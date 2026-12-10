#include "usb_hid.h"
#include "aqm_frame.h"
#include "device/usbd_pvt.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "tusb.h"
#include "usb_device.h"
#include <stdatomic.h>
#include <stdlib.h>

/* Vendor page FF31, usage 1, 64-byte input/output, no feature reports. */
const uint8_t aqm_hid_descriptor[27] = {
    0x06, 0x31, 0xff, 0x09, 0x01, 0xa1, 0x01, 0x15, 0x00,
    0x26, 0xff, 0x00, 0x75, 0x08, 0x95, 0x40, 0x09, 0x01,
    0x81, 0x02, 0x95, 0x40, 0x09, 0x01, 0x91, 0x02, 0xc0};

enum { RX_SLOTS = 2 };

typedef struct
{
    uint32_t epoch;
    uint8_t bytes[AQM_REPORT_SIZE];
} report_t;

typedef struct
{
    char *body;
    size_t used;
    uint32_t id;
    uint16_t next;
    bool assembling;
} receiver_t;

typedef enum
{
    TX_IDLE,
    TX_WAITING,
    TX_SUBMITTING,
    TX_SUBMITTED,
    TX_BUSY
} tx_state_t;

/* Only TinyUSB writes s_write; only the worker writes s_read. The worker
 * releases each slot after copying it, before processing or acknowledging it. */
static report_t s_reports[RX_SLOTS];
static size_t s_write, s_read;
static atomic_uint s_pending;
static TaskHandle_t s_worker;
static SemaphoreHandle_t s_usb_gate;
static portMUX_TYPE s_tx_lock = portMUX_INITIALIZER_UNLOCKED;
static report_t s_tx_report;
static uintptr_t s_tx_ticket;
static tx_state_t s_tx_state;
static bool s_tx_in_flight, s_processing, s_assembling;
static TickType_t s_tx_sent_at;
static atomic_bool s_active, s_rearm_scheduled;
static atomic_uint s_epoch;
static usb_device_request_handler_t s_handler;
static const usb_device_stream_handler_t *s_stream;
static bool s_dispatching;
static uint32_t s_dispatch_epoch;

/* Entry points shared with the generated TinyUSB class. */
void aqm_hid_rearm_out(void *unused);
bool aqm_hid_out_ready(uint8_t instance);
bool aqm_hid_receive(uint8_t instance, uint8_t id, hid_report_type_t type,
                     uint8_t const *data, uint16_t length, bool interrupt_out);
void aqm_hid_bus_reset(void);

void usb_device_set_request_handler(usb_device_request_handler_t fn)
{
    s_handler = fn;
}

void usb_device_set_stream_handler(const usb_device_stream_handler_t *handler)
{
    s_stream = handler;
}

void usb_hid_disconnected(void)
{
    portENTER_CRITICAL(&s_tx_lock);
    atomic_fetch_add(&s_epoch, 1);
    s_tx_in_flight = false;
    s_assembling = false;
    portEXIT_CRITICAL(&s_tx_lock);
    if (s_worker)
    {
        xTaskNotifyGive(s_worker);
    }
}

void aqm_hid_bus_reset(void)
{
    usb_hid_disconnected();
}

uint32_t usb_device_connection_generation(void)
{
    /* OTA control calls must use the generation that received the message,
     * even if TinyUSB reports a disconnect during command dispatch. */
    TaskHandle_t caller = xTaskGetCurrentTaskHandle();
    if (caller == s_worker && s_dispatching)
    {
        return s_dispatch_epoch;
    }
    uint32_t epoch = atomic_load(&s_epoch);
    return epoch;
}

void usb_hid_mounted(void)
{
    aqm_hid_rearm_out(NULL);
}

static void deferred_rearm(void *unused)
{
    atomic_store(&s_rearm_scheduled, false);
    aqm_hid_rearm_out(unused);
}

static void request_rearm(void)
{
    BaseType_t locked = xSemaphoreTake(s_usb_gate, portMAX_DELAY);
    if (locked == pdTRUE)
    {
        bool active = atomic_load(&s_active);
        bool scheduled = false;
        if (active)
        {
            scheduled = atomic_exchange(&s_rearm_scheduled, true);
        }
        if (active && !scheduled)
        {
            usbd_defer_func(deferred_rearm, NULL, false);
        }
        xSemaphoreGive(s_usb_gate);
    }
}

void usb_hid_active(bool active)
{
    if (!s_usb_gate)
    {
        return;
    }
    BaseType_t locked = xSemaphoreTake(s_usb_gate, portMAX_DELAY);
    if (locked == pdTRUE)
    {
        if (!active)
        {
            atomic_store(&s_active, false);
            atomic_store(&s_rearm_scheduled, false);
        }
        usb_hid_disconnected();
        if (active)
        {
            atomic_store(&s_active, true);
        }
        xSemaphoreGive(s_usb_gate);
    }
    if (active)
    {
        request_rearm();
    }
}

