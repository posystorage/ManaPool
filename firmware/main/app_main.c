#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "board.h"
#include "power_control.h"
#include "device_storage.h"
#include "input.h"
#include "i2c_bus.h"
#include "audio.h"
#include "display_st7305.h"
#include "lvgl_port.h"
#include "usb_device.h"
#include "touch_cst836u.h"
#include "ui.h"
#include "network.h"
#include "management.h"
#include "query_service.h"
#include "lan_service.h"
#include "ota_service.h"
#include "aqm_resources.h"
#include "cJSON.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
static const char *TAG = "app";
static bool management_entry_ready;

static void *allocate_json_in_psram(size_t size)
{
    void *memory = heap_caps_malloc(size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    return memory;
}

static esp_err_t ota_pause(const char **stage)
{
    network_snapshot_t net = network_snapshot();
    if (net.portal_active)
    {
        *stage = "QUIESCE_PORTAL";
        return ESP_ERR_INVALID_STATE;
    }
    if (net.state == NET_CONNECTING)
    {
        *stage = "QUIESCE_WIFI_CONNECT";
        return ESP_ERR_INVALID_STATE;
    }
    if (net.state == NET_CONNECTED && !net.saved)
    {
        *stage = "QUIESCE_WIFI_SAVE";
        return ESP_ERR_INVALID_STATE;
    }

    *stage = "QUIESCE_POWER";
    bool present;
    bool fresh = board_vbus_read_present(&present);
    board_voltage_t battery = board_battery_voltage();
    bool battery_ready = false;
    if (!(fresh && present))
    {
        int64_t requested = board_battery_request_sample();
        for (unsigned attempt = 0; attempt < 15; ++attempt)
        {
            vTaskDelay(pdMS_TO_TICKS(10));
            fresh = board_vbus_read_present(&present);
            battery = board_battery_voltage();
            battery_ready = battery.valid && battery.sampled_us >= requested;
            if ((fresh && present) || battery_ready)
            {
                break;
            }
        }
    }
    if (!(fresh && present) && (!battery_ready || battery.input_mv < 3600))
    {
        ESP_LOGW(TAG, "OTA power: VBUS fresh=%d present=%d, battery valid=%d mV=%d",
                 fresh, present, battery_ready, battery.input_mv);
        return ESP_ERR_INVALID_STATE;
    }
    *stage = "QUIESCE_QUERY";
    esp_err_t result = query_quiesce();
    if (result != ESP_OK)
    {
        return result;
    }
    *stage = "QUIESCE_AUDIO";
    result = audio_quiesce();
    if (result == ESP_OK)
    {
        *stage = "QUIESCE_CONFIG";
        result = device_storage_config_begin(2500);
        if (result == ESP_OK)
        {
            device_storage_config_end();
            return ESP_OK;
        }
        device_config_state_t config_state = device_storage_config_state();
        ESP_LOGW(TAG, "OTA configuration volume state=%d", (int)config_state);
    }
    audio_resume();
    query_resume();
    return result;
}
static void ota_resume(void) {audio_resume();query_resume();}
static void boot_health(void)
{
    int64_t now = esp_timer_get_time();
    const int64_t until = now + 8000000;
    bool ui_ready = ui_running();
    while (!ui_ready && now < until)
    {
        vTaskDelay(pdMS_TO_TICKS(20));
        ui_ready = ui_running();
        now = esp_timer_get_time();
    }
    bool vertical = false;
    bool fonts_ready = ui_fonts_ready();
    bool resources_ready = aqm_resources_ready();
    bool settings_ready = management_settings_load(&vertical);
    size_t free_heap = esp_get_free_heap_size();
    uint32_t failed_checks = (ui_ready ? 0 : OTA_BOOT_UI) |
                             (fonts_ready ? 0 : OTA_BOOT_FONTS) |
                             (resources_ready ? 0 : OTA_BOOT_RESOURCES) |
                             (settings_ready ? 0 : OTA_BOOT_SETTINGS) |
                             (management_entry_ready ? 0 : OTA_BOOT_MANAGEMENT) |
                             (free_heap > 24000 ? 0 : OTA_BOOT_HEAP);
    esp_err_t result = ota_service_boot_check_report(failed_checks);
    if (result != ESP_OK)
    {
        ESP_LOGE(TAG, "OTA local self-test failed (checks=0x%x)", (unsigned)failed_checks);
    }
}
void app_main(void)
{
    /* Quota reports and configuration records allocate many small JSON
     * objects. Keep internal memory available for Wi-Fi and flash I/O. */
    cJSON_Hooks json_memory = {.malloc_fn = allocate_json_in_psram, .free_fn = heap_caps_free};
    cJSON_InitHooks(&json_memory);
    esp_err_t entropy = management_entropy_bootstrap();
    ESP_ERROR_CHECK(entropy);
    ESP_ERROR_CHECK(board_init());
    bool raw_requested = ui_consume_raw_boot_request() || board_button_pressed(BOARD_BUTTON_RIGHT);
    bool pending_verify = ota_service_pending_verify();
    bool low = power_control_low_candidate();
    bool raw = raw_requested && !pending_verify && !low;
    esp_err_t resource_result = aqm_resources_init();
    if (resource_result != ESP_OK)
    {
        const char *resource_error = esp_err_to_name(resource_result);
        ESP_LOGE(TAG, "Shared resources unavailable: %s; recovery UI only", resource_error);
    }
    /* With R21 fitted, LCD initialization also resets the powered touch IC. */
    esp_err_t panel_result = st7305_init();
    ESP_ERROR_CHECK(panel_result);
    esp_err_t ret = ESP_OK;
    if (!raw)
    {
        ret = i2c_bus_init();
        if (ret == ESP_OK)
        {
            ret = touch_init();
        }
        if (ret != ESP_OK)
        {
            const char *error = esp_err_to_name(ret);
            ESP_LOGW(TAG, "touch startup: %s", error);
        }
    }
    if (raw) {
        ESP_LOGW(TAG, "bare panel mode (right GPIO46 HIGH); touch/audio/USB not started");
        st7305_draw_test_pattern();
        for (;;) {
            esp_err_t ret = st7305_refresh(500);
            if (ret != ESP_OK)
                ESP_LOGW(TAG, "refresh %s", esp_err_to_name(ret));
            vTaskDelay(pdMS_TO_TICKS(1000));
        }
    }
    esp_err_t security = management_security_init();
    ESP_ERROR_CHECK(security);
    esp_err_t storage = device_storage_init();
    if (storage != ESP_OK)
    {
        const char *error = esp_err_to_name(storage);
        ESP_LOGW(TAG, "Storage: %s", error);
    }
    esp_err_t management = management_init();
    ESP_ERROR_CHECK(management);
    const char *resources = aqm_resources_hash();
    esp_err_t ota = ota_service_init(resources, ota_pause, ota_resume, management_random);
    ESP_ERROR_CHECK(ota);
    ota_service_bind_usb();
    ret = usb_device_init();
    management_entry_ready=ret==ESP_OK;
    if (ret != ESP_OK)
        ESP_LOGW(TAG, "USB: %s", esp_err_to_name(ret));
    ret = audio_init();
    if (ret != ESP_OK)
        ESP_LOGW(TAG, "audio: %s", esp_err_to_name(ret));
    /* Never put a new OTA image to sleep before its local health verdict. */
    if (!pending_verify)
    {
        power_control_boot_check();
    }
    ret = network_init();
    if (ret != ESP_OK)
        ESP_LOGW(TAG, "network: %s", esp_err_to_name(ret));
    ESP_ERROR_CHECK(query_service_init());
    ESP_ERROR_CHECK(lan_service_init());
    ESP_ERROR_CHECK(lvgl_port_init());
    ESP_ERROR_CHECK(input_init(ui_post_input, NULL));
    boot_health();
    lvgl_port_start_frames();
    ESP_LOGI(TAG, "hardware: I2C SDA=%d SCL=%d; SD CLK=%d D0=%d; keys 0/46/4, LCD RST41, TP_RST=RC, PDM47/48, I2S42/7/8, UART43/44",
             BOARD_I2C_SDA_GPIO, BOARD_I2C_SCL_GPIO, BOARD_SD_CLK_GPIO, BOARD_SD_D0_GPIO);
}
