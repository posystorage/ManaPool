#include "power_control.h"
#include "battery_guard.h"
#include "audio.h"
#include "board.h"
#include "board_cpu.h"
#include "display_st7305.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "i2c_bus.h"
#include "network.h"
#include "ota_service.h"
#include "query_service.h"
#include "touch_cst836u.h"
#include "ui_events.h"
#include "device_storage.h"
#include "usb_device.h"

static const char *TAG = "power";
static portMUX_TYPE s_lock = portMUX_INITIALIZER_UNLOCKED;
static bool s_busy;
static bool s_low_warning;
static power_control_stage_t s_stage;

bool power_control_low_warning(void)
{
    portENTER_CRITICAL(&s_lock);
    bool visible = s_low_warning;
    portEXIT_CRITICAL(&s_lock);
    return visible;
}

bool power_control_busy(void)
{
    portENTER_CRITICAL(&s_lock);
    bool busy = s_busy;
    portEXIT_CRITICAL(&s_lock);
    return busy;
}

power_control_stage_t power_control_last_stage(void)
{
    portENTER_CRITICAL(&s_lock);
    power_control_stage_t stage = s_stage;
    portEXIT_CRITICAL(&s_lock);
    return stage;
}

static esp_err_t wait_for_release(void)
{
    int64_t now = esp_timer_get_time();
    const int64_t deadline = now + 5000000;
    int64_t release = 0;
    while (now < deadline)
    {
        touch_snapshot_t touch = touch_snapshot();
        bool released = board_keys_released();
        if (released && !touch.pressed)
        {
            if (release == 0)
            {
                release = now;
            }
            if (now - release >= 50000)
            {
                return ESP_OK;
            }
        }
        else
        {
            release = 0;
        }
        vTaskDelay(pdMS_TO_TICKS(5));
        now = esp_timer_get_time();
    }
    return ESP_ERR_TIMEOUT;
}

bool power_control_update_idle(power_idle_policy_t *policy, bool standby)
{
    bool shutting_down = power_control_busy();
    if (shutting_down)
    {
        /* The shutdown guard owns wake-source setup until rollback. */
        return true;
    }
    bool updating = ota_service_busy();
    bool vbus = board_vbus_present();
    if (!policy->known || standby != policy->standby || updating != policy->updating || vbus != policy->vbus)
    {
        *policy = (power_idle_policy_t){.known = true, .standby = standby, .updating = updating, .vbus = vbus};
        network_power_policy_changed();
    }
    bool querying = query_service_busy();
    bool busy = updating || querying;
    if (standby && querying && !updating)
    {
        board_cpu_set_query_idle();
    }
    else
    {
        board_cpu_set_standby(standby && !busy);
    }
    return busy;
}

