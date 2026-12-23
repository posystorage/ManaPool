#include "ui.h"
#include "aqm_ui.h"
#include "audio.h"
#include "battery_estimate.h"
#include "board.h"
#include "board_cpu.h"
#include "card_capture.h"
#include "card_layout.h"
#include "device_proxy.h"
#include "display_st7305.h"
#include "esp_app_desc.h"
#include "esp_flash.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_attr.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_heap_caps.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "home_data.h"
#include "i2c_bus.h"
#include "management.h"
#include "ui_events.h"
#include "network.h"
#include "power_control.h"
#include "query_service.h"
#include "touch_cst836u.h"
#include "touch_sleep.h"
#include "touch_upgrade.h"
#include "device_storage.h"
#include "usb_device.h"
#include "ota_service.h"
#include "ui_fonts.h"
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

static QueueHandle_t s_keys;
typedef struct
{
  input_event_t event;
  uint32_t queued_us;
} ui_key_event_t;
static QueueHandle_t s_settings_requests, s_settings_results;
typedef struct
{
  bool proxy;
  bool enabled;
  bool touch_sleep;
  bool touch_upgrade;
  uint16_t seconds;
  uint32_t revision;
} settings_request_t;
typedef struct
{
  settings_request_t request;
  esp_err_t status;
  touch_upgrade_result_t upgrade_result;
} settings_result_t;
static bool s_settings_pending, s_saved_vertical;
static atomic_bool s_ui_live;
static atomic_bool s_fonts_ready;
bool ui_running(void) { return atomic_load(&s_ui_live); }
bool ui_fonts_ready(void) { return atomic_load(&s_fonts_ready); }
static void settings_worker(void *arg)
{
  (void)arg;
  for (;;)
  {
    settings_result_t result = {0};
    BaseType_t received = xQueueReceive(s_settings_requests, &result.request, portMAX_DELAY);
    if (received == pdTRUE)
    {
      if (result.request.touch_upgrade)
      {
        result.upgrade_result = touch_upgrade_run();
      }
      else if (result.request.touch_sleep)
      {
        result.status = touch_sleep_save(result.request.seconds);
      }
      else if (result.request.proxy)
      {
        result.status = device_proxy_set_enabled(result.request.revision, result.request.enabled);
      }
      else
      {
        bool saved = management_settings_save(result.request.enabled);
        result.status = saved ? ESP_OK : ESP_FAIL;
      }
      BaseType_t sent = xQueueSend(s_settings_results, &result, portMAX_DELAY);
      if (sent == pdTRUE)
      {
        ui_events_post(UI_EVENT_DATA);
      }
    }
  }
}
static aqm_snapshot_t *s_snapshot;
static management_account_t *s_account_view;
static unsigned s_account_limit;
static management_home_order_t s_home_order;
static bool s_home_order_valid;
static bool s_priority_published;
static management_home_order_t s_published_order;
static unsigned s_published_page;
#define s_data (*s_snapshot)

static void publish_home_priority(unsigned page)
{
  if (!s_home_order_valid)
  {
    return;
  }
  unsigned pages = s_home_order.count ? (s_home_order.count + 1) / 2 : 1;
  if (page >= pages)
  {
    page = pages - 1;
  }
  size_t bytes = s_home_order.count * sizeof(s_home_order.slots[0]);
  int order_change = memcmp(s_published_order.slots, s_home_order.slots, bytes);
  if (s_priority_published && s_published_order.count == s_home_order.count &&
      s_published_page == page && order_change == 0)
  {
    return;
  }
  query_set_home_priority(s_home_order.slots, s_home_order.count, page);
  s_published_order = s_home_order;
  s_published_page = page;
  s_priority_published = true;
}

static void collect_proxy_status(void)
{
  device_proxy_status_t proxy;
  esp_err_t status = device_proxy_get_status(&proxy);
  if (status == ESP_ERR_TIMEOUT)
  {
    return;
  }
  s_data.proxy_available = status == ESP_OK;
  s_data.proxy_enabled = s_data.proxy_available && proxy.enabled;
  s_data.proxy_revision = s_data.proxy_available ? proxy.revision : 0;
  s_data.proxy_socks5 = s_data.proxy_available && proxy.scheme == DEVICE_PROXY_SOCKS5;
  if (s_data.proxy_revision)
  {
    const char *colon = strchr(proxy.host, ':');
    const char *format = colon ? "[%s]:%u" : "%s:%u";
    int written = snprintf(s_data.proxy_address, sizeof(s_data.proxy_address),
                           format, proxy.host, (unsigned)proxy.port);
    if (written < 0 || (size_t)written >= sizeof(s_data.proxy_address))
    {
      s_data.proxy_address[0] = '\0';
    }
  }
  else
  {
    s_data.proxy_address[0] = '\0';
  }
}

static bool s_wait_release = true, s_power_pending, s_setup_requested;
static uint32_t s_generation, s_last_update;
static int s_preview_id = -1;
static int64_t s_preview_until;
static cJSON *s_preview;
static card_status_icon_t s_preview_status_icon;
uint32_t ui_preview_job(unsigned id) {
  const cJSON *j =
      s_preview ? cJSON_GetObjectItemCaseSensitive(s_preview, "job") : NULL;
  return s_preview_id == (int)id && j ? (uint32_t)j->valuedouble : 0;
}
static RTC_NOINIT_ATTR uint32_t s_raw_boot, s_raw_boot_inv;
#define RAW_BOOT_MAGIC 0x41514d52U

