#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "lvgl.h"
#include "card_model.h"
#include "home_cards.h"
#ifndef AQM_ACCOUNT_MAX
#define AQM_ACCOUNT_MAX 32
#endif

typedef enum {
    AQM_HOME,
    AQM_WIFI,
    AQM_SETTINGS,
    AQM_DISPLAY,
    AQM_INFO,
    AQM_STORAGE,
    AQM_AUDIO,
    AQM_DIAGNOSTICS,
    AQM_POWER,
    AQM_WIFI_GUIDE,
    AQM_OTA_PAGE,
    AQM_DIALOG,
    AQM_PROXY,
    AQM_TOUCH_FW
} aqm_page_t;
typedef enum {
    AQM_NO_COMMAND,
    AQM_START_SETUP,
    AQM_STOP_SETUP,
    AQM_REFRESH,
    AQM_OTA,
    AQM_OTA_CONFIRM,
    AQM_OTA_CANCEL,
    AQM_TOUCH_RETRY,
    AQM_RAW_TEST,
    AQM_RECORD,
    AQM_PLAY,
    AQM_TONE,
    AQM_AUDIO_STOP,
    AQM_SHUTDOWN,
    AQM_SAVE_SIDE,
    AQM_SAVE_STACK,
    AQM_SD_DETECT,
    AQM_SD_EJECT,
    AQM_PROXY_TOGGLE,
    AQM_SAVE_TOUCH_SLEEP,
    AQM_TOUCH_UPGRADE
} aqm_command_t;
typedef enum
{
    AQM_SD_UNMOUNTED,
    AQM_SD_DETECTING,
    AQM_SD_MOUNTED,
    AQM_SD_EJECTING,
    AQM_SD_NOT_DETECTED,
    AQM_SD_MOUNT_FAILED,
    AQM_SD_EJECT_FAILED,
    AQM_SD_ERROR,
    AQM_SD_EJECTED
} aqm_sd_status_t;
typedef enum {
    AQM_WIFI_UNAVAILABLE,
    AQM_WIFI_UNCONFIGURED,
    AQM_WIFI_SETUP,
    AQM_WIFI_CONNECTING,
    AQM_WIFI_CONNECTED,
    AQM_WIFI_ERROR
} aqm_wifi_status_t;
typedef enum { AQM_LEFT, AQM_RIGHT, AQM_SELECT, AQM_POWER_LONG, AQM_LEFT_LONG, AQM_RIGHT_LONG } aqm_key_t;
typedef struct {
    bool portal_active, wifi_saved;
    uint32_t display_pack_us, display_send_us, display_wait_us, display_skipped, spi_khz;
    uint32_t display_requested, display_te_period_us, display_late_te;
    bool demo, usb_connected, usb_present, charging, touch_online, touch_initializing, power_busy, audio_ready;
    bool desktop_usb, desktop_lan, online_standby;
    uint16_t touch_sleep_seconds;
    bool touch_id_valid, touch_upgrade_allowed, touch_upgrade_busy;
    uint16_t touch_fw_version, touch_fw_checksum;
    char touch_upgrade_status[96];
    bool boot_from_deep_sleep, boot_from_power_key, light_sleep_enabled, light_sleep_usb_blocked;
    uint32_t light_sleep_count, light_sleep_seconds;
    int battery_mv, vbus_mv, audio_mode;
    int battery_percent;
    bool battery_estimated;
    int boot_battery_mv;
    int64_t battery_since_us;
    uint32_t uptime_minutes, unplugged_minutes, previous_seconds;
    uint32_t previous_tail_seconds;
    uint16_t previous_start_mv, previous_end_mv;
    uint32_t audio_samples, audio_peak, audio_errors, touch_errors, touch_resets, display_frames, te_timeouts;
    uint32_t bus_touch, bus_aux, bus_max_us;
    uint16_t raw_x, raw_y;
    char version[40], device_id[24];
    uint32_t flash_size_bytes;
    uint64_t cfg_free_bytes, cfg_total_bytes, sd_free_bytes, sd_total_bytes;
    bool cfg_free_valid, cfg_restart_required, sd_capacity_valid;
    aqm_sd_status_t sd_status;
    uint8_t ota_running_slot;
    char ota_state[32], ota_version[40], ota_source[12], ota_error[64], ota_sha[17];
    uint32_t ota_committed, ota_total;
    bool ota_busy, ota_can_cancel, ota_window;
    aqm_home_cards_t *home_cards;
    unsigned account_count, account_slots[AQM_ACCOUNT_MAX];
    bool card_preview_active;
    unsigned card_preview_slot;
    aqm_wifi_status_t wifi_status;
    int wifi_rssi;
    bool wifi_rssi_valid, wifi_link_issue;
    char ssid[40], ip[48], ap_ssid[40], ap_password[24], setup_url[80], wifi_error[96];
    bool proxy_available, proxy_enabled, proxy_pending, proxy_socks5;
    uint32_t proxy_revision;
    char proxy_address[262];
} aqm_snapshot_t;
typedef struct {
    unsigned account;
    const card_data_t *data;
    uint32_t revision;
    int x, y, width, height;
} aqm_card_view_t;
/* argument is the account index for refresh, seconds for AQM_SAVE_TOUCH_SLEEP. */
typedef void (*aqm_command_cb_t)(aqm_command_t command, unsigned argument, void *context);
typedef void (*aqm_home_page_cb_t)(unsigned page);
typedef bool (*aqm_home_bitmap_cb_t)(lv_obj_t *current, lv_obj_t *neighbor, unsigned page,
                                     uint32_t revision, int offset, bool final);
