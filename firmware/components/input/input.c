#include "input.h"
#include "board.h"
#include "board_cpu.h"
#include "driver/gpio.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "ui_events.h"
#include <stdatomic.h>

static input_event_cb_t s_callback;
static void *s_callback_arg;
static _Atomic(TaskHandle_t) s_task;

static void IRAM_ATTR key_isr(void *arg)
{
    (void)arg;
    TaskHandle_t task = atomic_load_explicit(&s_task, memory_order_acquire);
    if (task)
    {
        BaseType_t higher_priority_woken = pdFALSE;
        vTaskNotifyGiveFromISR(task, &higher_priority_woken);
        if (higher_priority_woken)
        {
            portYIELD_FROM_ISR();
        }
    }
}

typedef struct
{
    bool raw, stable, long_sent, armed;
    TickType_t changed_at, pressed_at;
} key_state_t;

typedef struct
{
    gpio_num_t pin;
    board_button_t button;
    input_event_t short_event, long_event;
    const char *name;
} key_binding_t;

static const key_binding_t keys[] = {
    {BOARD_KEY_POWER_GPIO, BOARD_BUTTON_POWER, INPUT_EVENT_POWER_SHORT, INPUT_EVENT_POWER_LONG, "power"},
    {BOARD_KEY_LEFT_GPIO, BOARD_BUTTON_LEFT, INPUT_EVENT_LEFT_SHORT, INPUT_EVENT_LEFT_LONG, "left"},
    {BOARD_KEY_RIGHT_GPIO, BOARD_BUTTON_RIGHT, INPUT_EVENT_RIGHT_SHORT, INPUT_EVENT_RIGHT_LONG, "right"},
};

static void emit(input_event_t event)
{
    if (s_callback)
    {
        s_callback(event, s_callback_arg);
    }
}

static TickType_t poll_key(const key_binding_t *key, key_state_t *state, TickType_t now)
{
    const TickType_t debounce = pdMS_TO_TICKS(30);
    const TickType_t long_press = pdMS_TO_TICKS(1500);
    bool down = board_button_pressed(key->button);
    if (down != state->raw)
    {
        state->raw = down;
        state->changed_at = now;
        board_note_activity();
    }
    if (!state->armed || down != state->stable)
    {
        TickType_t elapsed = now - state->changed_at;
        if (elapsed < debounce)
        {
            return debounce - elapsed;
        }
        state->stable = down;
        /* A key held at boot becomes eligible only after a debounced release. */
        if (!state->armed)
        {
            state->armed = !down;
            return portMAX_DELAY;
        }
        board_note_activity();
        ESP_LOGI("keys", "%s %s", key->name, down ? "DOWN" : "UP");
        if (down)
        {
            state->pressed_at = now;
            state->long_sent = false;
        }
        else if (!state->long_sent)
        {
            emit(key->short_event);
        }
    }
    if (down && !state->long_sent)
    {
        TickType_t elapsed = now - state->pressed_at;
        if (elapsed < long_press)
        {
            return long_press - elapsed;
        }
        state->long_sent = true;
        board_note_activity();
        emit(key->long_event);
    }
    return portMAX_DELAY;
}

static void input_task(void *arg)
{
    (void)arg;
    key_state_t state[sizeof(keys) / sizeof(keys[0])] = {0};
    TickType_t started = xTaskGetTickCount();
    bool reported = false;
    bool keys_held = false;
    for (unsigned i = 0; i < sizeof(keys) / sizeof(keys[0]); i++)
    {
        state[i].changed_at = started;
    }
    for (;;)
    {
        TickType_t now = xTaskGetTickCount();
        TickType_t wait = portMAX_DELAY;
        bool any_held = false;
        bool wake_ui = board_cpu_take_gpio_wake();
        if (wake_ui)
        {
            board_note_activity();
        }
        for (unsigned i = 0; i < sizeof(keys) / sizeof(keys[0]); i++)
        {
            TickType_t next = poll_key(&keys[i], &state[i], now);
            any_held = any_held || state[i].raw || state[i].stable;
            if (next < wait)
            {
                wait = next;
            }
        }
        if (!reported || any_held != keys_held)
        {
            board_set_keys_held(any_held);
            /* Wake the standby display before a key command is ready to dispatch. */
            wake_ui = wake_ui || (reported && any_held);
            keys_held = any_held;
            reported = true;
        }
        if (wake_ui)
        {
            ui_events_post(UI_EVENT_DATA);
        }
        uint32_t edges = ulTaskNotifyTake(pdTRUE, wait);
        (void)edges;
    }
}

esp_err_t input_init(input_event_cb_t callback, void *arg)
{
    TaskHandle_t task = atomic_load_explicit(&s_task, memory_order_acquire);
    if (task)
    {
        return ESP_ERR_INVALID_STATE;
    }
    /* Touch and LCD TE share the GPIO ISR service. Never uninstall their service. */
    esp_err_t result = gpio_install_isr_service(ESP_INTR_FLAG_IRAM);
    if (result != ESP_OK && result != ESP_ERR_INVALID_STATE)
    {
        return result;
    }
    unsigned installed = 0;
    for (; installed < sizeof(keys) / sizeof(keys[0]); installed++)
    {
        gpio_num_t pin = keys[installed].pin;
        result = gpio_set_intr_type(pin, GPIO_INTR_ANYEDGE);
        if (result == ESP_OK)
        {
            result = gpio_isr_handler_add(pin, key_isr, NULL);
        }
        if (result != ESP_OK)
        {
            break;
        }
    }
    if (installed == sizeof(keys) / sizeof(keys[0]))
    {
        s_callback = callback;
        s_callback_arg = arg;
        BaseType_t created = xTaskCreate(input_task, "input", 3072, NULL, 5, &task);
        if (created == pdPASS)
        {
            atomic_store_explicit(&s_task, task, memory_order_release);
            /* Covers a GPIO change between first sampling and task publication. */
            BaseType_t notified = xTaskNotifyGive(task);
            (void)notified;
            return ESP_OK;
        }
        result = ESP_ERR_NO_MEM;
    }
    for (unsigned i = 0; i < installed; i++)
    {
        esp_err_t removed = gpio_isr_handler_remove(keys[i].pin);
        (void)removed;
    }
    return result;
}