bool ui_consume_raw_boot_request(void) {
  bool yes = esp_reset_reason() == ESP_RST_SW && s_raw_boot == RAW_BOOT_MAGIC &&
             s_raw_boot_inv == ~RAW_BOOT_MAGIC;
  s_raw_boot = s_raw_boot_inv = 0;
  return yes;
}
void ui_post_input(input_event_t event, void *arg) {
  (void)arg;
  if (s_keys)
  {
    uint32_t queued = (uint32_t)esp_timer_get_time();
    const ui_key_event_t key = {event, queued};
    BaseType_t sent = xQueueSend(s_keys, &key, 0);
    if (sent == pdTRUE)
    {
      ui_events_post(UI_EVENT_INPUT);
    }
  }
}
static aqm_sd_status_t sd_display_state(const device_sd_status_t *sd)
{
    if (sd->busy)
    {
        return sd->state == DEVICE_SD_MOUNTED ? AQM_SD_EJECTING : AQM_SD_DETECTING;
    }
    switch (sd->state)
    {
    case DEVICE_SD_UNCHECKED:
        return AQM_SD_UNMOUNTED;
    case DEVICE_SD_NO_RESPONSE:
        return AQM_SD_NOT_DETECTED;
    case DEVICE_SD_MOUNT_FAILED:
        return AQM_SD_MOUNT_FAILED;
    case DEVICE_SD_MOUNTED:
        return sd->error == ESP_OK ? AQM_SD_MOUNTED : AQM_SD_EJECT_FAILED;
    case DEVICE_SD_EJECTED:
        return AQM_SD_EJECTED;
    default:
        return AQM_SD_ERROR;
    }
}
static void collect_storage_status(void)
{
    uint32_t usable_bytes = 0;
    esp_err_t result = esp_flash_get_size(NULL, &usable_bytes);
    s_data.flash_size_bytes = result == ESP_OK ? usable_bytes : 0;

    const esp_partition_t *running = esp_ota_get_running_partition();
    s_data.ota_running_slot = 0;
    if (running != NULL && running->subtype == ESP_PARTITION_SUBTYPE_APP_OTA_0)
    {
        s_data.ota_running_slot = 1;
    }
    else if (running != NULL && running->subtype == ESP_PARTITION_SUBTYPE_APP_OTA_1)
    {
        s_data.ota_running_slot = 2;
    }

    device_config_capacity_t capacity = device_storage_config_capacity();
    device_config_state_t state = device_storage_config_state();
    s_data.cfg_restart_required = state == DEVICE_CONFIG_RESTART_REQUIRED;
    if (capacity.cfg_total_bytes > 0)
    {
        s_data.cfg_free_valid = true;
        s_data.cfg_free_bytes = capacity.cfg_free_bytes;
        s_data.cfg_total_bytes = capacity.cfg_total_bytes;
    }
    else
    {
        if (state != DEVICE_CONFIG_READY)
        {
            s_data.cfg_free_valid = false;
        }
    }
    device_sd_status_t sd = device_storage_sd_status();
    aqm_sd_status_t sd_status = sd_display_state(&sd);
    s_data.sd_status = sd_status;
    s_data.sd_free_bytes = sd.free_bytes;
    s_data.sd_total_bytes = sd.total_bytes;
    s_data.sd_capacity_valid = sd.capacity_valid;
}

static void collect_power_history(int64_t now)
{
    int64_t since;
    battery_run_t previous;
    board_power_history(&since, &previous);
    s_data.previous_seconds = previous.seconds;
    s_data.previous_start_mv = previous.start_mv;
    s_data.previous_end_mv = previous.end_mv;
    s_data.battery_tracking = since >= 0;
    /* Never repaint a sleeping screen just because another minute elapsed. */
    if (!s_data.online_standby || since != s_data.battery_since_us)
    {
        s_data.battery_since_us = since;
        s_data.uptime_minutes = (uint32_t)(now / 60000000);
        s_data.unplugged_minutes = s_data.battery_tracking && now > since ? (uint32_t)((now - since) / 60000000) : 0;
    }
}

static void collect_touch_upgrade(const touch_snapshot_t *state)
{
  touch_power_stats_t id = touch_power_stats();
  s_data.touch_id_valid = id.identity_valid;
  s_data.touch_fw_version = id.firmware;
  s_data.touch_fw_checksum = id.checksum;
  s_data.touch_upgrade_allowed = false;
  s_data.touch_upgrade_status[0] = 0;
  if (s_data.touch_upgrade_busy || !state->online || state->initializing || !id.identity_valid)
  {
    return;
  }
  if (id.kind == TOUCH_FW_UNKNOWN)
  {
    const char message[] = "版本或校验不匹配，无法升级";
    memcpy(s_data.touch_upgrade_status, message, sizeof(message));
    return;
  }
  if (id.kind != TOUCH_FW_0015_F0B5)
  {
    return;
  }
  bool supplied = touch_upgrade_supply_available();
  if (!supplied)
  {
    const char message[] = "请接入电源或充电至 3.6 V";
    memcpy(s_data.touch_upgrade_status, message, sizeof(message));
    return;
  }
  s_data.touch_upgrade_allowed = !s_data.ota_busy && !state->paused && !id.pause_requested &&
      !id.resume_pending && !id.reset_pending && !id.deep_ack && !s_settings_pending &&
      !s_power_pending && s_settings_requests != NULL;
}

