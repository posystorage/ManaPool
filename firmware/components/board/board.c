#include "board.h"
#include "board_policy.h"
#include "driver/rtc_io.h"
#include "esp_adc/adc_oneshot.h"
#include "esp_adc/adc_cali.h"
#include "esp_adc/adc_cali_scheme.h"
#include "esp_efuse.h"
#include "esp_efuse_table.h"
#include "esp_log.h"
#include "esp_sleep.h"
#include "esp_attr.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "board";
typedef struct {
    adc_oneshot_unit_handle_t unit;
    adc_cali_handle_t cali;
    adc_channel_t channel;
} voltage_adc_t;
static voltage_adc_t s_battery_adc, s_vbus_adc;
/* One ADC1 owner; channels are sampled serially by voltage_task. */
static adc_oneshot_unit_handle_t s_adc1;
static TaskHandle_t s_voltage_task;
static board_voltage_t s_battery = {.raw = -1, .pin_mv = -1, .input_mv = -1},
                       s_vbus = {.raw = -1, .pin_mv = -1, .input_mv = -1};
static portMUX_TYPE s_lock = portMUX_INITIALIZER_UNLOCKED;
static bool s_vbus_present, s_started;
static int s_boot_battery_mv = -1;
static bool s_history_external;
static int64_t s_last_unplug_us;
static bool s_battery_boot;
static RTC_DATA_ATTR battery_run_t s_previous_run;
static battery_run_t s_current_run;
/* Switch banks at power transitions by changing only the completed header.
 * Reading the full traces is reserved for an explicit diagnostic request. */
static RTC_DATA_ATTR uint16_t s_voltage_log[2][BATTERY_RUN_POINTS];
static battery_window_t s_window;
static bool (*s_battery_loaded)(int64_t, uint32_t);
static bool s_boot_from_deep_sleep, s_boot_from_power_key;
static bool s_usb_probe_parked;
/* Keep startup active until the input task publishes its first key sample. */
static bool s_keys_held = true;
static bool s_before_first_input = true;
static void (*s_vbus_callback)(void);
static void (*s_battery_callback)(void);
static bool s_battery_paused, s_battery_requested, s_battery_sampling, s_battery_periodic;
static bool s_amp_power, s_bat_rail_enabled;
static int64_t s_last_activity_us, s_bat_rail_ready_us, s_battery_attempt_us;
enum
{
    VBUS_FRESH_US = 10000,
    SUPPLY_CONFIRM_US = 500000,
    ABSENT_VBUS_PERIOD_MS = 1000,
    PARKED_VBUS_PERIOD_MS = 50,
    STANDBY_IDLE_US = 5000000,
    BATTERY_ACTIVE_PERIOD_US = 1000000,
    BATTERY_STANDBY_PERIOD_US = 30000000,
    BATTERY_SETTLE_US = 40000
};
_Static_assert(CONFIG_BOARD_VBUS_ON_MV > CONFIG_BOARD_VBUS_OFF_MV, "VBUS hysteresis thresholds reversed");

static esp_err_t adc_init(gpio_num_t pin, voltage_adc_t *adc) {
    adc_unit_t unit;
    esp_err_t ret = adc_oneshot_io_to_channel(pin, &unit, &adc->channel);
    if (ret != ESP_OK)
        return ret;
    if (unit != ADC_UNIT_1)
        return ESP_ERR_INVALID_ARG;
    if (!s_adc1) {
        adc_oneshot_unit_init_cfg_t cfg = {.unit_id = ADC_UNIT_1, .ulp_mode = ADC_ULP_MODE_DISABLE};
        ret = adc_oneshot_new_unit(&cfg, &s_adc1);
        if (ret != ESP_OK)
            return ret;
    }
    adc->unit = s_adc1;
    adc_oneshot_chan_cfg_t chan = {.atten = ADC_ATTEN_DB_12, .bitwidth = ADC_BITWIDTH_DEFAULT};
    ret = adc_oneshot_config_channel(adc->unit, adc->channel, &chan);
    if (ret != ESP_OK) {
        /* The other channel may already use this shared unit. */
        adc->unit = NULL;
        return ret;
    }
    adc_cali_curve_fitting_config_t cal = {
        .unit_id = unit, .chan = adc->channel, .atten = ADC_ATTEN_DB_12, .bitwidth = ADC_BITWIDTH_DEFAULT};
    ret = adc_cali_create_scheme_curve_fitting(&cal, &adc->cali);
    if (ret != ESP_OK)
        ESP_LOGW(TAG, "GPIO%d ADC calibration unavailable: %s", pin, esp_err_to_name(ret));
    return ESP_OK; /* Raw samples remain diagnostic; uncalibrated VBUS never enables USB. */
}
/* Only VBAT gets a burst. VBUS keeps its single conversion and deadlines. */
static esp_err_t read_battery_raw(voltage_adc_t *adc, int *raw)
{
    int values[16];
    for (int i = 0; i < 16; ++i)
    {
        int value;
        esp_err_t result = adc_oneshot_read(adc->unit, adc->channel, &value);
        if (result != ESP_OK)
        {
            return result;
        }
        if (value >= 4095 || value < 0)
        {
            return ESP_ERR_INVALID_RESPONSE;
        }
        int j = i;
        while (j > 0 && values[j - 1] > value)
        {
            values[j] = values[j - 1];
            --j;
        }
        values[j] = value;
    }
    int sum = 0;
    for (int i = 3; i < 13; ++i)
    {
        sum += values[i];
    }
    *raw = (sum + 5) / 10;
    return ESP_OK;
}

