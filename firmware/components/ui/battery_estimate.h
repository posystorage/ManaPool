#pragma once
#include <stdbool.h>
#include <stdint.h>

/* Display estimate only. Replace the 10% steps with this pack's measured
 * discharge curve when available. Zephyr's default Li-polymer OCV curve
 * (Analog Devices AN 4189, table 1), rounded to mV, with ManaPool endpoints.
 * https://docs.zephyrproject.org/latest/doxygen/html/group__devicetree-battery.html
 * Loaded and charging terminal voltages differ from open-circuit voltage. */
static const int battery_curve_mv[11] = {
    3200, 3687, 3741, 3775, 3793, 3821, 3884, 3945, 4008, 4086, 4200
};

typedef struct
{
    int64_t sampled_us;
    int filtered_mv;
    int percent;
    bool external;
    bool querying;
} battery_estimate_t;

static inline int battery_percent_from_mv(int mv, int previous)
{
    if (mv < 2800 || mv > 4500)
    {
        return -1;
    }
    if (mv <= battery_curve_mv[0])
    {
        return 0;
    }
    if (mv >= battery_curve_mv[10])
    {
        return 100;
    }
    int step = 0;
    while (mv > battery_curve_mv[step + 1])
    {
        step++;
    }
    int span = battery_curve_mv[step + 1] - battery_curve_mv[step];
    int offset = mv - battery_curve_mv[step];
    int tenths = step * 100 + (offset * 100 + span / 2) / span;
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
    /* Avoid mixing voltages from opposite sides of a supply change. React
     * immediately in the bottom 5% and after recovering from a query load. */
    int low_mv = (battery_curve_mv[0] + battery_curve_mv[1]) / 2;
    bool reset = !state->filtered_mv || state->external != external ||
                 mv <= low_mv || state->filtered_mv <= low_mv ||
                 mv >= battery_curve_mv[10] || (state->querying && !querying && mv > state->filtered_mv);
    int filtered = mv;
    if (!reset)
    {
        int change = mv - state->filtered_mv;
        if (querying && !state->querying && change < 0)
        {
            /* Suppress one transient dip. A sustained load still converges. */
            filtered = state->filtered_mv;
        }
        else
        {
            /* Weight 30 s standby samples more heavily than 1 s active ones.
             * Round toward the sample so repeated equal readings converge. */
            int divisor = sampled_us - state->sampled_us >= 10000000 ? 2 : 4;
            int bias = change < 0 ? 1 - divisor : divisor - 1;
            filtered = state->filtered_mv + (change + bias) / divisor;
        }
    }
    int previous = reset ? -1 : state->percent;
    int percent = battery_percent_from_mv(filtered, previous);
    state->sampled_us = sampled_us;
    state->filtered_mv = percent < 0 ? 0 : filtered;
    state->percent = percent;
    state->external = external;
    state->querying = querying;
}
