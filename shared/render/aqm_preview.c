#include "aqm_card.h"
#include "aqm_runtime.h"
#include "card_layout.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
/* Host-only offscreen LVGL display. Caller serializes access to LVGL. */
static unsigned char *s_output;
static int s_width, s_height;
static void flush(lv_display_t *display, const lv_area_t *a, uint8_t *map) {
  unsigned stride = (s_width + 7) / 8;
  const uint8_t *bits = map + 8;
  for (int y = a->y1; y <= a->y2 && y < s_height; y++)
    for (int x = a->x1; x <= a->x2 && x < s_width; x++)
      s_output[y * s_width + x] =
          (bits[(y - a->y1) * stride + (x - a->x1) / 8] &
           (0x80 >> ((x - a->x1) % 8)))
              ? 255
              : 0;
  lv_display_flush_ready(display);
}

int aqm_card_pixels(const char *json, const char *data_json,
                    unsigned char *pixels, size_t capacity, int *width,
                    int *height) {
  if(!json || !data_json || !pixels || !width || !height) return -1;
  cJSON *j = aqm_json_parse(json, strlen(json)),
        *d = aqm_json_parse(data_json, strlen(data_json));
  card_layout_t *layout = calloc(1, sizeof(*layout));
  card_data_t *data = calloc(1,sizeof(*data));
  int code = -1;
  if (!layout || !data || !card_layout_parse(j, layout) || !cJSON_IsObject(d) ||
      capacity < (size_t)layout->width * layout->height)
    goto done;
  data->remaining_percent=-1;
  card_data_parse(d, data);
  const cJSON *metrics=cJSON_GetObjectItemCaseSensitive(d,"metrics");
  if(metrics && (!cJSON_IsArray(metrics) || cJSON_GetArraySize(metrics)>CARD_MAX_METRICS ||
      (cJSON_GetArraySize(metrics)>0 && !data->metric_count))) goto done;
  if(!data->valid && !cJSON_IsFalse(cJSON_GetObjectItemCaseSensitive(d,"valid")))
    goto done;
  if (!lv_is_initialized()) {
    lv_init();
  }
  s_output = pixels;
  s_width = layout->width;
  s_height = layout->height;
  *width = s_width;
  *height = s_height;
  size_t size = ((s_width + 7) / 8) * s_height + 8;
  unsigned char *buffer = calloc(1, size);
  if (!buffer)
    goto done;
  lv_display_t *display = lv_display_create(s_width, s_height);
  if (!display) {
    free(buffer);
    goto done;
  }
  lv_display_set_default(display);
  lv_display_set_color_format(display, LV_COLOR_FORMAT_I1);
  lv_display_set_buffers(display, buffer, NULL, size,
                         LV_DISPLAY_RENDER_MODE_FULL);
  lv_display_set_flush_cb(display, flush);
  lv_obj_t *root = lv_display_get_screen_active(display);
  lv_obj_remove_style_all(root);
  lv_obj_set_style_bg_color(root, lv_color_white(), 0);
  lv_obj_set_style_bg_opa(root, LV_OPA_COVER, 0);
  lv_obj_t *widgets[CARD_MAX_WIDGETS] = {0};
  aqm_card_build(root, layout, data, widgets);
  if (data->status_icon != CARD_STATUS_ICON_NONE)
  {
    lv_obj_t *icon = aqm_card_status_create(root);
    aqm_card_status_update(icon, layout, data, widgets);
  }
  lv_obj_update_layout(root);
  lv_refr_now(display);
  lv_display_delete(display);
  free(buffer);
  s_output = NULL;
  code = 0;
done:
  free(layout);
  free(data);
  cJSON_Delete(j);
  cJSON_Delete(d);
  return code;
}