static board_voltage_t sample(voltage_adc_t *adc, int num, int den, int gain, int offset)
{
    board_voltage_t out = {.raw = -1,
                           .pin_mv = -1,
                           .input_mv = -1,
                           .sampled_us = esp_timer_get_time(),
                           .error = ESP_ERR_INVALID_STATE};
    if (!adc->unit)
    {
        return out;
    }
    if (adc == &s_battery_adc)
    {
        out.error = read_battery_raw(adc, &out.raw);
    }
    else
    {
        out.error = adc_oneshot_read(adc->unit, adc->channel, &out.raw);
    }
    if (out.error != ESP_OK)
    {
        return out;
    }
    if (!adc->cali)
    {
        out.error = ESP_ERR_NOT_SUPPORTED;
        return out;
    }
    out.error = adc_cali_raw_to_voltage(adc->cali, out.raw, &out.pin_mv);
    if (out.error != ESP_OK)
    {
        return out;
    }
    out.calibrated = true;
    /* Saturation is not a valid measurement, including for USB presence. */
    if (out.raw >= 4095)
    {
        out.error = ESP_ERR_INVALID_RESPONSE;
        return out;
    }
    out.input_mv = board_scaled_mv(out.pin_mv, num, den, gain, offset);
    out.valid = out.input_mv >= 0;
    if (!out.valid)
    {
        out.error = ESP_ERR_INVALID_RESPONSE;
    }
    return out;
}
/* These helpers require s_lock. GPIO3 supplies both the divider and amplifier. */
static bool online_standby_locked(int64_t now)
{
    return !s_keys_held && now - s_last_activity_us >= STANDBY_IDLE_US;
}

/* Always notify outside s_lock. A pending notification also covers the gap
 * between selecting the next ADC deadline and blocking in voltage_task. */
static void wake_voltage_task(void)
{
    if (s_voltage_task)
    {
        BaseType_t notified = xTaskNotifyGive(s_voltage_task);
        (void)notified;
    }
}

static uint32_t voltage_interval_ms_locked(int64_t now, bool settling)
{
    /* Maintain fast follow-up in the hysteresis band or after conversion errors. */
    bool idle = online_standby_locked(now);
    bool reliable = s_vbus.valid && s_vbus.error == ESP_OK &&
                    now - s_vbus.sampled_us <= VBUS_FRESH_US;
    if (!reliable || settling)
    {
        return 2;
    }
    if (!s_vbus_present && s_vbus.input_mv < CONFIG_BOARD_VBUS_ABSENT_MV)
    {
        /* An unrelated wake must not push the next battery check back by a
         * full cable probe period. The divider still gets its own settling time. */
        int64_t period_us = idle ? BATTERY_STANDBY_PERIOD_US : BATTERY_ACTIVE_PERIOD_US;
        int64_t remaining_us = s_battery_attempt_us + period_us - now;
        if (!s_battery_paused && !s_battery_sampling && remaining_us < ABSENT_VBUS_PERIOD_MS * 1000)
        {
            return remaining_us > 0 ? (uint32_t)((remaining_us + 999) / 1000) : 1;
        }
        return ABSENT_VBUS_PERIOD_MS;
    }
    if (s_vbus.input_mv >= CONFIG_BOARD_VBUS_ON_MV && s_vbus_present)
    {
        return idle && s_usb_probe_parked ? PARKED_VBUS_PERIOD_MS : 5;
    }
    return 2;
}

