#include "ui_events.h"
#include <stdatomic.h>

typedef void (*wake_handler_t)(void);
static _Atomic(wake_handler_t) s_wake;
static atomic_uint s_pending;

void ui_events_wake(void)
{
    /* A policy-only wake does not enqueue an LVGL data event. */
    wake_handler_t wake = atomic_load(&s_wake);
    if (wake)
    {
        wake();
    }
}

void ui_events_post(unsigned flags)
{
    unsigned previous = atomic_fetch_or(&s_pending, flags);
    if ((previous & flags) != flags)
    {
        ui_events_wake();
    }
}

unsigned ui_events_take(void)
{
    unsigned flags = atomic_exchange(&s_pending, 0);
    return flags;
}

void ui_events_set_wake_handler(void (*wake)(void))
{
    atomic_store(&s_wake, wake);
    unsigned pending = atomic_load(&s_pending);
    if (wake && pending)
    {
        wake();
    }
}
