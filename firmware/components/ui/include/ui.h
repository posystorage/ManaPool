#pragma once
#include <stdbool.h>
#include "esp_err.h"
#include "input.h"
esp_err_t ui_init(void);
void ui_tick(unsigned events); /* LVGL task only. */
void ui_task_ready(void);
void ui_prepare_input(void);
void ui_post_input(input_event_t event, void *arg);
bool ui_consume_raw_boot_request(void);
bool ui_running(void);
bool ui_fonts_ready(void);