static esp_err_t update_battery_rail_locked(int64_t now)
{
    bool enable = !s_battery_paused && (s_battery_sampling || s_amp_power);
    if (enable == s_bat_rail_enabled)
    {
        return ESP_OK;
    }
    esp_err_t result = gpio_set_level(BOARD_BAT_EN_GPIO, enable);
    if (result == ESP_OK)
    {
        s_bat_rail_enabled = enable;
        /* Let the divider's 100 nF node settle before conversion. */
        s_bat_rail_ready_us = enable ? now + BATTERY_SETTLE_US : 0;
    }
    return result;
}

static bool battery_conversion_due_locked(int64_t now)
{
    if (s_battery_paused)
    {
        return false;
    }
    bool standby = online_standby_locked(now);
    int64_t period = standby ? BATTERY_STANDBY_PERIOD_US : BATTERY_ACTIVE_PERIOD_US;
    if (!s_battery_sampling && (s_battery_requested || now - s_battery_attempt_us >= period))
    {
        s_battery_periodic = !s_battery_requested;
        s_battery_requested = false;
        s_battery_attempt_us = now;
        s_battery_sampling = true;
        esp_err_t result = update_battery_rail_locked(now);
        if (result != ESP_OK)
        {
            s_battery_sampling = false;
        }
    }
    return s_battery_sampling && now >= s_bat_rail_ready_us;
}

static void track_battery_locked(board_voltage_t reading, bool loaded)
{
    if (s_history_external || (!s_last_unplug_us && !s_battery_boot) ||
        !s_vbus.valid || s_vbus.error != ESP_OK || s_vbus.input_mv >= CONFIG_BOARD_VBUS_ABSENT_MV ||
        reading.sampled_us < s_last_unplug_us || reading.input_mv < 2800 || reading.input_mv > 4500)
    {
        return;
    }
    if (!s_current_run.start_mv)
    {
        s_current_run.start_mv = (uint16_t)reading.input_mv;
    }
    s_current_run.end_mv = (uint16_t)reading.input_mv;
    if (!s_battery_periodic)
    {
        return;
    }
    uint16_t stable_mv = loaded || s_amp_power ? 0 : (uint16_t)reading.input_mv;
    int64_t elapsed = reading.sampled_us - s_last_unplug_us;
    battery_window_update(&s_current_run, &s_window, s_voltage_log[s_current_run.slot], elapsed, stable_mv);
}

static void read_battery(void)
{
    board_voltage_t reading = sample(&s_battery_adc, CONFIG_BOARD_BATTERY_DIVIDER_NUM,
                                     CONFIG_BOARD_BATTERY_DIVIDER_DEN, 1000000, 0);
    /* Never take the query service mutex while holding the board spinlock. */
    portENTER_CRITICAL(&s_lock);
    bool (*check_load)(int64_t, uint32_t) = s_battery_periodic ? s_battery_loaded : NULL;
    portEXIT_CRITICAL(&s_lock);
    bool loaded = false;
    if (reading.valid && check_load)
    {
        loaded = check_load(reading.sampled_us, 5000);
    }
    int64_t now = esp_timer_get_time();
    void (*updated)(void) = NULL;
    portENTER_CRITICAL(&s_lock);
    if (s_battery_sampling)
    {
        s_battery_sampling = false;
        if (reading.valid)
        {
            if (!s_battery.valid)
            {
                s_boot_battery_mv = reading.input_mv;
            }
            track_battery_locked(reading, loaded);
            s_battery = reading;
            updated = s_battery_callback;
        }
    }
    esp_err_t rail_result = update_battery_rail_locked(now);
    portEXIT_CRITICAL(&s_lock);
    if (rail_result != ESP_OK)
    {
        ESP_LOGW("board", "Battery rail: %d", (int)rail_result);
    }
    if (updated)
    {
        updated();
    }
}

/* Keep the last completed interval across deep sleep. A brief low-voltage
 * wake without an actual unplug must not replace the previous run. */
static battery_run_t completed_run_locked(int64_t now)
{
    if (s_history_external || (!s_last_unplug_us && !s_battery_boot))
    {
        return s_previous_run;
    }
    int64_t elapsed = now - s_last_unplug_us;
    if (elapsed < 1000000 || (s_battery_boot && elapsed < 60000000))
    {
        return s_previous_run;
    }
    battery_window_update(&s_current_run, &s_window, s_voltage_log[s_current_run.slot], elapsed, 0);
    battery_run_t result = s_current_run;
    result.seconds = (uint32_t)(elapsed / 1000000);
    return result;
}

/* Request a fresh reading on unplug without changing USB detection.
 * Require consecutive valid samples spanning at least half a second. */