void aqm_ui_init(const aqm_snapshot_t *snapshot, aqm_command_cb_t callback, void *context);
void aqm_ui_set_home_page_listener(aqm_home_page_cb_t callback);
void aqm_ui_update(const aqm_snapshot_t *snapshot);
void aqm_ui_set_idle_scan(bool enabled);
void aqm_ui_process(void);
void aqm_ui_key(aqm_key_t key);
void aqm_ui_open(aqm_page_t page);
void aqm_ui_message(const char *title, const char *message);
void aqm_ui_low_battery(void);
void aqm_ui_cancel_touch(void);
aqm_page_t aqm_ui_page(void);
#ifdef MANAPOOL_TOUCH_MENU_TEST
/* On the UI task only. Includes the implicit initial focus before any key. */
const char *aqm_ui_focus_id(void);
#endif
uint32_t aqm_ui_generation(void);
bool aqm_ui_vertical(void);
bool aqm_ui_home_moving(void);
/* Both a moving slide and visible spinner consume display frame completions. */
bool aqm_ui_home_animating(void);
uint32_t aqm_ui_frame_epoch(void);
void aqm_ui_frame_advance(void);
/* Firmware can present I1 snapshots while the LVGL card controls stay stationary. */
void aqm_ui_set_home_bitmap_presenter(aqm_home_bitmap_cb_t present);
lv_obj_t *aqm_ui_home_bitmap_neighbor(int direction, bool prepare, unsigned *page, uint32_t *revision);
lv_obj_t *aqm_ui_home_bitmap_track(void);
void aqm_ui_set_vertical(bool vertical);
void aqm_ui_show_account(unsigned account,bool vertical);
/* Both visible views may be consumed together on the UI task. Consume them
 * before collecting data, rendering cards, or preparing a neighboring page. */
bool aqm_ui_card_view(unsigned slot, aqm_card_view_t *view);
bool aqm_ui_visible_card(unsigned slot,unsigned *account,const card_data_t **data,uint32_t *revision);
/* Exposes actual hit targets for native host interaction tests. */
lv_obj_t *aqm_ui_find_control(const char *id);
bool aqm_ui_validate_layout(void);
