#pragma once
#include "cJSON.h"
#include "esp_err.h"
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#define AQM_OTA_BASELINE "aqm-s3-flex-v2"
#define AQM_OTA_LAYOUT "aqm-app4x2-res7-cfgflex-v2"
#define AQM_OTA_LAN_BLOCK_SIZE 16384U
enum
{
    OTA_BOOT_UI = 1U << 0,
    OTA_BOOT_FONTS = 1U << 1,
    OTA_BOOT_RESOURCES = 1U << 2,
    OTA_BOOT_SETTINGS = 1U << 3,
    OTA_BOOT_MANAGEMENT = 1U << 4,
    OTA_BOOT_HEAP = 1U << 5,
};
typedef struct {
    bool usb;
    uint32_t generation;
} ota_source_t;
typedef struct {
    char state[32], version[40], source[12], error[64], sha256[65];
    uint32_t committed, total;
    bool busy, can_cancel, window_open;
} ota_snapshot_t;
/* On failure, stage names the barrier using a string literal. */
typedef esp_err_t (*ota_pause_fn)(const char **stage);
typedef void (*ota_resume_fn)(void);
typedef bool (*ota_random_fn)(void *output, size_t length);
esp_err_t ota_service_init(const char *resource_sha256, ota_pause_fn pause, ota_resume_fn resume, ota_random_fn random);
/* Local input only: never expose these two calls as management commands. */
esp_err_t ota_service_open_window(void);
esp_err_t ota_service_confirm(void);
void ota_service_cancel_local(void);
bool ota_service_busy(void);
bool ota_service_power_acquire(void);
void ota_service_power_release(void);
bool ota_service_network_acquire(void);
void ota_service_network_release(void);
ota_snapshot_t ota_service_snapshot(void);
cJSON *ota_service_command(const cJSON *request, ota_source_t source, const char **error);
/* Called by the authenticated LAN handler. On enqueue, the worker takes *data
 * and clears it. The caller owns *data on all other paths. */
cJSON *ota_service_lan_block(const char *token, uint32_t offset, uint32_t crc32,
                             uint8_t **data, size_t length, const char **error);
/* Encoded in byte 6 of the USB BLOCK_RESULT report. */
typedef enum
{
    OTA_USB_BLOCK_OK = 0,
    OTA_USB_BLOCK_REJECTED = 1,
    OTA_USB_BLOCK_SESSION = 2,
    OTA_USB_BLOCK_INVALID = 3,
    OTA_USB_BLOCK_DATA = 4,
    OTA_USB_BLOCK_CRC = 5,
    OTA_USB_BLOCK_BUSY = 6,
    OTA_USB_BLOCK_FLASH = 7,
    OTA_USB_BLOCK_TIMEOUT = 8,
    OTA_USB_BLOCK_MALFORMED_END = 9,
} ota_usb_block_result_t;
void ota_service_bind_usb(void);
/* Ordered USB reports, dispatched from task context. END succeeds only after writing. */
bool ota_service_usb_block_begin(const char *token, uint16_t block_index, uint32_t offset,
                                 uint16_t length, uint32_t crc32, uint32_t generation);
void ota_service_usb_data(uint16_t block_index, uint8_t frame_index, const uint8_t *data,
                          uint8_t length, uint32_t generation);
void ota_service_usb_invalidate(uint32_t generation);
ota_usb_block_result_t ota_service_usb_block_end(const char *token, uint16_t block_index,
                                                uint32_t generation, bool report_valid,
                                                uint32_t *next_offset);
void ota_service_usb_disconnected(uint32_t generation);
void ota_service_add_identity(cJSON *object);
bool ota_service_pending_verify(void);
esp_err_t ota_service_boot_check_report(uint32_t failed_checks);
esp_err_t ota_service_boot_check(bool local_services_healthy);
