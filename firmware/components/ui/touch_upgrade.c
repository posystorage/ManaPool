#include "touch_upgrade.h"
#include "cst_patch_f4b1.h"
#include "board.h"
#include "display_st7305.h"
#include "esp_heap_caps.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "i2c_bus.h"
#include "psa/crypto.h"
#include "touch_cst836u.h"
#include "esp_pm.h"

/* The hardware addresses are registered only on a confirmed local request. */
static bus_device_t s_factory;
static bus_device_t s_loader;

bool touch_upgrade_supply_available(void)
{
    bool external = board_vbus_present();
    board_voltage_t battery = board_battery_voltage();
    return external || (battery.valid && battery.input_mv >= 3600);
}

static bool fresh_supply(void)
{
    bool external = board_vbus_present();
    if (external)
    {
        return true;
    }
    int64_t requested = board_battery_request_sample();
    for (unsigned attempt = 0; attempt < 50; ++attempt)
    {
        vTaskDelay(pdMS_TO_TICKS(20));
        board_voltage_t battery = board_battery_voltage();
        if (battery.valid && battery.sampled_us >= requested)
        {
            return battery.input_mv >= 3600;
        }
    }
    return false;
}

static bool digest_equal(const uint8_t *data, size_t size, const uint8_t *expected)
{
    uint8_t digest[32];
    size_t bytes = 0;
    psa_status_t rc = psa_hash_compute(PSA_ALG_SHA_256, data, size, digest, sizeof(digest), &bytes);
    if (rc != PSA_SUCCESS || bytes != sizeof(digest))
    {
        return false;
    }
    int different = memcmp(digest, expected, bytes);
    return different == 0;
}

static bool current_identity(touch_firmware_kind_t wanted)
{
    uint8_t identity[8];
    esp_err_t rc = touch_read_paused_identity(identity);
    if (rc != ESP_OK)
    {
        return false;
    }
    touch_firmware_kind_t kind = touch_identify_firmware(identity);
    return kind == wanted;
}

static bool capture_code(uint8_t *code)
{
    esp_err_t rc = st7305_touch_update_pulse(false);
    if (rc != ESP_OK)
    {
        return false;
    }
    rc = i2c_bus_cst_read_code(s_factory, code, CST_CODE_BYTES);
    return rc == ESP_OK;
}

static touch_upgrade_result_t program_verified(uint8_t *target, uint8_t *readback)
{
    bool complete = capture_code(target);
    if (!complete)
    {
        return TOUCH_UPGRADE_READ;
    }
    complete = capture_code(readback);
    if (!complete)
    {
        return TOUCH_UPGRADE_READ;
    }
    int changed = memcmp(target, readback, CST_CODE_BYTES);
    bool stock = digest_equal(target, CST_PROGRAM_APP_BYTES, s_stock_sha256);
    bool boot = digest_equal(target + CST_PROGRAM_APP_BYTES, CST_CODE_BYTES - CST_PROGRAM_APP_BYTES, s_boot_sha256);
    if (changed || !stock || !boot)
    {
        return TOUCH_UPGRADE_MISMATCH;
    }
    cst_patch_verified_copy(target);
    bool correct = digest_equal(target, CST_PROGRAM_APP_BYTES, s_target_sha256);
    int validation = cst_program_validate(target, CST_PROGRAM_APP_BYTES, CST_PROGRAM_CHECKSUM);
    if (!correct || validation != CST_PROGRAM_OK)
    {
        return TOUCH_UPGRADE_MISMATCH;
    }
    bool power = fresh_supply();
    if (!power)
    {
        return TOUCH_UPGRADE_SUPPLY;
    }
    esp_err_t rc = st7305_touch_update_pulse(true);
    if (rc != ESP_OK)
    {
        return TOUCH_UPGRADE_READ;
    }
    cst_program_result_t result = {0};
    int written = i2c_bus_cst_program(s_loader, target, CST_PROGRAM_APP_BYTES, &result);
    if (written != CST_PROGRAM_OK || !result.commit_sent || result.pages_done != CST_PROGRAM_PAGES ||
        result.stage != CST_PROGRAM_DONE || result.checksum != CST_PROGRAM_CHECKSUM)
    {
        return result.commit_sent ? TOUCH_UPGRADE_PROGRAM : TOUCH_UPGRADE_READ;
    }
    /* Retain the untouched final 1 KiB of target for the full comparison. */
    complete = capture_code(readback);
    if (!complete)
    {
        return TOUCH_UPGRADE_VERIFY;
    }
    changed = memcmp(target, readback, CST_CODE_BYTES);
    correct = digest_equal(readback, CST_PROGRAM_APP_BYTES, s_target_sha256);
    boot = digest_equal(readback + CST_PROGRAM_APP_BYTES, CST_CODE_BYTES - CST_PROGRAM_APP_BYTES, s_boot_sha256);
    if (changed || !correct || !boot)
    {
        return TOUCH_UPGRADE_VERIFY;
    }
    return TOUCH_UPGRADE_OK;
}

