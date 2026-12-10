/* Offline allocation probe: no credentials, HTTP or production limit changes. */
#include "aqm_runtime.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
typedef union { double alignment; size_t bytes; } header_t;
static size_t live,peak,allocations,small_live,small_peak;
static void *tracked_malloc(size_t n) {
 header_t *h=malloc(sizeof(*h)+n);if(!h)return NULL;h->bytes=n;
 live+=n;allocations++;if(live>peak)peak=live;
 if(n<=16384){small_live+=n;if(small_live>small_peak)small_peak=small_live;}
 return h+1;
}
static void tracked_free(void *p) {
 if(!p)return;header_t *h=(header_t*)p-1;live-=h->bytes;if(h->bytes<=16384)small_live-=h->bytes;free(h);
}
static char *read_file(const char *path,size_t *length) {
 FILE *f=fopen(path,"rb");if(!f)return NULL;fseek(f,0,SEEK_END);long n=ftell(f);rewind(f);
 if(n<0||n>8*1024*1024){fclose(f);return NULL;}
 char *s=malloc((size_t)n+1);if(!s){fclose(f);return NULL;}
 if(fread(s,1,(size_t)n,f)!=(size_t)n){free(s);fclose(f);return NULL;}s[n]=0;fclose(f);*length=(size_t)n;return s;
}
typedef struct {size_t nodes,strings,string_bytes,tokens,max_depth;} counts_t;
static void count(const cJSON *v,size_t depth,counts_t *c) {
 if(!v)return;c->nodes++;if(depth>c->max_depth)c->max_depth=depth;
 if(v->string){c->strings++;c->tokens++;c->string_bytes+=strlen(v->string)+1;}
 if(cJSON_IsString(v)){c->strings++;c->tokens++;c->string_bytes+=strlen(v->valuestring)+1;}
 for(const cJSON *p=v->child;p;p=p->next)count(p,depth+1,c);
}
static int inspect(const char *path) {
 size_t n;char *s=read_file(path,&n);if(!s){fprintf(stderr,"Unable to read input\n");return 1;}
 peak=live;small_peak=small_live;allocations=0;
 cJSON *v=cJSON_ParseWithLength(s,n+1);counts_t c={0};count(v,1,&c);
 size_t parsed_live=live,parsed_peak=peak,parsed_allocs=allocations,parsed_small=small_peak;
 char *encoded=v?cJSON_PrintUnformatted(v):NULL;size_t encoded_bytes=encoded?strlen(encoded):0;
 printf("{\"file\":\"%s\",\"raw_bytes\":%zu,\"parse_ok\":%s,\"host_node_bytes\":%zu,\"nodes\":%zu,\"strings\":%zu,\"string_bytes\":%zu,\"quoted_tokens\":%zu,\"max_depth\":%zu,\"parse_live\":%zu,\"parse_peak\":%zu,\"parse_allocations\":%zu,\"small_allocation_peak\":%zu,\"esp32_live_estimate_node40\":%zu,\"serialize_bytes\":%zu,\"serialize_peak\":%zu,\"production_size_limit_exceeded\":%s,\"production_token_limit_exceeded\":%s}\n",
 path,n,v?"true":"false",sizeof(cJSON),c.nodes,c.strings,c.string_bytes,c.tokens,c.max_depth,parsed_live,parsed_peak,parsed_allocs,parsed_small,parsed_live>=c.nodes*(sizeof(cJSON)-40)?parsed_live-c.nodes*(sizeof(cJSON)-40):0,encoded_bytes,peak,n>60000?"true":"false",c.tokens>4096?"true":"false");
 cJSON_free(encoded);cJSON_Delete(v);free(s);return live?2:0;
}
typedef struct {const cJSON *body[3];unsigned cursor;int summary_status;} replay_t;
static int replay(void *context,const char *request,char *out,size_t cap) {
 replay_t *r=context;cJSON *q=cJSON_Parse(request);if(!q)return 1;
 const cJSON *kind=cJSON_GetObjectItemCaseSensitive(q,"kind");
 if(cJSON_IsString(kind)&&!strcmp(kind->valuestring,"credentials")){snprintf(out,cap,"{\"ok\":true}");cJSON_Delete(q);return 0;}
 if(r->cursor>=3){cJSON_Delete(q);return 2;}
 cJSON *reply=cJSON_CreateObject();cJSON_AddNumberToObject(reply,"status",r->cursor==2?r->summary_status:200);cJSON_AddItemToObject(reply,"body",cJSON_Duplicate(r->body[r->cursor++],1));
 char *s=cJSON_PrintUnformatted(reply);int code=!s||strlen(s)>=cap?1:0;if(!code)strcpy(out,s);
 cJSON_free(s);cJSON_Delete(reply);cJSON_Delete(q);return code;
}
static int run(const char *script_path,char **paths,int summary_status) {
 replay_t r={.summary_status=summary_status};size_t size;char *script=read_file(script_path,&size);if(!script)return 1;
 for(unsigned i=0;i<3;i++){char *s=read_file(paths[i],&size);if(!s)return 1;r.body[i]=cJSON_ParseWithLength(s,size+1);free(s);if(!r.body[i])return 1;}
 size_t baseline=live;peak=live;small_peak=small_live;
 char *output=malloc(32768);int code=aqm_run(script,"{\"access_token\":\"synthetic-replay-only\"}","[\"daily-cloudcode-pa.googleapis.com\",\"cloudcode-pa.googleapis.com\"]",1790985600,replay,NULL,&r,output,32768);
 size_t run_peak=peak;cJSON *result=cJSON_Parse(output);const cJSON *ok=cJSON_GetObjectItemCaseSensitive(result,"ok"),*error=cJSON_GetObjectItemCaseSensitive(result,"error"),*metrics=cJSON_GetObjectItemCaseSensitive(result,"metrics");
 const cJSON *data=cJSON_GetObjectItemCaseSensitive(result,"data"),*status=cJSON_GetObjectItemCaseSensitive(data,"status");
 printf("{\"data_status\":\"%s\",\"output_metric_count\":%d}\n",cJSON_IsString(status)?status->valuestring:"",cJSON_GetArraySize(cJSON_GetObjectItemCaseSensitive(data,"metrics")));
 printf("{\"runtime_http_test_limit\":1048576,\"runtime_lua_limit\":262144,\"json_token_limit\":4096,\"json_depth_limit\":16,\"ffi_code\":%d,\"ok\":%s,\"error\":\"%s\",\"replay_requests\":%u,\"cjson_baseline\":%zu,\"cjson_peak\":%zu,\"cjson_peak_extra\":%zu,\"lua_peak_bytes\":%.0f}\n",code,cJSON_IsTrue(ok)?"true":"false",cJSON_IsString(error)?error->valuestring:"",r.cursor,baseline,run_peak,run_peak-baseline,cJSON_GetObjectItemCaseSensitive(metrics,"lua_peak_bytes")?cJSON_GetObjectItemCaseSensitive(metrics,"lua_peak_bytes")->valuedouble:0);
 cJSON_Delete(result);for(unsigned i=0;i<3;i++)cJSON_Delete((cJSON*)r.body[i]);free(script);free(output);return live?2:0;
}
int run_allocation_faults(void);
int main(int argc,char **argv) {
 if (argc == 2 && strcmp(argv[1], "faults") == 0)
 {
   int result = run_allocation_faults();
   return result;
 }
 cJSON_Hooks hooks={tracked_malloc,tracked_free};cJSON_InitHooks(&hooks);
 if((argc==6||argc==7)&&!strcmp(argv[1],"run"))return run(argv[2],argv+3,argc==7?atoi(argv[6]):200);
 if(argc>=3&&!strcmp(argv[1],"inspect")){for(int i=2;i<argc;i++)if(inspect(argv[i]))return 1;return 0;}
 fprintf(stderr,"Usage: memory_probe inspect response.json ... | run adapter.lua load.json models.json summary.json [summary_status]\n");return 1;
}
