#include "aqm_runtime.h"
#include "card_layout.h"
#include "aqm_card.h"
#include <assert.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#undef assert
#define assert(condition) do { if(!(condition)) { fprintf(stderr,"Assertion failed at line %d: %s\n",__LINE__,#condition);exit(1); } } while(0)
static cJSON *parse(const char *s) {cJSON *v=aqm_json_parse(s,strlen(s));assert(v);return v;}
LV_FONT_DECLARE(ui_font_14);
LV_FONT_DECLARE(ui_font_10);
LV_FONT_DECLARE(ui_font_12);
LV_FONT_DECLARE(ui_font_18);
LV_FONT_DECLARE(ui_font_24);
LV_FONT_DECLARE(ui_font_40);
static void pixels_and_fonts(void) {
 const char *layout="{\"schema\":\"aqm.card/v2\",\"width\":178,\"height\":138,\"widgets\":[{\"id\":\"x\",\"type\":\"value\",\"x\":0,\"y\":0,\"width\":100,\"height\":24,\"font\":18,\"text\":\"\",\"binding\":\"value\",\"metric_tag\":\"chosen\"}]}";
 unsigned char *a=malloc(178*138),*b=malloc(178*138);int width,height;
 assert(aqm_card_pixels(layout,"{\"metrics\":[{\"tag\":\"other\",\"label\":\"Other\",\"value\":99,\"unit\":\"\"},{\"tag\":\"chosen\",\"label\":\"Chosen\",\"value\":12,\"unit\":\"\"}]}",a,178*138,&width,&height)==0);
 assert(width==178&&height==138);
 assert(aqm_card_pixels(layout,"{\"metrics\":[{\"tag\":\"chosen\",\"label\":\"Chosen\",\"value\":12,\"unit\":\"\"},{\"tag\":\"other\",\"label\":\"Other\",\"value\":99,\"unit\":\"\"}]}",b,178*138,&width,&height)==0);
 assert(!memcmp(a,b,178*138));
 assert(aqm_card_pixels(layout,"{\"metrics\":[{\"tag\":\"chosen\",\"label\":\"Chosen\",\"value\":null,\"unit\":\"\"}]}",a,178*138,&width,&height)==0);
 assert(aqm_card_pixels(layout,"{}",b,178*138,&width,&height)==0);assert(!memcmp(a,b,178*138));
 cJSON *j=parse(layout);cJSON *w=cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(j,"widgets"),0);
 cJSON_ReplaceItemInObjectCaseSensitive(w,"binding",cJSON_CreateString(""));cJSON_ReplaceItemInObjectCaseSensitive(w,"text",cJSON_CreateString("--"));char *literal=cJSON_PrintUnformatted(j);
 assert(aqm_card_pixels(literal,"{}",b,178*138,&width,&height)==0);assert(!memcmp(a,b,178*138));free(literal);
 cJSON_ReplaceItemInObjectCaseSensitive(w,"text",cJSON_CreateString("Static note 123"));literal=cJSON_PrintUnformatted(j);
 assert(aqm_card_pixels(literal,"{\"metrics\":[]}",a,178*138,&width,&height)==0);
 assert(memcmp(a,b,178*138));bool static_ink=false;for(int i=0;i<178*138;i++)if(a[i]==0)static_ink=true;assert(static_ink);free(literal);
 cJSON_ReplaceItemInObjectCaseSensitive(w,"type",cJSON_CreateString("bar"));cJSON_ReplaceItemInObjectCaseSensitive(w,"binding",cJSON_CreateString("remaining_percent"));literal=cJSON_PrintUnformatted(j);
 assert(aqm_card_pixels(literal,"{\"metrics\":[{\"tag\":\"chosen\",\"value\":null,\"remaining_percent\":50,\"status\":\"unavailable\"}]}",a,178*138,&width,&height)==0);
 for(int y=0;y<138;y++)for(int x=0;x<178;x++){bool border=x<100&&y<24&&(x==0||x==99||y==0||y==23);assert(a[y*178+x]==(border?0:255));}
 for(int pct=0;pct<=100;pct+=50){char values[160];snprintf(values,sizeof(values),"{\"metrics\":[{\"tag\":\"chosen\",\"value\":0,\"remaining_percent\":%d}]}",pct);assert(aqm_card_pixels(literal,values,b,178*138,&width,&height)==0);
  for(int y=0;y<138;y++)for(int x=0;x<178;x++){bool border=x<100&&y<24&&(x==0||x==99||y==0||y==23);bool fill=x>=1&&x<1+98*pct/100&&y>=1&&y<23;assert(b[y*178+x]==(border||fill?0:255));}
  if(pct==0)assert(!memcmp(a,b,178*138));
 }free(literal);cJSON_Delete(j);
 assert(aqm_card_pixels(NULL,"{}",a,178*138,&width,&height)==-1);
 assert(aqm_card_pixels(layout,"{\"valid\":false,\"metrics\":[{\"tag\":\"dup\",\"value\":1},{\"tag\":\"dup\",\"value\":2}]}",a,178*138,&width,&height)==-1);
 const lv_font_t *fonts[]={&ui_font_14,&ui_font_18,&ui_font_24,&ui_font_40};
 for(unsigned i=0;i<4;i++){lv_font_glyph_dsc_t glyph;assert(lv_font_get_glyph_dsc(fonts[i],&glyph,0x6635,0));assert(lv_font_get_glyph_dsc(fonts[i],&glyph,0x79f0,0));assert(lv_font_get_glyph_dsc(fonts[i],&glyph,'@',0));assert(glyph.box_w>5&&glyph.box_h>5);}
 /* Text must occupy multiple rows; equal blank renders are not a font test. */
 assert(aqm_card_pixels(layout,"{\"metrics\":[{\"tag\":\"chosen\",\"value\":12}]}",a,178*138,&width,&height)==0);
 unsigned ink_rows=0;for(int y=0;y<24;y++){bool ink=false;for(int x=0;x<100;x++)if(!a[y*178+x])ink=true;if(ink)ink_rows++;}printf("Text ink rows: %u\n",ink_rows);assert(ink_rows>=10);
 free(a);free(b);
}
static void card_v3(void) {
 char out[64];card_reset_in_zh("267400",1000,out,sizeof(out));assert(!strcmp(out,"3天2时"));
 card_reset_in_zh("9040",1000,out,sizeof(out));assert(!strcmp(out,"2时14分"));
 card_reset_in_zh(NULL,1000,out,sizeof(out));assert(!out[0]);
 card_reset_in_zh("1000",1000,out,sizeof(out));assert(!strcmp(out,"待刷新"));
 card_value_unit("12.5","CNY",true,out,sizeof(out));assert(!strcmp(out,"¥12.5"));
 card_value_unit("42","%",true,out,sizeof(out));assert(!strcmp(out,"42%"));
 assert(!strcmp(card_plan_tag("codex"," ProLite "),"PRO100"));
 assert(!strcmp(card_plan_tag("codex","pro"),"PRO200"));
 assert(!strcmp(card_plan_tag("antigravity","g1-ultra-tier"),"ULTRA"));
 assert(!card_plan_tag("antigravity","future-ultrapro")[0]);
 assert(ui_font_10.line_height==12&&ui_font_12.line_height==18&&ui_font_40.line_height==49);
 const lv_font_t *fonts[]={&ui_font_12,&ui_font_14,&ui_font_18,&ui_font_24,&ui_font_40};
 for(unsigned i=0;i<5;i++){lv_font_glyph_dsc_t g;assert(lv_font_get_glyph_dsc(fonts[i],&g,0x00a5,0));assert(lv_font_get_glyph_dsc(fonts[i],&g,0x20ac,0));assert(lv_font_get_glyph_dsc(fonts[i],&g,0x6635,0));}
 lv_font_glyph_dsc_t g;assert(!lv_font_get_glyph_dsc(&ui_font_10,&g,0x6635,0));
 cJSON *j=parse("{\"schema\":\"aqm.card/v3\",\"width\":178,\"height\":138,\"widgets\":[{\"id\":\"plan\",\"type\":\"badge\",\"x\":0,\"y\":0,\"width\":60,\"height\":16,\"font\":10,\"text\":\"\",\"binding\":\"plan_name\"},{\"id\":\"name\",\"type\":\"text\",\"x\":0,\"y\":20,\"width\":65,\"height\":18,\"font\":12,\"text\":\"\",\"binding\":\"display_name\"},{\"id\":\"val\",\"type\":\"value\",\"x\":0,\"y\":40,\"width\":100,\"height\":18,\"font\":12,\"text\":\"\",\"binding\":\"value_unit\",\"metric_tag\":\"q\"}]}");
 card_layout_t *l=calloc(1,sizeof(*l));assert(card_layout_parse(j,l));
 cJSON *name=cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(j,"widgets"),1);
 cJSON_ReplaceItemInObjectCaseSensitive(name,"font",cJSON_CreateNumber(10));assert(!card_layout_parse(j,l));
 cJSON_ReplaceItemInObjectCaseSensitive(name,"binding",cJSON_CreateString("value"));assert(!card_layout_parse(j,l));
 cJSON_ReplaceItemInObjectCaseSensitive(name,"binding",cJSON_CreateString("display_name"));
 cJSON_ReplaceItemInObjectCaseSensitive(name,"font",cJSON_CreateNumber(12));assert(card_layout_parse(j,l));
 cJSON *d=parse("{\"account\":{\"provider\":\"codex\",\"account_name\":\"Account\",\"remark\":\"中文备注非常非常长\\n第二行\"},\"subscription\":{\"plan\":\"prolite\"},\"metrics\":[{\"tag\":\"q\",\"value\":12.5,\"unit\":\"CNY\"}]}");
 card_data_t *data=calloc(1,sizeof(*data));card_data_parse(d,data);
 lv_display_t *display=lv_display_create(178,138);lv_obj_t *widgets[CARD_MAX_WIDGETS]={0};aqm_card_build(lv_display_get_screen_active(display),l,data,widgets);
 assert(!strcmp(lv_label_get_text(lv_obj_get_child(widgets[0],0)),"PRO100"));
 lv_obj_update_layout(lv_display_get_screen_active(display));
 assert(lv_obj_get_width(widgets[0])<60&&lv_obj_get_x(widgets[0])+lv_obj_get_width(widgets[0])==60);
 assert(lv_obj_get_height(widgets[0])==16);
 const char *s=lv_label_get_text(widgets[1]);assert(strstr(s,"...")&&!strchr(s,'\n')&&!strncmp(s,"中文",6));
 lv_point_t size;lv_text_get_size(&size,s,&ui_font_12,0,0,32767,LV_TEXT_FLAG_EXPAND);assert(size.x<=65);
 assert(!strcmp(lv_label_get_text(widgets[2]),"¥12.5"));
 strcpy(data->plan_name,"future-ultrapro");strcpy(data->remark,"  ");aqm_card_update(l,data,widgets);
 assert(lv_obj_has_flag(widgets[0],LV_OBJ_FLAG_HIDDEN));assert(!strcmp(lv_label_get_text(widgets[1]),"Account"));
 strcpy(data->plan_name,"plus");aqm_card_update(l,data,widgets);assert(!lv_obj_has_flag(widgets[0],LV_OBJ_FLAG_HIDDEN));
 lv_display_delete(display);free(l);free(data);cJSON_Delete(j);cJSON_Delete(d);
}
static void percentage_display(void) {
 char out[96];
 const struct {const char *value;const char *expected;} cases[]={
  {"98.69064","98.7%"},{"99.34532","99.3%"},{"100","100%"},
  {"42.0","42%"},{"0","0%"},{"99.99","100%"},{"0.05","0.1%"},
  {"-0.04","0%"},{"-0.05","0%"},{"-1.25","-1.2%"},{"1e1","10%"},
  {"0.049999999999999996","0%"},
  {"bad","bad%"},{"2cards","2cards%"},{"nan","nan%"},{"inf","inf%"},
  {"1e999","1e999%"},{"","--"}
 };
 for(unsigned i=0;i<sizeof(cases)/sizeof(cases[0]);i++){
  card_value_unit(cases[i].value,"%",true,out,sizeof(out));assert(!strcmp(out,cases[i].expected));
 }
 card_value_unit("98.69064","USD",true,out,sizeof(out));assert(!strcmp(out,"$98.69064"));
 card_value_unit("98.69064","",true,out,sizeof(out));assert(!strcmp(out,"98.69064"));
 card_value_unit("98.69064","%",false,out,sizeof(out));assert(!strcmp(out,"--"));
 cJSON *j=parse("{\"schema\":\"aqm.card/v3\",\"width\":178,\"height\":138,\"widgets\":[{\"id\":\"pct\",\"type\":\"value\",\"x\":0,\"y\":0,\"width\":44,\"height\":18,\"font\":12,\"text\":\"\",\"binding\":\"value_unit\",\"metric_tag\":\"quota\"},{\"id\":\"bar\",\"type\":\"bar\",\"x\":0,\"y\":20,\"width\":100,\"height\":4,\"font\":12,\"text\":\"\",\"binding\":\"remaining_percent\",\"metric_tag\":\"quota\"},{\"id\":\"raw\",\"type\":\"value\",\"x\":0,\"y\":30,\"width\":178,\"height\":18,\"font\":12,\"text\":\"\",\"binding\":\"value\",\"metric_tag\":\"quota\"}]}");
 card_layout_t *l=calloc(1,sizeof(*l));assert(card_layout_parse(j,l));
 cJSON *d=parse("{\"metrics\":[{\"tag\":\"quota\",\"value\":98.69064,\"unit\":\"%\",\"remaining_percent\":98.69064}]}");
 card_data_t *data=calloc(1,sizeof(*data));card_data_parse(d,data);
 assert(!strcmp(data->metrics[0].value,"98.69064"));assert(data->metrics[0].remaining_percent==98);
 lv_display_t *display=lv_display_create(178,138);lv_obj_t *widgets[CARD_MAX_WIDGETS]={0};
 aqm_card_build(lv_display_get_screen_active(display),l,data,widgets);lv_obj_update_layout(lv_display_get_screen_active(display));
 assert(!strcmp(lv_label_get_text(widgets[0]),"98.7%"));
 assert(!strcmp(lv_label_get_text(widgets[2]),"98.69064"));
 assert(lv_obj_get_width(lv_obj_get_child(widgets[1],0))==98*98/100);
 lv_point_t size;lv_text_get_size(&size,lv_label_get_text(widgets[0]),&ui_font_12,0,0,32767,LV_TEXT_FLAG_EXPAND);
 printf("Rounded percentage font12 width: %d / 44 px\n",(int)size.x);assert(size.x==35&&size.x<=44);
 assert(!strcmp(data->metrics[0].value,"98.69064"));
 data->metrics[0].available=false;aqm_card_update(l,data,widgets);assert(!strcmp(lv_label_get_text(widgets[0]),"--"));
 assert(lv_obj_has_flag(lv_obj_get_child(widgets[1],0),LV_OBJ_FLAG_HIDDEN));
 lv_display_delete(display);free(l);free(data);cJSON_Delete(j);cJSON_Delete(d);
}
static void date_and_visibility(void) {
 char out[128];
 const struct{const char *value;int offset;const char *expected;} cases[]={
  {"2025-12-31T20:30:00Z",480,"01/01 04:30"},
  {"2024-02-28T20:30:00Z",480,"02/29 04:30"},
  {"2024-03-01T00:30:00Z",-60,"02/29 23:30"},
  {"2023-03-01T00:30:00Z",-60,"02/28 23:30"},
  {"0",-840,"12/31 10:00"},{"0",840,"01/01 14:00"},
  {"253402300799",840,"01/01 13:59"},
  {"2026-10-14T08:30:00+08:00",480,"10/14 08:30"}
 };
 for(unsigned i=0;i<sizeof(cases)/sizeof(cases[0]);i++){assert(card_date_time(cases[i].value,cases[i].offset,"",out,sizeof(out)));assert(!strcmp(out,cases[i].expected));}
 const char *bad[]={NULL,"","bad","-1","253402300800","999999999999999999999999","2023-02-29T00:00:00Z","2026-10-14"};
 for(unsigned i=0;i<sizeof(bad)/sizeof(bad[0]);i++){assert(!card_date_time(bad[i],0,"到期 ",out,sizeof(out)));assert(!out[0]);}
 assert(!card_date_time("0",841,"",out,sizeof(out)));
 cJSON *j=parse("{\"schema\":\"aqm.card/v3\",\"width\":178,\"height\":138,\"widgets\":[{\"id\":\"count\",\"type\":\"value\",\"x\":0,\"y\":0,\"width\":178,\"height\":18,\"font\":12,\"text\":\"\",\"binding\":\"value_unit\",\"metric_tag\":\"count\",\"visible_when_positive\":\"count\"},{\"id\":\"date\",\"type\":\"text\",\"x\":0,\"y\":20,\"width\":178,\"height\":18,\"font\":12,\"text\":\"到期 \",\"binding\":\"date_time\",\"metric_tag\":\"expiry\",\"visible_when_positive\":\"count\",\"utc_offset_minutes\":480}]}");
 card_layout_t *l=calloc(1,sizeof(*l));assert(card_layout_parse(j,l));
 cJSON *date=cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(j,"widgets"),1);
 cJSON_ReplaceItemInObjectCaseSensitive(date,"utc_offset_minutes",cJSON_CreateNumber(840.5));assert(!card_layout_parse(j,l));
 cJSON_ReplaceItemInObjectCaseSensitive(date,"utc_offset_minutes",cJSON_CreateNumber(480));
 cJSON_ReplaceItemInObjectCaseSensitive(date,"font",cJSON_CreateNumber(10));assert(!card_layout_parse(j,l));
 cJSON_ReplaceItemInObjectCaseSensitive(date,"font",cJSON_CreateNumber(12));
 cJSON_ReplaceItemInObjectCaseSensitive(j,"schema",cJSON_CreateString("aqm.card/v2"));assert(!card_layout_parse(j,l));
 cJSON_ReplaceItemInObjectCaseSensitive(j,"schema",cJSON_CreateString("aqm.card/v3"));assert(card_layout_parse(j,l));
 cJSON *d=parse("{\"metrics\":[{\"tag\":\"count\",\"value\":2,\"unit\":\"张\"},{\"tag\":\"expiry\",\"value\":1767213000}]}");
 card_data_t *data=calloc(1,sizeof(*data));card_data_parse(d,data);assert(!strcmp(data->metrics[1].value,"1767213000"));
 lv_display_t *display=lv_display_create(178,138);lv_obj_t *widgets[CARD_MAX_WIDGETS]={0};aqm_card_build(lv_display_get_screen_active(display),l,data,widgets);
 assert(!lv_obj_has_flag(widgets[0],LV_OBJ_FLAG_HIDDEN)&&!lv_obj_has_flag(widgets[1],LV_OBJ_FLAG_HIDDEN));
 assert(!strcmp(lv_label_get_text(widgets[1]),"到期 01/01 04:30"));
 strcpy(data->metrics[0].value,"0");aqm_card_update(l,data,widgets);assert(lv_obj_has_flag(widgets[0],LV_OBJ_FLAG_HIDDEN)&&lv_obj_has_flag(widgets[1],LV_OBJ_FLAG_HIDDEN));
 strcpy(data->metrics[0].value,"3");aqm_card_update(l,data,widgets);assert(!lv_obj_has_flag(widgets[0],LV_OBJ_FLAG_HIDDEN)&&!lv_obj_has_flag(widgets[1],LV_OBJ_FLAG_HIDDEN));
 strcpy(data->metrics[1].value,"bad");aqm_card_update(l,data,widgets);assert(lv_obj_has_flag(widgets[1],LV_OBJ_FLAG_HIDDEN));
 data->metrics[1].available=false;aqm_card_update(l,data,widgets);assert(lv_obj_has_flag(widgets[1],LV_OBJ_FLAG_HIDDEN));
 strcpy(data->metrics[1].value,"1767213000");data->metrics[1].available=true;aqm_card_update(l,data,widgets);assert(!lv_obj_has_flag(widgets[1],LV_OBJ_FLAG_HIDDEN));
 data->metrics[0].available=false;aqm_card_update(l,data,widgets);assert(lv_obj_has_flag(widgets[0],LV_OBJ_FLAG_HIDDEN)&&lv_obj_has_flag(widgets[1],LV_OBJ_FLAG_HIDDEN));
 data->metrics[0].available=true;data->valid=false;aqm_card_update(l,data,widgets);assert(lv_obj_has_flag(widgets[0],LV_OBJ_FLAG_HIDDEN)&&lv_obj_has_flag(widgets[1],LV_OBJ_FLAG_HIDDEN));
 data->valid=true;l->widgets[1].visible=false;aqm_card_update(l,data,widgets);assert(!lv_obj_has_flag(widgets[0],LV_OBJ_FLAG_HIDDEN)&&lv_obj_has_flag(widgets[1],LV_OBJ_FLAG_HIDDEN));
 l->widgets[1].visible=true;aqm_card_update(l,data,widgets);assert(!lv_obj_has_flag(widgets[1],LV_OBJ_FLAG_HIDDEN));
 const char *invalid_counts[]={"-1","nan","inf","2cards",""};
 for(unsigned i=0;i<sizeof(invalid_counts)/sizeof(invalid_counts[0]);i++){strcpy(data->metrics[0].value,invalid_counts[i]);aqm_card_update(l,data,widgets);assert(lv_obj_has_flag(widgets[0],LV_OBJ_FLAG_HIDDEN));}
 lv_display_delete(display);cJSON_Delete(j);cJSON_Delete(d);free(l);free(data);
}
static void resets_and_subscription(void) {
 char out[64];
 const struct {const char *reset;int64_t now;const char *expected;} cases[]={
  {"9040",1000,"2h 14m"},{"267400",1000,"3d 2h"},{"1000",1000,"已到重置时间"},
  {"999",1000,"已到重置时间"},{NULL,1000,"--"},{"bad",1000,"--"},{"9040",0,"--"},
  {"1970-01-02T00:00:00Z",60,"23h 59m"},{"1970-01-02T08:00:00+08:00",60,"23h 59m"},
  {"1970-01-01T22:00:00-02:00",60,"23h 59m"},{"1970-01-02T00:00:00.999Z",60,"23h 59m"},
  {"2024-01-01T00:00:00Z",1704067140,"1m"},{"2024-02-29T00:00:00Z",1704067200,"59d 0h"},
  {"2023-02-29T00:00:00Z",1704067200,"--"},{"2024-01-01T00:00:00",1704067140,"--"}
 };
 for(unsigned i=0;i<sizeof(cases)/sizeof(cases[0]);i++){card_reset_in(cases[i].reset,cases[i].now,out,sizeof(out));assert(!strcmp(out,cases[i].expected));}
 cJSON *d=parse("{\"subscription\":{\"plan\":\"Pro\"},\"metrics\":[{\"tag\":\"quota\",\"label\":\"Quota\",\"value\":10,\"unit\":\"%\",\"reset_at\":1800000001}]}");assert(aqm_data_valid(d));
 cJSON_AddNumberToObject(d,"now",1799991961);card_data_t *data=calloc(1,sizeof(*data));card_data_parse(d,data);assert(!strcmp(data->plan_name,"Pro")&&!strcmp(data->metrics[0].reset_at,"1800000001"));card_reset_in(data->metrics[0].reset_at,data->now,out,sizeof(out));assert(!strcmp(out,"2h 14m"));
 cJSON *layout=parse("{\"schema\":\"aqm.card/v2\",\"width\":178,\"height\":138,\"widgets\":[{\"id\":\"plan\",\"type\":\"text\",\"x\":0,\"y\":0,\"width\":100,\"height\":24,\"font\":18,\"text\":\"\",\"binding\":\"plan_name\"},{\"id\":\"reset\",\"type\":\"text\",\"x\":0,\"y\":24,\"width\":150,\"height\":24,\"font\":18,\"text\":\"\",\"binding\":\"reset_in\",\"metric_tag\":\"quota\"},{\"id\":\"pct\",\"type\":\"value\",\"x\":0,\"y\":48,\"width\":100,\"height\":24,\"font\":18,\"text\":\"\",\"binding\":\"remaining_percent\",\"metric_tag\":\"quota\"}]}");
 card_layout_t *parsed=calloc(1,sizeof(*parsed));assert(card_layout_parse(layout,parsed));lv_display_t *display=lv_display_create(178,138);lv_obj_t *widgets[CARD_MAX_WIDGETS]={0};aqm_card_build(lv_display_get_screen_active(display),parsed,data,widgets);
 assert(!strcmp(lv_label_get_text(widgets[0]),"Pro"));assert(!strcmp(lv_label_get_text(widgets[1]),"2h 14m"));assert(!strcmp(lv_label_get_text(widgets[2]),"--"));
 data->metrics[0].remaining_percent=0;aqm_card_update(parsed,data,widgets);assert(!strcmp(lv_label_get_text(widgets[2]),"0"));
 data->metrics[0].available=false;data->now=1800000001;aqm_card_update(parsed,data,widgets);assert(!strcmp(lv_label_get_text(widgets[2]),"--"));assert(!strcmp(lv_label_get_text(widgets[1]),"已到重置时间"));lv_display_delete(display);cJSON_Delete(layout);free(parsed);
 char output[2048];assert(aqm_run("return function(ctx) return {subscription={plan='Pro'},metrics={{tag='q',label='Quota',value=10,unit='%'}}} end","{}","[]",0,NULL,NULL,NULL,output,sizeof(output))==0);cJSON *r=parse(output);assert(cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(r,"ok")));assert(!strcmp(cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(r,"data"),"subscription"),"plan")->valuestring,"Pro"));cJSON_Delete(r);
 cJSON_Delete(d);free(data);
 d=parse("{\"subscription\":{\"plan\":\"Pro\",\"extra\":1},\"metrics\":[]}");assert(!aqm_data_valid(d));cJSON_Delete(d);
}
static void primary_reading_detection(void)
{
 cJSON *result = parse("{\"metrics\":["
                       "{\"tag\":\"quota\",\"remaining_percent\":67},"
                       "{\"tag\":\"reset_credits.available_count\",\"value\":1},"
                       "{\"tag\":\"reset_credits.next_expires_at\",\"value\":1800000000,\"unit\":\"timestamp\"}]}");
 card_data_t *data = calloc(1, sizeof(*data));
 card_layout_t *layout = calloc(1, sizeof(*layout));
 assert(data && layout);
 card_data_parse(result, data);
 layout->schema_version = 3;
 layout->count = 4;
 layout->widgets[0] = (card_widget_t){.type = CARD_TEXT, .binding = CARD_VALUE_UNIT,
    .metric_tag = "missing", .width = 120, .height = 18, .font = 12, .visible = true};
 layout->widgets[1] = (card_widget_t){.type = CARD_BAR, .binding = CARD_PERCENT,
    .metric_tag = "quota", .width = 100, .height = 4, .visible = true};
 layout->widgets[2] = (card_widget_t){.type = CARD_VALUE, .binding = CARD_VALUE_UNIT,
    .metric_tag = "reset_credits.available_count", .width = 50, .height = 18, .font = 12, .visible = true};
 layout->widgets[3] = (card_widget_t){.type = CARD_BADGE, .binding = CARD_DATE_TIME,
    .metric_tag = "reset_credits.next_expires_at", .width = 120, .height = 18, .font = 12, .visible = true};

 bool shows = aqm_card_layout_shows_primary_reading(layout, data);
 assert(!shows);
 bool has_quota = aqm_card_has_primary_reading(data, &data->metrics[0]);
 bool has_credits = aqm_card_has_primary_reading(data, &data->metrics[1]);
 bool has_expiry = aqm_card_has_primary_reading(data, &data->metrics[2]);
 assert(has_quota && !has_credits && !has_expiry);

 layout->widgets[0].visible = false;
 shows = aqm_card_layout_shows_primary_reading(layout, data);
 assert(shows);
 data->metrics[0].remaining_percent = 0;
 shows = aqm_card_layout_shows_primary_reading(layout, data);
 assert(!shows);
 has_quota = aqm_card_has_primary_reading(data, &data->metrics[0]);
 assert(has_quota);

 layout->widgets[0].visible = true;
 char *tag = strcpy(layout->widgets[0].metric_tag, "quota");
 assert(tag == layout->widgets[0].metric_tag);
 shows = aqm_card_layout_shows_primary_reading(layout, data);
 assert(shows);
 layout->widgets[0].width = 1;
 shows = aqm_card_layout_shows_primary_reading(layout, data);
 assert(!shows);
 free(layout);
 free(data);
 cJSON_Delete(result);
}