static esp_err_t shutdown_peripherals(power_control_stage_t *failed_stage)
{
    bool query_paused = false;
    bool network_paused = false;
    bool audio_attempted = false;
    bool mic_hold = false;
    bool touch_paused = false;
    bool i2c_paused = false;
    bool usb_attempted = false;
    bool storage_attempted = false;
    const char *stage = "input release";
    *failed_stage = POWER_STAGE_INPUT;
    esp_err_t result = wait_for_release();
    if (result == ESP_OK)
    {
        stage = "query";
        *failed_stage = POWER_STAGE_QUERY;
        result = query_quiesce();
        query_paused = result == ESP_OK;
    }
    /* A slow in-flight request can outlast the warning. Honour a cable
     * inserted during the storage barrier before powering peripherals down. */
    bool low = power_control_low_warning();
    if (result == ESP_OK && low)
    {
        bool unplugged = board_vbus_absent();
        if (!unplugged)
        {
            *failed_stage = POWER_STAGE_NONE;
            result = ESP_ERR_INVALID_STATE;
        }
    }
    if (result == ESP_OK)
    {
        stage = "Wi-Fi";
        *failed_stage = POWER_STAGE_NETWORK;
        result = network_quiesce();
        network_paused = result == ESP_OK;
    }
    if (result == ESP_OK)
    {
        stage = "audio";
        *failed_stage = POWER_STAGE_AUDIO;
        audio_attempted = true;
        result = audio_quiesce();
        if (result == ESP_OK)
        {
            result = audio_shutdown_hold();
            mic_hold = result == ESP_OK;
        }
    }
    if (result == ESP_OK)
    {
        stage = "touch";
        *failed_stage = POWER_STAGE_TOUCH;
        result = touch_pause();
        touch_paused = result == ESP_OK;
    }
    if (result == ESP_OK)
    {
        stage = "touch deep sleep";
        result = touch_enter_deep_sleep();
        /* Quiesce the bus for GPIO41 recovery even after an ambiguous write. */
        esp_err_t bus_result = i2c_bus_pause();
        i2c_paused = bus_result == ESP_OK;
        if (result == ESP_OK && bus_result != ESP_OK)
        {
            stage = "I2C";
            *failed_stage = POWER_STAGE_I2C;
            result = bus_result;
        }
    }
    if (result == ESP_OK)
    {
        stage = "LCD";
        *failed_stage = POWER_STAGE_DISPLAY;
        result = st7305_set_sleep(true);
    }
    if (result == ESP_OK)
    {
        stage = "USB";
        *failed_stage = POWER_STAGE_STORAGE;
        usb_attempted = true;
        result = usb_device_prepare_shutdown();
    }
    if (result == ESP_OK)
    {
        stage = "storage";
        storage_attempted = true;
        result = device_storage_stop();
    }
    if (result == ESP_OK)
    {
        stage = "deep sleep";
        *failed_stage = POWER_STAGE_SLEEP;
        result = board_power_off();
        if (result == ESP_OK)
        {
            result = ESP_ERR_INVALID_STATE;
        }
    }

    const char *error = esp_err_to_name(result);
    ESP_LOGW(TAG, "Shutdown stopped at %s: %s", stage, error);
    if (storage_attempted)
    {
        esp_err_t resumed = device_storage_init();
        if (resumed != ESP_OK)
        {
            const char *resume_error = esp_err_to_name(resumed);
            ESP_LOGE(TAG, "Storage restart: %s", resume_error);
            result = resumed;
            *failed_stage = POWER_STAGE_STORAGE;
        }
    }
    if (usb_attempted)
    {
        esp_err_t resumed = usb_device_init();
        if (resumed != ESP_OK)
        {
            const char *resume_error = esp_err_to_name(resumed);
            ESP_LOGE(TAG, "USB restart: %s", resume_error);
            result = resumed;
            *failed_stage = POWER_STAGE_USB_RESTORE;
        }
    }
    bool panel_ready = false;
    if (touch_paused)
    {
        touch_begin_shutdown_rollback();
    }
    if (touch_paused && i2c_paused)
    {
        /* The touch worker is parked and the A5 transaction has returned.
         * Reset both controllers before restarting the touch reader. */
        touch_panel_reset_begin();
        esp_err_t resumed = st7305_reset_shared_panel();
        panel_ready = resumed == ESP_OK;
        if (resumed != ESP_OK)
        {
            const char *resume_error = esp_err_to_name(resumed);
            ESP_LOGE(TAG, "LCD wake: %s", resume_error);
            result = resumed;
            *failed_stage = POWER_STAGE_DISPLAY_RESTORE;
        }
    }
    if (i2c_paused)
    {
        i2c_bus_resume();
    }
    if (panel_ready)
    {
        esp_err_t resumed = touch_resume();
        if (resumed != ESP_OK)
        {
            const char *resume_error = esp_err_to_name(resumed);
            ESP_LOGE(TAG, "Touch restart: %s", resume_error);
            result = resumed;
            *failed_stage = POWER_STAGE_TOUCH_RESTORE;
        }
    }
    if (audio_attempted)
    {
        esp_err_t released = ESP_OK;
        if (mic_hold)
        {
            released = audio_shutdown_release();
        }
        if (released == ESP_OK)
        {
            audio_resume();
        }
        else
        {
            result = released;
            *failed_stage = POWER_STAGE_AUDIO;
            const char *resume_error = esp_err_to_name(released);
            ESP_LOGE(TAG, "Microphone clock release: %s", resume_error);
        }
    }
    if (network_paused)
    {
        network_resume();
    }
    if (query_paused)
    {
        query_resume();
    }
    return result;
}

