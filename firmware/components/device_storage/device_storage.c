#include "device_storage.h"
#include "board.h"
#include "config_volume.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_vfs_fat.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "sdcard.h"
#include "ui_events.h"
#include "wear_levelling.h"
#include <stdatomic.h>

static const char *TAG = "device_storage";
static wl_handle_t s_wl_handle = WL_INVALID_HANDLE;
static _Atomic(device_config_state_t) s_config_state = DEVICE_CONFIG_UNAVAILABLE;
static atomic_uint_least32_t s_flash_physical_bytes, s_cfg_partition_bytes;
static atomic_uint_least32_t s_boot_partition_bytes;
static SemaphoreHandle_t s_storage_gate;
static atomic_bool s_storage_enabled;
static portMUX_TYPE s_repair_lock = portMUX_INITIALIZER_UNLOCKED;
static device_config_repair_t s_repair;
static bool s_rebuild;
static void (*s_repair_complete)(esp_err_t);

typedef enum
{
    SD_REQUEST_NONE,
    SD_REQUEST_DETECT,
    SD_REQUEST_EJECT,
} sd_request_t;

static SemaphoreHandle_t s_sd_gate;
static TaskHandle_t s_sd_worker;
static portMUX_TYPE s_sd_status_lock = portMUX_INITIALIZER_UNLOCKED;
static device_sd_status_t s_sd_status;
static sd_request_t s_sd_request;
static bool s_sd_boot_decided;

device_sd_status_t device_storage_sd_status(void)
{
    portENTER_CRITICAL(&s_sd_status_lock);
    device_sd_status_t status = s_sd_status;
    status.busy = s_sd_request != SD_REQUEST_NONE;
    portEXIT_CRITICAL(&s_sd_status_lock);
    return status;
}

static esp_err_t request_sd(sd_request_t request)
{
    esp_err_t result = ESP_ERR_INVALID_STATE;
    portENTER_CRITICAL(&s_sd_status_lock);
    bool enabled = atomic_load(&s_storage_enabled);
    bool mounted = s_sd_status.state == DEVICE_SD_MOUNTED;
    if (enabled && s_sd_worker && s_sd_request == SD_REQUEST_NONE &&
        ((request == SD_REQUEST_DETECT && !mounted) ||
         (request == SD_REQUEST_EJECT && mounted)))
    {
        s_sd_request = request;
        result = ESP_OK;
    }
    portEXIT_CRITICAL(&s_sd_status_lock);
    if (result == ESP_OK)
    {
        BaseType_t notified = xTaskNotifyGive(s_sd_worker);
        (void)notified;
    }
    return result;
}

esp_err_t device_storage_sd_request_detect(void)
{
    esp_err_t result = request_sd(SD_REQUEST_DETECT);
    return result;
}

esp_err_t device_storage_sd_request_eject(void)
{
    esp_err_t result = request_sd(SD_REQUEST_EJECT);
    return result;
}

static void finish_sd_request(device_sd_status_t status)
{
    portENTER_CRITICAL(&s_sd_status_lock);
    s_sd_status = status;
    s_sd_request = SD_REQUEST_NONE;
    portEXIT_CRITICAL(&s_sd_status_lock);
}

static esp_err_t change_sd_mount(bool mount)
{
    /* Disk allocation and VFS registration are shared with /cfg. SD protocol
     * probing and free-space scans only need the SD lease. */
    BaseType_t locked = xSemaphoreTakeRecursive(s_storage_gate, portMAX_DELAY);
    if (locked != pdTRUE)
    {
        return ESP_ERR_TIMEOUT;
    }
    esp_err_t result;
    if (mount)
    {
        result = sdcard_mount();
    }
    else
    {
        result = sdcard_deinit_card();
    }
    xSemaphoreGiveRecursive(s_storage_gate);
    return result;
}

