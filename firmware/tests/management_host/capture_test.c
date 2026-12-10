#include <assert.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include "card_capture.h"
#include "management.h"
#include "aqm_frame.h"
static management_account_t account;
static unsigned snapshots;
static bool race;
unsigned management_account_limit(void)
{
  return AQM_ACCOUNT_LIMIT_STANDARD;
}
bool management_account(unsigned slot,management_account_t *out) {
  if(slot!=0||!account.present)return false;
  *out=account;if(race&&++snapshots==2)out->revision++;
  return true;
}
const char *management_account_display_name(const management_account_t *value)
{
  return value->has_device_display_name ? value->device_display_name : value->account_name;
}
const char *management_account_display_remark(const management_account_t *value)
{
  int same = strcmp(value->remark, value->account_name);
  return value->has_device_display_name && same == 0 ? value->device_display_name : value->remark;
}
bool management_hash(const void *bytes,size_t size,uint8_t out[32]){(void)bytes;(void)size;memset(out,0,32);return true;}
void management_hex(const uint8_t *bytes,size_t size,char *out){const char *hex="0123456789abcdef";for(size_t i=0;i<size;i++){out[i*2]=hex[bytes[i]>>4];out[i*2+1]=hex[bytes[i]&15];}out[size*2]=0;}
int main(void) {
  assert(card_capture_init()==ESP_OK);
  account=(management_account_t){.id="acc_one",.provider="codex",.account_name="one@example.com",.remark="work",.present=true,.enabled=true,.revision=1};
  card_data_t *data=calloc(1,sizeof(*data));assert(data);snprintf(data->id,sizeof(data->id),"acc_one");data->metric_count=32;
  data->status_icon = CARD_STATUS_ICON_LEFT;
  data->status_phase = 2;
  data->now=1791775200;snprintf(data->plan_name,sizeof(data->plan_name),"plus");
  uint8_t *frame=malloc(15000);assert(frame);memset(frame,255,15000);
  for(unsigned i=0;i<32;i++){card_metric_t *m=&data->metrics[i];snprintf(m->tag,sizeof(m->tag),"quota_%u",i);snprintf(m->label,sizeof(m->label),"Quota %u",i);snprintf(m->value,sizeof(m->value),"50");snprintf(m->unit,sizeof(m->unit),"%%");m->available=true;m->remaining_percent=50;}
  data->metrics[0].period_seconds = 604800;
  card_capture_publish(0,frame,50,17,63,178,138,data,1,7);
  cJSON *r=card_capture_get(0);assert(r);char *encoded=cJSON_PrintUnformatted(r);assert(encoded&&strlen(encoded)<AQM_MESSAGE_MAX);free(encoded);
  cJSON *d=cJSON_GetObjectItemCaseSensitive(r,"data");assert(cJSON_GetArraySize(cJSON_GetObjectItemCaseSensitive(d,"metrics"))==32);
  const cJSON *metrics = cJSON_GetObjectItemCaseSensitive(d, "metrics");
  const cJSON *weekly = cJSON_GetArrayItem(metrics, 0);
  const cJSON *period = cJSON_GetObjectItemCaseSensitive(weekly, "period_seconds");
  assert(period && period->valueint == 604800);
  const cJSON *status_icon = cJSON_GetObjectItemCaseSensitive(d, "card_status_icon");
  bool icon_enabled = cJSON_IsTrue(status_icon);
  const cJSON *status_icon_left = cJSON_GetObjectItemCaseSensitive(d, "card_status_icon_left");
  bool icon_on_left = cJSON_IsTrue(status_icon_left);
  const cJSON *status_phase = cJSON_GetObjectItemCaseSensitive(d, "card_status_phase");
  assert(icon_enabled && icon_on_left && status_phase && status_phase->valueint == 2);
  assert(cJSON_GetObjectItemCaseSensitive(d,"now")->valuedouble==1791775200);
  assert(!strcmp(cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(d,"subscription"),"plan")->valuestring,"plus"));
  assert(!strcmp(cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(d,"account"),"id")->valuestring,"acc_one"));cJSON_Delete(r);
  account.has_device_display_name = true;
  memcpy(account.device_display_name, "o*e@example.com", sizeof("o*e@example.com"));
  memcpy(account.remark, account.account_name, sizeof(account.remark));
  card_capture_publish(0, frame, 50, 17, 63, 178, 138, data, 1, 7);
  r = card_capture_get(0);
  assert(r);
  encoded = cJSON_PrintUnformatted(r);
  assert(encoded);
  const char *visible_name = strstr(encoded, "o*e@example.com");
  const char *original_name = strstr(encoded, "one@example.com");
  assert(visible_name && !original_name);
  free(encoded);
  cJSON_Delete(r);
  unsigned id;
  bool candidate;
  card_status_icon_t icon;
  card_capture_show(0, true, CARD_STATUS_ICON_LEFT);
  bool show = card_capture_take_show(&id, &candidate, &icon);
  assert(show && id == 0 && candidate && icon == CARD_STATUS_ICON_LEFT);
  card_capture_show(0, true, CARD_STATUS_ICON_NONE);
  card_capture_forget(0);
  show = card_capture_take_show(&id, &candidate, &icon);
  assert(!show);
  r = card_capture_get(0);
  assert(!r);
  race=true;snapshots=0;card_capture_publish(0,frame,50,17,63,178,138,data,1,7);assert(!card_capture_get(0));race=false;
  snprintf(data->id,sizeof(data->id),"deleted_account");card_capture_publish(0,frame,50,17,63,178,138,data,1,7);assert(!card_capture_get(0));snprintf(data->id,sizeof(data->id),"acc_one");
  for(unsigned i=0;i<32;i++) {card_metric_t *m=&data->metrics[i];memset(m->label,'"',96);memset(m->reset_at,'"',96);memset(m->status,'"',96);memset(m->pool,'"',96);memset(m->window,'"',96);memset(m->value,'"',63);memset(m->unit,'"',63);}
  card_capture_publish(0,frame,50,17,63,178,138,data,1,7);r=card_capture_get(0);assert(r&&!strcmp(cJSON_GetObjectItemCaseSensitive(r,"error")->valuestring,"FRAME_TOO_LARGE"));cJSON_Delete(r);
  card_capture_forget(0);account.enabled=false;
  card_capture_publish(0,frame,50,17,63,178,138,data,1,7);assert(!card_capture_get(0));
  card_capture_publish(0,frame,50,17,63,178,138,data,0x80000001U,8);r=card_capture_get(0);assert(r);cJSON_Delete(r);
  card_capture_forget(0);free(data);free(frame);
  puts("PASS capture: all32metrics and identity retained, pending references cleared, account replacement race rejected, oversized frame explicit error");return 0;
}