static void low_shutdown(bool boot, power_control_stage_t *stage)
{
    bool confirmed = battery_guard_confirm();
    if (!confirmed)
    {
        return;
    }
    if (!boot)
    {
        query_set_low_battery(true);
    }
    board_note_activity();
    portENTER_CRITICAL(&s_lock);
    s_low_warning = true;
    portEXIT_CRITICAL(&s_lock);
    if (boot)
    {
        battery_guard_boot_message();
    }
    else
    {
        ui_events_post(UI_EVENT_DATA);
    }
    int64_t now = esp_timer_get_time();
    int64_t deadline = now + 3000000;
    bool external = false;
    while (now < deadline)
    {
        vTaskDelay(pdMS_TO_TICKS(50));
        external = board_vbus_present();
        if (external)
        {
            break;
        }
        now = esp_timer_get_time();
    }
    if (!external)
    {
        bool low = battery_guard_still_low();
        if (low)
        {
            esp_err_t result = shutdown_peripherals(stage);
            (void)result;
        }
    }
    portENTER_CRITICAL(&s_lock);
    s_low_warning = false;
    portEXIT_CRITICAL(&s_lock);
    if (!boot)
    {
        query_set_low_battery(false);
    }
    battery_guard_recover();
}

static void finish_shutdown(power_control_stage_t stage)
{
    esp_err_t guard_result = board_cpu_shutdown_guard_release();
    if (guard_result != ESP_OK)
    {
        stage = POWER_STAGE_SLEEP;
    }
    ota_service_power_release();
    portENTER_CRITICAL(&s_lock);
    s_stage = stage;
    s_busy = false;
    portEXIT_CRITICAL(&s_lock);
    ui_events_post(UI_EVENT_DATA);
}

static void task(void *arg)
{
    power_control_stage_t stage = POWER_STAGE_NONE;
    if (arg)
    {
        low_shutdown(false, &stage);
    }
    else
    {
        esp_err_t result = shutdown_peripherals(&stage);
        (void)result;
    }
    finish_shutdown(stage);
    vTaskDelete(NULL);
}

static esp_err_t reserve_power(void)
{
    bool acquired = ota_service_power_acquire();
    if (!acquired)
    {
        return ESP_ERR_INVALID_STATE;
    }
    portENTER_CRITICAL(&s_lock);
    if (s_busy)
    {
        portEXIT_CRITICAL(&s_lock);
        ota_service_power_release();
        return ESP_ERR_INVALID_STATE;
    }
    s_busy = true;
    s_stage = POWER_STAGE_NONE;
    portEXIT_CRITICAL(&s_lock);
    esp_err_t guard_result = board_cpu_shutdown_guard_acquire();
    if (guard_result != ESP_OK)
    {
        portENTER_CRITICAL(&s_lock);
        s_busy = false;
        s_stage = POWER_STAGE_SLEEP;
        portEXIT_CRITICAL(&s_lock);
        ota_service_power_release();
        return guard_result;
    }
    return ESP_OK;
}

static esp_err_t start_shutdown(bool automatic)
{
    esp_err_t reserved = reserve_power();
    if (reserved != ESP_OK)
    {
        return reserved;
    }
    void *arg = automatic ? &s_low_warning : NULL;
    BaseType_t created = xTaskCreate(task, "power", 4096, arg, 6, NULL);
    if (created != pdPASS)
    {
        portENTER_CRITICAL(&s_lock);
        s_busy = false;
        portEXIT_CRITICAL(&s_lock);
        esp_err_t released = board_cpu_shutdown_guard_release();
        ota_service_power_release();
        if (released != ESP_OK)
        {
            return released;
        }
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

esp_err_t power_control_request_shutdown(void)
{
    esp_err_t result = start_shutdown(false);
    return result;
}

void power_control_boot_check(void)
{
    /* A held wake key may make deep sleep impossible. Wait for key release
     * or external power instead of starting the radio on a depleted cell. */
    for (;;)
    {
        battery_guard_recover();
        bool low = power_control_low_candidate();
        if (!low)
        {
            return;
        }
        bool unplugged = board_vbus_absent();
        if (!unplugged)
        {
            return;
        }
        esp_err_t reserved = reserve_power();
        if (reserved != ESP_OK)
        {
            return;
        }
        power_control_stage_t stage = POWER_STAGE_NONE;
        low_shutdown(true, &stage);
        finish_shutdown(stage);
        if (stage == POWER_STAGE_NONE)
        {
            return;
        }
        vTaskDelay(pdMS_TO_TICKS(500));
    }
}

void power_control_check_battery(void)
{
    static int64_t retry_at;
    bool busy = power_control_busy();
    if (busy)
    {
        return;
    }
    battery_guard_recover();
    bool low = power_control_low_candidate();
    int64_t now = esp_timer_get_time();
    if (low && now >= retry_at)
    {
        esp_err_t result = start_shutdown(true);
        retry_at = now + (result == ESP_OK ? 5000000 : 1000000);
    }
}
