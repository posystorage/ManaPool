#include "nvs.h"
#include <string.h>

enum
{
    SECURITY_NAMESPACE = 1,
    PROXY_NAMESPACE = 2,
};

static uint8_t s_security_keys[2][32];
static bool s_security_present[2];
uint8_t test_nvs_proxy_blob[1024];
size_t test_nvs_proxy_size;
bool test_nvs_proxy_namespace;
bool test_nvs_proxy_guard_present;
uint8_t test_nvs_proxy_guard;
bool test_nvs_proxy_fail_write;
bool test_nvs_proxy_partial_write;

esp_err_t nvs_open(const char *name, int mode, nvs_handle_t *handle)
{
    int proxy = strcmp(name, "aqm_proxy");
    if (proxy == 0)
    {
        if (mode == NVS_READONLY && !test_nvs_proxy_namespace)
        {
            return ESP_ERR_NVS_NOT_FOUND;
        }
        test_nvs_proxy_namespace = true;
        *handle = PROXY_NAMESPACE;
    }
    else
    {
        *handle = SECURITY_NAMESPACE;
    }
    return ESP_OK;
}

esp_err_t nvs_get_blob(nvs_handle_t handle, const char *name, void *out, size_t *size)
{
    const void *value;
    size_t length;
    if (handle == PROXY_NAMESPACE)
    {
        value = test_nvs_proxy_blob;
        length = test_nvs_proxy_size;
    }
    else
    {
        int lan = strcmp(name, "lan");
        unsigned index = lan == 0 ? 1 : 0;
        value = s_security_keys[index];
        length = s_security_present[index] ? sizeof(s_security_keys[index]) : 0;
    }
    if (length == 0)
    {
        return ESP_ERR_NVS_NOT_FOUND;
    }
    if (*size < length)
    {
        return ESP_ERR_NVS_INVALID_LENGTH;
    }
    memcpy(out, value, length);
    *size = length;
    return ESP_OK;
}

esp_err_t nvs_set_blob(nvs_handle_t handle, const char *name, const void *in, size_t size)
{
    if (handle == PROXY_NAMESPACE)
    {
        if (test_nvs_proxy_fail_write || size > sizeof(test_nvs_proxy_blob))
        {
            return ESP_FAIL;
        }
        memcpy(test_nvs_proxy_blob, in, size);
        test_nvs_proxy_size = size;
        if (test_nvs_proxy_partial_write)
        {
            return ESP_ERR_NVS_REMOVE_FAILED;
        }
    }
    else
    {
        int lan = strcmp(name, "lan");
        unsigned index = lan == 0 ? 1 : 0;
        if (size != sizeof(s_security_keys[index]))
        {
            return ESP_FAIL;
        }
        memcpy(s_security_keys[index], in, size);
        s_security_present[index] = true;
    }
    return ESP_OK;
}

esp_err_t nvs_get_u8(nvs_handle_t handle, const char *name, uint8_t *out)
{
    int guard = strcmp(name, "proxy_guard");
    if (handle != SECURITY_NAMESPACE || guard != 0 || !test_nvs_proxy_guard_present)
    {
        return ESP_ERR_NVS_NOT_FOUND;
    }
    *out = test_nvs_proxy_guard;
    return ESP_OK;
}

esp_err_t nvs_set_u8(nvs_handle_t handle, const char *name, uint8_t value)
{
    int guard = strcmp(name, "proxy_guard");
    if (handle != SECURITY_NAMESPACE || guard != 0)
    {
        return ESP_FAIL;
    }
    test_nvs_proxy_guard_present = true;
    test_nvs_proxy_guard = value;
    return ESP_OK;
}

esp_err_t nvs_commit(nvs_handle_t handle)
{
    (void)handle;
    return ESP_OK;
}

void nvs_close(nvs_handle_t handle)
{
    (void)handle;
}