static device_sd_status_t run_sd_request(sd_request_t request, device_sd_status_t previous)
{
    esp_err_t result = change_sd_mount(false);
    if (result != ESP_OK)
    {
        bool mounted = sdcard_is_mounted();
        if (!mounted)
        {
            previous = (device_sd_status_t){.state = DEVICE_SD_ERROR};
        }
        previous.error = result;
        return previous;
    }
    if (request == SD_REQUEST_EJECT)
    {
        return (device_sd_status_t){.state = DEVICE_SD_EJECTED};
    }

    sdcard_probe_t response;
    result = sdcard_probe(&response);
    if (result == ESP_OK)
    {
        result = change_sd_mount(true);
        if (result != ESP_OK)
        {
            esp_err_t stopped = change_sd_mount(false);
            if (stopped != ESP_OK)
            {
                return (device_sd_status_t){.state = DEVICE_SD_ERROR, .error = stopped};
            }
        }
    }
    if (result != ESP_OK)
    {
        device_sd_state_t state = DEVICE_SD_ERROR;
        if (response == SDCARD_PROBE_NO_RESPONSE)
        {
            state = DEVICE_SD_NO_RESPONSE;
        }
        else if (response == SDCARD_PROBE_RESPONDED)
        {
            state = DEVICE_SD_MOUNT_FAILED;
        }
        return (device_sd_status_t){.state = state, .error = result};
    }

    device_sd_status_t status = {.state = DEVICE_SD_MOUNTED};
    uint64_t total, free;
    result = sdcard_capacity(&total, &free);
    if (result == ESP_OK)
    {
        status.total_bytes = total;
        status.free_bytes = free;
        status.capacity_valid = true;
    }
    else
    {
        const char *error = esp_err_to_name(result);
        ESP_LOGW(TAG, "SD capacity unavailable: %s", error);
    }
    return status;
}

static void service_sd_request(void)
{
    BaseType_t locked = xSemaphoreTake(s_sd_gate, portMAX_DELAY);
    if (locked != pdTRUE)
    {
        return;
    }
    portENTER_CRITICAL(&s_sd_status_lock);
    sd_request_t request = s_sd_request;
    device_sd_status_t status = s_sd_status;
    portEXIT_CRITICAL(&s_sd_status_lock);
    if (request != SD_REQUEST_NONE)
    {
        status = run_sd_request(request, status);
        finish_sd_request(status);
        if (status.error != ESP_OK && status.state != DEVICE_SD_NO_RESPONSE)
        {
            const char *error = esp_err_to_name(status.error);
            ESP_LOGW(TAG, "SD operation failed: %s", error);
        }
    }
    xSemaphoreGive(s_sd_gate);
    if (request != SD_REQUEST_NONE)
    {
        ui_events_post(UI_EVENT_DATA);
    }
}

static void sd_worker(void *arg)
{
    (void)arg;
    for (;;)
    {
        uint32_t requests = ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        if (requests != 0)
        {
            service_sd_request();
        }
    }
}

/* Probe at most once per application boot. */
static void request_boot_sd_probe(void)
{
    if (s_sd_boot_decided)
    {
        return;
    }
    s_sd_boot_decided = true;
    bool deep_sleep = board_boot_from_deep_sleep();
    bool power_key = board_boot_from_power_key();
    if (!deep_sleep || power_key)
    {
        esp_err_t queued = device_storage_sd_request_detect();
        (void)queued;
    }
}
static esp_err_t open_config_volume(bool rebuild)
{
    device_config_state_t previous = atomic_load(&s_config_state);
    if (previous == DEVICE_CONFIG_RESTART_REQUIRED)
    {
        return ESP_ERR_INVALID_STATE;
    }
    device_config_state_t state;
    uint32_t physical_size, partition_size;
    uint32_t expected_size = atomic_load(&s_boot_partition_bytes);
    esp_err_t ret = config_volume_open(&s_wl_handle, &state, rebuild, expected_size,
                                      &physical_size, &partition_size);
    atomic_store(&s_flash_physical_bytes, physical_size);
    atomic_store(&s_cfg_partition_bytes, partition_size);
    atomic_store(&s_config_state, state);
    return ret;
}

static void init_storage(void)
{
    if (s_wl_handle == WL_INVALID_HANDLE)
    {
        esp_err_t ret = open_config_volume(false);
        if (ret != ESP_OK)
        {
            const char *error = esp_err_to_name(ret);
            ESP_LOGW(TAG, "Configuration volume unavailable: %s", error);
        }
    }
    atomic_store(&s_storage_enabled, true);
}

device_config_state_t device_storage_config_state(void)
{
    device_config_state_t state = atomic_load(&s_config_state);
    return state;
}

bool device_storage_config_select_boot_geometry(void)
{
    uint32_t physical_size = atomic_load(&s_flash_physical_bytes);
    uint32_t partition_size = atomic_load(&s_boot_partition_bytes);
    if (partition_size == 0)
    {
        partition_size = atomic_load(&s_cfg_partition_bytes);
        if (partition_size == 0)
        {
            partition_size = config_volume_standard_partition_size();
        }
        atomic_store(&s_boot_partition_bytes, partition_size);
    }
    bool extended = config_volume_extended(physical_size, partition_size);
    return extended;
}