/* The same lock covers enqueue, the transition to processing, and the
 * hardware IN transfer. Disconnecting an idle host cannot interrupt a request. */
bool usb_hid_pause_if_idle(void)
{
    if (!s_usb_gate)
    {
        return true;
    }
    BaseType_t locked = xSemaphoreTake(s_usb_gate, pdMS_TO_TICKS(100));
    if (locked != pdTRUE)
    {
        return false;
    }
    TickType_t now = xTaskGetTickCount();
    portENTER_CRITICAL(&s_tx_lock);
    unsigned pending = atomic_load(&s_pending);
    bool reply_pending = s_tx_in_flight && now - s_tx_sent_at < pdMS_TO_TICKS(1500);
    bool idle = pending == 0 && !s_processing && !s_assembling && !reply_pending;
    if (idle)
    {
        atomic_store(&s_active, false);
        atomic_store(&s_rearm_scheduled, false);
    }
    portEXIT_CRITICAL(&s_tx_lock);
    if (idle)
    {
        usb_hid_disconnected();
    }
    xSemaphoreGive(s_usb_gate);
    return idle;
}

uint8_t const *tud_hid_descriptor_report_cb(uint8_t instance)
{
    (void)instance;
    return aqm_hid_descriptor;
}

uint16_t tud_hid_get_report_cb(uint8_t instance, uint8_t report_id,
                               hid_report_type_t type, uint8_t *buffer,
                               uint16_t size)
{
    (void)instance;
    (void)report_id;
    (void)type;
    (void)buffer;
    (void)size;
    return 0;
}

bool aqm_hid_out_ready(uint8_t instance)
{
    bool active = atomic_load(&s_active);
    unsigned pending = atomic_load(&s_pending);
    return instance == 0 && active && pending < RX_SLOTS;
}

bool aqm_hid_receive(uint8_t instance, uint8_t id, hid_report_type_t type,
                     uint8_t const *data, uint16_t length, bool interrupt_out)
{
    portENTER_CRITICAL(&s_tx_lock);
    bool active = atomic_load(&s_active);
    if (instance || id || type != HID_REPORT_TYPE_OUTPUT || !active)
    {
        portEXIT_CRITICAL(&s_tx_lock);
        return interrupt_out;
    }
    unsigned pending = atomic_load(&s_pending);
    /* Leave space for an already armed interrupt transfer. Raw OTA uses
     * interrupt OUT exclusively. */
    if (!interrupt_out &&
        (length != AQM_REPORT_SIZE || data[2] != 1 || pending >= RX_SLOTS - 1))
    {
        portEXIT_CRITICAL(&s_tx_lock);
        return false;
    }
    if (pending >= RX_SLOTS)
    {
        portEXIT_CRITICAL(&s_tx_lock);
        return false;
    }
    report_t *report = &s_reports[s_write];
    report->epoch = atomic_load(&s_epoch);
    if (length == AQM_REPORT_SIZE)
    {
        memcpy(report->bytes, data, AQM_REPORT_SIZE);
    }
    else
    {
        memset(report->bytes, 0, AQM_REPORT_SIZE);
    }
    s_write = (s_write + 1) % RX_SLOTS;
    atomic_fetch_add(&s_pending, 1);
    portEXIT_CRITICAL(&s_tx_lock);
    xTaskNotifyGive(s_worker);
    return true;
}

void tud_hid_report_complete_cb(uint8_t instance, uint8_t const *report, uint16_t length)
{
    (void)report;
    (void)length;
    if (instance == 0)
    {
        portENTER_CRITICAL(&s_tx_lock);
        s_tx_in_flight = false;
        portEXIT_CRITICAL(&s_tx_lock);
    }
}

void tud_hid_report_failed_cb(uint8_t instance, hid_report_type_t type,
                             uint8_t const *report, uint16_t length)
{
    if (type == HID_REPORT_TYPE_INPUT)
    {
        tud_hid_report_complete_cb(instance, report, length);
    }
}

/* SET_REPORT is handled before the status stage by the overlay. The patched
 * class uses aqm_hid_receive for both endpoints. */
void tud_hid_set_report_cb(uint8_t instance, uint8_t id, hid_report_type_t type,
                           uint8_t const *buffer, uint16_t size)
{
    (void)instance;
    (void)id;
    (void)type;
    (void)buffer;
    (void)size;
}

static bool current_connection(uint32_t epoch)
{
    bool active = atomic_load(&s_active);
    uint32_t current = atomic_load(&s_epoch);
    return active && epoch == current;
}

/* Reset and endpoint submission both run in the TinyUSB task. A ticket also
 * prevents a deferred callback from consuming a newer report after timeout. */