static void track_supply_locked(bool external, bool on_battery, int64_t now)
{
    static int64_t candidate_us = -1;
    /* Only the opposite of the confirmed state can start a transition. */
    bool first_battery = !s_history_external && !s_last_unplug_us && !s_battery_boot && on_battery;
    bool changing = s_history_external ? on_battery : (external || first_battery);
    static bool candidate_external;
    if (candidate_external != external)
    {
        candidate_us = -1;
        candidate_external = external;
    }
    if (!changing)
    {
        candidate_us = -1;
        return;
    }
    if (candidate_us < 0)
    {
        candidate_us = now;
        return;
    }
    if (now - candidate_us < SUPPLY_CONFIRM_US)
    {
        return;
    }
    if (external)
    {
        battery_run_t completed = completed_run_locked(candidate_us);
        s_previous_run = completed;
    }
    else
    {
        s_current_run = (battery_run_t){.slot = (uint16_t)(1U - s_previous_run.slot)};
        s_window = (battery_window_t){0};
        if (first_battery)
        {
            if (s_boot_battery_mv >= 2800 && s_boot_battery_mv <= 4500)
            {
                s_current_run.start_mv = (uint16_t)s_boot_battery_mv;
            }
        }
        else
        {
            s_last_unplug_us = candidate_us;
        }
        if (s_battery.valid && s_battery.sampled_us >= candidate_us &&
            s_battery.input_mv >= 2800 && s_battery.input_mv <= 4500)
        {
            s_current_run.end_mv = (uint16_t)s_battery.input_mv;
            if (!s_current_run.start_mv)
            {
                s_current_run.start_mv = (uint16_t)s_battery.input_mv;
            }
        }
        if (!first_battery && !s_battery_sampling && !s_current_run.end_mv)
        {
            s_battery_requested = true;
        }
    }
    s_battery_boot = first_battery;
    s_history_external = external;
    candidate_us = -1;
}

static void voltage_task(void *arg)
{
    (void)arg;
    bool last_present = false;
    bool last_fresh = false;
    bool last_idle = false;
    for (;;)
    {
        board_voltage_t v = sample(&s_vbus_adc, CONFIG_BOARD_VBUS_DIVIDER_NUM, CONFIG_BOARD_VBUS_DIVIDER_DEN,
                                   CONFIG_BOARD_VBUS_GAIN_PPM, CONFIG_BOARD_VBUS_OFFSET_MV);
        bool external = v.valid && v.input_mv >= CONFIG_BOARD_VBUS_ON_MV;
        bool on_battery = false;
        /* This task is the sole writer. Once on battery, only a confirmed
         * rising VBUS can end the interval; no further GPIO reads are needed. */
        if ((s_history_external || (!s_last_unplug_us && !s_battery_boot)) &&
            v.valid && v.input_mv < CONFIG_BOARD_VBUS_ABSENT_MV)
        {
            bool charging = board_charger_active();
            on_battery = !charging;
        }
        int64_t now = esp_timer_get_time();
        portENTER_CRITICAL(&s_lock);
        track_supply_locked(external, on_battery, now);
        if (v.valid)
        {
            s_vbus = v;
            s_vbus_present = board_vbus_hysteresis(s_vbus_present, true, v.input_mv, CONFIG_BOARD_VBUS_ON_MV,
                                                   CONFIG_BOARD_VBUS_OFF_MV);
        }
        else
        {
            /* Keep only the last valid sample on a transient conversion failure;
               existing 10ms age checks still fail closed if conversion does not recover. */
            s_vbus.error = v.error;
        }
        bool battery_due = battery_conversion_due_locked(now);
        bool settling = s_battery_sampling && !battery_due;
        uint32_t interval_ms = voltage_interval_ms_locked(now, settling);
        bool fresh = s_vbus.valid && now - s_vbus.sampled_us <= VBUS_FRESH_US;
        bool idle = online_standby_locked(now);
        bool changed = last_present != s_vbus_present || last_fresh != fresh || last_idle != idle;
        last_idle = idle;
        last_present = s_vbus_present;
        last_fresh = fresh;
        void (*vbus_callback)(void) = changed ? s_vbus_callback : NULL;
        portEXIT_CRITICAL(&s_lock);
        if (vbus_callback)
        {
            vbus_callback();
        }
        if (battery_due)
        {
            read_battery();
        }
        TickType_t wait = pdMS_TO_TICKS(interval_ms);
        uint32_t notifications = ulTaskNotifyTake(pdTRUE, wait ? wait : 1);
        (void)notifications;
    }
}
static gpio_num_t button_pin(board_button_t key) {
    switch (key) {
    case BOARD_BUTTON_POWER:
        return BOARD_KEY_POWER_GPIO;
    case BOARD_BUTTON_LEFT:
        return BOARD_KEY_LEFT_GPIO;
    case BOARD_BUTTON_RIGHT:
        return BOARD_KEY_RIGHT_GPIO;
    default:
        return GPIO_NUM_NC;
    }
}
bool board_button_pressed(board_button_t key) {
    gpio_num_t pin = button_pin(key);
    return pin != GPIO_NUM_NC && board_key_level_pressed(key, gpio_get_level(pin));
}
bool board_keys_released(void) {
    return !board_button_pressed(BOARD_BUTTON_POWER) && !board_button_pressed(BOARD_BUTTON_LEFT) &&
           !board_button_pressed(BOARD_BUTTON_RIGHT);
}
bool board_charger_active(void) { return gpio_get_level(BOARD_CHARGER_STATUS_GPIO) == 0; }
void board_note_activity(void)
{
    int64_t now = esp_timer_get_time();
    portENTER_CRITICAL(&s_lock);
    s_before_first_input = false;
    bool was_idle = online_standby_locked(now);
    if (now > s_last_activity_us)
    {
        s_last_activity_us = now;
    }
    portEXIT_CRITICAL(&s_lock);
    if (was_idle)
    {
        wake_voltage_task();
    }
}

