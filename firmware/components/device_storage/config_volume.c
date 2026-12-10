#include "config_volume.h"
#include "diskio_impl.h"
#include "diskio_wl.h"
#include "esp_flash.h"
#include "esp_log.h"
#include "esp_partition.h"
#include "esp_vfs_fat.h"
#include "nvs.h"
#include <stdlib.h>

static const char *TAG = "config_volume";
static const char *s_label = "storage";
static const char *s_namespace = "aqm_cfg";
static const char *s_layout_key = "init_layout";

enum
{
    CONFIG_PARTITION_OFFSET = 0xF20000,
    FLASH_SIZE_16_MIB = 0x1000000,
    FLASH_SIZE_32_MIB = 0x2000000,
    CONFIG_PARTITION_16_MIB_BOARD = FLASH_SIZE_16_MIB - CONFIG_PARTITION_OFFSET,
    CONFIG_PARTITION_32_MIB_BOARD = FLASH_SIZE_32_MIB - CONFIG_PARTITION_OFFSET,
};

bool config_volume_extended(uint32_t physical_size, uint32_t partition_size)
{
    return physical_size == FLASH_SIZE_32_MIB && partition_size == CONFIG_PARTITION_32_MIB_BOARD;
}

uint32_t config_volume_standard_partition_size(void)
{
    return CONFIG_PARTITION_16_MIB_BOARD;
}

/* Values stored in NVS. Keep them stable across firmware versions. */
enum
{
    CONFIG_PHASE_NONE = 0,
    CONFIG_PHASE_INITIALIZING = 1,
    CONFIG_PHASE_COMPLETE = 2,
    CONFIG_PHASE_REBUILDING = 3,
};

static bool valid_phase(uint8_t phase)
{
    return phase == CONFIG_PHASE_INITIALIZING || phase == CONFIG_PHASE_COMPLETE ||
           phase == CONFIG_PHASE_REBUILDING;
}

static bool valid_partition_size(uint32_t size)
{
    return size == CONFIG_PARTITION_16_MIB_BOARD || size == CONFIG_PARTITION_32_MIB_BOARD;
}

static esp_err_t read_init_layout(uint8_t *phase, uint32_t *partition_size)
{
    *phase = CONFIG_PHASE_NONE;
    *partition_size = 0;
    nvs_handle_t handle;
    esp_err_t ret = nvs_open(s_namespace, NVS_READONLY, &handle);
    if (ret == ESP_ERR_NVS_NOT_FOUND)
    {
        return ESP_OK;
    }
    if (ret != ESP_OK)
    {
        return ret;
    }
    uint32_t layout = 0;
    ret = nvs_get_u32(handle, s_layout_key, &layout);
    nvs_close(handle);
    if (ret == ESP_ERR_NVS_NOT_FOUND)
    {
        return ESP_OK;
    }
    if (ret == ESP_OK)
    {
        *phase = (uint8_t)layout;
        *partition_size = layout & ~UINT32_C(0xff);
        bool phase_valid = valid_phase(*phase);
        bool size_valid = valid_partition_size(*partition_size);
        if (!phase_valid || !size_valid)
        {
            return ESP_ERR_INVALID_STATE;
        }
    }
    return ret;
}

static esp_err_t write_init_layout(uint8_t phase, uint32_t partition_size)
{
    nvs_handle_t handle;
    esp_err_t ret = nvs_open(s_namespace, NVS_READWRITE, &handle);
    if (ret != ESP_OK)
    {
        return ret;
    }
    /* Keep the phase and sector-aligned geometry in a single NVS value. */
    uint32_t layout = partition_size | phase;
    ret = nvs_set_u32(handle, s_layout_key, layout);
    if (ret == ESP_OK)
    {
        ret = nvs_commit(handle);
    }
    nvs_close(handle);
    return ret;
}

