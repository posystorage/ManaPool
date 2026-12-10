#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

typedef struct
{
    bool running, connected, vbus;
} usb_status_t;

esp_err_t usb_device_init(void);
bool usb_device_is_running(void);
bool usb_device_light_sleep_blocked(void);
usb_status_t usb_device_status(void);
esp_err_t usb_device_prepare_shutdown(void);

/* Changes on USB disconnect/reinitialization; binds management OTA sessions. */
uint32_t usb_device_connection_generation(void);

/* Register once before usb_device_init. Handler returns a malloc-owned JSON response. */
typedef char *(*usb_device_request_handler_t)(const char *request);
void usb_device_set_request_handler(usb_device_request_handler_t handler);

/* Optional AQM report stream. Register before starting USB. On a true return,
 * the transport sends the response using the same connection generation. */
typedef struct
{
    uint8_t version;
    bool (*report)(uint32_t generation, const uint8_t *data, uint8_t *response);
    void (*interrupted)(uint32_t generation);
    void (*disconnected)(uint32_t generation);
} usb_device_stream_handler_t;
void usb_device_set_stream_handler(const usb_device_stream_handler_t *handler);
void usb_device_debug_write(const char *text);
