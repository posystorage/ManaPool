#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

typedef struct
{
    bool enabled;
    uint32_t count;
    uint64_t total_us;
    uint32_t rejected;
    uint32_t last_wake_causes;
} board_light_sleep_stats_t;

/* Called from the UI task, after input processing. */
void board_cpu_set_standby(bool standby);
/* Keep CPU headroom for background queries. The query worker owns the sleep lock. */
void board_cpu_set_query_idle(void);
/* Published by the query worker, applied only by the UI policy owner. */
void board_cpu_request_bulk(bool enabled);
board_light_sleep_stats_t board_cpu_light_sleep_stats(void);
/* Called from the key worker, including after a latched GPIO wake pulse. */
bool board_cpu_take_gpio_wake(void);
/* One owner serializes acquisition and release for manual shutdown. */
esp_err_t board_cpu_shutdown_guard_acquire(void);
esp_err_t board_cpu_shutdown_guard_release(void);
