#include "touch_cst836u.h"
#include "cst836u_protocol.h"
#include "board.h"
#include "i2c_bus.h"
#include "esp_attr.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "ui_events.h"
#define CST836U_I2C_HZ 200000
/* Zero leaves the F4B1 firmware in control of the interval. */
#ifndef TOUCH_IDLE_MS_F4B1
#define TOUCH_IDLE_MS_F4B1 63
#endif
enum { TOUCH_DEFAULT_MS = 20 };
enum { TOUCH_INPUT_CAPACITY = 12 };
static const char *TAG="cst836u";
static portMUX_TYPE s_lock=portMUX_INITIALIZER_UNLOCKED;
static touch_snapshot_t s_state;
static touch_snapshot_t s_input[TOUCH_INPUT_CAPACITY];
static unsigned s_input_head, s_input_count;
static bool s_input_overrun;
static bool s_recover,s_started,s_pause;
static bool s_idle, s_mode_changed, s_d0_uncertain;
static touch_power_stats_t s_power;
static bus_device_t s_device;
static SemaphoreHandle_t s_irq,s_pause_ack;
touch_snapshot_t touch_snapshot(void)
{
    portENTER_CRITICAL(&s_lock);touch_snapshot_t state=s_state;portEXIT_CRITICAL(&s_lock);return state;
}

touch_snapshot_t touch_read_input(bool discard, bool *more)
{
    portENTER_CRITICAL(&s_lock);
    touch_snapshot_t state = s_state;
    *more = false;
    if (discard)
    {
        s_input_head = 0;
        s_input_count = 0;
        s_input_overrun = false;
    }
    else if (s_input_overrun)
    {
        /* A stalled consumer must cancel the gesture before using live state. */
        s_input_overrun = false;
        state.pressed = false;
        state.cancelled = true;
        *more = true;
    }
    else if (s_input_count)
    {
        state = s_input[s_input_head];
        s_input_head = (s_input_head + 1) % TOUCH_INPUT_CAPACITY;
        s_input_count--;
        *more = s_input_count != 0;
    }
    portEXIT_CRITICAL(&s_lock);
    return state;
}

