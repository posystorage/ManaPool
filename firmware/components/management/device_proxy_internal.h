#pragma once

#include "cJSON.h"
#include "device_proxy.h"

esp_err_t device_proxy_init(void);
typedef enum
{
  DEVICE_PROXY_READ,
  DEVICE_PROXY_WRITE,
  DEVICE_PROXY_RESET,
} device_proxy_operation_t;
cJSON *device_proxy_command(device_proxy_operation_t operation, cJSON *request, const char **error);
void device_proxy_clear_request(cJSON *request);
