/* Management regression tests do not run the OTA worker. Its real flash state
 * machine is independently exercised by tests/run_ota_host_tests.py. */
#include "ota_service.h"
#include "battery_run.h"
#include "../../components/management/wifi_management.h"
battery_history_t fixture_battery_history;
void board_read_battery_history(battery_history_t *history)
{
    *history = fixture_battery_history;
}

bool ota_service_busy(void) { return false; }
static bool power_reserved;
bool ota_service_power_acquire(void)
{
    if (power_reserved)
    {
        return false;
    }
    power_reserved = true;
    return true;
}
void ota_service_power_release(void)
{
    power_reserved = false;
}
void ota_service_add_identity(cJSON *o) { cJSON_AddNumberToObject(o,"ota_protocol",1); }
cJSON *ota_service_command(const cJSON *q,ota_source_t source,const char **error) {
    (void)q;(void)source;*error="OTA_UNAVAILABLE";return 0;
}
uint32_t usb_device_connection_generation(void) { return 1; }
cJSON *wifi_management_command(const char *op, const cJSON *request, bool physical, const char **error)
{
    (void)op;
    (void)request;
    (void)physical;
    *error = "UNKNOWN_COMMAND";
    return NULL;
}
uint64_t aqm_test_free_bytes=1024*1024;
esp_err_t esp_vfs_fat_info(const char *path,uint64_t *total,uint64_t *free_bytes) {
    (void)path;*total=1024*1024;*free_bytes=aqm_test_free_bytes;return ESP_OK;
}
