#include "card_capture.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "management_crypto.h"
#include "management.h"
#include "aqm_frame.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static SemaphoreHandle_t s_lock;
esp_err_t card_capture_init(void){if(!s_lock)s_lock=xSemaphoreCreateMutex();return s_lock?ESP_OK:ESP_ERR_NO_MEM;}
static cJSON *s_frames[AQM_ACCOUNT_MAX];
static portMUX_TYPE s_request_lock = portMUX_INITIALIZER_UNLOCKED;
static int s_show = -1;
static bool s_candidate;
static card_status_icon_t s_status_icon;
void card_capture_show(unsigned id, bool candidate, card_status_icon_t status_icon)
{
  unsigned limit = management_account_limit();
  if (id >= limit)
  {
    return;
  }
  portENTER_CRITICAL(&s_request_lock);
  s_show = id;
  s_candidate = candidate;
  s_status_icon = status_icon;
  portEXIT_CRITICAL(&s_request_lock);
}
bool card_capture_take_show(unsigned *id, bool *candidate, card_status_icon_t *status_icon)
{
  portENTER_CRITICAL(&s_request_lock);
  bool present = s_show >= 0;
  if (present)
  {
    *id = s_show;
    *candidate = s_candidate;
    *status_icon = s_status_icon;
    s_show = -1;
  }
  portEXIT_CRITICAL(&s_request_lock);
  return present;
}
void card_capture_publish(unsigned id, const uint8_t *frame, unsigned stride,
                          int x, int y, int w, int h, const card_data_t *data,
                          uint32_t revision, uint32_t job) {
  unsigned limit = management_account_limit();
  if (id >= limit)
  {
    return;
  }
  if (!s_lock)
    return;
  management_account_t account={0};
  bool candidate=(revision&0x80000000U)!=0;
  if(!management_account(id,&account)||(!account.enabled&&!candidate)||strcmp(account.id,data->id)) return;
  size_t n = ((size_t)w * h + 7) / 8;
  uint8_t *bits = calloc(1, n);
  char *hex = malloc(n * 2 + 1);
  if (!bits || !hex) {
    free(bits);
    free(hex);
    return;
  }
  for (int iy = 0; iy < h; iy++)
    for (int ix = 0; ix < w; ix++)
      if (!(frame[(y + iy) * stride + (x + ix) / 8] &
            (0x80 >> ((x + ix) % 8)))) {
        size_t k = iy * w + ix;
        bits[k / 8] |= 0x80 >> (k % 8);
      }
  management_hex(bits, n, hex);
  uint8_t digest[32];
  char hash[65];
  management_hash(bits, n, digest);
  management_hex(digest, 32, hash);
  cJSON *o = cJSON_CreateObject();
  cJSON_AddNumberToObject(o, "width", w);
  cJSON_AddNumberToObject(o, "height", h);
  cJSON_AddStringToObject(o, "encoding", "mono1-msb-black-hex");
  cJSON_AddStringToObject(o, "pixels", hex);
  cJSON_AddStringToObject(o, "sha256", hash);
  cJSON_AddNumberToObject(o, "layout_revision", revision);
  cJSON_AddNumberToObject(o, "job", job);
  cJSON_AddNumberToObject(o, "captured_at_ms", esp_timer_get_time() / 1000);
  cJSON_AddStringToObject(o, "evidence",
                          "display_driver_queued_not_panel_readback");
  cJSON *d = cJSON_AddObjectToObject(o, "data");
  cJSON_AddStringToObject(d, "value", data->value);
  cJSON_AddStringToObject(d, "unit", data->unit);
  cJSON_AddStringToObject(d, "status", data->caption);
  cJSON_AddStringToObject(d, "updated", data->updated);
  cJSON_AddNumberToObject(d, "remaining_percent", data->remaining_percent);
  cJSON_AddBoolToObject(d, "valid", data->valid);
  if (data->status_icon != CARD_STATUS_ICON_NONE)
  {
    cJSON_AddBoolToObject(d, "card_status_icon", true);
    if (data->status_icon == CARD_STATUS_ICON_LEFT)
    {
      cJSON_AddBoolToObject(d, "card_status_icon_left", true);
    }
    cJSON_AddNumberToObject(d, "card_status_phase", data->status_phase);
  }
  cJSON_AddNumberToObject(d,"now",(double)data->now);
  if(data->plan_name[0]) {
    cJSON *subscription=cJSON_AddObjectToObject(d,"subscription");
    cJSON_AddStringToObject(subscription,"plan",data->plan_name);
  }
  const char *display_name = management_account_display_name(&account);
  const char *display_remark = management_account_display_remark(&account);
  cJSON *display_field = cJSON_AddStringToObject(d,"name",display_name);
  (void)display_field;
  cJSON_AddStringToObject(d,"account_name",display_name);
  cJSON_AddStringToObject(d,"remark",display_remark);
  cJSON_AddStringToObject(d,"provider_name",account.provider);
  cJSON *metadata=cJSON_AddObjectToObject(d,"account");
  cJSON_AddStringToObject(metadata,"id",account.id);cJSON_AddStringToObject(metadata,"provider",account.provider);
  cJSON_AddStringToObject(metadata,"account_name",display_name);cJSON_AddStringToObject(metadata,"remark",display_remark);
  cJSON_AddNumberToObject(metadata,"revision",account.revision);cJSON_AddBoolToObject(metadata,"enabled",account.enabled);
  cJSON *metrics=cJSON_AddArrayToObject(d,"metrics");
  for(unsigned i=0;i<data->metric_count;i++) {
    const card_metric_t *m=&data->metrics[i];cJSON *item=cJSON_CreateObject();
    cJSON_AddStringToObject(item,"tag",m->tag);cJSON_AddStringToObject(item,"label",m->label);
    if(m->available)cJSON_AddStringToObject(item,"value",m->value);else cJSON_AddNullToObject(item,"value");
    cJSON_AddStringToObject(item,"unit",m->unit);cJSON_AddStringToObject(item,"reset_at",m->reset_at);
    cJSON_AddStringToObject(item,"status",m->status);cJSON_AddStringToObject(item,"pool",m->pool);cJSON_AddStringToObject(item,"window",m->window);
    if (m->period_seconds > 0)
    {
      cJSON_AddNumberToObject(item, "period_seconds", m->period_seconds);
    }
    cJSON_AddNumberToObject(item,"remaining_percent",m->remaining_percent);cJSON_AddItemToArray(metrics,item);
  }
  char *encoded=cJSON_PrintUnformatted(o);
  if(!encoded||strlen(encoded)>AQM_MESSAGE_MAX-128) {
    cJSON_Delete(o);o=cJSON_CreateObject();cJSON_AddStringToObject(o,"error","FRAME_TOO_LARGE");
  }
  free(encoded);
  xSemaphoreTake(s_lock, portMAX_DELAY);
  management_account_t current={0};
  if(management_account(id,&current)&&(current.enabled||candidate)&&current.revision==account.revision&&!strcmp(current.id,account.id)) {
    cJSON_Delete(s_frames[id]);s_frames[id]=o;
  } else cJSON_Delete(o);
  xSemaphoreGive(s_lock);
  free(bits);
  free(hex);
}
cJSON *card_capture_get(unsigned id)
{
  unsigned limit = management_account_limit();
  if (id >= limit || !s_lock)
  {
    return NULL;
  }
  xSemaphoreTake(s_lock, portMAX_DELAY);
  cJSON *o = cJSON_Duplicate(s_frames[id], true);
  xSemaphoreGive(s_lock);
  return o;
}
void card_capture_forget(unsigned id)
{
  unsigned limit = management_account_limit();
  if (id >= limit || !s_lock)
  {
    return;
  }
  portENTER_CRITICAL(&s_request_lock);
  if (s_show == (int)id)
  {
    s_show = -1;
  }
  portEXIT_CRITICAL(&s_request_lock);
  xSemaphoreTake(s_lock, portMAX_DELAY);
  cJSON_Delete(s_frames[id]);
  s_frames[id] = NULL;
  xSemaphoreGive(s_lock);
}
