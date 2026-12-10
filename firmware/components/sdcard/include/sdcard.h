#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

#define SDCARD_MOUNT_POINT "/sdcard"

typedef enum
{
    SDCARD_PROBE_ERROR,
    SDCARD_PROBE_NO_RESPONSE,
    SDCARD_PROBE_RESPONDED,
} sdcard_probe_t;

/* All calls hold the SD lease. Mount and deinit also hold the shared VFS lease. */
esp_err_t sdcard_probe(sdcard_probe_t *probe);
/* Mount the card initialized by sdcard_probe(). Never formats. */
esp_err_t sdcard_mount(void);
esp_err_t sdcard_capacity(uint64_t *total_bytes, uint64_t *free_bytes);
esp_err_t sdcard_deinit_card(void);
bool sdcard_is_mounted(void);