device_config_capacity_t device_storage_config_capacity(void)
{
    device_config_capacity_t capacity = {0};
    capacity.flash_physical_bytes = atomic_load(&s_flash_physical_bytes);
    capacity.cfg_partition_bytes = atomic_load(&s_cfg_partition_bytes);
    esp_err_t acquired = device_storage_config_begin(0);
    if (acquired == ESP_OK)
    {
        uint64_t total, available;
        esp_err_t ret = esp_vfs_fat_info(CONFIG_VOLUME_PATH, &total, &available);
        device_storage_config_end();
        if (ret == ESP_OK)
        {
            capacity.cfg_total_bytes = total;
            capacity.cfg_free_bytes = available;
        }
    }
    return capacity;
}

static esp_err_t request_config_volume(bool rebuild)
{
    if (!s_storage_gate)
    {
        return ESP_ERR_INVALID_STATE;
    }
    const TickType_t timeout = pdMS_TO_TICKS(2000);
    BaseType_t locked = xSemaphoreTakeRecursive(s_storage_gate, timeout);
    if (locked != pdTRUE)
    {
        return ESP_ERR_TIMEOUT;
    }
    bool enabled = atomic_load(&s_storage_enabled);
    device_config_state_t state = device_storage_config_state();
    esp_err_t ret = ESP_ERR_INVALID_STATE;
    if (enabled && rebuild && state == DEVICE_CONFIG_RECOVERY_REQUIRED)
    {
        ret = open_config_volume(true);
    }
    else if (enabled && !rebuild)
    {
        if (s_wl_handle == WL_INVALID_HANDLE)
        {
            ret = open_config_volume(false);
        }
        else
        {
            ret = ESP_OK;
        }
    }
    BaseType_t released = xSemaphoreGiveRecursive(s_storage_gate);
    if (released != pdTRUE)
    {
        return ESP_ERR_INVALID_STATE;
    }
    return ret;
}

device_config_repair_t device_storage_config_repair_status(void)
{
    portENTER_CRITICAL(&s_repair_lock);
    device_config_repair_t status = s_repair;
    portEXIT_CRITICAL(&s_repair_lock);
    return status;
}

static void config_repair_worker(void *arg)
{
    (void)arg;
    portENTER_CRITICAL(&s_repair_lock);
    bool rebuild = s_rebuild;
    void (*complete)(esp_err_t) = s_repair_complete;
    portEXIT_CRITICAL(&s_repair_lock);

    esp_err_t result = request_config_volume(rebuild);
    if (complete)
    {
        complete(result);
    }
    portENTER_CRITICAL(&s_repair_lock);
    s_repair.result = result;
    s_repair.running = false;
    portEXIT_CRITICAL(&s_repair_lock);
    ui_events_post(UI_EVENT_DATA);
    vTaskDelete(NULL);
}