static esp_err_t get_config_partition(uint32_t physical_size, uint32_t saved_size,
                                      const esp_partition_t **partition)
{
    uint32_t accessible_size = 0;
    esp_err_t ret = esp_flash_get_size(NULL, &accessible_size);
    if (ret != ESP_OK)
    {
        return ret;
    }
    if (accessible_size < FLASH_SIZE_16_MIB ||
        (physical_size != 0 && physical_size < FLASH_SIZE_16_MIB))
    {
        return ESP_ERR_INVALID_SIZE;
    }
    uint32_t max_size = CONFIG_PARTITION_16_MIB_BOARD;
    if (physical_size == FLASH_SIZE_32_MIB && accessible_size >= FLASH_SIZE_32_MIB)
    {
        max_size = CONFIG_PARTITION_32_MIB_BOARD;
    }
    if (saved_size > max_size)
    {
        return ESP_ERR_INVALID_SIZE;
    }

    /* Keep the registry entry across mount retries and USB restarts. */
    *partition = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_FAT, s_label);
    if (*partition != NULL)
    {
        const esp_partition_t *existing = *partition;
        bool size_valid = valid_partition_size(existing->size);
        if (existing->address != CONFIG_PARTITION_OFFSET || existing->readonly || !size_valid ||
            existing->size > max_size || (saved_size != 0 && existing->size != saved_size))
        {
            return ESP_ERR_INVALID_STATE;
        }
        return ESP_OK;
    }
    uint32_t size = saved_size != 0 ? saved_size : max_size;
    ret = esp_partition_register_external(NULL, CONFIG_PARTITION_OFFSET, size, s_label,
                                          ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_FAT, partition);
    return ret;
}

static esp_err_t inspect_partition(const esp_partition_t *partition, bool rebuild, bool *erased)
{
    uint8_t block[1024];
    *erased = true;
    for (size_t offset = 0; offset < partition->size; offset += sizeof(block))
    {
        size_t bytes = partition->size - offset;
        if (bytes > sizeof(block))
        {
            bytes = sizeof(block);
        }
        esp_err_t ret = esp_partition_read_raw(partition, offset, block, bytes);
        if (ret != ESP_OK)
        {
            return ret;
        }
        if (*erased)
        {
            for (size_t i = 0; i < bytes; ++i)
            {
                if (block[i] != 0xff)
                {
                    *erased = false;
                    if (!rebuild)
                    {
                        return ESP_OK;
                    }
                    break;
                }
            }
        }
    }
    return ESP_OK;
}

static esp_err_t probe_existing(const esp_partition_t *partition, bool *damaged)
{
    *damaged = false;
    /* A normal WL mount can rewrite both state sectors when they are invalid,
     * even when FatFs formatting is disabled. Block writes during diagnosis. */
    esp_partition_t readonly = *partition;
    readonly.readonly = true;
    wl_handle_t handle = WL_INVALID_HANDLE;
    esp_err_t ret = wl_mount(&readonly, &handle);
    if (ret != ESP_OK)
    {
        *damaged = ret == ESP_ERR_NOT_ALLOWED;
        return ret;
    }

    BYTE drive = FF_DRV_NOT_USED;
    ret = ff_diskio_get_drive(&drive);
    if (ret == ESP_OK)
    {
        FATFS *fs = calloc(1, sizeof(*fs));
        if (!fs)
        {
            ret = ESP_ERR_NO_MEM;
        }
        else
        {
            ret = ff_diskio_register_wl_partition(drive, handle);
            if (ret == ESP_OK)
            {
                const char path[] = {(char)('0' + drive), ':', '\0'};
                FRESULT mounted = f_mount(fs, path, 1);
                FRESULT unmounted = f_mount(NULL, path, 0);
                ff_diskio_unregister(drive);
                ff_diskio_clear_pdrv_wl(handle);
                if (mounted != FR_OK || unmounted != FR_OK)
                {
                    *damaged = mounted == FR_NO_FILESYSTEM;
                    ret = ESP_FAIL;
                }
            }
            free(fs);
        }
    }
    esp_err_t closed = wl_unmount(handle);
    if (ret == ESP_OK && closed != ESP_ERR_NOT_ALLOWED)
    {
        ret = closed;
    }
    return ret;
}

static esp_err_t mount_flash(bool initialize, wl_handle_t *handle)
{
    const esp_vfs_fat_mount_config_t config = {
        .format_if_mount_failed = initialize,
        .max_files = 8,
        .allocation_unit_size = 4096,
    };
    wl_handle_t mounted = WL_INVALID_HANDLE;
    esp_err_t ret = esp_vfs_fat_spiflash_mount_rw_wl(CONFIG_VOLUME_PATH, s_label, &config, &mounted);
    if (ret == ESP_OK)
    {
        *handle = mounted;
    }
    else if (mounted != WL_INVALID_HANDLE)
    {
        /* IDF can leave the WL handle allocated after a FAT/VFS mount failure. */
        esp_err_t closed = wl_unmount(mounted);
        if (closed != ESP_OK && closed != ESP_ERR_NOT_FOUND)
        {
            const char *error = esp_err_to_name(closed);
            ESP_LOGW(TAG, "Could not release configuration volume driver: %s", error);
        }
    }
    return ret;
}

