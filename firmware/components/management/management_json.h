#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "cJSON.h"

const char *management_json_string(const cJSON *object, const char *key);
bool management_json_revision(const cJSON *value, uint32_t *revision);
/* length excludes the trailing terminator in bytes. */
cJSON *management_json_parse(const char *bytes, size_t length, bool *allocation_failed);
