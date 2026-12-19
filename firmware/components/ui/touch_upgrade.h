#pragma once

#include <stdbool.h>

typedef enum
{
    TOUCH_UPGRADE_OK,
    TOUCH_UPGRADE_BUSY,
    TOUCH_UPGRADE_SUPPLY,
    TOUCH_UPGRADE_IDENTITY,
    TOUCH_UPGRADE_READ,
    TOUCH_UPGRADE_MISMATCH,
    TOUCH_UPGRADE_PROGRAM,
    TOUCH_UPGRADE_VERIFY,
    TOUCH_UPGRADE_RESTORE
} touch_upgrade_result_t;

bool touch_upgrade_supply_available(void);
/* Called exclusively by the device settings worker after local confirmation.
 * The UI owns the power/OTA reservation until it consumes the result. */
touch_upgrade_result_t touch_upgrade_run(void);
