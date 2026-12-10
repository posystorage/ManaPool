#pragma once

#include <stdint.h>

typedef struct
{
    uint32_t device_id;
} esp_rom_spiflash_chip_t;

extern esp_rom_spiflash_chip_t g_rom_flashchip;
