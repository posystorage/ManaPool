#pragma once
#include <stdint.h>

typedef struct
{
    uint32_t seconds;
    uint32_t tail_seconds;
    uint16_t start_mv;
    uint16_t end_mv;
} battery_run_t;