static void collect(uint32_t home_timeout_ms)
{
  collect_proxy_status();
  ota_snapshot_t ota=ota_service_snapshot();
  snprintf(s_data.ota_state,sizeof(s_data.ota_state),"%s",ota.state);
  snprintf(s_data.ota_version,sizeof(s_data.ota_version),"%s",ota.version);
  snprintf(s_data.ota_source,sizeof(s_data.ota_source),"%s",ota.source);
  snprintf(s_data.ota_error,sizeof(s_data.ota_error),"%s",ota.error);
  snprintf(s_data.ota_sha,sizeof(s_data.ota_sha),"%.16s",ota.sha256);
  s_data.ota_committed=ota.committed;s_data.ota_total=ota.total;
  s_data.ota_busy=ota.busy;s_data.ota_can_cancel=ota.can_cancel;s_data.ota_window=ota.window_open;
  int previous_preview = s_preview_id;
  bool stacked = aqm_ui_vertical();
  uint32_t accounts_start = (uint32_t)esp_timer_get_time();
  int64_t wall_time = time(NULL);
  bool collected = aqm_home_collect(&s_data, s_account_view, &s_home_order, stacked,
                                    wall_time, home_timeout_ms);
  if (collected)
  {
    s_home_order_valid = true;
  }
  uint32_t accounts_end = (uint32_t)esp_timer_get_time();
  st7305_trace_span(ST7305_TRACE_ACCOUNT_READ, accounts_start, accounts_end, s_data.account_count);
  if (s_preview_id >= 0)
  {
    const management_account_t *account = &s_account_view[s_preview_id];
    const cJSON *meta = cJSON_GetObjectItemCaseSensitive(s_preview, "account");
    const cJSON *id = cJSON_GetObjectItemCaseSensitive(meta, "id");
    const cJSON *revision = cJSON_GetObjectItemCaseSensitive(meta, "revision");
    bool has_id = cJSON_IsString(id);
    bool has_revision = cJSON_IsNumber(revision);
    int changed_id = has_id ? strcmp(account->id, id->valuestring) : 1;
    if (!account->present || changed_id != 0 || !has_revision || revision->valuedouble != account->revision)
    {
      s_preview_id = -1;
      cJSON_Delete(s_preview);
      s_preview = NULL;
    }
  }
  unsigned show = 0;
  bool candidate = false;
  card_status_icon_t status_icon = CARD_STATUS_ICON_NONE;
  bool requested = card_capture_take_show(&show, &candidate, &status_icon);
  if (requested)
  {
    cJSON_Delete(s_preview);
    s_preview = NULL;
    s_preview_id = -1;
    if (candidate && show < s_account_limit)
    {
      s_preview = query_result(show);
      const cJSON *ok = cJSON_GetObjectItemCaseSensitive(s_preview, "ok");
      const cJSON *candidate_flag = cJSON_GetObjectItemCaseSensitive(s_preview, "candidate");
      bool ready = cJSON_IsTrue(ok);
      bool is_candidate = cJSON_IsTrue(candidate_flag);
      if (ready && is_candidate)
      {
        s_preview_id = show;
        s_preview_status_icon = status_icon;
        int64_t started = esp_timer_get_time();
        s_preview_until = started + 60000000;
      }
      else
      {
        cJSON_Delete(s_preview);
        s_preview = NULL;
      }
    }
  }
  int64_t now = esp_timer_get_time();
  if (s_preview_id >= 0 && now >= s_preview_until)
  {
    s_preview_id = -1;
    cJSON_Delete(s_preview);
    s_preview = NULL;
  }
  bool collected_stacked = stacked;
  if (s_preview_id >= 0)
  {
    unsigned i = s_preview_id;
    if (requested)
    {
      const cJSON *preview_layout = cJSON_GetObjectItemCaseSensitive(s_preview, "layout");
      const cJSON *width = cJSON_GetObjectItemCaseSensitive(preview_layout, "width");
      bool width_number = cJSON_IsNumber(width);
      if (width_number)
      {
        stacked = width->valuedouble == AQM_CARD_WIDE_WIDTH;
      }
    }
    bool saved = aqm_home_collect_preview(&s_data, &s_account_view[i], i, stacked,
                                          wall_time, s_preview_status_icon, s_preview);
    if (!saved)
    {
      aqm_home_cards_clear(s_data.home_cards, i, true);
      s_preview_id = -1;
      cJSON_Delete(s_preview);
      s_preview = NULL;
    }
  }
  if (previous_preview >= 0 && previous_preview != s_preview_id)
  {
    aqm_home_cards_clear(s_data.home_cards, (unsigned)previous_preview, true);
  }
  if (s_preview_id < 0)
  {
    stacked = previous_preview >= 0 ? s_saved_vertical : collected_stacked;
  }
  if (stacked != collected_stacked)
  {
    aqm_home_collect_layouts(&s_data, stacked);
    if (!requested || s_preview_id < 0)
    {
      aqm_ui_set_vertical(stacked);
    }
  }
  if (requested)
  {
    aqm_ui_update(&s_data);
    aqm_ui_show_account(show, stacked);
  }
  board_voltage_t v = board_vbus_voltage();
  touch_snapshot_t t = touch_snapshot();
  usb_status_t u = usb_device_status();
  audio_status_t a = audio_status();
  st7305_stats_t d = st7305_stats();
  bus_stats_t bus = i2c_bus_stats();
  const char *device_id = management_device_id();
  snprintf(s_data.device_id, sizeof(s_data.device_id), "%s", device_id);
  s_data.vbus_mv = v.valid ? v.input_mv : -1;
  s_data.usb_connected = u.connected;
  s_data.usb_present = u.vbus;
  bool charger_active = board_charger_active();
  s_data.charging = u.vbus && charger_active;
  s_data.touch_online = t.online;
  s_data.touch_initializing = t.initializing;
  s_data.touch_errors = t.errors;
  s_data.touch_resets = t.resets;
  collect_touch_upgrade(&t);
  s_data.raw_x = t.raw_x;
  s_data.raw_y = t.raw_y;
  s_data.audio_ready = a.ready;
  s_data.audio_mode = a.mode;
  s_data.audio_samples = a.samples;
  s_data.audio_peak = a.peak;
  s_data.audio_errors = a.errors;
  s_data.display_frames = d.frames;
  s_data.te_timeouts = d.timeouts;
  s_data.bus_touch = bus.touch_done;
  s_data.bus_aux = bus.aux_done;
  s_data.bus_max_us = bus.max_aux_us;
  s_data.power_busy = power_control_busy();
  s_data.online_standby = board_online_standby();
  static bool diagnostics_visible;
  static int64_t diagnostics_sampled_us;
  aqm_page_t current_page = aqm_ui_page();
  if (current_page == AQM_POWER)
  {
    collect_power_history(now);
  }
  if (current_page == AQM_STORAGE)
  {
    collect_storage_status();
  }
  bool show_diagnostics = current_page == AQM_DIAGNOSTICS;
  int64_t diagnostics_now = esp_timer_get_time();
  if (show_diagnostics && (!diagnostics_visible || diagnostics_now - diagnostics_sampled_us >= 5000000))
  {
    board_light_sleep_stats_t stats = board_cpu_light_sleep_stats();
    s_data.boot_from_deep_sleep = board_boot_from_deep_sleep();
    s_data.boot_from_power_key = board_boot_from_power_key();
    s_data.light_sleep_enabled = stats.enabled;
    s_data.light_sleep_usb_blocked = usb_device_light_sleep_blocked();
    s_data.light_sleep_count = stats.count;
    s_data.light_sleep_seconds = (uint32_t)(stats.total_us / 1000000U);
    diagnostics_sampled_us = diagnostics_now;
  }
  diagnostics_visible = show_diagnostics;
  network_snapshot_t net = network_snapshot();
  s_data.wifi_status = net.state == NET_SETUP         ? AQM_WIFI_SETUP
                       : net.state == NET_CONNECTING  ? AQM_WIFI_CONNECTING
                       : net.state == NET_CONNECTED   ? AQM_WIFI_CONNECTED
                       : net.state == NET_ERROR       ? AQM_WIFI_ERROR
                       : net.state == NET_UNAVAILABLE ? AQM_WIFI_UNAVAILABLE
                                                      : AQM_WIFI_UNCONFIGURED;
  s_data.wifi_rssi = 0;
  s_data.wifi_rssi_valid = false;
  s_data.wifi_link_issue = false;
  if (net.state == NET_CONNECTED)
  {
    wifi_ap_record_t ap;
    esp_err_t result = esp_wifi_sta_get_ap_info(&ap);
    if (result == ESP_OK)
    {
      s_data.wifi_rssi = ap.rssi;
      s_data.wifi_rssi_valid = true;
    }
    int no_ip = strcmp(net.ip, "0.0.0.0");
    s_data.wifi_link_issue = net.ip[0] == '\0' || no_ip == 0 || result == ESP_ERR_WIFI_NOT_CONNECT;
  }
  bool lan_online = net.state == NET_CONNECTED && !s_data.wifi_link_issue;
  int ota_usb = strcmp(ota.source, "USB");
  int ota_lan = strcmp(ota.source, "Wi-Fi");
  management_desktop_links_t desktop = management_desktop_links(u.connected, lan_online,
      ota.busy && ota_usb == 0, ota.busy && ota_lan == 0);
  s_data.desktop_usb = desktop.usb;
  s_data.desktop_lan = desktop.lan;
  s_data.portal_active = net.portal_active;
  s_data.wifi_saved = net.saved;
  snprintf(s_data.ssid, sizeof(s_data.ssid), "%s", net.ssid);
  snprintf(s_data.ip, sizeof(s_data.ip), "%s", net.ip);
  snprintf(s_data.ap_ssid, sizeof(s_data.ap_ssid), "%s", net.ap_ssid);
  snprintf(s_data.ap_password, sizeof(s_data.ap_password), "%s",
           net.ap_password);
  snprintf(s_data.setup_url, sizeof(s_data.setup_url), "%s", net.setup_url);
  snprintf(s_data.wifi_error, sizeof(s_data.wifi_error), "%.95s", net.message);
  s_data.display_pack_us = d.pack_us;
  s_data.display_send_us = d.send_us;
  s_data.display_wait_us = d.te_wait_us;
  s_data.display_skipped = d.skipped;
  s_data.display_requested = d.requested;
  s_data.display_te_period_us = d.te_period_us;
  s_data.display_late_te = d.late_te;
  s_data.spi_khz = d.actual_spi_khz;
}
static void failed(esp_err_t err, const char *title) {
  if (err != ESP_OK)
    aqm_ui_message(title, "设备忙或暂未就绪。\n请结束当前操作后再试。");
}
static void start_touch_upgrade(void)
{
  touch_snapshot_t state = touch_snapshot();
  collect_touch_upgrade(&state);
  aqm_page_t page = aqm_ui_page();
  if (page != AQM_TOUCH_FW || !s_data.touch_upgrade_allowed)
  {
    aqm_ui_update(&s_data);
    return;
  }
  bool pending = ota_service_pending_verify();
  if (pending)
  {
    aqm_ui_message("暂时无法升级", "请等待主控固件启动自检完成。");
    return;
  }
  bool reserved = ota_service_power_acquire();
  if (!reserved)
  {
    aqm_ui_message("设备忙", "请结束固件升级或关机操作。");
    return;
  }
  settings_request_t request = {.touch_upgrade = true};
  s_settings_pending = true;
  s_data.touch_upgrade_busy = true;
  s_data.touch_upgrade_allowed = false;
  BaseType_t sent = xQueueSend(s_settings_requests, &request, 0);
  if (sent != pdTRUE)
  {
    s_settings_pending = false;
    s_data.touch_upgrade_busy = false;
    ota_service_power_release();
    aqm_ui_message("暂时无法升级", "设置服务忙，请稍后重试。");
    return;
  }
  aqm_ui_update(&s_data);
}

