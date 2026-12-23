#pragma once
#include <stdbool.h>
#include <stdint.h>

/* Display remaining runtime for the reference 500 mAh pack. The guard
 * independently checks the unmodified battery voltage. */
enum
{
    BATTERY_EMPTY_MV = 3100,
    BATTERY_FIVE_PERCENT_MV = 3375,
    BATTERY_NEAR_FULL_MV = 4100,
    BATTERY_FULL_MV = 4200,
    BATTERY_CHARGE_CONFIRM_US = 30000000
};

typedef struct
{
    uint16_t mv;
    uint8_t percent;
} battery_point_t;

static const battery_point_t battery_curve[] =
{
    {BATTERY_EMPTY_MV, 0}, {3200, 1}, {3260, 2}, {3315, 3},
    {BATTERY_FIVE_PERCENT_MV, 5}, {3420, 10}, {3455, 15}, {3495, 20},
    {3530, 25}, {3560, 30}, {3590, 35}, {3615, 40}, {3650, 45},
    {3695, 50}, {3745, 55}, {3790, 60}, {3845, 65}, {3875, 70},
    {3910, 75}, {3955, 80}, {3985, 85}, {4015, 90}, {4055, 95},
    {BATTERY_NEAR_FULL_MV, 99}, {BATTERY_FULL_MV, 100}
};

typedef enum
{
    CHARGE_UNKNOWN,
    CHARGE_STARTED,
    CHARGE_SUSTAINED,
    CHARGE_STOPPED,
    CHARGE_COMPLETE
} battery_charge_phase_t;

typedef struct
{
    int64_t sampled_us;
    int64_t phase_since_us;
    battery_charge_phase_t phase;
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

/* CHRG inactive alone is ambiguous. Require both phases on USB and
 * carry a confirmed full reading across unplug only while near full. */
static inline void battery_track_charge(battery_estimate_t *state, int mv, int64_t sampled_us,
                                        bool external, bool charging)
{
    if (mv < 2800 || mv > 4500)
    {
        state->phase = CHARGE_UNKNOWN;
        return;
    }
    if (external && !state->external)
    {
        state->phase = CHARGE_UNKNOWN;
    }
    if (!external)
    {
        if (state->phase != CHARGE_COMPLETE || mv < BATTERY_NEAR_FULL_MV)
        {
            state->phase = CHARGE_UNKNOWN;
        }
        return;
    }
    if (charging)
    {
        if (state->phase != CHARGE_STARTED && state->phase != CHARGE_SUSTAINED)
        {
            state->phase = CHARGE_STARTED;
            state->phase_since_us = sampled_us;
        }
        else if (sampled_us - state->phase_since_us >= BATTERY_CHARGE_CONFIRM_US)
        {
            state->phase = CHARGE_SUSTAINED;
        }
        return;
    }
    if (mv < BATTERY_NEAR_FULL_MV || state->phase == CHARGE_STARTED)
    {
        state->phase = CHARGE_UNKNOWN;
    }
    else if (state->phase == CHARGE_SUSTAINED)
    {
        state->phase = CHARGE_STOPPED;
        state->phase_since_us = sampled_us;
    }
    else if (state->phase == CHARGE_STOPPED && sampled_us - state->phase_since_us >= BATTERY_CHARGE_CONFIRM_US)
    {
        state->phase = CHARGE_COMPLETE;
    }
}

static inline void battery_estimate_update(battery_estimate_t *state, int mv, int64_t sampled_us,
                                           bool external, bool charging, bool querying)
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
    battery_track_charge(state, mv, sampled_us, external, charging);
    if (state->phase == CHARGE_COMPLETE)
    {
        percent = 100;
    }
    state->sampled_us = sampled_us;
    state->filtered_mv = percent < 0 ? 0 : filtered;
    state->percent = percent;
    state->external = external;
    state->held = querying;
}