static void deferred_send(void *arg)
{
    uintptr_t ticket = (uintptr_t)arg;
    report_t report = {0};
    portENTER_CRITICAL(&s_tx_lock);
    bool waiting = s_tx_ticket == ticket && s_tx_state == TX_WAITING;
    if (waiting)
    {
        report = s_tx_report;
        s_tx_state = TX_SUBMITTING;
    }
    portEXIT_CRITICAL(&s_tx_lock);
    if (!waiting)
    {
        return;
    }

    bool sent = false;
    bool current = current_connection(report.epoch);
    if (current)
    {
        bool ready = tud_hid_ready();
        if (ready)
        {
            sent = tud_hid_report(0, report.bytes, AQM_REPORT_SIZE);
        }
    }
    TickType_t now = xTaskGetTickCount();
    portENTER_CRITICAL(&s_tx_lock);
    if (s_tx_ticket == ticket && s_tx_state == TX_SUBMITTING)
    {
        s_tx_state = sent ? TX_SUBMITTED : TX_BUSY;
        if (sent)
        {
            s_tx_in_flight = true;
            s_tx_sent_at = now;
        }
    }
    portEXIT_CRITICAL(&s_tx_lock);
    xTaskNotifyGive(s_worker);
}

static bool send_report(uint32_t epoch, const uint8_t *data)
{
    TickType_t start = xTaskGetTickCount();
    const TickType_t timeout = pdMS_TO_TICKS(1500);
    const TickType_t retry_delay = pdMS_TO_TICKS(1);
    for (;;)
    {
        TickType_t now = xTaskGetTickCount();
        bool current = current_connection(epoch);
        if (!current || now - start >= timeout)
        {
            return false;
        }
        BaseType_t locked = xSemaphoreTake(s_usb_gate, portMAX_DELAY);
        if (locked != pdTRUE)
        {
            return false;
        }
        current = current_connection(epoch);
        if (!current)
        {
            xSemaphoreGive(s_usb_gate);
            return false;
        }
        portENTER_CRITICAL(&s_tx_lock);
        uintptr_t ticket = ++s_tx_ticket;
        s_tx_report.epoch = epoch;
        memcpy(s_tx_report.bytes, data, AQM_REPORT_SIZE);
        s_tx_state = TX_WAITING;
        portEXIT_CRITICAL(&s_tx_lock);
        usbd_defer_func(deferred_send, (void *)ticket, false);
        xSemaphoreGive(s_usb_gate);

        for (;;)
        {
            now = xTaskGetTickCount();
            current = current_connection(epoch);
            TickType_t elapsed = now - start;
            portENTER_CRITICAL(&s_tx_lock);
            tx_state_t state = s_tx_state;
            bool finished = state == TX_SUBMITTED || state == TX_BUSY;
            bool expired = state == TX_WAITING && elapsed >= timeout;
            if (finished || !current || expired)
            {
                s_tx_state = TX_IDLE;
                memset(&s_tx_report, 0, sizeof(s_tx_report));
            }
            portEXIT_CRITICAL(&s_tx_lock);
            if (!current || expired)
            {
                return false;
            }
            if (state == TX_SUBMITTED)
            {
                return true;
            }
            if (state == TX_BUSY)
            {
                break;
            }
            TickType_t wait = elapsed < timeout ? timeout - elapsed : retry_delay;
            ulTaskNotifyTake(pdTRUE, wait);
        }
        vTaskDelay(retry_delay);
    }
}

static void send_reply(uint32_t epoch, uint32_t id, const char *response)
{
    size_t length = strlen(response);
    if (length > AQM_MESSAGE_MAX)
    {
        response = "{\"ok\":false,\"error\":\"RESPONSE_TOO_LARGE\"}";
        length = strlen(response);
    }
    for (size_t offset = 0, seq_out = 0; offset < length; seq_out++)
    {
        size_t n = length - offset;
        if (n > AQM_PAYLOAD_SIZE)
        {
            n = AQM_PAYLOAD_SIZE;
        }
        uint8_t flags = AQM_RESPONSE;
        if (offset == 0)
        {
            flags |= AQM_START;
        }
        if (offset + n == length)
        {
            flags |= AQM_END;
        }
        uint8_t out[AQM_REPORT_SIZE];
        aqm_frame_make(out, id, (uint16_t)seq_out, flags, response + offset, n);
        bool sent = send_report(epoch, out);
        if (!sent)
        {
            break;
        }
        offset += n;
    }
}

