#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "bootloader_flash_config.h"
#include "bootloader_flash_priv.h"
#include "esp_rom_spiflash.h"

esp_rom_spiflash_chip_t g_rom_flashchip;
void bootloader_after_init(void);

#define MIB16 0x01000000U
#define MIB32 0x02000000U
#define UNKNOWN_VENDOR_ID 0xAA3019U

static uint32_t size_after_hook;
static uint32_t size_set_calls;
static uint32_t sfdp_read_calls;
static bool octal_mode;
static uint32_t sfdp_words[128];
static unsigned int test_count;

void bootloader_flash_update_size(uint32_t size)
{
    size_after_hook = size;
    size_set_calls++;
}

bool bootloader_flash_is_octal_mode_enabled(void)
{
    return octal_mode;
}

uint32_t bootloader_flash_read_sfdp(uint32_t address, unsigned int bytes)
{
    assert(bytes == 4 && address % 4 == 0 && address / 4 < 128);
    sfdp_read_calls++;
    return sfdp_words[address / 4];
}

static void make_uniform_sfdp(void)
{
    void *initialized_words = memset(sfdp_words, 0xFF, sizeof(sfdp_words));
    assert(initialized_words == sfdp_words);
    sfdp_words[0x00 / 4] = 0x50444653; /* SFDP */
    sfdp_words[0x04 / 4] = 0xFF010106; /* SFDP 1.6, one additional table. */
    sfdp_words[0x08 / 4] = 0x10010600; /* BFPT 1.6, 16 DWORDs. */
    sfdp_words[0x0C / 4] = 0xFF000020; /* BFPT address. */
    sfdp_words[0x10 / 4] = 0x02010184; /* 4BAIT 1.1, two DWORDs. */
    sfdp_words[0x14 / 4] = 0xFF000060; /* 4BAIT address. */
    sfdp_words[0x24 / 4] = 0x0FFFFFFF; /* BFPT 32 MiB density. */
    sfdp_words[0x3C / 4] = 0xD810200C; /* BFPT 4 KiB type 1, 64 KiB type 2. */
    sfdp_words[0x40 / 4] = 0x00000000; /* Unused erase types 3 and 4. */
    sfdp_words[0x60 / 4] = 0x00000660; /* 4BAIT QIO, page program and types 1 & 2. */
    sfdp_words[0x64 / 4] = 0xFFFFDC21; /* 4BAIT erase opcodes 21h and DCh. */
}

static void check_hook(uint32_t jedec_id, uint32_t expected_size, bool expect_sfdp)
{
    g_rom_flashchip.device_id = jedec_id;
    size_after_hook = 0;
    size_set_calls = 0;
    sfdp_read_calls = 0;
    bootloader_after_init();
    assert(size_after_hook == expected_size);
    assert(size_set_calls == 1);
    assert((sfdp_read_calls != 0) == expect_sfdp);
    test_count++;
}

int main(void)
{
    check_hook(0xEF4018U, MIB16, false);
    check_hook(0xC84018U, MIB16, false);
    check_hook(0xEF4019U, MIB16, true);
    check_hook(0xEF7019U, MIB32, false);
    check_hook(0xC84019U, MIB32, false);
    check_hook(0xEF4020U, MIB16, false);
    check_hook(0xC84017U, MIB16, false);
    check_hook(0x000000U, MIB16, false);
    check_hook(0xFFFFFFU, MIB16, false);
    check_hook(0x004019U, MIB16, false);
    check_hook(0xFF4019U, MIB16, false);
    check_hook(0x7F4019U, MIB16, false);

    octal_mode = true;
    check_hook(0xEF4019U, MIB16, false);
    octal_mode = false;

    check_hook(UNKNOWN_VENDOR_ID, MIB16, true);
    make_uniform_sfdp();
    check_hook(UNKNOWN_VENDOR_ID, MIB32, true);
    sfdp_words[0x24 / 4] = 0x8000001C;
    check_hook(UNKNOWN_VENDOR_ID, MIB32, true);
    sfdp_words[0x24 / 4] = 0x07FFFFFF;
    check_hook(UNKNOWN_VENDOR_ID, MIB16, true);

    const struct
    {
        uint32_t address;
        uint32_t value;
    } bad_cases[] =
    {
        {0x04, 0xFF010206}, /* Unsupported SFDP major. */
        {0x08, 0x08010600}, /* Short BFPT. */
        {0x10, 0x01010184}, /* Short 4BAIT. */
        {0x14, 0xFF000014}, /* 4BAIT overlaps headers. */
        {0x14, 0xFFFFFFFC}, /* 4BAIT extent wraps the SFDP address. */
        {0x3C, 0xD810200F}, /* Correct opcode paired with the wrong erase geometry. */
        {0x60, 0x00000640}, /* Missing 4-byte QIO. */
        {0x60, 0x00000620}, /* Missing 4-byte single-I/O page program. */
        {0x60, 0x00000260}, /* Missing erase type 2 support. */
        {0x64, 0xFFFFDC20}, /* Wrong high sector erase opcode. */
        {0x64, 0xFFFFD821}, /* Wrong high block erase opcode. */
        {0x10, 0x02010181}  /* Sector map detected. */
    };

    for (size_t index = 0; index < sizeof(bad_cases) / sizeof(bad_cases[0]); ++index)
    {
        make_uniform_sfdp();
        sfdp_words[bad_cases[index].address / 4] = bad_cases[index].value;
        check_hook(UNKNOWN_VENDOR_ID, MIB16, true);
    }

    make_uniform_sfdp();
    sfdp_words[0x3C / 4] = 0;
    sfdp_words[0x40 / 4] = 0x200CD810;
    sfdp_words[0x60 / 4] = 0x00001860;
    sfdp_words[0x64 / 4] = 0x21DCFFFF;
    check_hook(UNKNOWN_VENDOR_ID, MIB32, true);
    make_uniform_sfdp();
    check_hook(0xEF4019U, MIB32, true);
    sfdp_words[0x04 / 4] = 0xFF000105; /* Earlier SFDP layout has only BFPT. */
    sfdp_words[0x08 / 4] = 0x10010500; /* JESD216A BFPT for W25Q256JV. */
    check_hook(0xEF4019U, MIB32, true);
    check_hook(UNKNOWN_VENDOR_ID, MIB16, true);
    sfdp_words[0x08 / 4] = 0x09010000; /* First-edition BFPT for W25Q256FV. */
    check_hook(0xEF4019U, MIB16, true);
    make_uniform_sfdp();
    sfdp_words[0x08 / 4] = 0x10010500;
    sfdp_words[0x10 / 4] = 0x01010184; /* Advertised but malformed 4BAIT. */
    check_hook(0xEF4019U, MIB16, true);
    int output_length = printf("%u flash capacity cases passed.\n", test_count);
    return output_length < 0 ? 1 : 0;
}