static void command(aqm_command_t cmd, unsigned argument, void *context) {
  (void)context;
  if (s_data.touch_upgrade_busy)
  {
    return;
  }
  if (power_control_busy())
    return;
  if(ota_service_busy() && cmd!=AQM_OTA && cmd!=AQM_OTA_CONFIRM && cmd!=AQM_OTA_CANCEL) {
    aqm_ui_message("固件升级中", "请先完成或取消升级，再操作电源、网络与音频。");return;
  }
  if (s_settings_pending && (cmd == AQM_SHUTDOWN || cmd == AQM_RAW_TEST)) {
    aqm_ui_message("正在保存设置", "保存完成后再进行电源操作。");
    return;
  }
  switch (cmd) {
  case AQM_TOUCH_UPGRADE:
  {
    start_touch_upgrade();
    break;
  }
  case AQM_SD_DETECT:
  case AQM_SD_EJECT:
  {
    esp_err_t result;
    if (cmd == AQM_SD_DETECT)
    {
      result = device_storage_sd_request_detect();
    }
    else
    {
      result = device_storage_sd_request_eject();
    }
    if (result != ESP_OK)
    {
      failed(result, "SD 卡操作未开始");
    }
    collect_storage_status();
    aqm_ui_update(&s_data);
    break;
  }
  case AQM_SAVE_SIDE:
  case AQM_SAVE_STACK:
  case AQM_SAVE_TOUCH_SLEEP:
  case AQM_PROXY_TOGGLE:
  {
    bool proxy = cmd == AQM_PROXY_TOGGLE;
    bool touch_sleep = cmd == AQM_SAVE_TOUCH_SLEEP;
    if (touch_sleep && argument == s_data.touch_sleep_seconds)
    {
      break;
    }
    settings_request_t request = {
      .proxy = proxy,
      .touch_sleep = touch_sleep,
      .seconds = touch_sleep ? (uint16_t)argument : 0,
      .enabled = proxy ? !s_data.proxy_enabled : cmd == AQM_SAVE_STACK,
      .revision = proxy ? s_data.proxy_revision : 0,
    };
    BaseType_t queued = pdFALSE;
    if (!s_settings_pending && s_settings_requests && (!proxy || request.revision))
    {
      queued = xQueueSend(s_settings_requests, &request, 0);
    }
    if (queued == pdTRUE)
    {
      s_settings_pending = true;
      if (proxy)
      {
        s_data.proxy_pending = true;
        aqm_ui_update(&s_data);
      }
    }
    else
    {
      const char *title = touch_sleep ? "触摸深睡暂不能保存" :
                          proxy ? "代理设置暂不能保存" : "显示设置暂不能保存";
      aqm_ui_message(title, "保存服务忙或不可用，请稍后重试。");
    }
    break;
  }
  case AQM_START_SETUP:
    if (network_snapshot().portal_active) {
      failed(network_start_setup(), "热点暂不能继续");
    } else {
      esp_err_t ret = network_start_setup();
      if (ret == ESP_OK)
        s_setup_requested = true;
      else
        failed(ret, "热点暂不能启动");
    }
    break;
  case AQM_STOP_SETUP: {
    esp_err_t ret = network_stop_setup();
    if (ret == ESP_OK)
      aqm_ui_open(AQM_WIFI);
    else
      failed(ret, "热点暂不能关闭");
    break;
  }
  case AQM_REFRESH:
  {
    unsigned provider = argument;
    uint32_t job;
    bool scheduled = query_schedule(provider, false, &job);
    if (s_preview_id >= 0)
    {
      card_capture_show(provider, false, CARD_STATUS_ICON_NONE);
    }
    collect(0);
    if (!scheduled)
    {
      const card_data_header_t *old = aqm_home_cards_header(s_data.home_cards, provider, false);
      if (old)
      {
        card_data_header_t card = *old;
        snprintf(card.caption, sizeof(card.caption), "%s", "QUERY_UNAVAILABLE");
        bool updated = aqm_home_cards_set_header(s_data.home_cards, provider, false, &card);
        (void)updated;
      }
    }
    aqm_ui_update(&s_data);
    break;
  }
  case AQM_OTA:
    if(!s_settings_pending&&!ota_service_busy())failed(ota_service_open_window(),"无法开启升级窗口");
    collect(0);
    aqm_ui_update(&s_data);
    aqm_ui_open(AQM_OTA_PAGE);
    break;
  case AQM_OTA_CONFIRM:
    failed(ota_service_confirm(),"无法确认升级");
    break;
  case AQM_OTA_CANCEL:
    ota_service_cancel_local();
    break;
  case AQM_TOUCH_RETRY: {
    esp_err_t r = i2c_bus_init();
    if (r == ESP_OK)
      r = touch_init();
    if (r == ESP_OK)
      touch_request_recovery();
    else
      failed(r, "触摸恢复失败");
    break;
  }
  case AQM_RECORD:
    failed(audio_record(), "无法开始录音");
    break;
  case AQM_PLAY:
    failed(audio_play_recording(), "请先录制音频");
    break;
  case AQM_TONE:
    failed(audio_test_tone(), "无法播放测试音");
    break;
  case AQM_AUDIO_STOP:
    audio_cancel();
    break;
  case AQM_SHUTDOWN: {
    esp_err_t r = power_control_request_shutdown();
    if (r != ESP_OK)
      aqm_ui_message("暂不能切换电源",
                     "设备忙或暂未就绪，请稍后再试。");
    else {
      s_power_pending = true;
      s_data.power_busy = true;
      aqm_ui_update(&s_data);
    }
    break;
  }
  case AQM_RAW_TEST:
  {
    bool absent = board_vbus_absent();
    usb_status_t u = usb_device_status();
    audio_status_t audio = audio_status();
    if (u.connected || !absent || audio.mode != AUDIO_IDLE)
    {
      aqm_ui_message("暂不能重启", "请拔掉 USB，并停止音频。");
    }
    else
    {
      bool acquired = ota_service_power_acquire();
      if (!acquired)
      {
        aqm_ui_message("固件升级中", "请结束升级后再重启。");
        break;
      }
      s_raw_boot = RAW_BOOT_MAGIC;
      s_raw_boot_inv = ~RAW_BOOT_MAGIC;
      esp_restart();
    }
    break;
  }
  default:
    break;
  }
}
static const char *shutdown_failure_message(power_control_stage_t stage)
{
  switch (stage)
  {
  case POWER_STAGE_INPUT:
    return "请松开按键和触摸屏后重试。";
  case POWER_STAGE_QUERY:
    return "查询尚未停止，请稍后重试。";
  case POWER_STAGE_NETWORK:
    return "网络尚未停止，请稍后重试。";
  case POWER_STAGE_AUDIO:
    return "音频尚未停止，请稍后重试。";
  case POWER_STAGE_TOUCH:
  case POWER_STAGE_TOUCH_RESTORE:
    return "触摸服务异常，请检查工程诊断。";
  case POWER_STAGE_I2C:
    return "设备总线忙，请稍后重试。";
  case POWER_STAGE_DISPLAY:
  case POWER_STAGE_DISPLAY_RESTORE:
    return "显示服务异常，请检查工程诊断。";
  case POWER_STAGE_STORAGE:
    return "USB 或存储忙，请结束读写后重试。";
  case POWER_STAGE_USB_RESTORE:
    return "USB 恢复失败，请检查连接。";
  case POWER_STAGE_SLEEP:
    return "设备未进入关机，请稍后重试。";
  default:
    return "设备忙或暂未就绪，请稍后重试。";
  }
}

