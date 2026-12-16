#include "board_cpu.h"
#include "board_pins.h"
#include "esp_log.h"
#include "esp_pm.h"
#include "esp_sleep.h"
#include "esp_timer.h"
#include "sdkconfig.h"
#include <stdatomic.h>
#include <stddef.h>

#if CONFIG_IDF_TARGET_ESP32S3 && CONFIG_PM_ENABLE && CONFIG_FREERTOS_USE_TICKLESS_IDLE && \
    CONFIG_PM_LIGHT_SLEEP_CALLBACKS && CONFIG_ESP_SLEEP_DEBUG && !CONFIG_PM_POWER_DOWN_PERIPHERAL_IN_LIGHT_SLEEP
#define BOARD_AUTO_LIGHT_SLEEP 1
#include "esp_private/esp_sleep_internal.h"
#include "soc/gpio_struct.h"
#else
#define BOARD_AUTO_LIGHT_SLEEP 0
#endif

#if CONFIG_PM_ENABLE
static const char *TAG = "board_cpu";
static esp_pm_lock_handle_t s_shutdown_guard;
#endif

#if BOARD_AUTO_LIGHT_SLEEP
static atomic_bool s_enabled, s_input_wake;
static atomic_uint s_stat_seq, s_count, s_rejected, s_elapsed_low, s_elapsed_high, s_causes;
static esp_sleep_context_t s_sleep_context;
static bool s_callbacks_ready, s_pending_input;

static const gpio_num_t wake_pins[] = {
    BOARD_KEY_LEFT_GPIO, BOARD_KEY_POWER_GPIO, BOARD_TOUCH_INT_GPIO, BOARD_KEY_RIGHT_GPIO,
};
static const uint32_t wake_low_mask =
    (1U << BOARD_KEY_LEFT_GPIO) | (1U << BOARD_KEY_POWER_GPIO) | (1U << BOARD_TOUCH_INT_GPIO);
static const uint32_t wake_high_mask = 1U << (BOARD_KEY_RIGHT_GPIO - 32);
static uint32_t s_pin_config[sizeof(wake_pins) / sizeof(wake_pins[0])];

/* Do not re-arm the paused touch IRQ in the PM callback. */
static bool s_touch_armed;
static bool input_pending(void)
{
    uint32_t mask = wake_low_mask;
    if (!s_touch_armed)
    {
        mask &= ~(1U << BOARD_TOUCH_INT_GPIO);
    }
    return ((GPIO.status | ~GPIO.in) & mask) != 0 ||
        ((GPIO.status1.intr_st | GPIO.in1.data) & wake_high_mask) != 0;
}

/* IDF wraps these callbacks in its PM critical section. Change only the GPIO
 * registers here: gpio_wakeup_enable would also replace the runtime IRQ type
 * and acquire driver locks. GPIO46 must use the digital wake detector. */
static esp_err_t prepare_light_sleep(int64_t planned_us, void *arg)
{
    (void)planned_us;
    (void)arg;
    s_sleep_context.sleep_request_result = ESP_ERR_INVALID_STATE;
    s_sleep_context.lightsleep_cnt = 0;
    s_touch_armed = GPIO.pin[BOARD_TOUCH_INT_GPIO].int_ena != 0;
    s_pending_input = input_pending();
    for (unsigned i = 0; i < sizeof(wake_pins) / sizeof(wake_pins[0]); i++)
    {
        gpio_num_t pin = wake_pins[i];
        s_pin_config[i] = GPIO.pin[pin].val;
        GPIO.pin[pin].int_ena = 0;
        GPIO.pin[pin].int_type = pin == BOARD_KEY_RIGHT_GPIO ? GPIO_INTR_HIGH_LEVEL : GPIO_INTR_LOW_LEVEL;
        GPIO.pin[pin].wakeup_enable = pin != BOARD_TOUCH_INT_GPIO || s_touch_armed;
    }
    return ESP_OK;
}

static void record_light_sleep(int64_t elapsed_us, esp_err_t result, uint32_t causes)
{
    atomic_fetch_add_explicit(&s_stat_seq, 1, memory_order_acq_rel);
    if (result == ESP_OK)
    {
        atomic_fetch_add_explicit(&s_count, 1, memory_order_relaxed);
        atomic_store_explicit(&s_causes, causes, memory_order_relaxed);
        uint32_t high = atomic_load_explicit(&s_elapsed_high, memory_order_relaxed);
        uint32_t low = atomic_load_explicit(&s_elapsed_low, memory_order_relaxed);
        uint64_t total = ((uint64_t)high << 32) | low;
        if (elapsed_us > 0)
        {
            total += (uint64_t)elapsed_us;
        }
        atomic_store_explicit(&s_elapsed_low, (uint32_t)total, memory_order_relaxed);
        atomic_store_explicit(&s_elapsed_high, (uint32_t)(total >> 32), memory_order_relaxed);
    }
    else
    {
        atomic_fetch_add_explicit(&s_rejected, 1, memory_order_relaxed);
    }
    atomic_fetch_add_explicit(&s_stat_seq, 1, memory_order_release);
}