static esp_err_t finish_initialization(const esp_partition_t *partition, bool erase,
                                       wl_handle_t *handle, device_config_state_t *state)
{
    *state = DEVICE_CONFIG_INITIALIZATION_PENDING;
    if (erase)
    {
        /* An interrupted mkfs can leave a mountable boot sector before the
         * FAT and root directory are complete. Start the authorized work over. */
        esp_err_t erased = esp_partition_erase_range(partition, 0, partition->size);
        if (erased != ESP_OK)
        {
            return erased;
        }
    }
    wl_handle_t mounted = WL_INVALID_HANDLE;
    esp_err_t ret = mount_flash(true, &mounted);
    if (ret != ESP_OK)
    {
        return ret;
    }
    ret = write_init_layout(CONFIG_PHASE_COMPLETE, partition->size);
    if (ret == ESP_OK)
    {
        /* Publish the filesystem only after further automatic erases are disabled. */
        *handle = mounted;
        *state = DEVICE_CONFIG_READY;
    }
    else
    {
        esp_err_t closed = config_volume_close(mounted);
        if (closed != ESP_OK)
        {
            const char *error = esp_err_to_name(closed);
            ESP_LOGW(TAG, "Could not close uncommitted configuration volume: %s", error);
        }
    }
    return ret;
}

esp_err_t config_volume_open(wl_handle_t *handle, device_config_state_t *state, bool rebuild,
                             uint32_t expected_partition_size,
                             uint32_t *physical_size, uint32_t *partition_size)
{
    *state = DEVICE_CONFIG_UNAVAILABLE;
    *physical_size = 0;
    *partition_size = 0;
    esp_err_t detected = esp_flash_get_physical_size(NULL, physical_size);
    if (detected != ESP_OK)
    {
        *physical_size = 0;
    }

    uint8_t phase;
    uint32_t saved_size;
    esp_err_t ret = read_init_layout(&phase, &saved_size);
    if (ret != ESP_OK)
    {
        return ret;
    }
    const esp_partition_t *partition = NULL;
    ret = get_config_partition(*physical_size, saved_size, &partition);
    if (ret != ESP_OK)
    {
        return ret;
    }
    *partition_size = partition->size;
    if (expected_partition_size != 0 && expected_partition_size != *partition_size)
    {
        *state = DEVICE_CONFIG_RESTART_REQUIRED;
        return ESP_ERR_INVALID_STATE;
    }

    if (phase == CONFIG_PHASE_INITIALIZING || phase == CONFIG_PHASE_REBUILDING)
    {
        *state = DEVICE_CONFIG_INITIALIZATION_PENDING;
        if (rebuild)
        {
            return ESP_ERR_INVALID_STATE;
        }
        ret = finish_initialization(partition, true, handle, state);
        return ret;
    }

    bool erased;
    ret = inspect_partition(partition, rebuild, &erased);
    if (ret != ESP_OK)
    {
        return ret;
    }
    if (erased && phase == CONFIG_PHASE_NONE)
    {
        if (rebuild)
        {
            return ESP_ERR_INVALID_STATE;
        }
        ret = write_init_layout(CONFIG_PHASE_INITIALIZING, partition->size);
        if (ret == ESP_OK)
        {
            ret = finish_initialization(partition, false, handle, state);
        }
        return ret;
    }

    bool damaged = erased;
    if (!erased)
    {
        ret = probe_existing(partition, &damaged);
    }
    if (!damaged)
    {
        if (ret != ESP_OK)
        {
            return ret;
        }
        ret = mount_flash(false, handle);
        if (ret != ESP_OK)
        {
            return ret;
        }
        *state = DEVICE_CONFIG_READY;
        if (phase == CONFIG_PHASE_NONE)
        {
            esp_err_t remembered = write_init_layout(CONFIG_PHASE_COMPLETE, partition->size);
            if (remembered != ESP_OK)
            {
                const char *error = esp_err_to_name(remembered);
                ESP_LOGW(TAG, "Could not record existing configuration volume: %s", error);
            }
        }
        if (rebuild)
        {
            return ESP_ERR_INVALID_STATE;
        }
        return ESP_OK;
    }

    *state = DEVICE_CONFIG_RECOVERY_REQUIRED;
    if (!rebuild)
    {
        return ESP_ERR_INVALID_STATE;
    }
    ret = write_init_layout(CONFIG_PHASE_REBUILDING, partition->size);
    if (ret == ESP_OK)
    {
        ret = finish_initialization(partition, true, handle, state);
    }
    return ret;
}

esp_err_t config_volume_close(wl_handle_t handle)
{
    esp_err_t ret = esp_vfs_fat_spiflash_unmount_rw_wl(CONFIG_VOLUME_PATH, handle);
    return ret;
}
