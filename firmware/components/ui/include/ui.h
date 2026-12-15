#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"
#include "input.h"
esp_err_t ui_init(void);
void ui_tick(unsigned events); /* LVGL task only. */
/* Set the home indicator and return the same target for the LCD worker. */
bool ui_lcd_idle_requested(bool standby);
/* LVGL task only. Bound the next wait by the separate touch deadline. */
uint32_t ui_touch_sleep_update(bool standby);
void ui_task_ready(void);
void ui_prepare_input(void);
void ui_post_input(input_event_t event, void *arg);
bool ui_consume_raw_boot_request(void);
bool ui_running(void);
bool ui_fonts_ready(void);
