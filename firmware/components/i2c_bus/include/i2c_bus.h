#pragma once
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include "esp_err.h"
#include "cst_program.h"
typedef struct bus_device *bus_device_t;
typedef struct { uint32_t touch_done,aux_done,timeouts,errors; uint32_t max_aux_us; } bus_stats_t;
esp_err_t i2c_bus_init(void);
/* Address unique on this bus. No driver handle escapes. */
esp_err_t i2c_bus_add_device(uint8_t address,uint32_t speed_hz,bus_device_t *device);
/* Synchronous RPC: worker owns all wire I/O. Deadline includes queueing; buffers live until return. */
esp_err_t i2c_bus_transfer(bus_device_t device,const uint8_t *tx,size_t tx_len,
                         uint8_t *rx,size_t rx_len,uint32_t deadline_ms);

/* Only the touch reader calls this after matching the full 0016/F4B1 identity.
 * A query ignores ms. Verify the returned E0 signature, guards and request. */
esp_err_t i2c_bus_cst_rate(bus_device_t app, bool write, uint8_t ms, uint8_t status[8]);

/* A single local updater owns the shared reset and pauses the touch reader,
 * not the bus. Use 100 kHz for both dedicated maintenance devices. Caller
 * supplies R21 entry timing before each call and panel recovery afterwards.
 * 0x66: fixed 16 KiB CODE read. 0x6A: fixed 15 KiB 0016/F4B1 APP only.
 * Check the source, Boot and target digests before programming. Successful
 * return still requires an independent full readback and identity check. */
esp_err_t i2c_bus_cst_read_code(bus_device_t factory, uint8_t *code, size_t length);
int i2c_bus_cst_program(bus_device_t loader, const uint8_t *image, size_t length,
                        cst_program_result_t *out);

void i2c_bus_touch_irq_from_isr(void);
uint32_t i2c_bus_touch_irq_sequence(void);
void i2c_bus_touch_serviced(uint32_t sequence,bool contact_down,bool initializing);
bus_stats_t i2c_bus_stats(void);
esp_err_t i2c_bus_pause(void);
void i2c_bus_resume(void);