void board_set_keys_held(bool held)
{
    int64_t now = esp_timer_get_time();
    portENTER_CRITICAL(&s_lock);
    bool wake = false;
    if (held != s_keys_held)
    {
        if (held)
        {
            s_before_first_input = false;
        }
        wake = online_standby_locked(now);
        s_keys_held = held;
        if (now > s_last_activity_us)
        {
            s_last_activity_us = now;
        }
    }
    portEXIT_CRITICAL(&s_lock);
    if (wake)
    {
        wake_voltage_task();
    }
}

bool board_battery_rail_enabled(void)
{
    portENTER_CRITICAL(&s_lock);
    bool enabled = s_bat_rail_enabled;
    portEXIT_CRITICAL(&s_lock);
    return enabled;
}

bool board_wifi_boot_idle(void)
{
    portENTER_CRITICAL(&s_lock);
    bool untouched = s_before_first_input && !s_keys_held;
    portEXIT_CRITICAL(&s_lock);
    return untouched;
}

uint32_t board_idle_ms(void)
{
    int64_t now = esp_timer_get_time();
    portENTER_CRITICAL(&s_lock);
    int64_t elapsed = s_keys_held ? 0 : now - s_last_activity_us;
    portEXIT_CRITICAL(&s_lock);
    if (elapsed <= 0)
    {
        return 0;
    }
    int64_t ms = elapsed / 1000;
    return ms > UINT32_MAX ? UINT32_MAX : (uint32_t)ms;
}

bool board_online_standby(void)
{
    int64_t now = esp_timer_get_time();
    portENTER_CRITICAL(&s_lock);
    bool standby = online_standby_locked(now);
    portEXIT_CRITICAL(&s_lock);
    return standby;
}

esp_err_t board_amp_power(bool enabled)
{
    int64_t now = esp_timer_get_time();
    portENTER_CRITICAL(&s_lock);
    esp_err_t result = ESP_ERR_INVALID_STATE;
    if (!enabled || !s_battery_paused)
    {
        s_amp_power = enabled;
        result = update_battery_rail_locked(now);
        if (result != ESP_OK)
        {
            s_amp_power = false;
        }
    }
    portEXIT_CRITICAL(&s_lock);
    return result;
}

void board_amp_enable(bool enabled)
{
    portENTER_CRITICAL(&s_lock);
    bool drive = enabled && s_amp_power && s_bat_rail_enabled && !s_battery_paused;
    esp_err_t result = gpio_set_level(BOARD_AMP_EN_GPIO, drive);
    (void)result;
    portEXIT_CRITICAL(&s_lock);
}

