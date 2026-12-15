#pragma once
#include <stdbool.h>
#include "esp_err.h"
typedef enum
{
    POWER_STAGE_NONE,
    POWER_STAGE_INPUT,
    POWER_STAGE_QUERY,
    POWER_STAGE_NETWORK,
    POWER_STAGE_AUDIO,
    POWER_STAGE_TOUCH,
    POWER_STAGE_I2C,
    POWER_STAGE_DISPLAY,
    POWER_STAGE_STORAGE,
    POWER_STAGE_SLEEP,
    POWER_STAGE_USB_RESTORE,
    POWER_STAGE_DISPLAY_RESTORE,
    POWER_STAGE_TOUCH_RESTORE
} power_control_stage_t;
/* Coordinates the peripheral barriers before entering deep-sleep shutdown. */
esp_err_t power_control_request_shutdown(void);
/* Before networking, then on battery changes in the UI task. */
bool power_control_low_candidate(void);
void power_control_boot_check(void);
void power_control_check_battery(void);
bool power_control_low_warning(void);
bool power_control_busy(void);
power_control_stage_t power_control_last_stage(void);

typedef struct
{
    bool known, standby, updating, vbus;
} power_idle_policy_t;

/* Applies the online idle policy and reports whether background work is active. */
bool power_control_update_idle(power_idle_policy_t *policy, bool standby);
