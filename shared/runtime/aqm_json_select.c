#include "aqm_json_select.h"
#include "aqm_runtime.h"
#ifdef ESP_PLATFORM
#include "esp_heap_caps.h"
#endif
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <math.h>
#define PATHS 16
#define SEGMENTS 8
#define DEPTH 16
#define KEY_BYTES 256
#define OPTION_BYTES 8192
typedef struct {uint16_t segment[SEGMENTS];uint8_t count;} path_t;
typedef struct {
 char key[KEY_BYTES+1];size_t index;uint16_t mask,key_size;
 uint8_t kind,state;bool selected,emitted,children;
} frame_t;
enum {T_NONE,T_STRING,T_NUMBER,T_LITERAL};
enum {N_MINUS,N_ZERO,N_INT,N_DOT,N_FRAC,N_EXP,N_SIGN,N_EXP_DIGITS};
struct aqm_json_selector {
 frame_t frames[DEPTH];path_t paths[PATHS];char pool[OPTION_BYTES];
 char *output;size_t output_size,output_limit,download_limit,received;
 const char *error,*literal;uint32_t unicode,high,utf8,utf8_min;
 uint8_t depth,path_count,token,number_state,escape,hex_digits,utf8_left,literal_at;
 bool key_token,token_selected,root_done,finished;char root_kind;
};
_Static_assert(sizeof(struct aqm_json_selector)<=16384,"Selector state must fit 16 KiB on 32/64-bit targets");

static void *selector_alloc(size_t size, bool zero)
{
#ifdef ESP_PLATFORM
 const uint32_t caps = MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT;
 size_t psram_size = heap_caps_get_total_size(caps);
 if (psram_size)
 {
  void *buffer;
  if (zero)
  {
   buffer = heap_caps_calloc(1, size, caps);
  }
  else
  {
   buffer = heap_caps_malloc(size, caps);
  }
  return buffer;
 }
#endif
 void *buffer;
 if (zero)
 {
  buffer = calloc(1, size);
 }
 else
 {
  buffer = malloc(size);
 }
 return buffer;
}

