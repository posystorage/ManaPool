#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

uint16_t touch_sleep_load(void);
esp_err_t touch_sleep_save(uint16_t seconds);
uint32_t touch_sleep_update(bool standby, uint16_t seconds);