static void publish(touch_snapshot_t state)
{
    state.updated_us = esp_timer_get_time();
    portENTER_CRITICAL(&s_lock);
    bool changed = state.online != s_state.online || state.pressed != s_state.pressed ||
        state.cancelled != s_state.cancelled || state.paused != s_state.paused ||
        state.initializing != s_state.initializing ||
        (state.pressed && (state.x != s_state.x || state.y != s_state.y));
    s_state = state;
    if (changed && !s_input_overrun)
    {
        if (s_input_count < TOUCH_INPUT_CAPACITY)
        {
            unsigned tail = (s_input_head + s_input_count) % TOUCH_INPUT_CAPACITY;
            s_input[tail] = state;
            s_input_count++;
        }
        else
        {
            s_input_head = 0;
            s_input_count = 0;
            s_input_overrun = true;
        }
    }
    portEXIT_CRITICAL(&s_lock);
    if (changed)
    {
        ui_events_post(UI_EVENT_INPUT);
    }
}
static bool pause_requested(void)
{
    portENTER_CRITICAL(&s_lock);bool paused=s_pause;portEXIT_CRITICAL(&s_lock);return paused;
}
void touch_request_recovery(void)
{
    /* Physical keys can always reach the existing recovery action. */
    portENTER_CRITICAL(&s_lock);
    s_recover = true;
    s_power.disabled = true;
    portEXIT_CRITICAL(&s_lock);
    if (s_irq)
    {
        BaseType_t notified = xSemaphoreGive(s_irq);
        (void)notified;
    }
}
static void IRAM_ATTR touch_isr(void *arg)
{
    (void)arg;
    i2c_bus_touch_irq_from_isr();
    BaseType_t woken=pdFALSE;xSemaphoreGiveFromISR(s_irq,&woken);
    if(woken)portYIELD_FROM_ISR();
}
static esp_err_t delay_interruptible(uint32_t ms)
{
    int64_t now = esp_timer_get_time();
    int64_t end = now + (int64_t)ms * 1000;
    while (now < end)
    {
        bool paused = pause_requested();
        if (paused)
        {
            return ESP_ERR_INVALID_STATE;
        }
        /* Conversion/compatibility waits never hold the bus or suppress AUX. */
        uint32_t sequence = i2c_bus_touch_irq_sequence();
        i2c_bus_touch_serviced(sequence, false, false);
        uint32_t remaining = (uint32_t)((end - now + 999) / 1000);
        BaseType_t woke = xSemaphoreTake(s_irq, pdMS_TO_TICKS(remaining));
        (void)woke;
        now = esp_timer_get_time();
    }
    return ESP_OK;
}
/* Each captured command is a write with STOP followed by a separate two-byte read. */
static esp_err_t panel_init(void)
{
    static const struct
    {
        uint8_t command[2];
        uint16_t delay_after_ms;
    } steps[] = {
        {{0xAD, 0x00}, 0}, {{0xAC, 0x46}, 130},
        {{0xAD, 0x00}, 0}, {{0xAC, 0x34}, 130},
        {{0xAD, 0x00}, 0}, {{0xAC, 0x33}, 670},
        {{0xAD, 0x00}, 0}, {{0xAC, 0x33}, 0},
    };
    for (size_t i = 0; i < sizeof(steps) / sizeof(steps[0]); i++)
    {
        bool paused = pause_requested();
        if (paused)
        {
            return ESP_ERR_INVALID_STATE;
        }
        esp_err_t result = i2c_bus_transfer(s_device, steps[i].command, 2, NULL, 0, 20);
        if (result == ESP_OK)
        {
            vTaskDelay(pdMS_TO_TICKS(1));
            uint8_t response[2];
            result = i2c_bus_transfer(s_device, NULL, 0, response, sizeof(response), 20);
        }
        if (result != ESP_OK)
        {
            const char *error = esp_err_to_name(result);
            ESP_LOGW(TAG, "init [%02X %02X]: %s", steps[i].command[0], steps[i].command[1], error);
            return result;
        }
        if (steps[i].delay_after_ms > 0)
        {
            result = delay_interruptible(steps[i].delay_after_ms);
            if (result != ESP_OK)
            {
                return result;
            }
        }
    }
    return ESP_OK;
}
touch_power_stats_t touch_power_stats(void)
{
    portENTER_CRITICAL(&s_lock);
    touch_power_stats_t stats = s_power;
    stats.pause_requested = s_pause;
    portEXIT_CRITICAL(&s_lock);
    return stats;
}

void touch_set_idle(bool idle)
{
    portENTER_CRITICAL(&s_lock);
    bool changed = s_idle != idle;
    s_idle = idle;
    s_mode_changed = s_mode_changed || changed;
    portEXIT_CRITICAL(&s_lock);
    if (changed && s_irq)
    {
        BaseType_t notified = xSemaphoreGive(s_irq);
        (void)notified;
    }
}

touch_firmware_kind_t touch_identify_firmware(const uint8_t raw[8])
{
    if (!raw || raw[1] != 0 || raw[2] != 1 || raw[3] != 1 || raw[4] != 0x13 || raw[5] != 0)
    {
        return TOUCH_FW_UNKNOWN;
    }
    if (raw[0] == 0x15 && raw[6] == 0xB5 && raw[7] == 0xF0)
    {
        return TOUCH_FW_0015_F0B5;
    }
    if (raw[0] == 0x16 && raw[6] == 0xB1 && raw[7] == 0xF4)
    {
        return TOUCH_FW_0016_F4B1;
    }
    return TOUCH_FW_UNKNOWN;
}

static esp_err_t read_identity_registers(uint8_t raw[8])
{
    const uint8_t reg = 0xA6;
    esp_err_t result = i2c_bus_transfer(s_device, &reg, 1, raw, 8, 20);
    return result;
}

esp_err_t touch_read_paused_identity(uint8_t raw[8])
{
    if (!raw)
    {
        return ESP_ERR_INVALID_ARG;
    }
    portENTER_CRITICAL(&s_lock);
    bool paused = s_pause && s_state.paused && !s_power.deep_ack;
    portEXIT_CRITICAL(&s_lock);
    if (!paused || !s_started || !s_device)
    {
        return ESP_ERR_INVALID_STATE;
    }
    esp_err_t result = read_identity_registers(raw);
    return result;
}

