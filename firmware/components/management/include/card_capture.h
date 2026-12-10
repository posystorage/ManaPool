#pragma once
void card_capture_forget(unsigned account);
#include "cJSON.h"
#include "card_model.h"
#include "esp_err.h"
esp_err_t card_capture_init(void);
/* Producer is exclusively the LVGL task. Consumers receive copies. */
void card_capture_publish(unsigned account,const uint8_t *frame,unsigned stride,int x,int y,int w,int h,const card_data_t *data,uint32_t revision,uint32_t job);
cJSON *card_capture_get(unsigned account);
void card_capture_show(unsigned account, bool candidate, card_status_icon_t status_icon);
bool card_capture_take_show(unsigned *account, bool *candidate, card_status_icon_t *status_icon);
