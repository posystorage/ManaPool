#pragma once
#include <stdbool.h>
#define SNTP_OPMODE_POLL 0
static bool test_sntp;
static inline bool esp_sntp_enabled(void){return test_sntp;}
static inline void esp_sntp_setoperatingmode(int mode){(void)mode;}
static inline void esp_sntp_setservername(int index,const char *name){(void)index;(void)name;}
static inline void esp_sntp_init(void){test_sntp=true;}
static inline bool esp_sntp_restart(void)
{
    return test_sntp;
}
struct timeval;
static inline void esp_sntp_set_time_sync_notification_cb(void (*callback)(struct timeval *)){(void)callback;}
