#pragma once
#include "esp_err.h"
#include <stdbool.h>
#include <stdint.h>
esp_err_t usb_hid_init(void);
void usb_hid_active(bool active);
bool usb_hid_pause_if_idle(void);
void usb_hid_mounted(void);
void usb_hid_disconnected(void);
extern const uint8_t aqm_hid_descriptor[27];