static esp_err_t finish_light_sleep(int64_t elapsed_us, void *arg)
{
    (void)arg;
    /* IDF fills its debug result before returning from esp_light_sleep_start.
     * The PM layer can also skip calling it after a slow entry callback. */
    bool attempted = s_sleep_context.lightsleep_cnt != 0;
    esp_err_t result = s_sleep_context.sleep_request_result;
    uint32_t causes = 0;
    if (attempted && result == ESP_OK)
    {
        causes = esp_sleep_get_wakeup_causes();
    }
    bool pending = input_pending();
    bool replay = s_pending_input || pending || (causes & (1U << ESP_SLEEP_WAKEUP_GPIO)) != 0;
    uint32_t replay_low = 0;
    uint32_t replay_high = 0;
    for (unsigned i = 0; i < sizeof(wake_pins) / sizeof(wake_pins[0]); i++)
    {
        gpio_num_t pin = wake_pins[i];
        GPIO.pin[pin].val = s_pin_config[i];
        if (replay && GPIO.pin[pin].int_ena)
        {
            if (pin < 32)
            {
                replay_low |= 1U << pin;
            }
            else
            {
                replay_high |= 1U << (pin - 32);
            }
        }
    }
    if (replay_low || replay_high)
    {
        /* The S3 RTC GPIO wake cause aggregates pins. Re-run the normal input
         * handlers so a released wake pulse still prompts a CST836U read. Key
         * commands still require normal debouncing of live pin levels. */
        atomic_store_explicit(&s_input_wake, true, memory_order_release);
        GPIO.status_w1ts = replay_low;
        GPIO.status1_w1ts.val = replay_high;
    }
    if (attempted)
    {
        record_light_sleep(elapsed_us, result, causes);
    }
    return ESP_OK;
}

static esp_err_t prepare_automatic_sleep(void)
{
    if (!s_callbacks_ready)
    {
        /* Preserve input bias and the outputs that hold external hardware in
         * its idle state. Other pads retain the default S3 sleep workaround. */
        const gpio_num_t keep_active[] = {
            BOARD_KEY_LEFT_GPIO, BOARD_KEY_POWER_GPIO, BOARD_KEY_RIGHT_GPIO, BOARD_TOUCH_INT_GPIO,
            BOARD_BAT_EN_GPIO, BOARD_AMP_EN_GPIO, BOARD_MIC_CLK_GPIO, BOARD_PANEL_RESET_GPIO,
            BOARD_LCD_CS_GPIO, BOARD_LCD_DC_GPIO, BOARD_LCD_SCK_GPIO, BOARD_LCD_MOSI_GPIO,
            BOARD_I2C_SDA_GPIO, BOARD_I2C_SCL_GPIO
        };
        for (unsigned i = 0; i < sizeof(keep_active) / sizeof(keep_active[0]); i++)
        {
            esp_err_t result = gpio_sleep_sel_dis(keep_active[i]);
            if (result != ESP_OK)
            {
                return result;
            }
        }
        esp_pm_sleep_cbs_register_config_t callbacks = {
            .enter_cb = prepare_light_sleep,
            .exit_cb = finish_light_sleep,
        };
        esp_err_t result = esp_pm_light_sleep_register_cbs(&callbacks);
        if (result != ESP_OK)
        {
            /* IDF can register the enter callback before the exit allocation fails. */
            esp_err_t removed = esp_pm_light_sleep_unregister_cbs(&callbacks);
            if (removed != ESP_OK)
            {
                return removed;
            }
            return result;
        }
        esp_sleep_set_sleep_context(&s_sleep_context);
        s_callbacks_ready = true;
    }
    esp_err_t wake = esp_sleep_enable_gpio_wakeup();
    return wake;
}
#endif

board_light_sleep_stats_t board_cpu_light_sleep_stats(void)
{
    board_light_sleep_stats_t stats = {0};
#if BOARD_AUTO_LIGHT_SLEEP
    for (;;)
    {
        unsigned before = atomic_load_explicit(&s_stat_seq, memory_order_acquire);
        if (before & 1U)
        {
            continue;
        }
        stats.count = atomic_load_explicit(&s_count, memory_order_relaxed);
        stats.rejected = atomic_load_explicit(&s_rejected, memory_order_relaxed);
        stats.last_wake_causes = atomic_load_explicit(&s_causes, memory_order_relaxed);
        uint32_t high = atomic_load_explicit(&s_elapsed_high, memory_order_relaxed);
        uint32_t low = atomic_load_explicit(&s_elapsed_low, memory_order_relaxed);
        stats.total_us = ((uint64_t)high << 32) | low;
        atomic_thread_fence(memory_order_acquire);
        unsigned after = atomic_load_explicit(&s_stat_seq, memory_order_relaxed);
        if (before == after)
        {
            break;
        }
    }
    stats.enabled = atomic_load_explicit(&s_enabled, memory_order_acquire);
#endif
    return stats;
}

