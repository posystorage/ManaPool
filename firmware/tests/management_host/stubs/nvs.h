#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"
typedef int nvs_handle_t;
#define NVS_READONLY 0
#define NVS_READWRITE 1
#define ESP_ERR_NVS_NOT_FOUND 258
#define ESP_ERR_NVS_TYPE_MISMATCH 260
#define ESP_ERR_NVS_INVALID_LENGTH 261
#define ESP_ERR_NVS_REMOVE_FAILED 262

extern uint8_t test_nvs_proxy_blob[1024];
extern size_t test_nvs_proxy_size;
extern bool test_nvs_proxy_namespace;
extern bool test_nvs_proxy_guard_present;
extern uint8_t test_nvs_proxy_guard;
extern bool test_nvs_proxy_fail_write;
extern bool test_nvs_proxy_partial_write;

esp_err_t nvs_open(const char *name, int mode, nvs_handle_t *handle);
esp_err_t nvs_get_blob(nvs_handle_t handle, const char *name, void *out, size_t *size);
esp_err_t nvs_set_blob(nvs_handle_t handle, const char *name, const void *in, size_t size);
esp_err_t nvs_get_u8(nvs_handle_t handle, const char *name, uint8_t *out);
esp_err_t nvs_set_u8(nvs_handle_t handle, const char *name, uint8_t value);
esp_err_t nvs_commit(nvs_handle_t handle);
void nvs_close(nvs_handle_t handle);