static int fail(aqm_json_selector *s,const char *error){if(!s->error)s->error=error;return -1;}
static int json_error(aqm_json_selector *s){return fail(s,"HTTP_SELECT_JSON");}
static int append(aqm_json_selector *s,const char *bytes,size_t n) {
 if(n>s->output_limit-s->output_size)return fail(s,"HTTP_SELECT_OUTPUT_LIMIT");
 memcpy(s->output+s->output_size,bytes,n);s->output_size+=n;s->output[s->output_size]=0;return 0;
}
static int put(aqm_json_selector *s,char c){return append(s,&c,1);}
static int write_key(aqm_json_selector *s,const frame_t *f) {
 if(put(s,'"'))return -1;
 for(unsigned i=0;i<f->key_size;i++) {
  unsigned char c=(unsigned char)f->key[i];
  if(c=='"'||c=='\\'){char escaped[2]={'\\',(char)c};if(append(s,escaped,2))return -1;}
  else if(c<32){char escaped[7];snprintf(escaped,sizeof(escaped),"\\u%04x",c);if(append(s,escaped,6))return -1;}
  else if(put(s,(char)c))return -1;
 }
 return append(s,"\":",2);
}
static int ensure_frame(aqm_json_selector *s,unsigned index);
static int prefix(aqm_json_selector *s,unsigned parents) {
 if(!parents)return 0;
 if(ensure_frame(s,parents-1))return -1;
 frame_t *p=&s->frames[parents-1];
 if(p->children&&put(s,','))return -1;
 p->children=true;
 return p->kind=='{'?write_key(s,p):0;
}
static int ensure_frame(aqm_json_selector *s,unsigned index) {
 frame_t *f=&s->frames[index];if(f->emitted)return 0;
 if(prefix(s,index)||put(s,(char)f->kind))return -1;
 f->emitted=true;return 0;
}
static void value_done(aqm_json_selector *s) {
 if(!s->depth){s->root_done=true;return;}
 frame_t *p=&s->frames[s->depth-1];p->state=4;if(p->kind=='[')p->index++;
}
static void match(aqm_json_selector *s,uint16_t *mask,bool *selected) {
 *mask=0;*selected=false;if(!s->depth)return;
 frame_t *p=&s->frames[s->depth-1];*selected=p->selected;
 char index[32];if(p->kind=='[')snprintf(index,sizeof(index),"%llu",(unsigned long long)p->index);
 const char *key=p->kind=='['?index:p->key;
 size_t length=p->kind=='['?strlen(index):p->key_size;
 unsigned position=s->depth-1;
 for(unsigned i=0;i<s->path_count;i++)if(p->mask&(1u<<i)) {
  const path_t *path=&s->paths[i];if(position>=path->count)continue;
  const char *segment=s->pool+path->segment[position];
  if(!strcmp(segment,"*")||(strlen(segment)==length&&!memcmp(segment,key,length))) {
   if(position+1==path->count)*selected=true;else *mask|=(uint16_t)(1u<<i);
  }
 }
}
static int begin_value(aqm_json_selector *s,unsigned char c) {
 uint16_t mask;bool selected;match(s,&mask,&selected);
 if(!s->depth)s->root_kind=(char)c;
 if(c=='{'||c=='[') {
  if(s->depth>=DEPTH)return json_error(s);
  unsigned i=s->depth++;frame_t *f=&s->frames[i];memset(f,0,sizeof(*f));
  f->kind=c;f->mask=i?mask:(uint16_t)((1u<<s->path_count)-1u);f->selected=selected;
  return selected?ensure_frame(s,i):0;
 }
 if(c!='"'&&c!='-'&&(c<'0'||c>'9')&&c!='t'&&c!='f'&&c!='n')return json_error(s);
 s->token_selected=selected;s->key_token=false;
 if(selected&&prefix(s,s->depth))return -1;
 if(selected&&put(s,(char)c))return -1;
 if(c=='"'){s->token=T_STRING;s->escape=s->utf8_left=0;s->high=0;}
 else if(c=='t'||c=='f'||c=='n'){s->token=T_LITERAL;s->literal=c=='t'?"true":c=='f'?"false":"null";s->literal_at=1;}
 else {s->token=T_NUMBER;s->number_state=c=='-'?N_MINUS:c=='0'?N_ZERO:N_INT;}
 return 0;
}
static int close_frame(aqm_json_selector *s) {
 frame_t *f=&s->frames[s->depth-1];if(f->emitted&&put(s,f->kind=='{'?'}':']'))return -1;
 s->depth--;value_done(s);return 0;
}
static int key_byte(aqm_json_selector *s,unsigned char c) {
 if(!s->key_token)return 0;
 frame_t *f=&s->frames[s->depth-1];
 if(f->key_size>=KEY_BYTES)return json_error(s);
 f->key[f->key_size++]=(char)c;f->key[f->key_size]=0;return 0;
}
static int key_codepoint(aqm_json_selector *s,uint32_t cp) {
 if(cp<0x80)return key_byte(s,(unsigned char)cp);
 if(cp<0x800){if(key_byte(s,(unsigned char)(0xc0|(cp>>6))))return -1;}
 else if(cp<0x10000){if(key_byte(s,(unsigned char)(0xe0|(cp>>12)))||key_byte(s,(unsigned char)(0x80|((cp>>6)&63))))return -1;}
 else {if(key_byte(s,(unsigned char)(0xf0|(cp>>18)))||key_byte(s,(unsigned char)(0x80|((cp>>12)&63)))||key_byte(s,(unsigned char)(0x80|((cp>>6)&63))))return -1;}
 return key_byte(s,(unsigned char)(0x80|(cp&63)));
}
static int string_byte(aqm_json_selector *s,unsigned char c) {
 if(s->token_selected&&put(s,(char)c))return -1;
 if(s->utf8_left) {
  if((c&0xc0)!=0x80)return json_error(s);
  s->utf8=(s->utf8<<6)|(c&63);s->utf8_left--;
  if(!s->utf8_left&&(s->utf8<s->utf8_min||s->utf8>0x10ffff||(s->utf8>=0xd800&&s->utf8<=0xdfff)))return json_error(s);
  return key_byte(s,c);
 }
 if(s->escape==3){if(c!='\\')return json_error(s);s->escape=4;return 0;}
 if(s->escape==4){if(c!='u')return json_error(s);s->escape=2;s->hex_digits=0;s->unicode=0;return 0;}
 if(s->escape==2) {
  unsigned digit;if(c>='0'&&c<='9')digit=c-'0';else if(c>='a'&&c<='f')digit=c-'a'+10;else if(c>='A'&&c<='F')digit=c-'A'+10;else return json_error(s);
  s->unicode=s->unicode*16+digit;if(++s->hex_digits<4)return 0;
  uint32_t cp=s->unicode;s->escape=0;
  if(s->high){if(cp<0xdc00||cp>0xdfff)return json_error(s);cp=0x10000+((s->high-0xd800)<<10)+(cp-0xdc00);s->high=0;}
  else if(cp>=0xd800&&cp<=0xdbff){s->high=cp;s->escape=3;return 0;}
  else if(cp>=0xdc00&&cp<=0xdfff)return json_error(s);
  return key_codepoint(s,cp);
 }
 if(s->escape==1) {
  s->escape=0;if(c=='u'){s->escape=2;s->unicode=0;s->hex_digits=0;return 0;}
  const char *names="\"\\/bfnrt",*values="\"\\/\b\f\n\r\t";const char *p=strchr(names,c);
  return c&&p?key_byte(s,(unsigned char)values[p-names]):json_error(s);
 }
 if(c=='"'){s->token=T_NONE;if(s->key_token)s->frames[s->depth-1].state=2;else value_done(s);return 0;}
 if(c=='\\'){s->escape=1;return 0;}
 if(c<32)return json_error(s);
 if(c>=0x80) {
  if(c>=0xc2&&c<=0xdf){s->utf8=c&31;s->utf8_left=1;s->utf8_min=0x80;}
  else if(c>=0xe0&&c<=0xef){s->utf8=c&15;s->utf8_left=2;s->utf8_min=0x800;}
  else if(c>=0xf0&&c<=0xf4){s->utf8=c&7;s->utf8_left=3;s->utf8_min=0x10000;}
  else return json_error(s);
 }
 return key_byte(s,c);
}
static bool number_complete(const aqm_json_selector *s){return s->number_state==N_ZERO||s->number_state==N_INT||s->number_state==N_FRAC||s->number_state==N_EXP_DIGITS;}
/* 1 means the character terminates the number and must be consumed again. */
static int number_byte(aqm_json_selector *s,unsigned char c) {
 bool digit=c>='0'&&c<='9';unsigned state=s->number_state;
 if(state==N_MINUS){if(!digit)return json_error(s);s->number_state=c=='0'?N_ZERO:N_INT;}
 else if(state==N_DOT){if(!digit)return json_error(s);s->number_state=N_FRAC;}
 else if(state==N_EXP){if(c=='+'||c=='-')s->number_state=N_SIGN;else if(digit)s->number_state=N_EXP_DIGITS;else return json_error(s);}
 else if(state==N_SIGN){if(!digit)return json_error(s);s->number_state=N_EXP_DIGITS;}
 else if(digit){if(state==N_ZERO)return json_error(s);}
 else if(c=='.'&&(state==N_ZERO||state==N_INT))s->number_state=N_DOT;
 else if((c=='e'||c=='E')&&(state==N_ZERO||state==N_INT||state==N_FRAC))s->number_state=N_EXP;
 else {if(!number_complete(s))return json_error(s);s->token=T_NONE;value_done(s);return 1;}
 return s->token_selected?put(s,(char)c):0;
}
static int consume(aqm_json_selector *s,unsigned char c) {
 if(s->token==T_STRING)return string_byte(s,c);
 if(s->token==T_LITERAL){if(c!=(unsigned char)s->literal[s->literal_at])return json_error(s);if(s->token_selected&&put(s,(char)c))return -1;if(!s->literal[++s->literal_at]){s->token=T_NONE;value_done(s);}return 0;}
 if(s->token==T_NUMBER){int result=number_byte(s,c);if(result<=0)return result;}
 if(c==' '||c=='\t'||c=='\r'||c=='\n')return 0;
 if(s->root_done)return json_error(s);
 if(!s->depth)return begin_value(s,c);
 frame_t *p=&s->frames[s->depth-1];
 if(p->kind=='{') {
  if(p->state==0||p->state==1){if(c=='}'&&p->state==0)return close_frame(s);if(c!='"')return json_error(s);p->key_size=0;p->key[0]=0;s->token=T_STRING;s->key_token=true;s->token_selected=false;s->escape=s->utf8_left=0;s->high=0;return 0;}
  if(p->state==2){if(c!=':')return json_error(s);p->state=3;return 0;}
  if(p->state==4){if(c=='}')return close_frame(s);if(c!=',')return json_error(s);p->state=1;return 0;}
 } else {
  if(p->state==4){if(c==']')return close_frame(s);if(c!=',')return json_error(s);p->state=1;return 0;}
  if(c==']'&&p->state==0)return close_frame(s);
 }
 return begin_value(s,c);
}
static bool bounded_integer(const cJSON *v,size_t max,size_t *out) {
 if(!cJSON_IsNumber(v)||!isfinite(v->valuedouble)||v->valuedouble<1||v->valuedouble>max||floor(v->valuedouble)!=v->valuedouble)return false;
 *out=(size_t)v->valuedouble;return true;
}
static bool valid_utf8(const char *text) {
 uint32_t cp=0,min=0;unsigned left=0;
 for(const unsigned char *p=(const unsigned char *)text;*p;p++) {
  unsigned char c=*p;
  if(left) {
   if((c&0xc0)!=0x80)return false;
   cp=(cp<<6)|(c&63);
   if(!--left&&(cp<min||cp>0x10ffff||(cp>=0xd800&&cp<=0xdfff)))return false;
  } else if(c>=0x80) {
   if(c>=0xc2&&c<=0xdf){cp=c&31;left=1;min=0x80;}
   else if(c>=0xe0&&c<=0xef){cp=c&15;left=2;min=0x800;}
   else if(c>=0xf0&&c<=0xf4){cp=c&7;left=3;min=0x10000;}
   else return false;
  }
 }
 return left==0;
}
aqm_json_selector *aqm_select_create(const char *options) {
 if(!options||strlen(options)>OPTION_BYTES)return NULL;
 cJSON *o=aqm_json_parse(options,strlen(options));if(!cJSON_IsObject(o)){cJSON_Delete(o);return NULL;}
 const cJSON *mode=cJSON_GetObjectItemCaseSensitive(o,"mode"),*keep=cJSON_GetObjectItemCaseSensitive(o,"keep");size_t output,download;
 bool valid=cJSON_IsString(mode)&&!strcmp(mode->valuestring,"json_select")&&cJSON_IsArray(keep)&&cJSON_GetArraySize(keep)>=1&&cJSON_GetArraySize(keep)<=PATHS&&
 bounded_integer(cJSON_GetObjectItemCaseSensitive(o,"max_output_bytes"),60000,&output)&&bounded_integer(cJSON_GetObjectItemCaseSensitive(o,"max_download_bytes"),1048576,&download);
 for(const cJSON *p=o->child;p;p=p->next)if(strcmp(p->string,"mode")&&strcmp(p->string,"keep")&&strcmp(p->string,"max_output_bytes")&&strcmp(p->string,"max_download_bytes"))valid=false;
 aqm_json_selector *s = NULL;
 if (valid)
 {
  s = selector_alloc(sizeof(*s), true);
 }
 if (!s)
 {
  cJSON_Delete(o);
  return NULL;
 }
 s->output_limit=output;s->download_limit=download;size_t used=0;
 const cJSON *path;cJSON_ArrayForEach(path,keep) {
  if(!cJSON_IsArray(path)||cJSON_GetArraySize(path)<1||cJSON_GetArraySize(path)>SEGMENTS){valid=false;break;}
  path_t *v=&s->paths[s->path_count++];const cJSON *segment;
  cJSON_ArrayForEach(segment,path) {
   if(!cJSON_IsString(segment)||strlen(segment->valuestring)>KEY_BYTES||!valid_utf8(segment->valuestring)){valid=false;break;}
   size_t n=strlen(segment->valuestring)+1;if(n>OPTION_BYTES-used){valid=false;break;}
   v->segment[v->count++]=(uint16_t)used;memcpy(s->pool+used,segment->valuestring,n);used+=n;
  }
  if(!valid)break;
 }
 cJSON_Delete(o);
 if (valid)
 {
  s->output = selector_alloc(output + 1, false);
 }
 if(!valid||!s->output){aqm_select_destroy(s);return NULL;}s->output[0]=0;return s;
}
int aqm_select_feed(aqm_json_selector *s,const char *bytes,size_t n) {
 if(!s||s->error)return -1;
 if(s->finished||(!bytes&&n))return json_error(s);
 if(n>s->download_limit-s->received){s->received=n>SIZE_MAX-s->received?SIZE_MAX:s->received+n;return fail(s,"HTTP_SELECT_DOWNLOAD_LIMIT");}
 s->received+=n;for(size_t i=0;i<n;i++)if(consume(s,(unsigned char)bytes[i]))return -1;return 0;
}
int aqm_select_finish(aqm_json_selector *s) {
 if(!s||s->error)return -1;
 if(s->finished)return 0;
 if(s->token==T_NUMBER&&number_complete(s)){s->token=T_NONE;value_done(s);}
 if(s->token||s->depth||!s->root_done)return json_error(s);
 if(!s->output_size&&append(s,s->root_kind=='{'?"{}":s->root_kind=='['?"[]":"null",s->root_kind=='{'||s->root_kind=='['?2:4))return -1;
 cJSON *v=aqm_json_parse(s->output,s->output_size);if(!v)return json_error(s);cJSON_Delete(v);s->finished=true;return 0;
}
const char *aqm_select_output(const aqm_json_selector *s){return s&&s->finished&&!s->error?s->output:NULL;}
size_t aqm_select_output_size(const aqm_json_selector *s){return s&&s->finished&&!s->error?s->output_size:0;}
const char *aqm_select_error(const aqm_json_selector *s){return s?s->error:"HTTP_SELECT_OPTIONS";}
size_t aqm_select_received(const aqm_json_selector *s){return s?s->received:0;}
void aqm_select_destroy(aqm_json_selector *s){if(s){free(s->output);free(s);}}