static void handle_message(receiver_t *rx, const report_t *report)
{
    const uint8_t *data = report->bytes;
    uint8_t flags = data[3];
    bool valid = aqm_frame_valid(data, AQM_REPORT_SIZE);
    if (!valid || (flags & ~(AQM_START | AQM_END)))
    {
        rx->assembling = false;
        return;
    }
    uint16_t seq = (uint16_t)(data[8] | data[9] << 8);
    uint32_t id = aqm_u32(data + 4);
    if (flags & AQM_START)
    {
        memset(rx->body, 0, AQM_MESSAGE_MAX + 1);
        rx->used = 0;
        rx->next = 0;
        rx->id = id;
        rx->assembling = true;
    }
    if (!rx->assembling || rx->id != id || rx->next != seq ||
        !data[10] || rx->used + data[10] > AQM_MESSAGE_MAX)
    {
        rx->assembling = false;
        return;
    }
    memcpy(rx->body + rx->used, data + 16, data[10]);
    rx->used += data[10];
    rx->next++;
    uint8_t out[AQM_REPORT_SIZE];
    aqm_frame_make(out, id, seq, AQM_ACK, NULL, 0);
    bool sent = send_report(report->epoch, out);
    if (!sent || (flags & AQM_END))
    {
        rx->assembling = false;
    }
    if (!sent || !(flags & AQM_END))
    {
        return;
    }
    rx->body[rx->used] = 0;
    size_t length = strlen(rx->body);
    bool current = current_connection(report->epoch);
    char *reply = NULL;
    if (current && length == rx->used && s_handler)
    {
        s_dispatch_epoch = report->epoch;
        s_dispatching = true;
        reply = s_handler(rx->body);
        s_dispatching = false;
    }
    memset(rx->body, 0, AQM_MESSAGE_MAX + 1);
    const char *response = reply ? reply : "{\"ok\":false,\"error\":\"SERVICE_UNAVAILABLE\"}";
    send_reply(report->epoch, id, response);
    if (reply)
    {
        length = strlen(reply);
        memset(reply, 0, length);
        free(reply);
    }
}

static void worker(void *arg)
{
    receiver_t rx = {.body = arg};
    uint32_t epoch = 0;
    for (;;)
    {
        uint32_t current = atomic_load(&s_epoch);
        if (current != epoch)
        {
            if (s_stream)
            {
                s_stream->disconnected(epoch);
            }
            epoch = current;
            rx.assembling = false;
            memset(rx.body, 0, AQM_MESSAGE_MAX + 1);
        }
        unsigned pending = atomic_load(&s_pending);
        if (pending == 0)
        {
            uint32_t notified = ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(3000));
            if (notified == 0 && rx.assembling)
            {
                rx.assembling = false;
                memset(rx.body, 0, AQM_MESSAGE_MAX + 1);
                portENTER_CRITICAL(&s_tx_lock);
                s_assembling = false;
                portEXIT_CRITICAL(&s_tx_lock);
            }
            continue;
        }
        report_t *slot = &s_reports[s_read];
        report_t report = *slot;
        bool active = current_connection(report.epoch);
        if (active && epoch != report.epoch)
        {
            /* A new-generation report arrived after the loop sampled epoch. */
            continue;
        }
        memset(slot, 0, sizeof(*slot));
        s_read = (s_read + 1) % RX_SLOTS;
        portENTER_CRITICAL(&s_tx_lock);
        s_processing = true;
        unsigned previous = atomic_fetch_sub(&s_pending, 1);
        portEXIT_CRITICAL(&s_tx_lock);
        if (previous == RX_SLOTS)
        {
            request_rearm();
        }
        active = current_connection(report.epoch);
        if (active && epoch == report.epoch)
        {
            const uint8_t *data = report.bytes;
            if (s_stream && data[0] == 0x41 && data[1] == 0x51 && data[2] == s_stream->version)
            {
                rx.assembling = false;
                uint8_t response[AQM_REPORT_SIZE] = {0};
                bool ready = s_stream->report(epoch, data, response);
                if (ready)
                {
                    bool sent = send_report(epoch, response);
                    (void)sent;
                }
            }
            else
            {
                if (s_stream)
                {
                    s_stream->interrupted(epoch);
                }
                handle_message(&rx, &report);
            }
        }
        portENTER_CRITICAL(&s_tx_lock);
        current = atomic_load(&s_epoch);
        s_assembling = rx.assembling && current == epoch;
        s_processing = false;
        portEXIT_CRITICAL(&s_tx_lock);
    }
}

esp_err_t usb_hid_init(void)
{
    if (s_worker)
    {
        return ESP_OK;
    }
    s_usb_gate = xSemaphoreCreateMutex();
    char *body = calloc(1, AQM_MESSAGE_MAX + 1);
    if (s_usb_gate && body)
    {
        BaseType_t created = xTaskCreate(worker, "aqm_hid", 8192, body, 5, &s_worker);
        if (created == pdPASS)
        {
            return ESP_OK;
        }
    }
    if (s_usb_gate)
    {
        vSemaphoreDelete(s_usb_gate);
    }
    s_usb_gate = NULL;
    free(body);
    return ESP_ERR_NO_MEM;
}