static void pointer_read(lv_indev_t *input, lv_indev_data_t *out) {
  uint32_t generation = aqm_ui_generation();
  bool generation_changed = generation != s_generation;
  bool more = false;
  touch_snapshot_t t = touch_read_input(generation_changed, &more);
  out->continue_reading = more;
  if (generation_changed) {
    s_generation = generation;
    s_wait_release = true;
    if (t.pressed)
      lv_indev_wait_release(input);
    aqm_ui_cancel_touch();
  }
  bool invalid = !t.online || t.cancelled || t.paused ||
                 (t.pressed && !more && esp_timer_get_time() - t.updated_us > 200000);
  if (invalid) {
    s_wait_release = true;
    lv_indev_wait_release(input);
    aqm_ui_cancel_touch();
  }
  if (!invalid && t.pressed)
  {
    board_note_activity();
  }
  if (s_wait_release) {
    out->state = LV_INDEV_STATE_RELEASED;
    if (!invalid && !t.pressed)
      s_wait_release = false;
    return;
  }
  out->point.x = t.x;
  out->point.y = t.y;
  out->state = t.pressed ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
}
static lv_timer_t *s_pointer_timer;

static void battery_updated(void)
{
  ui_events_post(UI_EVENT_BATTERY);
}

static bool refresh_battery(void)
{
  static battery_estimate_t estimate;
  board_voltage_t battery = board_battery_voltage();
  if (!battery.valid || !battery.calibrated || battery.error != ESP_OK)
  {
    return false;
  }
  if (!s_data.battery_estimated)
  {
    estimate = (battery_estimate_t){0};
  }
  else if (battery.sampled_us <= estimate.sampled_us)
  {
    return false;
  }
  bool external = board_vbus_present();
  bool charging = false;
  if (external)
  {
    charging = board_charger_active();
  }
  bool querying = query_battery_sample_loaded(battery.sampled_us, 3000);
  battery_estimate_update(&estimate, battery.input_mv, battery.sampled_us, external, charging, querying);
  bool changed = !s_data.battery_estimated || s_data.battery_mv != battery.input_mv ||
                 s_data.battery_percent != estimate.percent;
  s_data.battery_mv = battery.input_mv;
  s_data.battery_percent = estimate.percent;
  s_data.battery_estimated = true;
  return changed;
}

