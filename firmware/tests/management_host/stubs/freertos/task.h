#pragma once
#include "FreeRTOS.h"
#define pdPASS 1
static inline void vTaskDelay(unsigned ms){(void)ms;}
/* The integration test drives the real worker's run() deterministically. */
static inline int xTaskCreate(void (*fn)(void *),const char *name,unsigned stack,void *arg,unsigned priority,void *out){(void)fn;(void)name;(void)stack;(void)arg;(void)priority;(void)out;return pdPASS;}