static void clear_identity_locked(void)
{
    s_power.identity_valid = false;
    s_power.kind = TOUCH_FW_UNKNOWN;
    s_power.firmware = 0;
    s_power.module = 0;
    s_power.project = 0;
    s_power.chip = 0;
    s_power.checksum = 0;
    s_power.rate_valid = false;
    s_power.requested_ms = 0;
    s_power.loaded_ms = 0;
}

static void cache_identity(const uint8_t bytes[8], esp_err_t result)
{
    touch_firmware_kind_t kind = touch_identify_firmware(bytes);
    portENTER_CRITICAL(&s_lock);
    clear_identity_locked();
    if (result == ESP_OK)
    {
        s_power.firmware = bytes[0] | ((uint16_t)bytes[1] << 8);
        s_power.module = bytes[2];
        s_power.project = bytes[3];
        s_power.chip = bytes[4] | ((uint16_t)bytes[5] << 8);
        s_power.checksum = bytes[6] | ((uint16_t)bytes[7] << 8);
        s_power.identity_valid = s_power.chip != 0 && s_power.chip != UINT16_MAX;
        s_power.kind = kind;
        if (kind == TOUCH_FW_0016_F4B1)
        {
            /* Re-evaluate the current UI mode after R21, even without a new
             * idle transition. The first point read retains priority. */
            s_mode_changed = true;
        }
    }
    if (!s_power.identity_valid)
    {
        s_power.disabled = true;
    }
    portEXIT_CRITICAL(&s_lock);
}

static esp_err_t initialize_controller(void)
{
    /* R21 already started the CST836U application. AC/AD are part of its
     * identity window: the old AC 33 transaction leaves 33 in AD. A known
     * part must keep the full checksum intact for a later paused recheck. */
    uint8_t raw[8] = {0};
    for (unsigned attempt = 0; attempt < 3; ++attempt)
    {
        bool paused = pause_requested();
        if (paused)
        {
            return ESP_ERR_INVALID_STATE;
        }
        esp_err_t rc = read_identity_registers(raw);
        if (rc == ESP_OK)
        {
            touch_firmware_kind_t kind = touch_identify_firmware(raw);
            if (kind != TOUCH_FW_UNKNOWN)
            {
                cache_identity(raw, rc);
                return ESP_OK;
            }
            uint16_t chip = raw[4] | ((uint16_t)raw[5] << 8);
            if (chip != 0 && chip != UINT16_MAX)
            {
                break;
            }
        }
        if (attempt < 2)
        {
            esp_err_t waited = delay_interruptible(20);
            if (waited != ESP_OK)
            {
                return waited;
            }
        }
    }
    /* Preserve the previous startup sequence for unrecognized panels. */
    esp_err_t initialized = panel_init();
    if (initialized == ESP_OK)
    {
        esp_err_t result = read_identity_registers(raw);
        cache_identity(raw, result);
    }
    return initialized;
}

/* E0 has a guarded 16-bit frame counter. Retry a torn read, never a write. */
static bool sample_rate(bool write, uint8_t ms, uint8_t status[8])
{
    bool valid = false;
    for (unsigned attempt = 0; attempt < 4; ++attempt)
    {
        bool send = write && attempt == 0;
        esp_err_t result = i2c_bus_cst_rate(s_device, send, ms, status);
        if (result != ESP_OK || status[2] != 0xC8 || status[3] != 0x19)
        {
            break;
        }
        if (status[4] != status[7] || (status[4] & 1))
        {
            continue;
        }
        valid = !write || status[0] == ms;
        break;
    }
    portENTER_CRITICAL(&s_lock);
    s_power.rate_valid = valid;
    s_power.requested_ms = valid ? status[0] : 0;
    s_power.loaded_ms = valid ? status[1] : 0;
    if (!valid)
    {
        ++s_power.rate_failures;
    }
    portEXIT_CRITICAL(&s_lock);
    return valid;
}

typedef enum
{
    RATE_DONE,
    RATE_READ_RELOAD,
    RATE_READ_AFTER_STARTUP,
    RATE_RESTORE_DEFAULT
} rate_followup_t;

/* Only the worker uses E0. The controller handles fast scan during contact.
 * A delayed, interruptible sample accounts for a reload lag or the startup
 * run of 101 idle decisions. No periodic polling in steady standby. */
