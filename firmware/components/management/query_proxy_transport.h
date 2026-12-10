#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "device_proxy.h"
#include "esp_transport.h"

typedef struct
{
  const char *stage;
  esp_err_t esp_tls_error;
  int tls_error;
  int tls_flags;
  int socket_error;
} query_proxy_error_t;

/* The caller keeps the query snapshot alive and destroys the custom transport
 * after esp_http_client_cleanup(). deadline is in esp_timer_get_time() units. */
esp_transport_handle_t query_proxy_transport_create(const device_proxy_config_t *proxy,
                                                     int64_t deadline, bool async_read);
query_proxy_error_t query_proxy_transport_error(esp_transport_handle_t transport);
