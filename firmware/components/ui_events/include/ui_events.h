#pragma once

enum
{
    UI_EVENT_INPUT = 1u << 0,
    UI_EVENT_DATA = 1u << 1,
    UI_EVENT_BATTERY = 1u << 2,
};

/* Producers call from task context after publishing their own data. */
void ui_events_post(unsigned flags);
/* The single display task consumes coalesced notifications. */
unsigned ui_events_take(void);
void ui_events_set_wake_handler(void (*wake)(void));
