#pragma once
#include <stdint.h>
#include "esp_err.h"
esp_err_t lan_service_bootstrap(void);
esp_err_t lan_service_init(void);
/* USB management serializes pairing requests. NULL denotes success. */
const char *lan_service_pair(uint8_t key[32]);