static void preview_ignores_device_status(void)
{
 const char *layout = "{\"schema\":\"aqm.card/v2\",\"width\":178,\"height\":138,\"widgets\":[{\"id\":\"x\",\"type\":\"value\",\"x\":0,\"y\":0,\"width\":100,\"height\":24,\"font\":18,\"text\":\"\",\"binding\":\"value\",\"metric_tag\":\"balance\"}]}";
 const char *pending = "{\"valid\":false}";
 const char *failed = "{\"valid\":false,\"status\":\"NETWORK_UNAVAILABLE\"}";
 size_t capacity = 178u * 138u;
 unsigned char *first = calloc(capacity, 1);
 unsigned char *second = calloc(capacity, 1);
 assert(first && second);
 int width1 = 0;
 int height1 = 0;
 int width2 = 0;
 int height2 = 0;
 int result = aqm_card_pixels(layout, pending, first, capacity, &width1, &height1);
 assert(result == 0);
 result = aqm_card_pixels(layout, failed, second, capacity, &width2, &height2);
 assert(result == 0);
 assert(width1 == width2 && height1 == height2);
 result = memcmp(first, second, capacity);
 assert(result == 0);
 free(first);
 free(second);
}
int main(void) {
 assert(!strcmp(card_brand_name("newapi"),"New API"));
 assert(!strcmp(card_brand_name("sub2api"),"Sub2API"));
 cJSON *d=parse("{\"metrics\":[{\"tag\":\"balance\",\"label\":\"余额\",\"value\":12,\"unit\":\"USD\",\"remaining_percent\":50},{\"tag\":\"quota/week\",\"label\":\"周额度\",\"value\":null,\"unit\":\"tokens\"}]}");
 assert(aqm_data_valid(d));
 card_data_t *data=calloc(1,sizeof(*data));card_data_parse(d,data);
 assert(data->metric_count==2&&data->metrics[0].available&&!data->metrics[1].available);
 assert(!strcmp(data->metrics[0].label,"余额"));
 const char *layout="{\"schema\":\"aqm.card/v2\",\"width\":178,\"height\":138,\"widgets\":[{\"id\":\"x\",\"type\":\"value\",\"x\":0,\"y\":0,\"width\":100,\"height\":24,\"font\":18,\"text\":\"\",\"binding\":\"value\",\"metric_tag\":\"balance\"}]}";
 cJSON *j=parse(layout);card_layout_t *l=calloc(1,sizeof(*l));assert(card_layout_parse(j,l));
 assert(l->schema_version==2&&l->widgets[0].visible);
 lv_init();lv_display_t *display=lv_display_create(178,138);lv_obj_t *root=lv_display_get_screen_active(display),*widgets[CARD_MAX_WIDGETS]={0};aqm_card_build(root,l,data,widgets);
 primary_reading_detection();
 assert(!strcmp(lv_label_get_text(widgets[0]),"12"));
 strcpy(l->widgets[0].metric_tag,"quota/week");aqm_card_update(l,data,widgets);assert(!strcmp(lv_label_get_text(widgets[0]),"--"));
 l->widgets[0].metric_tag[0]=0;aqm_card_update(l,data,widgets);assert(!strcmp(lv_label_get_text(widgets[0]),"--"));
 l->widgets[0].type=CARD_BAR;l->widgets[0].binding=CARD_PERCENT;aqm_card_update(l,data,widgets);assert(!lv_obj_has_flag(widgets[0],LV_OBJ_FLAG_HIDDEN));
 l->widgets[0].type=CARD_VALUE;l->widgets[0].binding=CARD_AMOUNT;
 l->widgets[0].visible=false;aqm_card_update(l,data,widgets);assert(lv_obj_has_flag(widgets[0],LV_OBJ_FLAG_HIDDEN));
 cJSON_Delete(j);cJSON_Delete(d);
 d=parse("{\"metrics\":[{\"tag\":\"x\",\"label\":\"x\",\"value\":1,\"unit\":\"\"},{\"tag\":\"x\",\"label\":\"x\",\"value\":2,\"unit\":\"\"}]}");assert(!aqm_data_valid(d));card_data_parse(d,data);assert(!data->valid&&data->metric_count==0);cJSON_Delete(d);
 d=parse("{\"value\":7,\"unit\":\"USD\"}");assert(aqm_data_valid(d));card_data_parse(d,data);l->schema_version=1;l->widgets[0].visible=true;aqm_card_update(l,data,widgets);assert(!strcmp(lv_label_get_text(widgets[0]),"7"));cJSON_Delete(d);
 j=parse(layout);cJSON_ReplaceItemInObjectCaseSensitive(j,"schema",cJSON_CreateString("aqm.card/v1"));assert(card_layout_parse(j,l)&&l->schema_version==1);cJSON_Delete(j);
 d=parse("{\"account\":{\"account_name\":\"中文账户\",\"remark\":\"备用\",\"provider\":\"openai\"},\"metrics\":[{\"tag\":\"absent\",\"label\":\"缺失\",\"unit\":\"USD\"}]}");card_data_parse(d,data);assert(!strcmp(data->account_name,"中文账户")&&!strcmp(data->remark,"备用")&&!data->metrics[0].available);cJSON_Delete(d);
 char unicode[202];memset(unicode,'a',191);memcpy(unicode+191,"账户",7);d=cJSON_CreateObject();cJSON_AddStringToObject(d,"account_name",unicode);card_data_parse(d,data);assert(strlen(data->account_name)==191);cJSON_Delete(d);
 char output[32768];assert(aqm_run("return function(ctx) local m={} for i=1,32 do m[i]={tag='metric'..i,label='Quota',value=i,unit='USD'} end return {metrics=m} end","{}","[]",0,NULL,NULL,NULL,output,sizeof(output))==0);cJSON *report=parse(output);assert(cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(report,"ok")));assert(cJSON_GetArraySize(cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(report,"data"),"metrics"))==32);cJSON_Delete(report);
 d=cJSON_CreateObject();cJSON *a=cJSON_AddArrayToObject(d,"metrics");for(int i=0;i<33;i++){cJSON *m=cJSON_CreateObject();char tag[16];snprintf(tag,sizeof(tag),"m%d",i);cJSON_AddStringToObject(m,"tag",tag);cJSON_AddStringToObject(m,"label",tag);cJSON_AddNullToObject(m,"value");cJSON_AddStringToObject(m,"unit","");cJSON_AddItemToArray(a,m);}assert(!aqm_data_valid(d));cJSON_Delete(d);
 printf("card_data_t=%zu, card_layout_t=%zu bytes\n",sizeof(*data),sizeof(*l));free(l);free(data);lv_display_delete(display);pixels_and_fonts();resets_and_subscription();card_v3();percentage_display();date_and_visibility();preview_ignores_device_status();puts("shared metric contract tests passed");return 0;
}
