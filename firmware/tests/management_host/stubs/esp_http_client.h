#pragma once
#include "esp_err.h"
#include <stdbool.h>
#include <stddef.h>
#define ESP_ERR_HTTP_CONNECT 0x7002
#define ESP_ERR_HTTP_WRITE_DATA 0x7003
#define ESP_ERR_HTTP_FETCH_HEADER 0x7004
#define ESP_ERR_HTTP_EAGAIN 0x7007
#define ESP_ERR_HTTP_CONNECTION_CLOSED 0x7008
#define ESP_ERR_HTTP_READ_TIMEOUT 0x700b
#define ESP_ERR_HTTP_INCOMPLETE_DATA 0x700c
#define HTTP_EVENT_ON_DATA 1
#define HTTP_EVENT_ON_HEADER 2
#define HTTP_EVENT_ON_HEADERS_COMPLETE 3
#define HTTP_METHOD_POST 1
#define HTTP_METHOD_GET 0
typedef void *esp_http_client_handle_t;
typedef struct {int event_id,data_len;void *user_data,*data;esp_http_client_handle_t client;} esp_http_client_event_t;
typedef struct {const char *url;int (*crt_bundle_attach)(void*);int timeout_ms;bool is_async,disable_auto_redirect;esp_err_t (*event_handler)(esp_http_client_event_t*);void *user_data;int buffer_size,buffer_size_tx,max_authorization_retries;} esp_http_client_config_t;
static inline esp_http_client_handle_t esp_http_client_init(const esp_http_client_config_t *c){(void)c;return NULL;}
static inline int esp_http_client_close(esp_http_client_handle_t h){(void)h;return 0;}
static inline int esp_http_client_set_method(esp_http_client_handle_t h,int m){(void)h;(void)m;return 0;}
static inline int esp_http_client_set_header(esp_http_client_handle_t h,const char *k,const char *v){(void)h;(void)k;(void)v;return 0;}
static inline int esp_http_client_set_post_field(esp_http_client_handle_t h,const char *b,int n){(void)h;(void)b;(void)n;return 0;}
static inline int esp_http_client_perform(esp_http_client_handle_t h){(void)h;return ESP_FAIL;}
static inline int esp_http_client_get_status_code(esp_http_client_handle_t h){(void)h;return 0;}
static inline int esp_http_client_cleanup(esp_http_client_handle_t h){(void)h;return 0;}
