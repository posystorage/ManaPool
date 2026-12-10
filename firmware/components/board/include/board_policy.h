#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <limits.h>

/* Shared by target code and host tests. */
static inline bool board_key_level_pressed(unsigned button, int level)
{
    return button == 2 ? level != 0 : button < 2 && level == 0;
}
static inline int board_scaled_mv(int pin_mv, int num, int den, int gain_ppm, int offset_mv)
{
    if (pin_mv < 0 || num <= 0 || den <= 0 || gain_ppm <= 0) return -1;
    int64_t value = ((int64_t)pin_mv * num * gain_ppm) / ((int64_t)den * 1000000) + offset_mv;
    if(value<0)value=0; /* Calibrated offset can put an absent input slightly below zero. */
    return value <= INT_MAX ? (int)value : -1;
}
static inline bool board_vbus_hysteresis(bool was_present, bool valid, int mv, int on, int off)
{
    if (!valid || mv < 0 || on <= off) return false;
    return was_present ? mv > off : mv >= on;
}
