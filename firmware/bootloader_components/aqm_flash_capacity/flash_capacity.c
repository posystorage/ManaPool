#include <inttypes.h>
#include <stdbool.h>
#include <stdint.h>

#include "bootloader_flash_config.h"
#include "bootloader_flash_priv.h"
#include "esp_log.h"
#include "esp_rom_spiflash.h"
#include "sdkconfig.h"

#if !defined(CONFIG_ESPTOOLPY_FLASHSIZE_16MB) || !defined(CONFIG_ESPTOOLPY_FLASHMODE_QIO) || \
    defined(CONFIG_ESPTOOLPY_OCT_FLASH) || defined(CONFIG_SPI_FLASH_SIZE_OVERRIDE) || defined(CONFIG_SPI_FLASH_ROM_IMPL)
#error "Dynamic flash sizing requires a 16 MiB image header and the ESP-IDF QIO driver without the app size override"
#endif

#define AQM_FLASH_SIZE_16_MIB 0x01000000U
#define AQM_FLASH_SIZE_32_MIB 0x02000000U
#define SFDP_SIGNATURE 0x50444653U
#define SFDP_BFPT_ID 0xFF00U
#define SFDP_SECTOR_MAP_ID 0xFF81U
#define SFDP_4BAIT_ID 0xFF84U
#define SFDP_4BAIT_QIO_PAGE_PROGRAM ((1U << 5) | (1U << 6))

ESP_LOG_ATTR_TAG(TAG, "aqm_flash");

static bool sfdp_supports_high_address(uint32_t jedec_id)
{
    uint32_t signature = bootloader_flash_read_sfdp(0, 4);
    if (signature != SFDP_SIGNATURE)
    {
        return false;
    }

    uint32_t version_and_count = bootloader_flash_read_sfdp(4, 4);
    if (((version_and_count >> 8) & 0xFFU) != 1U)
    {
        return false;
    }

    uint32_t parameter_count = ((version_and_count >> 16) & 0xFFU) + 1U;
    uint32_t headers_end = 8U + 8U * parameter_count;
    uint32_t bfpt_address = 0;
    uint8_t bfpt_minor_version = 0;
    uint32_t instructions_address = 0;
    bool has_4bait_header = false;

    for (uint32_t header_address = 8U; header_address < headers_end; header_address += 8U)
    {
        uint32_t descriptor = bootloader_flash_read_sfdp(header_address, 4);
        uint32_t pointer_and_id = bootloader_flash_read_sfdp(header_address + 4U, 4);
        uint32_t parameter_id = ((pointer_and_id >> 24) << 8) | (descriptor & 0xFFU);
        uint32_t table_address = pointer_and_id & 0xFFFFFFU;
        uint32_t table_words = descriptor >> 24;

        if (parameter_id == SFDP_SECTOR_MAP_ID)
        {
            /* The IDF driver uses uniform erase sizes without consulting a sector map. */
            return false;
        }

        has_4bait_header = has_4bait_header || parameter_id == SFDP_4BAIT_ID;
        if (((descriptor >> 16) & 0xFFU) != 1U || table_address < headers_end ||
            table_words * 4U > 0x1000000U - table_address)
        {
            continue;
        }

        if (parameter_id == SFDP_BFPT_ID && table_words >= 9U)
        {
            bfpt_address = table_address;
            bfpt_minor_version = (descriptor >> 8) & 0xFFU;
        }
        else if (parameter_id == SFDP_4BAIT_ID && table_words >= 2U)
        {
            instructions_address = table_address;
        }
    }

    if (bfpt_address == 0U)
    {
        return false;
    }

    uint32_t density = bootloader_flash_read_sfdp(bfpt_address + 4U, 4);
    if (density != AQM_FLASH_SIZE_32_MIB * 8U - 1U && density != 0x8000001CU)
    {
        return false;
    }

    if (instructions_address == 0U)
    {
        /* W25Q256JV and W25Q256FV share EF4019. For parts without 4BAIT,
         * the JESD216A BFPT identifies the JV with dedicated 4-byte commands. */
        return !has_4bait_header && jedec_id == 0xEF4019U && bfpt_minor_version == 5U;
    }

    uint32_t instruction_support = bootloader_flash_read_sfdp(instructions_address, 4);
    if ((instruction_support & SFDP_4BAIT_QIO_PAGE_PROGRAM) != SFDP_4BAIT_QIO_PAGE_PROGRAM)
    {
        return false;
    }

    uint32_t erase_opcodes = bootloader_flash_read_sfdp(instructions_address + 4U, 4);
    uint32_t erase_types_1_2 = bootloader_flash_read_sfdp(bfpt_address + 28U, 4);
    uint32_t erase_types_3_4 = bootloader_flash_read_sfdp(bfpt_address + 32U, 4);
    uint32_t erase_geometry[] = {erase_types_1_2, erase_types_3_4};
    bool sector_erase = false;
    bool block_erase = false;

    /* The 4BAIT support bits and opcodes index BFPT erase types 1 to 4. */
    for (uint32_t type = 0; type < 4U; ++type)
    {
        if ((instruction_support & (1U << (9U + type))) == 0)
        {
            continue;
        }

        uint8_t size_exponent = (erase_geometry[type / 2U] >> (16U * (type % 2U))) & 0xFFU;
        uint8_t opcode = (erase_opcodes >> (8U * type)) & 0xFFU;
        sector_erase = sector_erase || (size_exponent == 12U && opcode == 0x21U);
        block_erase = block_erase || (size_exponent == 16U && opcode == 0xDCU);
    }

    return sector_erase && block_erase;
}

/* ESP-IDF uses this symbol to link the object that implements the weak hook. */
void bootloader_hooks_include(void)
{
}

void bootloader_after_init(void)
{
    /* ESP-IDF has already read JEDEC RDID and applied the image header size. */
    uint32_t jedec_id = g_rom_flashchip.device_id;
    uint8_t manufacturer = (jedec_id >> 16) & 0xFFU;
    uint8_t density = jedec_id & 0xFFU;
    uint32_t flash_size = AQM_FLASH_SIZE_16_MIB;

    /* 0x7F is a JEDEC continuation byte. Its density is outside this three-byte ID. */
    if (manufacturer == 0x00U || manufacturer == 0x7FU || manufacturer == 0xFFU ||
        (density != 0x18U && density != 0x19U))
    {
        ESP_LOGW(TAG, "Unrecognized JEDEC ID 0x%06" PRIx32 ", using 16 MiB", jedec_id);
    }
    else if (density == 0x19U)
    {
        bool octal_mode = bootloader_flash_is_octal_mode_enabled();
        /* W25Q256JV DTR and GD25Q256 use the high-address commands in the IDF QIO driver. */
        bool supports_high_address = false;
        if (!octal_mode)
        {
            supports_high_address = jedec_id == 0xEF7019U || jedec_id == 0xC84019U;
            if (!supports_high_address)
            {
                supports_high_address = sfdp_supports_high_address(jedec_id);
            }
        }

        if (supports_high_address)
        {
            flash_size = AQM_FLASH_SIZE_32_MIB;
        }
        else
        {
            ESP_LOGW(TAG, "JEDEC ID 0x%06" PRIx32 " has no confirmed 4-byte QIO commands, using 16 MiB", jedec_id);
        }
    }

    bootloader_flash_update_size(flash_size);
    ESP_LOGI(TAG, "JEDEC ID 0x%06" PRIx32 ", flash address limit %" PRIu32 " MiB",
             jedec_id, flash_size / (1024U * 1024U));
}