static touch_upgrade_result_t update_paused(uint8_t *storage)
{
    esp_err_t rc = touch_pause();
    if (rc != ESP_OK)
    {
        return TOUCH_UPGRADE_BUSY;
    }
    touch_upgrade_result_t outcome = TOUCH_UPGRADE_IDENTITY;
    bool verified = current_identity(TOUCH_FW_0015_F0B5);
    if (verified)
    {
        /* Keep the LCD writer parked across all R21 pulses. Even a failed
         * attempt to sleep the panel requires the shared reset on exit. */
        touch_panel_reset_begin();
        rc = st7305_set_sleep(true);
        outcome = TOUCH_UPGRADE_READ;
        if (rc == ESP_OK)
        {
            outcome = program_verified(storage, storage + CST_CODE_BYTES);
        }
        rc = st7305_reset_shared_panel();
        if (rc != ESP_OK)
        {
            /* reset_pending lets the UI repeat only panel restoration. */
            return TOUCH_UPGRADE_RESTORE;
        }
        if (outcome == TOUCH_UPGRADE_OK)
        {
            bool installed = current_identity(TOUCH_FW_0016_F4B1);
            if (!installed)
            {
                outcome = TOUCH_UPGRADE_VERIFY;
            }
        }
    }
    rc = touch_resume();
    if (rc != ESP_OK)
    {
        return TOUCH_UPGRADE_RESTORE;
    }
    return outcome;
}

static bool setup_devices(void)
{
    esp_err_t rc = ESP_OK;
    if (!s_factory)
    {
        rc = i2c_bus_add_device(0x66, 100000, &s_factory);
    }
    if (rc == ESP_OK && !s_loader)
    {
        rc = i2c_bus_add_device(0x6A, 100000, &s_loader);
    }
    return rc == ESP_OK;
}

touch_upgrade_result_t touch_upgrade_run(void)
{
    touch_power_stats_t power = touch_power_stats();
    touch_snapshot_t state = touch_snapshot();
    if (!state.online || state.initializing || state.paused || power.pause_requested ||
        power.reset_pending || power.resume_pending || power.deep_ack || !power.identity_valid ||
        power.kind != TOUCH_FW_0015_F0B5)
    {
        return TOUCH_UPGRADE_IDENTITY;
    }
    bool supplied = fresh_supply();
    if (!supplied)
    {
        return TOUCH_UPGRADE_SUPPLY;
    }
    bool devices = setup_devices();
    if (!devices)
    {
        return TOUCH_UPGRADE_BUSY;
    }
    uint8_t *storage = heap_caps_malloc(2 * CST_CODE_BYTES, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!storage)
    {
        return TOUCH_UPGRADE_BUSY;
    }
    touch_upgrade_result_t outcome = TOUCH_UPGRADE_BUSY;
#if CONFIG_PM_ENABLE
    esp_pm_lock_handle_t guard = NULL;
    esp_err_t rc = esp_pm_lock_create(ESP_PM_NO_LIGHT_SLEEP, 0, "touch_fw", &guard);
    if (rc == ESP_OK)
    {
        rc = esp_pm_lock_acquire(guard);
        if (rc == ESP_OK)
        {
            outcome = update_paused(storage);
            esp_err_t released = esp_pm_lock_release(guard);
            (void)released;
        }
        esp_err_t deleted = esp_pm_lock_delete(guard);
        (void)deleted;
    }
#else
    outcome = update_paused(storage);
#endif
    heap_caps_free(storage);
    return outcome;
}
