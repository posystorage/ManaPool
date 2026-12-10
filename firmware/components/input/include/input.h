#pragma once
#include "esp_err.h"

typedef enum {
    INPUT_EVENT_LEFT_SHORT = 0,
    INPUT_EVENT_RIGHT_SHORT,
    INPUT_EVENT_POWER_SHORT,
    INPUT_EVENT_POWER_LONG,
    INPUT_EVENT_LEFT_LONG,
    INPUT_EVENT_RIGHT_LONG,
} input_event_t;

typedef void (*input_event_cb_t)(input_event_t event, void *arg);
esp_err_t input_init(input_event_cb_t callback, void *arg);