bool board_cpu_take_gpio_wake(void)
{
#if BOARD_AUTO_LIGHT_SLEEP
    bool wake = atomic_exchange_explicit(&s_input_wake, false, memory_order_acq_rel);
    return wake;
#else
    return false;
#endif
}

esp_err_t board_cpu_shutdown_guard_acquire(void)
{
#if CONFIG_PM_ENABLE
    if (!s_shutdown_guard)
    {
        esp_err_t created = esp_pm_lock_create(ESP_PM_NO_LIGHT_SLEEP, 0, "shutdown", &s_shutdown_guard);
        if (created != ESP_OK)
        {
            return created;
        }
    }
    esp_err_t result = esp_pm_lock_acquire(s_shutdown_guard);
    return result;
#else
    return ESP_OK;
#endif
}

esp_err_t board_cpu_shutdown_guard_release(void)
{
#if CONFIG_PM_ENABLE
    esp_err_t restored = ESP_OK;
#if BOARD_AUTO_LIGHT_SLEEP
    bool enabled = atomic_load_explicit(&s_enabled, memory_order_acquire);
    if (enabled)
    {
        restored = esp_sleep_enable_gpio_wakeup();
    }
#endif
    esp_err_t result = esp_pm_lock_release(s_shutdown_guard);
    return restored == ESP_OK ? result : restored;
#else
    return ESP_OK;
#endif
}

typedef enum
{
    CPU_INTERACTIVE,
    CPU_STANDBY,
    CPU_QUERY_IDLE,
    CPU_QUERY_BULK
} cpu_policy_t;

static atomic_bool s_query_bulk;

void board_cpu_request_bulk(bool enabled)
{
    /* The UI remains the sole owner of esp_pm_configure(). */
    atomic_store(&s_query_bulk, enabled);
}

static void apply_cpu_policy(cpu_policy_t policy)
{
#if CONFIG_PM_ENABLE
    static bool configured;
    static cpu_policy_t applied, retry_policy;
    static int64_t retry_at;
    bool idle = policy != CPU_INTERACTIVE;
    bool light_sleep = false;
#if BOARD_AUTO_LIGHT_SLEEP
    bool light_ready = atomic_load_explicit(&s_enabled, memory_order_acquire);
#else
    bool light_ready = true;
#endif
    if (configured && policy == applied && (!idle || light_ready))
    {
        return;
    }
    int64_t now = esp_timer_get_time();
    if (idle && policy == retry_policy && now < retry_at)
    {
        return;
    }
#if BOARD_AUTO_LIGHT_SLEEP
    if (idle)
    {
        esp_err_t preparation = prepare_automatic_sleep();
        light_sleep = preparation == ESP_OK;
        if (!light_sleep)
        {
            retry_policy = policy;
            retry_at = now + 5000000;
            ESP_LOGW(TAG, "Light-sleep wake setup failed (%d)", preparation);
        }
    }
#endif
    const int active_mhz = CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ;
    int maximum_mhz = active_mhz;
    if (policy == CPU_STANDBY && maximum_mhz > 80)
    {
        maximum_mhz = 80;
    }
    else if (policy == CPU_QUERY_IDLE && maximum_mhz > 160)
    {
        maximum_mhz = 160;
    }
    else if (policy == CPU_QUERY_BULK)
    {
        maximum_mhz = 240;
    }
    esp_pm_config_t config = {
        .max_freq_mhz = maximum_mhz,
        .min_freq_mhz = idle ? 40 : active_mhz,
        .light_sleep_enable = light_sleep,
    };
    esp_err_t result = esp_pm_configure(&config);
    if (result == ESP_OK)
    {
        configured = true;
        applied = policy;
#if BOARD_AUTO_LIGHT_SLEEP
        atomic_store_explicit(&s_enabled, light_sleep, memory_order_release);
#endif
        if (!idle || light_sleep)
        {
            retry_at = 0;
        }
    }
    else
    {
        retry_policy = policy;
        retry_at = now + 5000000;
        ESP_LOGW(TAG, "power policy update failed (%d)", result);
    }
#else
    (void)policy;
#endif
}

void board_cpu_set_standby(bool standby)
{
    apply_cpu_policy(standby ? CPU_STANDBY : CPU_INTERACTIVE);
}

void board_cpu_set_query_idle(void)
{
    bool bulk = atomic_load(&s_query_bulk);
    cpu_policy_t policy = bulk ? CPU_QUERY_BULK : CPU_QUERY_IDLE;
    apply_cpu_policy(policy);
}
