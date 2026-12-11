#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

typedef enum
{
  DEVICE_PROXY_UNCONFIGURED,
  DEVICE_PROXY_HTTP,
  DEVICE_PROXY_SOCKS5,
} device_proxy_scheme_t;

typedef struct
{
  bool enabled;
  bool other_http;
  device_proxy_scheme_t scheme;
  char host[254];
  uint16_t port;
  char username[256];
  char password[256];
  uint32_t revision;
} device_proxy_config_t;

typedef struct
{
  bool enabled;
  device_proxy_scheme_t scheme;
  uint32_t revision;
  uint16_t port;
  char host[254];
} device_proxy_status_t;

/* A fresh device is a successful, disabled snapshot with revision zero.
 * An unreadable previously saved profile returns an error and must not use direct transport. */
esp_err_t device_proxy_get_snapshot(device_proxy_config_t *out);
void device_proxy_clear_snapshot(device_proxy_config_t *config);

/* Zero-wait read for the device settings screen. */
esp_err_t device_proxy_get_status(device_proxy_status_t *out);
esp_err_t device_proxy_set_enabled(uint32_t expected_revision, bool enabled);