void ui_prepare_input(void)
{
  if (s_pointer_timer)
  {
    lv_timer_ready(s_pointer_timer);
  }
}

static void free_snapshot(void)
{
  if (s_snapshot)
  {
    aqm_home_cards_destroy(s_data.home_cards);
    heap_caps_free(s_snapshot);
    s_snapshot = NULL;
  }
  heap_caps_free(s_account_view);
  s_account_view = NULL;
}

esp_err_t ui_init(void)
{
  s_account_limit = management_account_limit();
  s_snapshot = heap_caps_calloc(1, sizeof(*s_snapshot), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!s_snapshot)
  {
    return ESP_ERR_NO_MEM;
  }
  s_data.home_cards = aqm_home_cards_create(s_account_limit);
  s_account_view = heap_caps_calloc(s_account_limit, sizeof(*s_account_view), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!s_data.home_cards || !s_account_view)
  {
    free_snapshot();
    return ESP_ERR_NO_MEM;
  }
  s_keys = xQueueCreate(16, sizeof(ui_key_event_t));
  if (!s_keys)
  {
    free_snapshot();
    return ESP_ERR_NO_MEM;
  }
  s_data.battery_mv = s_data.vbus_mv = -1;
  board_set_battery_callback(battery_updated, query_battery_sample_loaded);
  bool initial_battery = refresh_battery();
  (void)initial_battery;
  s_data.wifi_status = AQM_WIFI_UNAVAILABLE;
  snprintf(s_data.version, sizeof(s_data.version), "%s",
           esp_app_get_description()->version);
  collect(100);
  bool fonts_ok=ui_fonts_init();
  atomic_store(&s_fonts_ready,fonts_ok);
  s_data.touch_sleep_seconds = touch_sleep_load();
  aqm_ui_init(&s_data, command, NULL);
  aqm_ui_set_home_page_listener(publish_home_priority);
  bool vertical = false;
  if (management_settings_load(&vertical))
  {
    s_saved_vertical = vertical;
    aqm_ui_set_vertical(vertical);
    if (vertical)
    {
      collect(0);
      aqm_ui_update(&s_data);
    }
  }
  else
  {
    ESP_LOGW("ui", "Display settings unavailable; using side-by-side cards");
  }
  if(!fonts_ok)aqm_ui_message("RESOURCE ERROR","Shared fonts invalid.\nUSB recovery required.");
  lv_indev_t *pointer = lv_indev_create();
  if (!pointer) {
    vQueueDelete(s_keys);
    s_keys = NULL;
    free_snapshot();
    return ESP_ERR_NO_MEM;
  }
  s_settings_requests = xQueueCreate(1, sizeof(settings_request_t));
  s_settings_results = xQueueCreate(1, sizeof(settings_result_t));
  BaseType_t worker = pdFAIL;
  if (s_settings_requests && s_settings_results)
  {
    worker = xTaskCreate(settings_worker, "ui_settings", 6144, NULL, 2, NULL);
  }
  if (worker != pdPASS)
  {
    if (s_settings_requests)
    {
      vQueueDelete(s_settings_requests);
    }
    if (s_settings_results)
    {
      vQueueDelete(s_settings_results);
    }
    s_settings_requests = NULL;
    s_settings_results = NULL;
  }
  lv_indev_set_type(pointer, LV_INDEV_TYPE_POINTER);
  lv_indev_set_read_cb(pointer, pointer_read);
  lv_timer_t *read_timer = lv_indev_get_read_timer(pointer);
  s_pointer_timer = read_timer;
  if (read_timer)
  {
    lv_timer_set_period(read_timer, 16);
  }
  s_generation = aqm_ui_generation();
  return ESP_OK;
}
void ui_task_ready(void)
{
  atomic_store(&s_ui_live,true);
}

