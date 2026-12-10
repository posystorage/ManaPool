#pragma once
#include <stdbool.h>
#include <stddef.h>
#include "esp_err.h"
#include "aqm_resource_build.h"

/* Immutable for both app slots; never written by app-only OTA. */
esp_err_t aqm_resources_init(void);
bool aqm_resources_ready(void);
const char *aqm_resources_hash(void);
bool aqm_resource_find(const char *name, const void **data, size_t *size);
