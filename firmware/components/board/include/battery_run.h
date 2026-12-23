#pragma once
#include <stdbool.h>
#include <stdint.h>

enum
{
    BATTERY_RUN_POINTS = 7 * 24 * 2,
    BATTERY_INTERVAL_SECONDS = 1800,
    BATTERY_RECENT_SAMPLES = 4
};

typedef struct
{
    uint32_t seconds;
    uint16_t count;
    uint16_t slot;
    uint16_t start_mv;
    uint16_t end_mv;
} battery_run_t;

/* Caller-owned snapshot for diagnostics only. Read only the first run.count
 * entries. Zero marks a missing interval, never a measured voltage. */
typedef struct
{
    battery_run_t run;
    uint16_t mv[BATTERY_RUN_POINTS];
} battery_trace_t;

typedef struct
{
    battery_trace_t previous;
    battery_trace_t current;
    bool on_battery;
} battery_history_t;

void board_read_battery_history(battery_history_t *history);

/* Only the existing periodic ADC stream supplies the rolling average.
 * A zero input advances time without adding a sample (e.g. on shutdown). */
typedef struct
{
    uint32_t seconds[BATTERY_RECENT_SAMPLES];
    uint16_t mv[BATTERY_RECENT_SAMPLES];
    unsigned next;
} battery_window_t;

static inline void battery_window_update(battery_run_t *run, battery_window_t *window,
                                         uint16_t *points, int64_t elapsed_us, uint16_t mv)
{
    if (elapsed_us < 0 || run->count >= BATTERY_RUN_POINTS)
    {
        return;
    }
    uint32_t now = (uint32_t)(elapsed_us / 1000000);
    if (mv)
    {
        unsigned slot = window->next;
        window->seconds[slot] = now;
        window->mv[slot] = mv;
        window->next = (slot + 1) % BATTERY_RECENT_SAMPLES;
    }
    uint32_t end = (run->count + 1U) * BATTERY_INTERVAL_SECONDS;
    while (run->count < BATTERY_RUN_POINTS && now >= end)
    {
        unsigned sum = 0;
        unsigned valid = 0;
        /* Never backfill a missing half hour with later data. */
        if (now - end <= 60)
        {
            for (int i = 0; i < BATTERY_RECENT_SAMPLES; ++i)
            {
                if (window->mv[i] && now - window->seconds[i] <= 120)
                {
                    sum += window->mv[i];
                    ++valid;
                }
            }
        }
        points[run->count] = valid >= 3 ? (uint16_t)((sum + valid / 2) / valid) : 0;
        ++run->count;
        end += BATTERY_INTERVAL_SECONDS;
    }
}
