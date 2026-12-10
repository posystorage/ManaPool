#pragma once
#include <stdint.h>
typedef void *SemaphoreHandle_t;
static inline SemaphoreHandle_t xSemaphoreCreateMutex(void){return (void *)1;}
static inline SemaphoreHandle_t xSemaphoreCreateBinary(void){return (void *)2;}
static inline int xSemaphoreTake(SemaphoreHandle_t m,uint32_t ms){(void)m;(void)ms;return 1;}
static inline int xSemaphoreGive(SemaphoreHandle_t m){(void)m;return 1;}
static inline void vSemaphoreDelete(SemaphoreHandle_t m){(void)m;}

