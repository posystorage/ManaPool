#include "aqm_json_select.h"
#include "aqm_runtime.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static unsigned checks;
static const char *options = "{\"mode\":\"json_select\",\"keep\":[[\"items\",\"*\",\"quota\"],[\"meta\",\"id\"],[\"error\"]],\"max_output_bytes\":16384,\"max_download_bytes\":262144}";
static void equal_json(const char *actual,const char *expected) {
 cJSON *a=aqm_json_parse(actual,strlen(actual)),*b=aqm_json_parse(expected,strlen(expected));
 if(!a||!b||!cJSON_Compare(a,b,1)){fprintf(stderr,"Expected %s, got %s\n",expected,actual);abort();}
 cJSON_Delete(a);cJSON_Delete(b);checks++;
}
static void run(const char *opts,const char *input,size_t n,const char *expected,const char *error) {
 /* Every token boundary, plus changing irregular boundaries. */
 for(unsigned chunk=1;chunk<=19;chunk++) {
  aqm_json_selector *s=aqm_select_create(opts);assert(s);assert(!aqm_select_output(s));
  size_t at=0;int result=0;
  while(at<n&&!result){size_t take=chunk==19?((at*7+13)%47+1):chunk;if(take>n-at)take=n-at;result=aqm_select_feed(s,input+at,take);at+=take;}
  if(!result)result=aqm_select_finish(s);
  if(error){if(!result||!aqm_select_error(s)||strcmp(error,aqm_select_error(s))){fprintf(stderr,"Bad error for %.*s: %s\n",(int)n,input,aqm_select_error(s));abort();}assert(!aqm_select_output(s));}
  else {assert(!result);assert(!aqm_select_error(s));assert(!aqm_select_finish(s));assert(aqm_select_received(s)==n);assert(aqm_select_output_size(s)==strlen(aqm_select_output(s)));equal_json(aqm_select_output(s),expected);}
  aqm_select_destroy(s);checks++;
 }
}
#define OK(opts,input,expected) run(opts,input,sizeof(input)-1,expected,NULL)
#define BAD(input) run(options,input,sizeof(input)-1,NULL,"HTTP_SELECT_JSON")
static void selection(void) {
 OK(options,"{\"skip\":{\"nested\":[true,null,0]},\"items\":[{\"quota\":0,\"name\":\"a\"},{\"name\":\"b\"},{\"quota\":{\"left\":2,\"reset\":\"now\"}}],\"meta\":{\"id\":\"A\",\"hidden\":9}}","{\"items\":[{\"quota\":0},{\"quota\":{\"left\":2,\"reset\":\"now\"}}],\"meta\":{\"id\":\"A\"}}");
 OK(options,"{\"items\":{\"first\":{\"quota\":false},\"second\":{\"quota\":null}},\"error\":{\"code\":403}}","{\"items\":{\"first\":{\"quota\":false},\"second\":{\"quota\":null}},\"error\":{\"code\":403}}");
 OK(options,"{\"items\":[{},[],1,\"s\",null],\"meta\":{},\"irrelevant\":\"long\"}","{}");
 OK(options,"[1,{},null]","[]");OK(options,"42","null");OK(options,"\"hello\"","null");OK(options,"true","null");
 const char *root_wildcard="{\"mode\":\"json_select\",\"keep\":[[\"*\"]],\"max_output_bytes\":1024,\"max_download_bytes\":4096}";
 OK(root_wildcard,"[1,{},[],false,\"汉字\"]","[1,{},[],false,\"汉字\"]");
 OK(root_wildcard,"{\"a\":{},\"b\":[],\"c\":null}","{\"a\":{},\"b\":[],\"c\":null}");
 const char *empty_key="{\"mode\":\"json_select\",\"keep\":[[\"\"]],\"max_output_bytes\":1024,\"max_download_bytes\":4096}";
 OK(empty_key,"{\"\":1,\"skip\":2}","{\"\":1}");
 const char *siblings="{\"mode\":\"json_select\",\"keep\":[[\"a\",\"x\"],[\"a\",\"y\"],[\"b\",\"1\"],[\"empty\"],[\"whole\"],[\"whole\",\"nested\"]],\"max_output_bytes\":1024,\"max_download_bytes\":4096}";
 OK(siblings,"{\"a\":{\"x\":-0.25e+2,\"omit\":1,\"y\":1E-3},\"b\":[10,20,30],\"empty\":[],\"whole\":{\"nested\":{},\"k\":\"v\"}}","{\"a\":{\"x\":-25,\"y\":0.001},\"b\":[20],\"empty\":[],\"whole\":{\"nested\":{},\"k\":\"v\"}}");
 const char *unicode="{\"mode\":\"json_select\",\"keep\":[[\"汉字\"],[\"😀\"],[\"a\\\"b\"],[\"a\\nb\"]],\"max_output_bytes\":1024,\"max_download_bytes\":4096}";
 OK(unicode,"{\"\\u6c49字\":\"raw😀 / \\\" \\t \\uD83D\\uDE00\",\"\\ud83d\\ude00\":7,\"a\\\"b\":true,\"a\\nb\":false}","{\"汉字\":\"raw😀 / \\\" \\t 😀\",\"😀\":7,\"a\\\"b\":true,\"a\\nb\":false}");
 OK(options,"{\"skip\":\"\\u0000\",\"meta\":{\"id\":1}}","{\"meta\":{\"id\":1}}");
 BAD("{\"error\":\"\\u0000\"}");BAD("{\"error\":1,\"error\":2}");
 OK(options,"{\"skip\":1,\"skip\":2}","{}");
}
static void malformed(void) {
 BAD("");BAD(" ");BAD("{");BAD("[");BAD("{\"skip\" 1}");BAD("{\"skip\":1 \"next\":2}");BAD("{\"skip\":1,}");BAD("[1,]");BAD("[1 2]");BAD("{\"skip\":01}");BAD("{\"skip\":-.2}");BAD("{\"skip\":1.}");BAD("{\"skip\":1e}");BAD("{\"skip\":1e+}");BAD("{\"skip\":+1}");BAD("{\"skip\":NaN}");BAD("{\"skip\":tru}");BAD("{\"skip\":truefalse}");BAD("{\"skip\":null} trailing");BAD("{}{}");
 BAD("{\"skip\":\"\\x\"}");BAD("{\"skip\":\"\\u123\"}");BAD("{\"skip\":\"\\ud800\"}");BAD("{\"skip\":\"\\udc00\"}");BAD("{\"skip\":\"\\ud800\\u0041\"}");BAD("{\"skip\":\"a\nb\"}");BAD("{\"skip\":\"unterminated}");BAD("{\"skip\":\"\xc0\xaf\"}");BAD("{\"skip\":\"\xed\xa0\x80\"}");BAD("{\"skip\":\"\xf4\x90\x80\x80\"}");BAD("{\"skip\":\"\xe2\x82\"}");BAD("{\"skip\":\"\x80\"}");
 const char nul_escape[]={'{','"','s','"',':','"','\\',0,'"','}'};run(options,nul_escape,sizeof(nul_escape),NULL,"HTTP_SELECT_JSON");
}
static void limits(void) {
 char body[1024];size_t n=0;
 for(unsigned i=0;i<16;i++)body[n++]='[';for(unsigned i=0;i<16;i++)body[n++]=']';body[n]=0;run(options,body,n,"[]",NULL);
 body[n++]=' ';body[n]=0; /* A separate 17-deep document must fail even when discarded. */
 n=0;for(unsigned i=0;i<17;i++)body[n++]='[';for(unsigned i=0;i<17;i++)body[n++]=']';run(options,body,n,NULL,"HTTP_SELECT_JSON");
 n=0;body[n++]='{';body[n++]='"';memset(body+n,'k',256);n+=256;memcpy(body+n,"\":1}",4);n+=4;run(options,body,n,"{}",NULL);
 n=0;body[n++]='{';body[n++]='"';memset(body+n,'k',257);n+=257;memcpy(body+n,"\":1}",4);n+=4;run(options,body,n,NULL,"HTTP_SELECT_JSON");
 const char *small="{\"mode\":\"json_select\",\"keep\":[[\"error\"]],\"max_output_bytes\":11,\"max_download_bytes\":128}";
 OK(small,"{\"error\":0}","{\"error\":0}");run(small,"{\"error\":12}",12,NULL,"HTTP_SELECT_OUTPUT_LIMIT");
 const char *download="{\"mode\":\"json_select\",\"keep\":[[\"error\"]],\"max_output_bytes\":128,\"max_download_bytes\":10}";
 run(download,"{\"skip\":123}",12,NULL,"HTTP_SELECT_DOWNLOAD_LIMIT");
 aqm_json_selector *s=aqm_select_create(options);assert(s);assert(!aqm_select_feed(s,"{\"skip\":\"",9));
 char bytes[2048];memset(bytes,'x',sizeof(bytes));for(unsigned i=0;i<100;i++)assert(!aqm_select_feed(s,bytes,sizeof(bytes)));
 assert(!aqm_select_feed(s,"\",\"error\":7}",12));assert(!aqm_select_finish(s));equal_json(aqm_select_output(s),"{\"error\":7}");assert(aqm_select_received(s)==204821);aqm_select_destroy(s);
}
static void invalid_options(void) {
 const char *bad[]={"{}","null","{\"mode\":\"json_select\",\"keep\":[],\"max_output_bytes\":1,\"max_download_bytes\":1}","{\"mode\":\"json_select\",\"keep\":[[]],\"max_output_bytes\":1,\"max_download_bytes\":1}","{\"mode\":\"json_select\",\"keep\":[[1]],\"max_output_bytes\":1,\"max_download_bytes\":1}","{\"mode\":\"json_select\",\"keep\":[[\"x\"]],\"max_output_bytes\":60001,\"max_download_bytes\":1}","{\"mode\":\"json_select\",\"keep\":[[\"x\"]],\"max_output_bytes\":1,\"max_download_bytes\":1048577}","{\"mode\":\"json_select\",\"keep\":[[\"x\"]],\"max_output_bytes\":1.5,\"max_download_bytes\":1}","{\"mode\":\"json_select\",\"keep\":[[\"x\"]],\"max_output_bytes\":0,\"max_download_bytes\":1}","{\"mode\":\"json_select\",\"keep\":[[\"x\"]],\"max_output_bytes\":1,\"max_download_bytes\":1,\"unknown\":1}","{\"mode\":\"json_select\",\"mode\":\"json_select\",\"keep\":[[\"x\"]],\"max_output_bytes\":1,\"max_download_bytes\":1}","{\"mode\":\"json_select\",\"keep\":[[\"1\",\"2\",\"3\",\"4\",\"5\",\"6\",\"7\",\"8\",\"9\"]],\"max_output_bytes\":1,\"max_download_bytes\":1}"};
 for(unsigned i=0;i<sizeof(bad)/sizeof(*bad);i++){assert(!aqm_select_create(bad[i]));checks++;}
 assert(!aqm_select_create(NULL));assert(!strcmp(aqm_select_error(NULL),"HTTP_SELECT_OPTIONS"));
 assert(!aqm_select_create("{\"mode\":\"json_select\",\"keep\":[[\"\xff\"]],\"max_output_bytes\":1,\"max_download_bytes\":1}"));
 char many[1024];strcpy(many,"{\"mode\":\"json_select\",\"keep\":[");for(unsigned i=0;i<17;i++)strcat(many,i?",[\"x\"]":"[\"x\"]");strcat(many,"],\"max_output_bytes\":1,\"max_download_bytes\":1}");assert(!aqm_select_create(many));
}
static void generated(void) {
 /* Independent DOM projection oracle over many object/array mixtures. */
 for(unsigned seed=0;seed<150;seed++) {
  cJSON *doc=cJSON_CreateObject(),*items=cJSON_AddArrayToObject(doc,"items"),*expect=cJSON_CreateObject(),*selected=cJSON_CreateArray();
  cJSON_AddStringToObject(doc,"discard","escaped \" text \\ and 汉字😀");
  for(unsigned i=0;i<8;i++) {
   cJSON *item=cJSON_CreateObject();cJSON_AddItemToArray(items,item);cJSON_AddNumberToObject(item,"noise",seed+i);
   if((seed+i)%3) {cJSON *value=(seed+i)%2?cJSON_CreateNumber((double)(seed*13+i)/7):cJSON_CreateString("汉字😀");cJSON_AddItemToObject(item,"quota",value);cJSON *retained=cJSON_CreateObject();cJSON_AddItemToObject(retained,"quota",cJSON_Duplicate(value,1));cJSON_AddItemToArray(selected,retained);}
  }
  cJSON_AddItemToObject(expect,"items",selected);cJSON *meta=cJSON_AddObjectToObject(doc,"meta"),*metakeep=cJSON_AddObjectToObject(expect,"meta");cJSON_AddNumberToObject(meta,"id",seed);cJSON_AddNumberToObject(meta,"noise",42);cJSON_AddNumberToObject(metakeep,"id",seed);
  char *input=cJSON_PrintUnformatted(doc),*expected=cJSON_PrintUnformatted(expect);run(options,input,strlen(input),expected,NULL);cJSON_free(input);cJSON_free(expected);cJSON_Delete(doc);cJSON_Delete(expect);
 }
}
int main(void){selection();malformed();limits();invalid_options();generated();printf("JSON selector: %u checks passed\n",checks);return 0;}
