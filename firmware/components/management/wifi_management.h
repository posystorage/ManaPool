#pragma once

#include "cJSON.h"
#include <stdbool.h>

cJSON *wifi_management_command(const char *op, const cJSON *request, bool physical, const char **error);
