#pragma once
#include <stdint.h>
#define ESP_MAC_WIFI_STA 0
static inline int esp_read_mac(uint8_t *mac,int kind){(void)kind;for(int i=0;i<6;i++)mac[i]=i;return 0;}

