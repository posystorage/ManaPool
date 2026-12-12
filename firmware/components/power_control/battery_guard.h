#pragma once
#include "power_control.h"

bool battery_guard_confirm(void);
void battery_guard_recover(void);
bool battery_guard_still_low(void);
void battery_guard_boot_message(void);
