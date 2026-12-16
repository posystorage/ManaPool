#include "touch_sleep.h"
#include "board.h"
#include "board_cpu.h"
#include "display_st7305.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "i2c_bus.h"
#include "lvgl.h"
#include "nvs.h"
#include "ota_service.h"
#include "power_control.h"
#include "touch_cst836u.h"
#include "ui_events.h"

/* Keep device-only policy independent of the versioned display settings. */
static const char *const TAG = "touch_sleep";
static const char *const SLEEP_KEY = "touch_idle_s";

static bool valid_timeout(uint16_t seconds)
{
    return seconds == 0 || seconds == 30 || seconds == 120 || seconds == 600;
}

uint16_t touch_sleep_load(void)
{
    nvs_handle_t handle;
    uint16_t seconds = 0;
    esp_err_t result = nvs_open("mp_power", NVS_READONLY, &handle);
    if (result == ESP_OK)
    {
        result = nvs_get_u16(handle, SLEEP_KEY, &seconds);
        nvs_close(handle);
    }
    bool valid = valid_timeout(seconds);
    if (result != ESP_OK || !valid)
    {
        if (result != ESP_ERR_NVS_NOT_FOUND)
        {
            ESP_LOGW(TAG, "Invalid touch timeout, defaulting to never");
        }
        return 0;
    }
    return seconds;
}

esp_err_t touch_sleep_save(uint16_t seconds)
{
    bool valid = valid_timeout(seconds);
    if (!valid)
    {
        return ESP_ERR_INVALID_ARG;
    }
    nvs_handle_t handle;
    esp_err_t result = nvs_open("mp_power", NVS_READWRITE, &handle);
    if (result == ESP_OK)
    {
        result = nvs_set_u16(handle, SLEEP_KEY, seconds);
        if (result == ESP_OK)
        {
            result = nvs_commit(handle);
        }
        nvs_close(handle);
    }
    return result;
}

/* UI task only. Neither background refresh nor an LCD rate change ends A5. */
static bool s_failed;
static int64_t s_retry_at;
static uint32_t s_rollback_generation;

static uint32_t resume_panel(bool reset)
{
    int64_t now = esp_timer_get_time();
    if (now < s_retry_at)
    {
        return (uint32_t)((s_retry_at - now + 999) / 1000);
    }
    esp_err_t result = ESP_OK;
    if (reset)
    {
        board_cpu_set_standby(false);
        st7305_set_standby(false);
        result = i2c_bus_pause();
        if (result == ESP_OK)
        {
            touch_panel_reset_begin();
            result = st7305_reset_shared_panel();
            i2c_bus_resume();
        }
        if (result == ESP_OK)
        {
            lv_obj_t *screen = lv_screen_active();
            lv_obj_invalidate(screen);
            ui_events_post(UI_EVENT_DATA);
        }
    }
    if (result == ESP_OK)
    {
        result = touch_resume();
    }
    if (result != ESP_OK)
    {
        ESP_LOGW(TAG, "Panel recovery pending: %d", (int)result);
        now = esp_timer_get_time();
        s_retry_at = now + 1000000;
        return 1000;
    }
    s_retry_at = 0;
    return UINT32_MAX;
}

uint32_t touch_sleep_update(bool standby, uint16_t seconds)
{
    /* A cancelled shutdown can end before touch_pause(). Observe the wake
     * even while the power task has exclusive access to the panel. */
    bool wake = !standby || seconds == 0;
    if (wake)
    {
        s_failed = false;
    }
    bool shutdown = power_control_busy();
    if (shutdown)
    {
        return UINT32_MAX;
    }
    /* Shutdown rollback can resume the driver before its worker publishes
     * a new snapshot. Use the synchronous pause request as the authority. */
    touch_power_stats_t power = touch_power_stats();
    /* The whole awake interval can elapse while shutdown owns the panel. */
    if (s_rollback_generation != power.rollback_generation)
    {
        s_rollback_generation = power.rollback_generation;
        s_failed = false;
        s_retry_at = 0;
    }
    if (!power.pause_requested && !power.reset_pending)
    {
        s_retry_at = 0;
    }
    if (power.reset_pending || power.resume_pending || (power.pause_requested && (wake || s_retry_at)))
    {
        uint32_t delay = resume_panel(!power.resume_pending);
        return delay;
    }
    if (wake || power.pause_requested)
    {
        return UINT32_MAX;
    }
    uint32_t elapsed = board_idle_ms();
    uint32_t timeout = seconds * 1000U;
    if (elapsed < timeout)
    {
        s_failed = false;
        return timeout - elapsed;
    }
    if (s_failed)
    {
        return UINT32_MAX;
    }
    bool updating = ota_service_busy();
    touch_snapshot_t state = touch_snapshot();
    if (updating || !state.online || state.initializing || state.pressed || state.paused)
    {
        return UINT32_MAX;
    }
    esp_err_t result = touch_pause();
    if (result == ESP_OK)
    {
        /* A key may have arrived while waiting for the touch worker. */
        elapsed = board_idle_ms();
        if (elapsed < timeout)
        {
            uint32_t delay = resume_panel(true);
            return delay;
        }
        result = touch_enter_deep_sleep();
        power = touch_power_stats();
        if (result == ESP_OK && power.deep_ack)
        {
            return UINT32_MAX;
        }
        /* A failed write may have reached the chip. Recover before reading. */
        s_failed = true;
        ESP_LOGW(TAG, "Touch sleep not confirmed: %d", (int)result);
        uint32_t delay = resume_panel(true);
        return delay;
    }
    ESP_LOGW(TAG, "Touch pause failed: %d", (int)result);
    s_failed = true;
    power = touch_power_stats();
    if (power.resume_pending)
    {
        uint32_t delay = resume_panel(false);
        return delay;
    }
    return UINT32_MAX;
}
