#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

typedef enum
{
    DEVICE_CONFIG_UNAVAILABLE,
    DEVICE_CONFIG_READY,
    DEVICE_CONFIG_INITIALIZATION_PENDING,
    DEVICE_CONFIG_RECOVERY_REQUIRED,
    DEVICE_CONFIG_RESTART_REQUIRED,
} device_config_state_t;
typedef struct
{
    uint32_t flash_physical_bytes;
    uint32_t cfg_partition_bytes;
    uint64_t cfg_total_bytes;
    uint64_t cfg_free_bytes;
} device_config_capacity_t;
typedef enum
{
    DEVICE_SD_UNCHECKED,
    DEVICE_SD_NO_RESPONSE,
    DEVICE_SD_MOUNT_FAILED,
    DEVICE_SD_MOUNTED,
    DEVICE_SD_EJECTED,
    DEVICE_SD_ERROR,
} device_sd_state_t;
typedef struct
{
    device_sd_state_t state;
    bool busy, capacity_valid;
    uint64_t total_bytes, free_bytes;
    esp_err_t error;
} device_sd_status_t;

esp_err_t device_storage_init(void);
esp_err_t device_storage_stop(void);

/* Hold the lease until all handles on /cfg close. */
esp_err_t device_storage_config_begin(uint32_t timeout_ms);
void device_storage_config_end(void);
device_config_state_t device_storage_config_state(void);
/* Call once at boot after device_storage_init() and before starting config consumers.
 * Freeze the geometry until reboot and return true for the verified extended volume. */
bool device_storage_config_select_boot_geometry(void);
device_config_capacity_t device_storage_config_capacity(void);
typedef struct
{
    uint32_t job;
    bool running;
    esp_err_t result;
} device_config_repair_t;

/* The caller authorizes the operation. Completion runs after the filesystem
 * lease is released and before subsequent clients can open the rebuilt volume. */
esp_err_t device_storage_config_repair_start(uint32_t job, bool rebuild, void (*complete)(esp_err_t));
device_config_repair_t device_storage_config_repair_status(void);

/* Status is cached; detect and eject enqueue work. */
device_sd_status_t device_storage_sd_status(void);
esp_err_t device_storage_sd_request_detect(void);
esp_err_t device_storage_sd_request_eject(void);
