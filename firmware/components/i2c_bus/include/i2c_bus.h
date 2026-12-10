#pragma once
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include "esp_err.h"
typedef struct bus_device *bus_device_t;
typedef struct { uint32_t touch_done,aux_done,timeouts,errors; uint32_t max_aux_us; } bus_stats_t;
esp_err_t i2c_bus_init(void);
/* Address unique on this bus. Only 0x15 may claim touch priority. No driver handle escapes. */
esp_err_t i2c_bus_add_device(uint8_t address,uint32_t speed_hz,bus_device_t *device);
/* Synchronous RPC: worker owns all wire I/O. Deadline includes queueing; buffers live until return. */
esp_err_t i2c_bus_transfer(bus_device_t device,const uint8_t *tx,size_t tx_len,
                         uint8_t *rx,size_t rx_len,uint32_t deadline_ms);
void i2c_bus_touch_irq_from_isr(void);
uint32_t i2c_bus_touch_irq_sequence(void);
void i2c_bus_touch_serviced(uint32_t sequence,bool contact_down,bool initializing);
bus_stats_t i2c_bus_stats(void);
esp_err_t i2c_bus_pause(void);
void i2c_bus_resume(void);
