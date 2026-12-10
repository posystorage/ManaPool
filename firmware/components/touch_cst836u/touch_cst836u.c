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
enum { TOUCH_INPUT_CAPACITY = 12 };
static const char *TAG="cst836u";
static portMUX_TYPE s_lock=portMUX_INITIALIZER_UNLOCKED;
static touch_snapshot_t s_state;
static touch_snapshot_t s_input[TOUCH_INPUT_CAPACITY];
static unsigned s_input_head, s_input_count;
static bool s_input_overrun;
static bool s_recover,s_started,s_pause;
static bus_device_t s_device;
static SemaphoreHandle_t s_irq,s_pause_ack;
/* The touch rail survives deep sleep and MCU resets. A failed I2C write can
 * still reach the chip, so keep the marker until an exit write succeeds. */
#define CST836U_GESTURE_COOKIE UINT32_C(0x43535447)
static RTC_NOINIT_ATTR uint32_t s_gesture_cookie;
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
    portENTER_CRITICAL(&s_lock);s_recover=true;portEXIT_CRITICAL(&s_lock);
    if(s_irq)xSemaphoreGive(s_irq);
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
static esp_err_t set_gesture_standby(bool enabled)
{
    const uint8_t command[] = {0xD0, enabled ? 0x01 : 0x00};
    if (enabled)
    {
        s_gesture_cookie = CST836U_GESTURE_COOKIE;
    }
    esp_err_t result = i2c_bus_transfer(s_device, command, sizeof(command), NULL, 0, 20);
    if (result == ESP_OK && !enabled)
    {
        s_gesture_cookie = 0;
    }
    const char *status = esp_err_to_name(result);
    ESP_LOGI(TAG, "gesture mode write D0 %02X: %s", command[1], status);
    return result;
}

static esp_err_t exit_gesture_standby(void)
{
    if (s_gesture_cookie != CST836U_GESTURE_COOKIE)
    {
        return ESP_OK;
    }
    esp_err_t result = set_gesture_standby(false);
    return result;
}

/* Each captured command is a write with STOP followed by a separate two-byte read. */
static esp_err_t panel_init(void)
{
    esp_err_t wake_result = exit_gesture_standby();
    if (wake_result != ESP_OK)
    {
        return wake_result;
    }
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
static void task(void *arg)
{
    (void)arg;
    touch_snapshot_t state={.cancelled=true};
    unsigned attempts=0,failures=0;
    bool block = true;
    bool sample_now = true;
    bool contact_down = false;
    for(;;) {
        bool paused = pause_requested();
        if (paused)
        {
            state.paused=true;state.pressed=false;state.cancelled=true;state.initializing=false;publish(state);
            contact_down = false;
            i2c_bus_touch_serviced(i2c_bus_touch_irq_sequence(),false,false);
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
            attempts = 0;
            state.online = false;
        }
        if(!state.online) {
            state.pressed=false;state.cancelled=true;
            if(attempts>=3) {
                i2c_bus_touch_serviced(i2c_bus_touch_irq_sequence(),false,false);
                publish(state);
                BaseType_t woke = xSemaphoreTake(s_irq, portMAX_DELAY);
                (void)woke;
                continue;
            }
            attempts++;state.attempts++;state.initializing=true;publish(state);
            int64_t init_start_us = esp_timer_get_time();
            esp_err_t ret = panel_init();
            state.initializing=false;state.online=ret==ESP_OK;block=true;failures=0;
            if(ret!=ESP_OK) {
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
            BaseType_t wake = xSemaphoreTake(s_irq, wait_ticks);
            (void)wake;
            portENTER_CRITICAL(&s_lock);
            bool control_requested = s_pause || s_recover;
            portEXIT_CRITICAL(&s_lock);
            if (control_requested)
            {
                continue;
            }
        }
        sample_now = false;
        uint32_t sequence=i2c_bus_touch_irq_sequence();
        uint8_t reg=2,bytes[5];
        esp_err_t ret=i2c_bus_transfer(s_device,&reg,1,bytes,5,20);
        if(ret!=ESP_OK) {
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
    if (retry_init)
    {
        s_recover = true;
    }
    s_pause = false;
    portEXIT_CRITICAL(&s_lock);
    xSemaphoreGive(s_irq);
    return result;
}

esp_err_t touch_pause(void)
{
    if (!s_started)
    {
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
        /* The worker may still own the wire. No standby write was issued. */
        result = resume_touch_input(false);
        if (result != ESP_OK)
        {
            return result;
        }
        return ESP_ERR_TIMEOUT;
    }
    touch_snapshot_t state = touch_snapshot();
    if (!state.online)
    {
        /* An absent or uninitialized panel must not block power-off. */
        return ESP_OK;
    }
    result = set_gesture_standby(true);
    if (result != ESP_OK)
    {
        esp_err_t restored = touch_resume();
        if (restored != ESP_OK)
        {
            return restored;
        }
    }
    return result;
}
esp_err_t touch_resume(void)
{
    if (!s_started)
    {
        return ESP_OK;
    }
    esp_err_t wake_result = exit_gesture_standby();
    esp_err_t result = resume_touch_input(wake_result != ESP_OK);
    if (wake_result != ESP_OK)
    {
        return wake_result;
    }
    return result;
}
