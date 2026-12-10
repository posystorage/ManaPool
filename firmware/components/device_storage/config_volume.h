#pragma once

#include "device_storage.h"
#include "wear_levelling.h"

#define CONFIG_VOLUME_PATH "/cfg"

/* Serialize with other storage operations, including SD disk registration. */
esp_err_t config_volume_open(wl_handle_t *handle, device_config_state_t *state, bool rebuild,
                             uint32_t expected_partition_size,
                             uint32_t *physical_size, uint32_t *partition_size);
esp_err_t config_volume_close(wl_handle_t handle);
bool config_volume_extended(uint32_t physical_size, uint32_t partition_size);
uint32_t config_volume_standard_partition_size(void);