uint32_t ui_touch_sleep_update(bool standby)
{
  /* The update worker owns the shared reset until restoration on exit. */
  if (s_data.touch_upgrade_busy)
  {
    return UINT32_MAX;
  }
  uint32_t delay = touch_sleep_update(standby, s_data.touch_sleep_seconds);
  return delay;
}

bool ui_lcd_idle_requested(bool standby)
{
  bool idle = false;
  if (standby)
  {
    bool moving = aqm_ui_home_moving();
    bool animating = aqm_ui_home_animating();
    bool shutdown = power_control_busy();
    bool updating = ota_service_busy();
    bool available = st7305_idle_available();
    idle = available && !moving && !animating && !shutdown && !updating && !s_data.touch_upgrade_busy;
  }
  aqm_ui_set_idle_scan(idle);
  return idle;
}

static void finish_touch_upgrade(touch_upgrade_result_t result)
{
  static const char *const results[] =
  {
    [TOUCH_UPGRADE_OK] = "已验证 0016 / F4B1 和 Boot。\n触摸正在重新初始化。",
    [TOUCH_UPGRADE_BUSY] = "设备未就绪，未写入触摸固件。",
    [TOUCH_UPGRADE_SUPPLY] = "供电不足，未写入触摸固件。",
    [TOUCH_UPGRADE_IDENTITY] = "触摸身份不匹配，未写入。",
    [TOUCH_UPGRADE_READ] = "未能进入升级模式，未写入。\n请检查 R21 和触摸连接。",
    [TOUCH_UPGRADE_MISMATCH] = "原版程序、Boot 或目标校验失败。\n未写入触摸固件。",
    [TOUCH_UPGRADE_PROGRAM] = "写入中断，触摸可能无法使用。\n请保持供电，使用按键操作。",
    [TOUCH_UPGRADE_VERIFY] = "写入后校验失败，请保持供电。\n使用按键操作，检查触摸状态。",
    [TOUCH_UPGRADE_RESTORE] = "面板恢复失败。请保持供电，\n检查触摸和显示状态。"
  };
  s_data.touch_upgrade_busy = false;
  ota_service_power_release();
  board_note_activity();
  s_wait_release = true;
  BaseType_t cleared = xQueueReset(s_keys);
  (void)cleared;
  lv_obj_t *screen = lv_screen_active();
  lv_obj_invalidate(screen);
  collect(0);
  aqm_ui_update(&s_data);
  const char *title = result == TOUCH_UPGRADE_OK ? "触摸固件升级成功" : "触摸固件升级未完成";
  aqm_ui_message(title, results[result]);
}

