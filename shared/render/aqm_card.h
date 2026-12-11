#pragma once
#include "lvgl.h"
#include "card_model.h"
/* Pixel rows use 16-bit words, each starting at the most-significant bit. */
lv_obj_t *aqm_mono_bitmap_create(lv_obj_t *parent, int width, int height,
                                const uint16_t *rows);
void aqm_mono_bitmap_set(lv_obj_t *icon, const uint16_t *rows);
void aqm_card_build(lv_obj_t *parent,const card_layout_t *layout,const card_data_t *data,lv_obj_t **widgets);
void aqm_card_update(const card_layout_t *layout,const card_data_t *data,lv_obj_t **widgets);
/* A null metric selects the untagged reading on the card itself. */
bool aqm_card_has_primary_reading(const card_data_t *data, const card_metric_t *metric);
bool aqm_card_layout_shows_primary_reading(const card_layout_t *layout, const card_data_t *data);
lv_obj_t *aqm_card_status_create(lv_obj_t *parent);
void aqm_card_status_update(lv_obj_t *icon, const card_layout_t *layout,
                            const card_data_t *data, lv_obj_t **widgets);
typedef enum
{
  AQM_CARD_CURRENT,
  AQM_CARD_CACHED,
  AQM_CARD_NETWORK,
  AQM_CARD_AUTH,
  AQM_CARD_PARTIAL,
  AQM_CARD_SNAPSHOT,
  AQM_CARD_WAIT_SNAPSHOT
} aqm_card_state_t;
aqm_card_state_t aqm_card_state(const char *caption);
bool aqm_card_status_spinning(const card_data_t *data);
void aqm_card_status_set_phase(lv_obj_t *icon, uint8_t phase);
int aqm_card_pixels(const char *layout_json,const char *data_json,unsigned char *pixels,size_t capacity,int *width,int *height);