static board_voltage_t vbus_sample_with_age(bool for_display)
{
    portENTER_CRITICAL(&s_lock);
    board_voltage_t v = s_vbus;
    portEXIT_CRITICAL(&s_lock);
    int64_t maximum_age_us = VBUS_FRESH_US;
    if (for_display)
    {
        uint32_t period_ms = v.input_mv < CONFIG_BOARD_VBUS_ABSENT_MV ?
            ABSENT_VBUS_PERIOD_MS : PARKED_VBUS_PERIOD_MS;
        maximum_age_us += period_ms * 1000;
    }
    int64_t now = esp_timer_get_time();
    if (now - v.sampled_us > maximum_age_us)
    {
        v.valid = false;
        v.error = ESP_ERR_TIMEOUT;
    }
    return v;
}
board_voltage_t board_vbus_voltage(void)
{
    /* The display can retain the last sample through one standby scan. */
    board_voltage_t sample = vbus_sample_with_age(true);
    return sample;
}
board_voltage_t board_battery_voltage(void)
{
    portENTER_CRITICAL(&s_lock);
    board_voltage_t v = s_battery;
    portEXIT_CRITICAL(&s_lock);
    return v;
}

static bool tracking_battery_locked(void)
{
    return !s_history_external && (s_last_unplug_us > 0 || s_battery_boot);
}

static void copy_trace_locked(battery_trace_t *trace, const battery_run_t *run)
{
    trace->run = *run;
    for (unsigned i = 0; i < run->count; ++i)
    {
        trace->mv[i] = s_voltage_log[run->slot][i];
    }
}

void board_read_battery_history(battery_history_t *history)
{
    /* Take both headers and their valid prefixes together so a plug event
     * cannot swap the banks mid-read. No sampling or JSON work under lock. */
    int64_t now = esp_timer_get_time();
    portENTER_CRITICAL(&s_lock);
    bool active = tracking_battery_locked();
    history->on_battery = active;
    copy_trace_locked(&history->previous, &s_previous_run);
    if (active)
    {
        copy_trace_locked(&history->current, &s_current_run);
        int64_t elapsed = now - s_last_unplug_us;
        history->current.run.seconds = elapsed > 0 ? (uint32_t)(elapsed / 1000000) : 0;
    }
    portEXIT_CRITICAL(&s_lock);
}

void board_power_history(int64_t *battery_since_us, battery_run_t *previous)
{
    portENTER_CRITICAL(&s_lock);
    bool active = tracking_battery_locked();
    *battery_since_us = active ? s_last_unplug_us : -1;
    *previous = s_previous_run;
    portEXIT_CRITICAL(&s_lock);
}

void board_set_battery_callback(void (*callback)(void), bool (*loaded)(int64_t, uint32_t))
{
    portENTER_CRITICAL(&s_lock);
    s_battery_callback = callback;
    s_battery_loaded = loaded;
    portEXIT_CRITICAL(&s_lock);
}

int64_t board_battery_request_sample(void)
{
    portENTER_CRITICAL(&s_lock);
    int64_t now = esp_timer_get_time();
    s_battery_requested = true;
    portEXIT_CRITICAL(&s_lock);
    wake_voltage_task();
    return now;
}

esp_err_t board_battery_pause(void)
{
    int64_t now = esp_timer_get_time();
    portENTER_CRITICAL(&s_lock);
    esp_err_t result = gpio_set_level(BOARD_AMP_EN_GPIO, 0);
    if (result == ESP_OK)
    {
        s_amp_power = false;
        s_battery_sampling = false;
        s_battery_paused = true;
        result = update_battery_rail_locked(now);
        if (result != ESP_OK)
        {
            s_battery_paused = false;
        }
    }
    portEXIT_CRITICAL(&s_lock);
    return result;
}

void board_battery_resume(void)
{
    portENTER_CRITICAL(&s_lock);
    s_battery_paused = false;
    s_battery_requested = true;
    portEXIT_CRITICAL(&s_lock);
    wake_voltage_task();
}

void board_set_vbus_callback(void (*callback)(void))
{
    portENTER_CRITICAL(&s_lock);
    s_vbus_callback = callback;
    portEXIT_CRITICAL(&s_lock);
}

void board_set_usb_probe_parked(bool parked)
{
    portENTER_CRITICAL(&s_lock);
    bool resuming = s_usb_probe_parked && !parked;
    s_usb_probe_parked = parked;
    portEXIT_CRITICAL(&s_lock);
    if (resuming)
    {
        wake_voltage_task();
    }
}

bool board_vbus_read_state(bool *present, int64_t *valid_through_us)
{
    portENTER_CRITICAL(&s_lock);
    *present = s_vbus_present;
    bool valid = s_vbus.valid;
    int64_t stamp = s_vbus.sampled_us;
    portEXIT_CRITICAL(&s_lock);
    int64_t now = esp_timer_get_time();
    *valid_through_us = valid ? stamp + VBUS_FRESH_US : 0;
    return valid && now <= *valid_through_us;
}

