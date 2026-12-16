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
typedef struct
{
    bool identity_valid, gesture_ack, disabled, deep_ack;
    bool pause_requested, resume_pending, reset_pending;
    uint32_t deep_entries, rollback_generation;
    uint16_t firmware, chip;
    uint8_t module, project;
    uint32_t entered, exits, first_points, failures;
} touch_power_stats_t;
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