void ui_tick(unsigned events) {
  static bool data_requested;
  static bool battery_requested;
  static bool initial_sample = true;
  static bool warning_visible;
  bool idle = board_online_standby();
  if (initial_sample || (events & (UI_EVENT_DATA | UI_EVENT_BATTERY)) != 0)
  {
    if (!s_settings_pending && !s_power_pending)
    {
      initial_sample = false;
      power_control_check_battery();
    }
  }
  bool power_busy = power_control_busy();
  touch_set_idle(idle && !power_busy && !s_data.touch_upgrade_busy);
  bool warning = power_control_low_warning();
  if (warning)
  {
    if (!warning_visible)
    {
      warning_visible = true;
      aqm_ui_low_battery();
    }
    return;
  }
  if (warning_visible)
  {
    warning_visible = false;
    BaseType_t cleared = xQueueReset(s_keys);
    (void)cleared;
    s_wait_release = true;
    s_data.power_busy = false;
    aqm_ui_update(&s_data);
    aqm_ui_open(AQM_HOME);
    data_requested = true;
    battery_requested = true;
  }
  if ((events & UI_EVENT_DATA) != 0)
  {
    data_requested = true;
  }
  if ((events & UI_EVENT_BATTERY) != 0)
  {
    battery_requested = true;
  }
  settings_result_t result;
  BaseType_t received = pdFALSE;
  if (s_settings_results)
  {
    received = xQueueReceive(s_settings_results, &result, 0);
  }
  if (received == pdTRUE)
  {
    s_settings_pending = false;
    if (result.request.touch_upgrade)
    {
      finish_touch_upgrade(result.upgrade_result);
      return;
    }
    if (result.request.touch_sleep)
    {
      if (result.status == ESP_OK)
      {
        s_data.touch_sleep_seconds = result.request.seconds;
        aqm_ui_update(&s_data);
      }
      else
      {
        aqm_ui_message("触摸深睡未保存", "已保留原设置，请稍后重试。");
      }
    }
    else if (result.request.proxy)
    {
      s_data.proxy_pending = false;
      collect_proxy_status();
      aqm_ui_update(&s_data);
      if (result.status == ESP_ERR_INVALID_STATE)
      {
        aqm_ui_message("代理设置已更新", "请核对当前代理地址后重试。");
      }
      else if (result.status != ESP_OK)
      {
        aqm_ui_message("代理设置未保存", "存储不可用或写入失败，请稍后重试。");
      }
    }
    else if (result.status == ESP_OK)
    {
      s_saved_vertical = result.request.enabled;
      aqm_ui_set_vertical(result.request.enabled);
      collect(0);
      aqm_ui_update(&s_data);
    }
    else
    {
      aqm_ui_message("显示设置未保存", "存储不可用或写入失败。\n原分屏设置保持不变，请稍后重试。");
    }
  }
  ui_key_event_t key;
  static const aqm_key_t keys[] = {
      [INPUT_EVENT_LEFT_SHORT] = AQM_LEFT,
      [INPUT_EVENT_RIGHT_SHORT] = AQM_RIGHT,
      [INPUT_EVENT_POWER_SHORT] = AQM_SELECT,
      [INPUT_EVENT_POWER_LONG] = AQM_POWER_LONG,
      [INPUT_EVENT_LEFT_LONG] = AQM_LEFT_LONG,
      [INPUT_EVENT_RIGHT_LONG] = AQM_RIGHT_LONG,
  };
  while (s_keys && xQueueReceive(s_keys, &key, 0) == pdTRUE) {
    input_event_t event = key.event;
    if (event >= INPUT_EVENT_LEFT_SHORT && event <= INPUT_EVENT_RIGHT_LONG &&
        !power_control_busy()) {
      bool page_key = event == INPUT_EVENT_LEFT_SHORT || event == INPUT_EVENT_RIGHT_SHORT;
      uint32_t start = (uint32_t)esp_timer_get_time();
      if (page_key)
      {
        st7305_trace_span(ST7305_TRACE_KEY, key.queued_us, start, event);
      }
      aqm_ui_key(keys[event]);
      uint32_t before = aqm_ui_generation();
      aqm_ui_process();
      if (page_key)
      {
        uint32_t end = (uint32_t)esp_timer_get_time();
        uint32_t epoch = aqm_ui_frame_epoch();
        st7305_trace_span(ST7305_TRACE_KEY_DISPATCH, start, end, epoch);
      }
      if (before != aqm_ui_generation()) {
        xQueueReset(s_keys);
        break;
      }
    }
  }
  aqm_ui_process();
  uint32_t now = lv_tick_get();
  uint32_t elapsed = now - s_last_update;
  bool moving = aqm_ui_home_moving();
  bool standby = board_online_standby();
  bool updating = ota_service_busy();
  bool querying = query_service_busy();
  static aqm_page_t previous_page;
  aqm_page_t current_page = aqm_ui_page();
  bool entered_details = current_page != previous_page &&
                         (current_page == AQM_STORAGE || current_page == AQM_POWER || current_page == AQM_TOUCH_FW);
  previous_page = current_page;
  /* A nonblocking card read can miss the final worker notification. Keep
   * checking a visible spinner until the completed report replaces it. */
  bool animating = aqm_ui_home_animating();
  uint32_t interval = standby && !updating && !querying && !animating ? 30000U : 500U;
  bool battery_changed = false;
  if (battery_requested && !moving)
  {
    battery_requested = false;
    battery_changed = refresh_battery();
  }
  if ((elapsed >= interval || data_requested || entered_details) && !moving)
  {
    data_requested = false;
    s_last_update = now;
    uint32_t collect_start = (uint32_t)esp_timer_get_time();
    collect(0);
    uint32_t update_start = (uint32_t)esp_timer_get_time();
    st7305_trace_span(ST7305_TRACE_COLLECT, collect_start, update_start, 0);
    aqm_ui_update(&s_data);
    uint32_t update_end = (uint32_t)esp_timer_get_time();
    st7305_trace_span(ST7305_TRACE_CARD_UPDATE, update_start, update_end, 0);
    if (s_setup_requested && s_data.portal_active)
    {
      s_setup_requested = false;
      aqm_page_t page = aqm_ui_page();
      if (page == AQM_WIFI)
      {
        aqm_ui_open(AQM_WIFI_GUIDE);
      }
    } else if (s_data.wifi_status == AQM_WIFI_ERROR ||
               s_data.wifi_status == AQM_WIFI_UNAVAILABLE)
      s_setup_requested = false;
  }
  else if (battery_changed)
  {
    aqm_ui_update(&s_data);
  }
  if (s_power_pending && !power_control_busy()) {
    s_power_pending = false;
    collect(0);
    aqm_ui_update(&s_data);
    power_control_stage_t stage = power_control_last_stage();
    const char *message = shutdown_failure_message(stage);
    aqm_ui_message("关机未完成", message);
  }
}
