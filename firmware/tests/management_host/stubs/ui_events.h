#pragma once

enum { UI_EVENT_DATA = 1u << 1 };
static inline void ui_events_post(unsigned flags)
{
    (void)flags;
}
