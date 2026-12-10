#include "wifi_management.h"
#include "esp_log.h"
#include "network.h"
#include <string.h>

static cJSON *wifi_status(const char **error)
{
    static const char *const states[] = {"unavailable", "unconfigured", "setup", "connecting",
                                         "connected", "error", "paused"};
    static const char *const scan_states[] = {"idle", "queued", "scanning", "done", "error"};
    network_snapshot_t snapshot = network_snapshot();
    cJSON *result = cJSON_CreateObject();
    if (!result)
    {
        *error = "NO_MEMORY";
        return NULL;
    }
    cJSON *state = cJSON_AddStringToObject(result, "state", states[snapshot.state]);
    cJSON *scan_state = cJSON_AddStringToObject(result, "scan_state", scan_states[snapshot.scan_state]);
    cJSON *portal = cJSON_AddBoolToObject(result, "portal_active", snapshot.portal_active);
    cJSON *saved = cJSON_AddBoolToObject(result, "saved", snapshot.saved);
    cJSON *scan_busy = cJSON_AddBoolToObject(result, "scan_busy", snapshot.scan_busy);
    cJSON *pending = cJSON_AddBoolToObject(result, "connect_pending", snapshot.connect_pending);
    cJSON *candidate = cJSON_AddBoolToObject(result, "wired_candidate", snapshot.wired_candidate);
    cJSON *ssid = cJSON_AddStringToObject(result, "ssid", snapshot.ssid);
    cJSON *ip = cJSON_AddStringToObject(result, "ip", snapshot.ip);
    cJSON *message = cJSON_AddStringToObject(result, "message", snapshot.message);
    cJSON *reason = cJSON_AddNumberToObject(result, "disconnect_reason", snapshot.disconnect_reason);
    cJSON *networks = cJSON_AddArrayToObject(result, "networks");
    if (state && scan_state && portal && saved && scan_busy && pending && candidate && ssid && ip && message && reason && networks)
    {
        for (unsigned i = 0; i < snapshot.scan_count; i++)
        {
            const network_ap_t *ap = &snapshot.scan[i];
            cJSON *entry = cJSON_CreateObject();
            if (!entry)
            {
                goto failed;
            }
            cJSON *name = cJSON_AddStringToObject(entry, "ssid", ap->ssid);
            cJSON *rssi = cJSON_AddNumberToObject(entry, "rssi", ap->rssi);
            cJSON *secured = cJSON_AddBoolToObject(entry, "secured", ap->secured);
            bool added = false;
            if (name && rssi && secured)
            {
                added = cJSON_AddItemToArray(networks, entry);
            }
            if (!added)
            {
                cJSON_Delete(entry);
                goto failed;
            }
        }
        return result;
    }
failed:
    cJSON_Delete(result);
    *error = "NO_MEMORY";
    return NULL;
}

static esp_err_t connect_wifi(const cJSON *request)
{
    const cJSON *ssid_item = cJSON_GetObjectItemCaseSensitive(request, "ssid");
    const cJSON *password_item = cJSON_GetObjectItemCaseSensitive(request, "password");
    const char *ssid = cJSON_GetStringValue(ssid_item);
    char *password = cJSON_GetStringValue(password_item);
    size_t ssid_len = 0;
    size_t password_len = 0;
    if (ssid)
    {
        ssid_len = strlen(ssid);
    }
    if (password)
    {
        password_len = strlen(password);
    }
    network_credentials_t credentials = {0};
    esp_err_t ret = ESP_ERR_INVALID_ARG;
    if (ssid_len > 0 && ssid_len < sizeof(credentials.ssid) && password && password_len < sizeof(credentials.password))
    {
        memcpy(credentials.ssid, ssid, ssid_len);
        memcpy(credentials.password, password, password_len);
        ESP_LOGI("wifi_ssid_diag", "USB received: bytes=%u ssid=[%.*s]",
                 (unsigned)ssid_len, (int)ssid_len, credentials.ssid);
        ESP_LOG_BUFFER_HEX_LEVEL("wifi_usb_ssid", credentials.ssid, ssid_len, ESP_LOG_INFO);
        ret = network_wired_connect(&credentials);
    }
    if (password)
    {
        memset(password, 0, password_len);
    }
    memset(&credentials, 0, sizeof(credentials));
    return ret;
}

cJSON *wifi_management_command(const char *op, const cJSON *request, bool physical, const char **error)
{
    if (!physical)
    {
        *error = "WIFI_USB_REQUIRED";
        return NULL;
    }
    int is_status = strcmp(op, "wifi.status");
    if (is_status == 0)
    {
        cJSON *result = wifi_status(error);
        return result;
    }

    int is_scan = strcmp(op, "wifi.scan");
    int is_connect = strcmp(op, "wifi.connect");
    int is_cancel = strcmp(op, "wifi.cancel");
    int is_save = strcmp(op, "wifi.save");
    esp_err_t ret;
    if (is_scan == 0)
    {
        ret = network_wired_scan();
    }
    else if (is_connect == 0)
    {
        ret = connect_wifi(request);
    }
    else if (is_cancel == 0)
    {
        ret = network_wired_cancel();
    }
    else if (is_save == 0)
    {
        ret = network_wired_save();
    }
    else
    {
        *error = "UNKNOWN_COMMAND";
        return NULL;
    }
    if (ret == ESP_ERR_INVALID_ARG)
    {
        *error = "WIFI_CREDENTIALS";
        return NULL;
    }
    if (ret != ESP_OK)
    {
        network_snapshot_t snapshot = network_snapshot();
        *error = snapshot.portal_active ? "WIFI_HOTSPOT_ACTIVE" : "WIFI_BUSY";
        return NULL;
    }
    cJSON *result = cJSON_CreateObject();
    cJSON *accepted = cJSON_AddBoolToObject(result, "accepted", true);
    if (!accepted)
    {
        cJSON_Delete(result);
        *error = "NO_MEMORY";
        return NULL;
    }
    return result;
}
