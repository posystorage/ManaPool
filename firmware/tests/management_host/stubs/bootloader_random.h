#pragma once
/* Host esp_fill_random uses CNG; no device ADC exists in this adapter. */
static inline void bootloader_random_enable(void){}
static inline void bootloader_random_disable(void){}
