#include "battery_guard.h"
#include "board.h"
#include "display_st7305.h"
#include "esp_attr.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

/* Retained only through deep sleep. No NVS writes on a depleted cell. */
static RTC_DATA_ATTR bool s_low_latched;
static portMUX_TYPE s_guard_lock = portMUX_INITIALIZER_UNLOCKED;

enum
{
    CUTOFF_MV = 3200,
    RECOVERY_MV = 3300,
    FRESH_US = 150000,
    CONFIRM_COUNT = 3
};

static bool valid_voltage(board_voltage_t sample)
{
    return sample.valid && sample.calibrated && sample.error == ESP_OK && sample.input_mv > 0;
}

static bool below_limit(int mv)
{
    portENTER_CRITICAL(&s_guard_lock);
    bool latched = s_low_latched;
    portEXIT_CRITICAL(&s_guard_lock);
    return latched ? mv < RECOVERY_MV : mv <= CUTOFF_MV;
}

bool power_control_low_candidate(void)
{
    board_voltage_t sample = board_battery_voltage();
    bool valid = valid_voltage(sample);
    if (!valid)
    {
        return false;
    }
    bool external = board_vbus_present();
    if (external)
    {
        return false;
    }
    bool low = below_limit(sample.input_mv);
    return low;
}

static bool fresh_reading(int *mv)
{
    int64_t requested = board_battery_request_sample();
    for (unsigned attempt = 0; attempt < 30; ++attempt)
    {
        vTaskDelay(pdMS_TO_TICKS(5));
        board_voltage_t sample = board_battery_voltage();
        bool valid = valid_voltage(sample);
        int64_t now = esp_timer_get_time();
        if (valid && sample.sampled_us >= requested && now - sample.sampled_us <= FRESH_US)
        {
            bool unplugged = board_vbus_absent();
            if (unplugged)
            {
                *mv = sample.input_mv;
            }
            return unplugged;
        }
    }
    return false;
}

bool battery_guard_confirm(void)
{
    for (unsigned count = 0; count < CONFIRM_COUNT; ++count)
    {
        if (count > 0)
        {
            vTaskDelay(pdMS_TO_TICKS(200));
        }
        int mv;
        bool valid = fresh_reading(&mv);
        if (!valid)
        {
            return false;
        }
        bool low = below_limit(mv);
        if (!low)
        {
            return false;
        }
    }
    portENTER_CRITICAL(&s_guard_lock);
    s_low_latched = true;
    portEXIT_CRITICAL(&s_guard_lock);
    return true;
}

void battery_guard_recover(void)
{
    board_voltage_t sample = board_battery_voltage();
    bool valid = valid_voltage(sample);
    int64_t now = esp_timer_get_time();
    if (valid && sample.input_mv >= RECOVERY_MV && now - sample.sampled_us <= FRESH_US)
    {
        portENTER_CRITICAL(&s_guard_lock);
        s_low_latched = false;
        portEXIT_CRITICAL(&s_guard_lock);
    }
}

bool battery_guard_still_low(void)
{
    int mv;
    bool valid = fresh_reading(&mv);
    if (!valid)
    {
        return false;
    }
    bool low = below_limit(mv);
    return low;
}

/* The early boot path precedes LVGL and font initialization. */
static void solid(int x, int y, int width, int height)
{
    for (int row = y; row < y + height; ++row)
    {
        for (int col = x; col < x + width; ++col)
        {
            st7305_set_pixel(col, row, ST7305_PIXEL_BLACK);
        }
    }
}

void battery_guard_boot_message(void)
{
    /* 低电量 */
    static const uint16_t label[][16] = {
        {0x0800,0x081C,0x09E0,0x1100,0x1120,0x3120,0x51FE,0x9120,
         0x1120,0x1110,0x1110,0x1109,0x1145,0x1183,0x1120,0x1010},
        {0x0100,0x0100,0x0100,0x3FF8,0x2108,0x2108,0x2108,0x3FF8,
         0x2108,0x2108,0x2108,0x3FF8,0x2101,0x0101,0x00FE,0x0000},
        {0x1FF0,0x1010,0x1FF0,0x1010,0x1FF0,0x0000,0x7FFC,0x0000,
         0x1FF0,0x1110,0x1FF0,0x1110,0x1FF0,0x0100,0x1FF0,0x7FFC}
    };
    st7305_clear(ST7305_PIXEL_WHITE);
    solid(145, 75, 104, 5);
    solid(145, 128, 104, 5);
    solid(145, 80, 5, 48);
    solid(244, 80, 5, 48);
    solid(249, 93, 7, 22);
    solid(156, 86, 10, 36);
    for (unsigned glyph = 0; glyph < 3; ++glyph)
    {
        for (unsigned row = 0; row < 16; ++row)
        {
            for (unsigned col = 0; col < 16; ++col)
            {
                if ((label[glyph][row] & (0x8000U >> col)) != 0)
                {
                    solid(119 + 57 * glyph + col * 3, 165 + row * 3, 3, 3);
                }
            }
        }
    }
    esp_err_t result = st7305_refresh(250);
    if (result != ESP_OK)
    {
        ESP_LOGW("power", "Low battery warning refresh failed (%d)", result);
    }
}
