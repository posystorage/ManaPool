#include "sdcard.h"
#include "board_pins.h"
#include "diskio_impl.h"
#include "diskio_sdmmc.h"
#include "driver/sdmmc_host.h"
#include "esp_log.h"
#include "esp_vfs_fat.h"
#include "sdmmc_cmd.h"

static const char *TAG = "sdcard";
static sdmmc_card_t s_card;
static bool s_host_active, s_mounted;
static bool s_received_response, s_response_timeout;
static BYTE s_drive = FF_DRV_NOT_USED;

static esp_err_t probe_transaction(int slot, sdmmc_command_t *command)
{
    esp_err_t result = sdmmc_host_do_transaction(slot, command);
    if (command->flags & SCF_RSP_PRESENT)
    {
        esp_err_t response = result == ESP_OK ? command->error : result;
        if (response == ESP_OK || response == ESP_ERR_INVALID_CRC ||
            response == ESP_ERR_INVALID_RESPONSE)
        {
            s_received_response = true;
        }
        else if (response == ESP_ERR_TIMEOUT)
        {
            s_response_timeout = true;
        }
    }
    return result;
}

static esp_err_t stop_host(void)
{
    if (!s_host_active)
    {
        return ESP_OK;
    }
    esp_err_t result = sdmmc_host_deinit();
    if (result == ESP_OK)
    {
        s_host_active = false;
    }
    return result;
}

esp_err_t sdcard_probe(sdcard_probe_t *probe)
{
    *probe = SDCARD_PROBE_ERROR;
    if (s_host_active)
    {
        return ESP_ERR_INVALID_STATE;
    }
    sdmmc_host_t host = SDMMC_HOST_DEFAULT();
    host.do_transaction = probe_transaction;
    sdmmc_slot_config_t slot = SDMMC_SLOT_CONFIG_DEFAULT();
    slot.width = 4;
    slot.clk = BOARD_SD_CLK_GPIO;
    slot.cmd = BOARD_SD_CMD_GPIO;
    slot.d0 = BOARD_SD_D0_GPIO;
    slot.d1 = BOARD_SD_D1_GPIO;
    slot.d2 = BOARD_SD_D2_GPIO;
    slot.d3 = BOARD_SD_D3_GPIO;
    slot.cd = SDMMC_SLOT_NO_CD;
    slot.flags |= SDMMC_SLOT_FLAG_INTERNAL_PULLUP;

    esp_err_t result = sdmmc_host_init();
    if (result != ESP_OK)
    {
        return result;
    }
    s_host_active = true;
    result = sdmmc_host_init_slot(host.slot, &slot);
    if (result == ESP_OK)
    {
        s_received_response = false;
        s_response_timeout = false;
        result = sdmmc_card_init(&host, &s_card);
        s_card.host.do_transaction = sdmmc_host_do_transaction;
        if (result == ESP_OK || s_received_response)
        {
            *probe = SDCARD_PROBE_RESPONDED;
        }
        else if (s_response_timeout)
        {
            *probe = SDCARD_PROBE_NO_RESPONSE;
        }
    }
    if (result != ESP_OK)
    {
        esp_err_t stopped = stop_host();
        if (stopped != ESP_OK)
        {
            *probe = SDCARD_PROBE_ERROR;
            return stopped;
        }
    }
    return result;
}

esp_err_t sdcard_mount(void)
{
    BYTE drive;
    esp_err_t result = ff_diskio_get_drive(&drive);
    if (result != ESP_OK)
    {
        return result;
    }

    char logical_drive[3] = {(char)('0' + drive), ':', '\0'};
    const esp_vfs_fat_conf_t config = {
        .base_path = SDCARD_MOUNT_POINT,
        .fat_drive = logical_drive,
        .max_files = 4,
    };
    FATFS *fs = NULL;
    ff_diskio_register_sdmmc(drive, &s_card);
    result = esp_vfs_fat_register(&config, &fs);
    if (result != ESP_OK)
    {
        ff_diskio_unregister(drive);
        return result;
    }

    /* Register first so even a failed immediate mount can detach the FatFs object. */
    s_drive = drive;
    FRESULT mounted = f_mount(fs, logical_drive, 1);
    if (mounted != FR_OK)
    {
        ESP_LOGW(TAG, "FAT mount failed (%d)", mounted);
        return ESP_FAIL;
    }
    s_mounted = true;
    return ESP_OK;
}

bool sdcard_is_mounted(void)
{
    return s_mounted;
}

esp_err_t sdcard_capacity(uint64_t *total_bytes, uint64_t *free_bytes)
{
    /* Read our mounted drive directly. A free-cluster scan need not hold the
     * shared VFS lease or look through the VFS registry for /cfg. */
    char logical_drive[3] = {(char)('0' + s_drive), ':', '\0'};
    FATFS *fs = NULL;
    DWORD free_clusters;
    FRESULT result = f_getfree(logical_drive, &free_clusters, &fs);
    if (result != FR_OK)
    {
        ESP_LOGW(TAG, "FAT free-cluster read failed (%d)", result);
        return ESP_FAIL;
    }
#if FF_MAX_SS != FF_MIN_SS
    uint64_t cluster_bytes = (uint64_t)fs->csize * fs->ssize;
#else
    uint64_t cluster_bytes = (uint64_t)fs->csize * FF_MIN_SS;
#endif
    *total_bytes = (fs->n_fatent - 2) * cluster_bytes;
    *free_bytes = free_clusters * cluster_bytes;
    return ESP_OK;
}

esp_err_t sdcard_deinit_card(void)
{
    esp_err_t unregistered = ESP_OK;
    if (s_drive != FF_DRV_NOT_USED)
    {
        /* All file handles have closed under the SD lease, flushing their data. */
        char logical_drive[3] = {(char)('0' + s_drive), ':', '\0'};
        FRESULT detached = f_mount(NULL, logical_drive, 0);
        if (detached != FR_OK)
        {
            return ESP_FAIL;
        }
        s_mounted = false;
        unregistered = esp_vfs_fat_unregister_path(SDCARD_MOUNT_POINT);
        /* IDF 6 consumes the VFS context even if unregister reports an error. */
        ff_diskio_unregister(s_drive);
        s_drive = FF_DRV_NOT_USED;
    }
    esp_err_t stopped = stop_host();
    if (unregistered != ESP_OK)
    {
        return unregistered;
    }
    return stopped;
}