bool board_vbus_read_present(bool *present)
{
    int64_t valid_through_us;
    bool fresh = board_vbus_read_state(present, &valid_through_us);
    return fresh;
}
bool board_vbus_present(void)
{
    portENTER_CRITICAL(&s_lock);
    bool present = s_vbus_present;
    bool valid = s_vbus.valid;
    int64_t stamp = s_vbus.sampled_us;
    int64_t age_limit = s_usb_probe_parked ? PARKED_VBUS_PERIOD_MS * 1000 + VBUS_FRESH_US : VBUS_FRESH_US;
    portEXIT_CRITICAL(&s_lock);
    int64_t now = esp_timer_get_time();
    return present && valid && now - stamp <= age_limit;
}
bool board_vbus_absent(void)
{
    /* A cable can be inserted between the last idle probe and confirmation
     * of a bare-panel restart. Require a conversion started after this request. */
    int64_t requested = esp_timer_get_time();
    wake_voltage_task();
    for (unsigned attempt = 0; attempt <= 20; attempt++)
    {
        board_voltage_t v = vbus_sample_with_age(false);
        if (v.valid && v.sampled_us >= requested)
        {
            return v.error == ESP_OK && v.input_mv < CONFIG_BOARD_VBUS_ABSENT_MV;
        }
        if (attempt < 20)
        {
            vTaskDelay(1);
        }
    }
    return false;
}
esp_err_t board_init(void)
{
    if (s_started)
    {
        return ESP_OK;
    }
    /* Later automatic Light-sleep cycles replace the RTC wake status. */
    esp_reset_reason_t reset = esp_reset_reason();
    s_boot_from_deep_sleep = reset == ESP_RST_DEEPSLEEP;
    if (s_boot_from_deep_sleep)
    {
        uint32_t causes = esp_sleep_get_wakeup_causes();
        if ((causes & (UINT32_C(1) << ESP_SLEEP_WAKEUP_EXT1)) != 0)
        {
            uint64_t pins = esp_sleep_get_ext1_wakeup_status();
            s_boot_from_power_key = (pins & (UINT64_C(1) << BOARD_KEY_POWER_GPIO)) != 0;
        }
    }
    /* Configure the switched supply low before releasing any shutdown hold. */
    esp_err_t ret = gpio_set_level(BOARD_BAT_EN_GPIO, 0);
    if (ret == ESP_OK)
    {
        ret = gpio_set_direction(BOARD_BAT_EN_GPIO, GPIO_MODE_OUTPUT);
    }
    if (ret == ESP_OK)
    {
        ret = gpio_hold_dis(BOARD_BAT_EN_GPIO);
    }
    if (ret != ESP_OK)
    {
        return ret;
    }
    rtc_gpio_deinit(BOARD_KEY_POWER_GPIO);
    rtc_gpio_deinit(BOARD_TOUCH_INT_GPIO);
    rtc_gpio_deinit(BOARD_VBUS_ADC_GPIO);
    rtc_gpio_deinit(BOARD_BATTERY_ADC_GPIO);
    board_amp_enable(false);
    gpio_set_direction(BOARD_AMP_EN_GPIO, GPIO_MODE_OUTPUT);
    gpio_hold_dis(BOARD_AMP_EN_GPIO);
    gpio_deep_sleep_hold_dis();
    if (esp_efuse_read_field_bit(ESP_EFUSE_STRAP_JTAG_SEL))
        ESP_LOGW(TAG, "GPIO3 JTAG strapping enabled in eFuse: confirm board startup configuration");
    gpio_config_t inputs = {
        .pin_bit_mask = (1ULL << BOARD_KEY_POWER_GPIO) | (1ULL << BOARD_KEY_LEFT_GPIO) |
                        (1ULL << BOARD_CHARGER_STATUS_GPIO),
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
    };
    ret = gpio_config(&inputs);
    if (ret != ESP_OK)
        return ret;
    inputs.pin_bit_mask = 1ULL << BOARD_KEY_RIGHT_GPIO;
    inputs.pull_up_en = GPIO_PULLUP_DISABLE;
    inputs.pull_down_en = GPIO_PULLDOWN_ENABLE;
    ret = gpio_config(&inputs);
    if (ret != ESP_OK)
        return ret;
    ret = adc_init(BOARD_BATTERY_ADC_GPIO, &s_battery_adc);
    if (ret != ESP_OK)
        ESP_LOGW(TAG, "battery ADC: %s", esp_err_to_name(ret));
    ret = adc_init(BOARD_VBUS_ADC_GPIO, &s_vbus_adc);
    if (ret != ESP_OK)
        ESP_LOGE(TAG, "VBUS ADC: %s; USB stays disconnected", esp_err_to_name(ret));
    s_last_activity_us = esp_timer_get_time();
    s_battery_attempt_us = s_last_activity_us;
    /* Finish the first measurement before starting the ADC task and the UI. */
    s_battery_sampling = true;
    esp_err_t rail_result = update_battery_rail_locked(s_battery_attempt_us);
    if (rail_result == ESP_OK)
    {
        TickType_t settle = pdMS_TO_TICKS(BATTERY_SETTLE_US / 1000) + 1;
        vTaskDelay(settle);
        read_battery();
    }
    else
    {
        s_battery_sampling = false;
    }
    BaseType_t created = xTaskCreate(voltage_task, "voltage", 3072, NULL, 12, &s_voltage_task);
    if (created != pdPASS)
    {
        return ESP_ERR_NO_MEM;
    }
    s_started = true;
    ESP_LOGI(TAG, "keys L0(low)/R46(high)/P4(low); BAT_EN3; VBUS ADC1_CH0 GPIO1; BAT ADC1_CH1 GPIO2; CHRG GPIO18");
    return ESP_OK;
}
bool board_boot_from_deep_sleep(void)
{
    return s_boot_from_deep_sleep;
}

