#pragma once
#include <stdbool.h>
#include <stdint.h>
typedef enum { BUS_WAIT, BUS_TOUCH, BUS_AUX, BUS_EXPIRE_AUX } bus_choice_t;
static inline bus_choice_t bus_choose(bool touch_queued, bool aux_pending,
    bool irq_pending, bool contact_down, bool touch_initializing,
    int64_t now, int64_t quiet_until, int64_t aux_deadline)
{
    if(aux_pending && now>=aux_deadline)return BUS_EXPIRE_AUX;
    if(touch_queued)return BUS_TOUCH;
    if(aux_pending && !irq_pending && !contact_down && !touch_initializing && now>=quiet_until)return BUS_AUX;
    return BUS_WAIT;
}
