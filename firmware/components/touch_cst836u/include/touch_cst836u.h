#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"
typedef struct {
    bool online,pressed,initializing,cancelled,paused;
    uint16_t x,y,raw_x,raw_y;
    uint32_t errors,attempts,resets;
    int64_t updated_us;
} touch_snapshot_t;
esp_err_t touch_init(void);
/* Identify the firmware using all eight bytes from A6..AD. */
typedef enum
{
    TOUCH_FW_UNKNOWN,
    TOUCH_FW_0015_F0B5,
    TOUCH_FW_0016_F4B1
} touch_firmware_kind_t;

typedef struct
{
    bool identity_valid, gesture_ack, disabled, deep_ack;
    bool pause_requested, resume_pending, reset_pending;
    uint32_t deep_entries, rollback_generation;
    touch_firmware_kind_t kind;
    uint16_t firmware, chip, checksum;
    uint8_t module, project;
    /* E0 snapshot, not a measurement of the actual scan interval. */
    bool rate_valid;
    uint8_t requested_ms, loaded_ms;
    uint32_t rate_failures;
    uint32_t entered, exits, first_points, failures;
} touch_power_stats_t;
touch_firmware_kind_t touch_identify_firmware(const uint8_t raw[8]);
/* Upgrade worker only. Read A6..AD directly while touch_pause() owns the panel.
 * A known identity is only a hint. The updater must verify the full APP and Boot. */
esp_err_t touch_read_paused_identity(uint8_t raw[8]);
void touch_set_idle(bool idle);
touch_power_stats_t touch_power_stats(void);
touch_snapshot_t touch_snapshot(void);
/* Read one queued pointer state, or the latest snapshot if the queue is empty.
 * A rebuilt page can discard old pointer states without discarding live state. */
touch_snapshot_t touch_read_input(bool discard, bool *more);
void touch_request_recovery(void);
esp_err_t touch_pause(void);
/* Requires a successful touch_pause(). Use hardware reset before resuming. */
esp_err_t touch_enter_deep_sleep(void);
/* Parked reader stays paused until rollback or the UI completes recovery. */
void touch_begin_shutdown_rollback(void);
/* Call before a shared reset, even when LCD initialization may fail. */
void touch_panel_reset_begin(void);
esp_err_t touch_resume(void);