static rate_followup_t apply_rate(bool enter, uint32_t serviced)
{
    const uint8_t configured = TOUCH_IDLE_MS_F4B1;
    uint8_t status[8] = {0};
    bool valid = sample_rate(false, 0, status);
    if (!valid)
    {
        return !enter && configured ? RATE_RESTORE_DEFAULT : RATE_DONE;
    }
    bool standby = board_online_standby();
    uint8_t target = enter && standby ? configured : TOUCH_DEFAULT_MS;
    if (configured && target != status[0])
    {
        uint32_t pending = i2c_bus_touch_irq_sequence();
        bool paused = pause_requested();
        int level = gpio_get_level(BOARD_TOUCH_INT_GPIO);
        if (paused || level == 0 || pending != serviced)
        {
            return paused || enter ? RATE_DONE : RATE_RESTORE_DEFAULT;
        }
        valid = sample_rate(true, target, status);
        if (!valid)
        {
            /* A lost reply may hide a completed write. Read the request
             * again before attempting a single return to the default. */
            return RATE_RESTORE_DEFAULT;
        }
    }
    if (status[0] == status[1])
    {
        return RATE_DONE;
    }
    return status[1] == 11 ? RATE_READ_AFTER_STARTUP : RATE_READ_RELOAD;
}

/* Only the touch worker owns D0. ACK is a bus result, not proof of 50 Hz. */
static bool set_gesture(bool enter)
{
    const uint8_t command[2] = {0xD0, enter ? 0x01 : 0x00};
    esp_err_t result = i2c_bus_transfer(s_device, command, sizeof(command), NULL, 0, 20);
    portENTER_CRITICAL(&s_lock);
    s_d0_uncertain = enter || result != ESP_OK;
    s_power.gesture_ack = enter && result == ESP_OK;
    if (result != ESP_OK)
    {
        s_power.disabled = true;
        s_power.failures++;
    }
    else if (enter)
    {
        s_power.entered++;
    }
    else
    {
        s_power.exits++;
    }
    portEXIT_CRITICAL(&s_lock);
    return result == ESP_OK;
}

static void fail_first_report(void)
{
    portENTER_CRITICAL(&s_lock);
    s_power.disabled = true;
    s_power.failures++;
    portEXIT_CRITICAL(&s_lock);
}

