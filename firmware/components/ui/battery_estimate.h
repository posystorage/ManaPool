#pragma once
#include <stdbool.h>
#include <stdint.h>

/* Provisional loaded-voltage estimate for low-current operation.
 * Calibrate against remaining usable capacity on the actual pack. */
enum
{
    BATTERY_EMPTY_MV = 3100,
    BATTERY_FIVE_PERCENT_MV = 3550,
    BATTERY_FULL_MV = 4200
};

typedef struct
{
    uint16_t mv;
    uint8_t percent;
} battery_point_t;

static const battery_point_t battery_curve[] =
{
    {BATTERY_EMPTY_MV, 0}, {3320, 1}, {3400, 2}, {3470, 3},
    {BATTERY_FIVE_PERCENT_MV, 5}, {3600, 7}, {3640, 10}, {3670, 15},
    {3695, 20}, {3715, 25}, {3735, 30}, {3750, 35}, {3765, 40},
    {3780, 45}, {3800, 50}, {3825, 55}, {3850, 60}, {3885, 65},
    {3920, 70}, {3960, 75}, {4000, 80}, {4050, 85}, {4100, 90},
    {4150, 95}, {BATTERY_FULL_MV, 100}
};

typedef struct
{
    int64_t sampled_us;
    int filtered_mv;
    int percent;
    bool external;
    bool held;
} battery_estimate_t;

static inline int battery_percent_from_mv(int mv, int previous)
{
    if (mv < 2800 || mv > 4500)
    {
        return -1;
    }
    if (mv <= BATTERY_EMPTY_MV)
    {
        return 0;
    }
    if (mv >= BATTERY_FULL_MV)
    {
        return 100;
    }
    int step = 0;
    while (mv > battery_curve[step + 1].mv)
    {
        step++;
    }
    battery_point_t lo = battery_curve[step];
    battery_point_t hi = battery_curve[step + 1];
    int span = hi.mv - lo.mv;
    int delta_tenths = (hi.percent - lo.percent) * 10;
    int tenths = lo.percent * 10 + ((mv - lo.mv) * delta_tenths + span / 2) / span;
    /* Keep a 0.3 percentage point margin beyond each rounding boundary. */
    int delta = tenths - previous * 10;
    if (previous > 0 && previous < 100 && delta > -8 && delta < 8)
    {
        return previous;
    }
    int rounded = (tenths + 5) / 10;
    return rounded < 1 ? 1 : rounded > 99 ? 99 : rounded;
}

static inline void battery_estimate_update(battery_estimate_t *state, int mv, int64_t sampled_us,
                                           bool external, bool querying)
{
    /* Only hold the displayed percentage. The guard uses fresh ADC readings. */
    bool valid = mv >= 2800 && mv <= 4500;
    if (querying && valid && state->filtered_mv && state->external == external && mv > BATTERY_EMPTY_MV)
    {
        state->sampled_us = sampled_us;
        state->held = true;
        return;
    }
    bool reset = !valid || !state->filtered_mv || state->external != external ||
                 mv <= BATTERY_FIVE_PERCENT_MV || state->filtered_mv <= BATTERY_FIVE_PERCENT_MV ||
                 mv >= BATTERY_FULL_MV || state->held;
    int filtered = mv;
    if (!reset)
    {
        int change = mv - state->filtered_mv;
        int divisor = sampled_us - state->sampled_us >= 10000000 ? 2 : 4;
        int bias = change < 0 ? 1 - divisor : divisor - 1;
        filtered = state->filtered_mv + (change + bias) / divisor;
    }
    int previous = reset ? -1 : state->percent;
    int percent = battery_percent_from_mv(filtered, previous);
    state->sampled_us = sampled_us;
    state->filtered_mv = percent < 0 ? 0 : filtered;
    state->percent = percent;
    state->external = external;
    state->held = querying;
}