bool board_boot_from_power_key(void)
{
    return s_boot_from_power_key;
}

esp_err_t board_power_off(void)
{
    bool released = board_keys_released();
    if (!released)
    {
        return ESP_ERR_INVALID_STATE;
    }
    /* The shutdown guard blocks auto sleep and network quiesce disabled MAC wake. */
    esp_err_t result = esp_sleep_disable_wakeup_source(ESP_SLEEP_WAKEUP_TIMER);
    if (result != ESP_OK && result != ESP_ERR_INVALID_STATE)
    {
        return result;
    }
    result = esp_sleep_disable_wakeup_source(ESP_SLEEP_WAKEUP_GPIO);
    if (result != ESP_OK && result != ESP_ERR_INVALID_STATE)
    {
        return result;
    }
    result = esp_sleep_disable_ext1_wakeup_io(0);
    if (result == ESP_OK)
    {
        result = rtc_gpio_pulldown_dis(BOARD_KEY_POWER_GPIO);
    }
    if (result == ESP_OK)
    {
        result = rtc_gpio_pullup_en(BOARD_KEY_POWER_GPIO);
    }
    if (result == ESP_OK)
    {
        const uint64_t wake_pin = 1ULL << BOARD_KEY_POWER_GPIO;
        result = esp_sleep_enable_ext1_wakeup_io(wake_pin, ESP_EXT1_WAKEUP_ANY_LOW);
    }
    if (result != ESP_OK)
    {
        return result;
    }

    result = board_battery_pause();
    if (result == ESP_OK)
    {
        result = gpio_hold_en(BOARD_BAT_EN_GPIO);
    }
    if (result == ESP_OK)
    {
        result = gpio_hold_en(BOARD_AMP_EN_GPIO);
    }
    esp_err_t input_restore = ESP_OK;
    if (result == ESP_OK)
    {
        int64_t now = esp_timer_get_time();
        portENTER_CRITICAL(&s_lock);
        battery_run_t previous = s_previous_run;
        battery_run_t completed = completed_run_locked(now);
        s_previous_run = completed;
        portEXIT_CRITICAL(&s_lock);
        gpio_deep_sleep_hold_en();
        result = esp_deep_sleep_try_to_start();
        portENTER_CRITICAL(&s_lock);
        if (!s_history_external)
        {
            s_previous_run = previous;
        }
        portEXIT_CRITICAL(&s_lock);
        gpio_deep_sleep_hold_dis();
        /* A rejected sleep may leave GPIO4 routed to the RTC and held. */
        input_restore = rtc_gpio_hold_dis(BOARD_KEY_POWER_GPIO);
        if (input_restore == ESP_OK)
        {
            input_restore = rtc_gpio_deinit(BOARD_KEY_POWER_GPIO);
        }
    }
    esp_err_t amp_hold = gpio_hold_dis(BOARD_AMP_EN_GPIO);
    esp_err_t bat_hold = gpio_hold_dis(BOARD_BAT_EN_GPIO);
    esp_err_t wake = esp_sleep_disable_ext1_wakeup_io(0);
    board_battery_resume();
    if (amp_hold != ESP_OK)
    {
        return amp_hold;
    }
    if (bat_hold != ESP_OK)
    {
        return bat_hold;
    }
    if (wake != ESP_OK)
    {
        return wake;
    }
    if (input_restore != ESP_OK)
    {
        return input_restore;
    }
    return result;
}
