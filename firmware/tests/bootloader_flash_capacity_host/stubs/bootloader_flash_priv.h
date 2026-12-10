#pragma once

#include <stdbool.h>
#include <stdint.h>

bool bootloader_flash_is_octal_mode_enabled(void);
uint32_t bootloader_flash_read_sfdp(uint32_t address, unsigned int bytes);