esp_err_t device_storage_config_repair_start(uint32_t job, bool rebuild, void (*complete)(esp_err_t))
{
    if (job == 0)
    {
        return ESP_ERR_INVALID_ARG;
    }
    portENTER_CRITICAL(&s_repair_lock);
    bool enabled = atomic_load(&s_storage_enabled);
    device_config_state_t state = atomic_load(&s_config_state);
    bool allowed = rebuild ? state == DEVICE_CONFIG_RECOVERY_REQUIRED : state == DEVICE_CONFIG_UNAVAILABLE;
    bool start = enabled && allowed && !s_repair.running && s_repair.job != job;
    if (start)
    {
        s_rebuild = rebuild;
        s_repair_complete = complete;
        s_repair = (device_config_repair_t){.job = job, .running = true};
    }
    portEXIT_CRITICAL(&s_repair_lock);
    if (!start)
    {
        return ESP_ERR_INVALID_STATE;
    }
    BaseType_t created = xTaskCreate(config_repair_worker, "config_repair", 6144, NULL, 2, NULL);
    if (created != pdPASS)
    {
        portENTER_CRITICAL(&s_repair_lock);
        s_repair.result = ESP_ERR_NO_MEM;
        s_repair.running = false;
        portEXIT_CRITICAL(&s_repair_lock);
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

static esp_err_t cleanup_storage(void)
{
    /* The caller holds the SD and shared storage leases, with requests disabled. */
    device_sd_status_t status = device_storage_sd_status();
    status.busy = false;
    esp_err_t sd = sdcard_deinit_card();
    bool mounted = sdcard_is_mounted();
    if (sd != ESP_OK)
    {
        if (!mounted)
        {
            status = (device_sd_status_t){.state = DEVICE_SD_ERROR};
        }
        status.error = sd;
    }
    else if (status.state == DEVICE_SD_MOUNTED)
    {
        status = (device_sd_status_t){.state = DEVICE_SD_UNCHECKED};
    }
    finish_sd_request(status);

    esp_err_t ret = ESP_OK;
    if (s_wl_handle != WL_INVALID_HANDLE)
    {
        ret = config_volume_close(s_wl_handle);
        s_wl_handle = WL_INVALID_HANDLE;
    }
    device_config_state_t state = atomic_load(&s_config_state);
    if (state != DEVICE_CONFIG_RESTART_REQUIRED)
    {
        atomic_store(&s_config_state, DEVICE_CONFIG_UNAVAILABLE);
    }
    if (ret == ESP_OK)
    {
        ret = sd;
    }
    return ret;
}
esp_err_t device_storage_init(void)
{
    if (!s_storage_gate)
    {
        s_storage_gate = xSemaphoreCreateRecursiveMutex();
    }
    if (!s_storage_gate)
    {
        return ESP_ERR_NO_MEM;
    }
    BaseType_t locked = xSemaphoreTakeRecursive(s_storage_gate, portMAX_DELAY);
    if (locked != pdTRUE)
    {
        return ESP_ERR_TIMEOUT;
    }
    init_storage();
    xSemaphoreGiveRecursive(s_storage_gate);

    if (!s_sd_gate)
    {
        s_sd_gate = xSemaphoreCreateMutex();
    }
    if (!s_sd_gate)
    {
        return ESP_ERR_NO_MEM;
    }
    if (!s_sd_worker)
    {
        BaseType_t started = xTaskCreate(sd_worker, "sd_storage", 4096, NULL, 2, &s_sd_worker);
        if (started != pdPASS)
        {
            return ESP_ERR_NO_MEM;
        }
    }
    request_boot_sd_probe();
    ui_events_post(UI_EVENT_DATA);
    return ESP_OK;
}

esp_err_t device_storage_stop(void)
{
    if (!s_storage_gate)
    {
        return ESP_OK;
    }
    /* The SD task always takes the SD lease before the shared filesystem lease. */
    if (s_sd_gate)
    {
        BaseType_t locked = xSemaphoreTake(s_sd_gate, pdMS_TO_TICKS(2500));
        if (locked != pdTRUE)
        {
            return ESP_ERR_TIMEOUT;
        }
    }

    esp_err_t result = ESP_ERR_TIMEOUT;
    BaseType_t locked = xSemaphoreTakeRecursive(s_storage_gate, pdMS_TO_TICKS(2500));
    if (locked == pdTRUE)
    {
        portENTER_CRITICAL(&s_repair_lock);
        bool repairing = s_repair.running;
        bool enabled = atomic_load(&s_storage_enabled);
        if (!repairing)
        {
            atomic_store(&s_storage_enabled, false);
        }
        portEXIT_CRITICAL(&s_repair_lock);
        if (repairing)
        {
            result = ESP_ERR_INVALID_STATE;
        }
        else
        {
            result = cleanup_storage();
            if (result != ESP_OK)
            {
                atomic_store(&s_storage_enabled, enabled);
            }
        }
        xSemaphoreGiveRecursive(s_storage_gate);
    }
    if (s_sd_gate)
    {
        xSemaphoreGive(s_sd_gate);
    }
    return result;
}

esp_err_t device_storage_config_begin(uint32_t timeout_ms)
{
    if (!s_storage_gate)
    {
        return ESP_ERR_INVALID_STATE;
    }
    device_config_repair_t repair = device_storage_config_repair_status();
    if (repair.running)
    {
        return ESP_ERR_INVALID_STATE;
    }
    BaseType_t locked = xSemaphoreTakeRecursive(s_storage_gate, pdMS_TO_TICKS(timeout_ms));
    if (locked != pdTRUE)
    {
        return ESP_ERR_TIMEOUT;
    }
    bool enabled = atomic_load(&s_storage_enabled);
    repair = device_storage_config_repair_status();
    device_config_state_t state = atomic_load(&s_config_state);
    if (!enabled || repair.running || state != DEVICE_CONFIG_READY || s_wl_handle == WL_INVALID_HANDLE)
    {
        xSemaphoreGiveRecursive(s_storage_gate);
        return ESP_ERR_INVALID_STATE;
    }
    return ESP_OK;
}

void device_storage_config_end(void)
{
    xSemaphoreGiveRecursive(s_storage_gate);
}