static void task(void *arg)
{
    (void)arg;
    touch_snapshot_t state={.cancelled=true};
    unsigned attempts=0,failures=0;
    bool block = true;
    bool sample_now = true;
    bool contact_down = false;
    bool gesture = false;
    bool retry_point = false;
    rate_followup_t followup = RATE_DONE;
    uint32_t serviced = 0;
    for (;;)
    {
        bool paused = pause_requested();
        if (paused)
        {
            if (s_d0_uncertain)
            {
                bool exited = set_gesture(false);
                (void)exited;
                gesture = false;
            }
            state.paused=true;state.pressed=false;state.cancelled=true;state.initializing=false;publish(state);
            contact_down = false;
            retry_point = false;
            uint32_t paused_sequence = i2c_bus_touch_irq_sequence();
            i2c_bus_touch_serviced(paused_sequence, false, false);
            while (paused)
            {
                xSemaphoreGive(s_pause_ack);
                BaseType_t woke = xSemaphoreTake(s_irq, portMAX_DELAY);
                (void)woke;
                paused = pause_requested();
            }
            state.paused=false;block=true;sample_now=true;
        }
        portENTER_CRITICAL(&s_lock);bool retry=s_recover;s_recover=false;portEXIT_CRITICAL(&s_lock);
        if (retry)
        {
            if (s_d0_uncertain)
            {
                bool exited = set_gesture(false);
                (void)exited;
                gesture = false;
            }
            attempts = 0;
            retry_point = false;
            state.online = false;
        }
        if (!state.online)
        {
            followup = RATE_DONE;
            portENTER_CRITICAL(&s_lock);
            clear_identity_locked();
            portEXIT_CRITICAL(&s_lock);
            state.pressed = false;
            state.cancelled = true;
            if (attempts >= 3)
            {
                uint32_t offline_sequence = i2c_bus_touch_irq_sequence();
                i2c_bus_touch_serviced(offline_sequence, false, false);
                publish(state);
                BaseType_t woke = xSemaphoreTake(s_irq, portMAX_DELAY);
                (void)woke;
                continue;
            }
            ++attempts;
            ++state.attempts;
            state.initializing = true;
            publish(state);
            int64_t init_start_us = esp_timer_get_time();
            esp_err_t ret = initialize_controller();
            state.initializing = false;
            state.online = ret == ESP_OK;
            block = true;
            failures = 0;
            if (ret != ESP_OK)
            {
                state.errors++;
                const char *error = esp_err_to_name(ret);
                ESP_LOGW(TAG,"init attempt %u: %s",attempts,error);
                if (attempts == 3)
                {
                    ESP_LOGW(TAG, "offline: automatic retries exhausted");
                }
                publish(state);
                if (attempts < 3)
                {
                    esp_err_t wait_result = delay_interruptible(100);
                    if (wait_result != ESP_OK)
                    {
                        attempts = 0;
                    }
                }
                continue;
            }
            attempts = 0;
            publish(state);
            sample_now = true;
            int64_t init_end_us = esp_timer_get_time();
            long init_ms = (long)((init_end_us - init_start_us) / 1000);
            ESP_LOGI(TAG, "ready: %d kHz, init %ld ms, input register 0x02", CST836U_I2C_HZ / 1000, init_ms);
        }
        if (!sample_now)
        {
            /* Recover a missed release edge or a transient read failure.
             * A stable idle panel waits for its next report interrupt. */
            TickType_t wait_ticks = (contact_down || failures != 0) ?
                pdMS_TO_TICKS(25) : portMAX_DELAY;
            bool refresh = followup != RATE_DONE && !contact_down && !failures && !block;
            if (refresh)
            {
                uint32_t delay_ms = followup == RATE_READ_AFTER_STARTUP ? 2200 : 120;
                wait_ticks = pdMS_TO_TICKS(delay_ms);
            }
            portENTER_CRITICAL(&s_lock);
            bool mode_pending = s_mode_changed && !contact_down && failures == 0 && !block;
            portEXIT_CRITICAL(&s_lock);
            BaseType_t wake = xSemaphoreTake(s_irq, mode_pending ? 0 : wait_ticks);
            uint32_t pending = i2c_bus_touch_irq_sequence();
            portENTER_CRITICAL(&s_lock);
            bool control_requested = s_pause || s_recover;
            bool change = s_mode_changed && !control_requested && pending == serviced &&
                          !contact_down && failures == 0 && !block;
            bool enter = s_idle && s_power.identity_valid && !s_power.disabled;
            touch_firmware_kind_t kind = s_power.kind;
            if (change)
            {
                s_mode_changed = false;
            }
            portEXIT_CRITICAL(&s_lock);
            if (control_requested)
            {
                continue;
            }
            if (kind == TOUCH_FW_0016_F4B1)
            {
                if (change)
                {
                    followup = apply_rate(enter, serviced);
                    continue;
                }
                if (refresh && !wake && pending == serviced)
                {
                    if (followup == RATE_RESTORE_DEFAULT)
                    {
                        followup = apply_rate(false, serviced);
                        if (followup == RATE_RESTORE_DEFAULT)
                        {
                            followup = RATE_DONE;
                        }
                    }
                    else
                    {
                        followup = RATE_DONE;
                        uint8_t status[8] = {0};
                        bool valid = sample_rate(false, 0, status);
                        (void)valid;
                    }
                    continue;
                }
            }
            if (gesture && !change && pending == serviced)
            {
                continue;
            }
            if (change)
            {
                if (enter && !gesture)
                {
                    bool idle = board_online_standby();
                    int level = gpio_get_level(BOARD_TOUCH_INT_GPIO);
                    if (idle && level != 0)
                    {
                        gesture = set_gesture(true);
                        if (!gesture)
                        {
                            /* A failed transaction can still have reached the panel. */
                            bool restored = set_gesture(false);
                            if (!restored)
                            {
                                state.online = false;
                            }
                        }
                        continue;
                    }
                }
                else if (!enter && gesture)
                {
                    bool exited = set_gesture(false);
                    gesture = false;
                    if (!exited)
                    {
                        state.online = false;
                    }
                    continue;
                }
                else
                {
                    continue;
                }
            }
        }
        sample_now = false;
        uint32_t sequence=i2c_bus_touch_irq_sequence();
        serviced = sequence;
        uint8_t reg=2,bytes[5];
        esp_err_t ret=i2c_bus_transfer(s_device,&reg,1,bytes,5,20);
        /* Preserve a possible first report before the exit command. */
        bool first = gesture || retry_point;
        bool retrying = retry_point;
        retry_point = false;
        if (gesture)
        {
            bool exited = set_gesture(false);
            gesture = false;
            if (!exited)
            {
                state.online = false;
                ret = ESP_ERR_INVALID_RESPONSE;
            }
        }
        if (ret != ESP_OK)
        {
            if (first && state.online)
            {
                fail_first_report();
            }
            const char *error = esp_err_to_name(ret);
            ESP_LOGW(TAG, "read reg=0x02 failed: %s consecutive=%u irq=%lu",
                     error, failures + 1, (unsigned long)sequence);
            state.errors++;state.pressed=false;state.cancelled=true;block=true;
            failures++;
            if (failures >= 3)
            {
                state.online = false;
            }
            i2c_bus_touch_serviced(sequence,false,false);publish(state);continue;
        }
        failures=0;cst_point_t point;
        cst_result_t result=cst836u_decode(bytes,5,CONFIG_TOUCH_RAW_X_MAX,CONFIG_TOUCH_RAW_Y_MAX,
#ifdef CONFIG_TOUCH_SWAP_XY
            true,
#else
            false,
#endif
#ifdef CONFIG_TOUCH_INVERT_X
            true,
#else
            false,
#endif
#ifdef CONFIG_TOUCH_INVERT_Y
            true,
#else
            false,
#endif
            &point);
        bool contact = result == CST_PRESSED || result == CST_MULTIPLE;
        if (first && result == CST_INVALID)
        {
            fail_first_report();
        }
        if (first && !retrying && result == CST_RELEASED)
        {
            /* A gesture IRQ can precede the first XY report. Do not invent
             * a press for an empty packet or a replayed key wake. */
            i2c_bus_touch_serviced(sequence, false, false);
            vTaskDelay(pdMS_TO_TICKS(15));
            retry_point = true;
            sample_now = true;
            continue;
        }
        if (contact || (result == CST_RELEASED && contact_down))
        {
            board_note_activity();
        }
        if (result == CST_RELEASED)
        {
            block = false;
            contact_down = false;
        }
        else if (contact)
        {
            contact_down = true;
        }
        if(result==CST_MULTIPLE||result==CST_INVALID)block=true;
        if(result==CST_INVALID)state.errors++;
        state.cancelled=block;state.raw_x=point.raw_x;state.raw_y=point.raw_y;
        state.pressed=result==CST_PRESSED&&!block;
        if (first && state.pressed)
        {
            portENTER_CRITICAL(&s_lock);
            s_power.first_points++;
            portEXIT_CRITICAL(&s_lock);
        }
        if(state.pressed){state.x=point.x;state.y=point.y;}
        i2c_bus_touch_serviced(sequence, contact, false);
        publish(state);
    }
}
esp_err_t touch_init(void)
{
    if(s_started)return ESP_OK;
    if(!s_device) {
        esp_err_t ret=i2c_bus_add_device(0x15,CST836U_I2C_HZ,&s_device);
        if(ret!=ESP_OK)return ret;
    }
    s_irq=xSemaphoreCreateBinary();s_pause_ack=xSemaphoreCreateBinary();
    if(!s_irq||!s_pause_ack)goto fail;
    gpio_config_t cfg={.pin_bit_mask=1ULL<<BOARD_TOUCH_INT_GPIO,.mode=GPIO_MODE_INPUT,
        .pull_up_en=GPIO_PULLUP_ENABLE,.intr_type=GPIO_INTR_NEGEDGE};
    if(gpio_config(&cfg)!=ESP_OK)goto fail;
    esp_err_t ret=gpio_install_isr_service(ESP_INTR_FLAG_IRAM);
    if(ret!=ESP_OK&&ret!=ESP_ERR_INVALID_STATE)goto fail;
    if(gpio_isr_handler_add(BOARD_TOUCH_INT_GPIO,touch_isr,NULL)!=ESP_OK)goto fail;
    if(xTaskCreate(task,"touch",4096,NULL,6,NULL)!=pdPASS) {
        gpio_isr_handler_remove(BOARD_TOUCH_INT_GPIO);goto fail;
    }
    s_started=true;return ESP_OK;
fail:
    if(s_irq){vSemaphoreDelete(s_irq);s_irq=NULL;}
    if(s_pause_ack){vSemaphoreDelete(s_pause_ack);s_pause_ack=NULL;}
    return ESP_FAIL;
}
static esp_err_t resume_touch_input(bool retry_init)
{
    esp_err_t result = gpio_intr_enable(BOARD_TOUCH_INT_GPIO);
    portENTER_CRITICAL(&s_lock);
    s_power.resume_pending = result != ESP_OK;
    if (result != ESP_OK)
    {
        portEXIT_CRITICAL(&s_lock);
        return result;
    }
    if (retry_init)
    {
        s_recover = true;
    }
    s_pause = false;
    portEXIT_CRITICAL(&s_lock);
    BaseType_t notified = xSemaphoreGive(s_irq);
    (void)notified;
    return result;
}

esp_err_t touch_pause(void)
{
    if (!s_started)
    {
        return ESP_OK;
    }
    touch_power_stats_t power = touch_power_stats();
    if (power.deep_ack)
    {
        /* Automatic low battery shutdown can follow online standby. */
        return ESP_OK;
    }
    /* Stop the reader before changing the controller mode. */
    esp_err_t result = gpio_intr_disable(BOARD_TOUCH_INT_GPIO);
    if (result != ESP_OK)
    {
        return result;
    }
    BaseType_t stale = xSemaphoreTake(s_pause_ack, 0);
    (void)stale;
    portENTER_CRITICAL(&s_lock);
    s_pause = true;
    portEXIT_CRITICAL(&s_lock);
    xSemaphoreGive(s_irq);
    BaseType_t acknowledged = xSemaphoreTake(s_pause_ack, pdMS_TO_TICKS(1500));
    if (acknowledged != pdTRUE)
    {
        /* The worker may still own the wire. Only restore host input. */
        result = resume_touch_input(false);
        if (result != ESP_OK)
        {
            return result;
        }
        return ESP_ERR_TIMEOUT;
    }
    return ESP_OK;
}

esp_err_t touch_enter_deep_sleep(void)
{
    if (!s_started)
    {
        return ESP_OK;
    }
    bool paused = pause_requested();
    if (!paused)
    {
        return ESP_ERR_INVALID_STATE;
    }
    touch_snapshot_t state = touch_snapshot();
    touch_power_stats_t power = touch_power_stats();
    if (power.deep_ack)
    {
        return ESP_OK;
    }
    const uint8_t command[] = {0xA5, 0x03};
    esp_err_t result = i2c_bus_transfer(s_device, command, sizeof(command), NULL, 0, 20);
    if (result == ESP_ERR_INVALID_RESPONSE && !state.online && !s_d0_uncertain)
    {
        ESP_LOGW(TAG, "deep sleep A5 03: offline touch did not ACK; continuing power-off");
        return ESP_OK;
    }
    if (result == ESP_OK)
    {
        portENTER_CRITICAL(&s_lock);
        s_power.deep_ack = true;
        s_power.deep_entries++;
        portEXIT_CRITICAL(&s_lock);
        ESP_LOGI(TAG, "deep sleep A5 03: ACK");
    }
    else
    {
        const char *error = esp_err_to_name(result);
        ESP_LOGW(TAG, "deep sleep A5 03 failed: %s", error);
    }
    return result;
}

void touch_begin_shutdown_rollback(void)
{
    portENTER_CRITICAL(&s_lock);
    ++s_power.rollback_generation;
    s_power.reset_pending = true;
    s_power.resume_pending = false;
    portEXIT_CRITICAL(&s_lock);
}

void touch_panel_reset_begin(void)
{
    /* A reset pulse can wake the controller before the LCD reports failure. */
    portENTER_CRITICAL(&s_lock);
    clear_identity_locked();
    s_power.deep_ack = false;
    s_power.reset_pending = true;
    s_power.resume_pending = false;
    portEXIT_CRITICAL(&s_lock);
}

esp_err_t touch_resume(void)
{
    portENTER_CRITICAL(&s_lock);
    clear_identity_locked();
    s_power.reset_pending = false;
    s_power.deep_ack = false;
    portEXIT_CRITICAL(&s_lock);
    if (!s_started)
    {
        return ESP_OK;
    }
    esp_err_t result = resume_touch_input(true);
    return result;
}
