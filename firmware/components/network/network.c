#include "network.h"
#include "board.h"
#include "ota_service.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_netif.h"
#include "esp_random.h"
#include "esp_sleep.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "lwip/ip4_addr.h"
#include "network_store.h"
#include "nvs_flash.h"
#include "soc/soc_caps.h"
#include "ui_events.h"
#include <stdlib.h>

esp_err_t network_portal_start(void);
void network_portal_stop(void);
void network_portal_poll_dns(void);
typedef enum { CMD_SETUP, CMD_STOP, CMD_SCAN, CMD_CONNECT, CMD_SAVE, CMD_SLEEP, CMD_RESUME, CMD_WAKE } command_kind_t;
typedef struct {
    command_kind_t kind;
    network_credentials_t credentials;
    bool wired;
} command_t;
typedef struct
{
    network_state_t state;
    bool portal_active;
    bool scan_busy;
    bool has_ip;
    bool saved;
    bool wired_candidate;
} network_status_t;
static const char *TAG = "network";
static portMUX_TYPE s_lock = portMUX_INITIALIZER_UNLOCKED;
static network_snapshot_t s_state = {.state = NET_UNAVAILABLE};
static char s_token[33];
static QueueHandle_t s_commands;
static SemaphoreHandle_t s_sleep_ack;
static SemaphoreHandle_t s_query_power_ack;
static bool s_query_power_active, s_query_power_done, s_query_waiting;
static uint32_t s_query_power_generation;
static esp_err_t s_query_power_result;
static bool s_initialized, s_wifi_started, s_suspended, s_suspending;
#define NETWORK_WIFI_WAKE (CONFIG_FREERTOS_USE_TICKLESS_IDLE && SOC_WIFI_HW_TSF && SOC_PM_SUPPORT_WIFI_WAKEUP)
#if NETWORK_WIFI_WAKE
static bool s_wifi_wake_registered;
#endif
static bool s_power_mode_known;
static wifi_ps_type_t s_power_mode;
/* Units are AP beacon periods. Use the longer interval only between jobs. */
enum { STATION_LISTEN_BEACONS = 3 };
static bool s_long_listen_blocked;
static int64_t s_power_retry_at;
static int64_t s_discovery_until;
static int64_t s_discovery_wake_at;
static bool s_connect_queued, s_resume_requested;
static bool s_settings_confirmed_missing;
static bool s_attempting, s_candidate, s_pending_save, s_switching, s_have_current;
static network_credentials_t s_current, s_pending, s_saved;
static bool s_have_saved, s_load_pending;
static int64_t s_load_at, s_reconnect_at;
static esp_err_t s_sleep_result;
static esp_netif_t *s_sta, *s_ap;
static void (*s_query_ready_callback)(void);
static uint32_t s_events, s_disconnect_reason;
static uint8_t s_disconnect_bssid[6];
static int8_t s_disconnect_rssi;
static esp_netif_ip_info_t s_ip;
static unsigned s_retries;
static int64_t s_attempt_deadline, s_retry_at, s_switch_deadline, s_save_at, s_portal_deadline, s_close_at;
#define EV_DISCONNECT 1U
#define EV_IP 2U
#define EV_SCAN 4U

void network_log_dns(const char *context)
{
    if (!s_sta)
    {
        ESP_LOGW(TAG, "STA DNS unavailable during %s: interface not initialized", context);
        return;
    }
    const char *names[] = {"main", "backup", "fallback"};
    for (int index = 0; index < 3; index++)
    {
        esp_netif_dns_info_t dns = {0};
        esp_err_t ret = esp_netif_get_dns_info(s_sta, (esp_netif_dns_type_t)index, &dns);
        if (ret != ESP_OK)
        {
            const char *name = esp_err_to_name(ret);
            ESP_LOGW(TAG, "STA DNS %s during %s unavailable: %s", names[index], context, name);
        }
        else if (dns.ip.type == ESP_IPADDR_TYPE_V4)
        {
            ESP_LOGI(TAG, "STA DNS %s during %s: " IPSTR, names[index], context, IP2STR(&dns.ip.u_addr.ip4));
        }
        else
        {
            ESP_LOGI(TAG, "STA DNS %s during %s: address type %u", names[index], context, (unsigned)dns.ip.type);
        }
    }
}

network_snapshot_t network_snapshot(void) {
    portENTER_CRITICAL(&s_lock);
    network_snapshot_t v = s_state;
    v.connect_pending = s_connect_queued;
    portEXIT_CRITICAL(&s_lock);
    return v;
}

bool network_query_ready(void)
{
    portENTER_CRITICAL(&s_lock);
    bool ready = s_state.state == NET_CONNECTED && s_state.ip[0] != '\0';
    portEXIT_CRITICAL(&s_lock);
    return ready;
}

void network_set_query_ready_callback(void (*callback)(void))
{
    portENTER_CRITICAL(&s_lock);
    s_query_ready_callback = callback;
    portEXIT_CRITICAL(&s_lock);
}

bool network_offline_activation_available(void)
{
    portENTER_CRITICAL(&s_lock);
    bool available = s_settings_confirmed_missing && !s_suspending && !s_connect_queued &&
        !s_state.saved && !s_state.wired_candidate && !s_state.ip[0] &&
        (s_state.state == NET_UNCONFIGURED || s_state.state == NET_SETUP);
    portEXIT_CRITICAL(&s_lock);
    return available;
}

static esp_err_t load_saved_settings(network_credentials_t *credentials)
{
    bool confirmed_missing = false;
    esp_err_t ret = network_store_load_status(credentials, &confirmed_missing);
    portENTER_CRITICAL(&s_lock);
    s_settings_confirmed_missing = confirmed_missing;
    portEXIT_CRITICAL(&s_lock);
    return ret;
}

/* Control flow needs only these fields. A full snapshot includes the scan
 * results, strings, and portal password and can reserve a large stack slot
 * at each call site even if the caller reads only one field. */
static network_status_t read_status(void)
{
    portENTER_CRITICAL(&s_lock);
    network_status_t status = {
        .state = s_state.state,
        .portal_active = s_state.portal_active,
        .scan_busy = s_state.scan_busy,
        .has_ip = s_state.ip[0] != '\0',
        .saved = s_state.saved,
        .wired_candidate = s_state.wired_candidate,
    };
    portEXIT_CRITICAL(&s_lock);
    return status;
}
static void state(network_state_t value, const char *message)
{
    const char *next_message = message ? message : "";
    void (*ready_callback)(void) = NULL;
    portENTER_CRITICAL(&s_lock);
    bool changed = s_state.state != value || strcmp(s_state.message, next_message) != 0;
    if ((s_state.state == NET_CONNECTED) != (value == NET_CONNECTED))
    {
        ready_callback = s_query_ready_callback;
    }
    s_state.state = value;
    snprintf(s_state.message, sizeof(s_state.message), "%s", next_message);
    portEXIT_CRITICAL(&s_lock);
    if (ready_callback)
    {
        ready_callback();
    }
    if (changed)
    {
        ui_events_post(UI_EVENT_DATA);
    }
}
static const char *disconnect_message(uint32_t reason)
{
    switch (reason)
    {
        case WIFI_REASON_AUTH_EXPIRE:
            return "无线认证超时或被路由器终止，请检查 2.4 GHz 接入设置";
        case WIFI_REASON_AUTH_FAIL:
        case WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT:
        case WIFI_REASON_HANDSHAKE_TIMEOUT:
        case WIFI_REASON_802_1X_AUTH_FAILED:
            return "认证或握手失败，请检查密码和路由器设置";
        case WIFI_REASON_NO_AP_FOUND:
            return "未找到目标网络，请检查名称和覆盖范围";
        case WIFI_REASON_NO_AP_FOUND_W_COMPATIBLE_SECURITY:
        case WIFI_REASON_NO_AP_FOUND_IN_AUTHMODE_THRESHOLD:
        case WIFI_REASON_GROUP_CIPHER_INVALID:
        case WIFI_REASON_PAIRWISE_CIPHER_INVALID:
        case WIFI_REASON_AKMP_INVALID:
        case WIFI_REASON_CIPHER_SUITE_REJECTED:
            return "网络安全设置不兼容，请检查路由器设置";
        case WIFI_REASON_ASSOC_FAIL:
        case WIFI_REASON_ASSOC_TOOMANY:
        case WIFI_REASON_ASSOC_NOT_AUTHED:
        case WIFI_REASON_ASSOC_COMEBACK_TIME_TOO_LONG:
            return "无线关联失败，请检查路由器状态";
        case WIFI_REASON_BEACON_TIMEOUT:
        case WIFI_REASON_NO_AP_FOUND_IN_RSSI_THRESHOLD:
        case WIFI_REASON_TIMEOUT:
            return "无线信号或连接超时，请检查网络覆盖";
        default:
            return "无法连接，请检查网络和信号";
    }
}
static void wake_worker(void)
{
    if (s_commands)
    {
        command_t wake = {.kind = CMD_WAKE};
        /* A full queue already makes the worker runnable; event bits are durable until read. */
        BaseType_t queued = xQueueSend(s_commands, &wake, 0);
        (void)queued;
    }
}

void network_power_policy_changed(void)
{
    wake_worker();
}

void network_discovery_seen(void)
{
    /* Cover the next two desktop discovery ticks. Regular unicast traffic
     * and the management heartbeat never extend this window. */
    int64_t now = esp_timer_get_time();
    portENTER_CRITICAL(&s_lock);
    bool notify = now >= s_discovery_until;
    s_discovery_until = now + 5000000;
    portEXIT_CRITICAL(&s_lock);
    if (notify)
    {
        wake_worker();
    }
}

static bool station_on_battery(void)
{
    board_voltage_t supply = board_vbus_voltage();
    return supply.valid && supply.error == ESP_OK && supply.input_mv < CONFIG_BOARD_VBUS_ABSENT_MV;
}

/* Keep the existing query wait gate, including the untouched boot window.
 * A local gesture never grants a new server wait exemption. */
static bool query_idle_allowed(bool battery)
{
    bool standby = board_online_standby();
    if (standby)
    {
        return true;
    }
    bool untouched = board_wifi_boot_idle();
    return untouched && battery;
}

bool network_query_wait_begin(void)
{
    bool battery = station_on_battery();
    bool standby = query_idle_allowed(battery);
    bool updating = ota_service_busy();
    if (!standby || updating || !battery)
    {
        return false;
    }
    portENTER_CRITICAL(&s_lock);
    bool allowed = s_query_power_active && s_query_power_done && s_query_power_result == ESP_OK &&
                   s_state.state == NET_CONNECTED && !s_state.portal_active && !s_state.scan_busy;
    if (allowed)
    {
        s_query_waiting = true;
    }
    portEXIT_CRITICAL(&s_lock);
    if (allowed)
    {
        /* CMD_WAKE carries no state. The network task always reads the current
         * request, even after a short response or a newer query has started. */
        wake_worker();
    }
    return allowed;
}

void network_query_wait_end(void)
{
    portENTER_CRITICAL(&s_lock);
    bool notify = s_query_waiting;
    s_query_waiting = false;
    portEXIT_CRITICAL(&s_lock);
    if (notify)
    {
        wake_worker();
    }
}

void network_query_power_release(void)
{
    if (s_query_power_ack)
    {
        portENTER_CRITICAL(&s_lock);
        s_query_power_active = false;
        s_query_waiting = false;
        portEXIT_CRITICAL(&s_lock);
        wake_worker();
    }
}

esp_err_t network_query_power_acquire(void)
{
    if (!s_query_power_ack)
    {
        /* A failed network initialization cannot produce an online request. */
        return ESP_OK;
    }
    int64_t started = esp_timer_get_time();
    const int64_t deadline = started + 1000000;
    portENTER_CRITICAL(&s_lock);
    uint32_t generation = ++s_query_power_generation;
    s_query_power_active = true;
    s_query_power_done = false;
    s_query_waiting = false;
    portEXIT_CRITICAL(&s_lock);
    wake_worker();
    for (;;)
    {
        portENTER_CRITICAL(&s_lock);
        bool complete = generation == s_query_power_generation && s_query_power_done;
        esp_err_t result = s_query_power_result;
        portEXIT_CRITICAL(&s_lock);
        if (complete)
        {
            if (result != ESP_OK)
            {
                network_query_power_release();
            }
            return result;
        }
        int64_t now = esp_timer_get_time();
        if (now >= deadline)
        {
            network_query_power_release();
            return ESP_ERR_TIMEOUT;
        }
        uint32_t remaining_ms = (uint32_t)((deadline - now + 999) / 1000);
        TickType_t ticks = pdMS_TO_TICKS(remaining_ms);
        BaseType_t notified = xSemaphoreTake(s_query_power_ack, ticks ? ticks : 1);
        (void)notified;
    }
}

static void event_handler(void *arg, esp_event_base_t base, int32_t id, void *event) {
    (void)arg;
    portENTER_CRITICAL(&s_lock);
    bool was_empty = s_events == 0;
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        const wifi_event_sta_disconnected_t *disconnect = event;
        s_disconnect_reason = disconnect->reason;
        memcpy(s_disconnect_bssid, disconnect->bssid, sizeof(s_disconnect_bssid));
        s_disconnect_rssi = disconnect->rssi;
        /* Keep the latest link event, independently of a completed scan. */
        s_events &= ~EV_IP;
        s_events |= EV_DISCONNECT;
    }
    if (base == WIFI_EVENT && id == WIFI_EVENT_SCAN_DONE)
        s_events |= EV_SCAN;
    if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        s_ip = ((ip_event_got_ip_t *)event)->ip_info;
        s_events &= ~EV_DISCONNECT;
        s_events |= EV_IP;
    }
    bool notify = was_empty && s_events != 0;
    portEXIT_CRITICAL(&s_lock);
    if (notify)
    {
        wake_worker();
    }
}
void network_portal_token(char out[33]) {
    portENTER_CRITICAL(&s_lock);
    memcpy(out, s_token, 33);
    portEXIT_CRITICAL(&s_lock);
}
bool network_portal_authorize(const char *token)
{
    char actual[33];
    portENTER_CRITICAL(&s_lock);
    bool portal_active = s_state.portal_active;
    memcpy(actual, s_token, sizeof(actual));
    portEXIT_CRITICAL(&s_lock);
    if (!portal_active)
    {
        return false;
    }
    bool authorized = net_token_equal(actual, token);
    return authorized;
}
static esp_err_t post_command(command_kind_t kind, const network_credentials_t *credentials, bool wired)
{
    bool ota_busy = ota_service_busy();
    if (ota_busy || !s_commands)
    {
        return ESP_ERR_INVALID_STATE;
    }
    portENTER_CRITICAL(&s_lock);
    bool paused = s_suspending;
    portEXIT_CRITICAL(&s_lock);
    if (paused && kind != CMD_RESUME && kind != CMD_SLEEP)
    {
        return ESP_ERR_INVALID_STATE;
    }
    command_t cmd = {.kind = kind, .wired = wired};
    if (credentials)
    {
        cmd.credentials = *credentials;
    }
    BaseType_t sent = xQueueSend(s_commands, &cmd, 0);
    memset(&cmd, 0, sizeof(cmd));
    esp_err_t result = sent == pdTRUE ? ESP_OK : ESP_ERR_TIMEOUT;
    return result;
}
static esp_err_t post(command_kind_t kind, const network_credentials_t *credentials)
{
    esp_err_t ret = post_command(kind, credentials, false);
    return ret;
}
esp_err_t network_start_setup(void) { return post(CMD_SETUP, NULL); }
esp_err_t network_stop_setup(void) { return post(CMD_STOP, NULL); }
static esp_err_t queue_scan(bool wired)
{
    portENTER_CRITICAL(&s_lock);
    bool allowed = s_state.portal_active != wired && !s_connect_queued &&
                   s_state.state != NET_UNAVAILABLE && s_state.state != NET_PAUSED &&
                   s_state.state != NET_CONNECTING &&
                   s_state.scan_state != NET_SCAN_QUEUED && !s_state.scan_busy;
    if (allowed)
    {
        s_state.scan_count = 0;
        s_state.scan_state = NET_SCAN_QUEUED;
    }
    portEXIT_CRITICAL(&s_lock);
    if (!allowed)
    {
        return ESP_ERR_INVALID_STATE;
    }
    esp_err_t ret = post_command(CMD_SCAN, NULL, wired);
    if (ret != ESP_OK)
    {
        portENTER_CRITICAL(&s_lock);
        s_state.scan_state = NET_SCAN_ERROR;
        portEXIT_CRITICAL(&s_lock);
    }
    ui_events_post(UI_EVENT_DATA);
    return ret;
}
esp_err_t network_scan(void)
{
    esp_err_t ret = queue_scan(false);
    return ret;
}
esp_err_t network_wired_scan(void)
{
    esp_err_t ret = queue_scan(true);
    return ret;
}
static esp_err_t retry_save(bool wired)
{
    network_status_t status = read_status();
    if (status.state != NET_CONNECTED || !status.has_ip || status.saved ||
        (wired && (status.portal_active || !status.wired_candidate)))
    {
        return ESP_ERR_INVALID_STATE;
    }
    esp_err_t ret = post_command(CMD_SAVE, NULL, wired);
    return ret;
}
esp_err_t network_retry_save(void)
{
    esp_err_t ret = retry_save(false);
    return ret;
}
esp_err_t network_wired_save(void)
{
    esp_err_t ret = retry_save(true);
    return ret;
}
static esp_err_t submit_credentials(const network_credentials_t *c, bool wired)
{
    if (!c)
    {
        return ESP_ERR_INVALID_ARG;
    }
    bool valid = net_credentials_valid(c);
    if (!valid)
    {
        return ESP_ERR_INVALID_ARG;
    }
    portENTER_CRITICAL(&s_lock);
    if (s_connect_queued || s_state.portal_active == wired || s_state.state == NET_CONNECTING ||
        s_state.state == NET_UNAVAILABLE || s_state.state == NET_PAUSED)
    {
        portEXIT_CRITICAL(&s_lock);
        return ESP_ERR_INVALID_STATE;
    }
    s_connect_queued = true;
    portEXIT_CRITICAL(&s_lock);
    esp_err_t ret = post_command(CMD_CONNECT, c, wired);
    if (ret != ESP_OK)
    {
        portENTER_CRITICAL(&s_lock);
        s_connect_queued = false;
        portEXIT_CRITICAL(&s_lock);
    }
    ui_events_post(UI_EVENT_DATA);
    return ret;
}
esp_err_t network_submit_credentials(const network_credentials_t *credentials)
{
    esp_err_t ret = submit_credentials(credentials, false);
    return ret;
}
esp_err_t network_wired_connect(const network_credentials_t *credentials)
{
    esp_err_t ret = submit_credentials(credentials, true);
    return ret;
}
esp_err_t network_wired_cancel(void)
{
    network_status_t status = read_status();
    if (status.portal_active || !status.wired_candidate)
    {
        return ESP_ERR_INVALID_STATE;
    }
    esp_err_t ret = post_command(CMD_STOP, NULL, true);
    return ret;
}
static esp_err_t initialize(void) {
    esp_err_t ret = nvs_flash_init();
    if (ret != ESP_OK)
        return ret; /* Never erase NVS automatically. */
    ret = esp_netif_init();
    if (ret != ESP_OK && ret != ESP_ERR_INVALID_STATE)
        return ret;
    ret = esp_event_loop_create_default();
    if (ret != ESP_OK && ret != ESP_ERR_INVALID_STATE)
        return ret;
    s_sta = esp_netif_create_default_wifi_sta();
    s_ap = esp_netif_create_default_wifi_ap();
    if (!s_sta || !s_ap)
        return ESP_ERR_NO_MEM;
    esp_netif_ip_info_t ip = {0};
    IP4_ADDR(&ip.ip, 192, 168, 4, 1);
    IP4_ADDR(&ip.gw, 192, 168, 4, 1);
    IP4_ADDR(&ip.netmask, 255, 255, 255, 0);
    ret = esp_netif_dhcps_stop(s_ap);
    if (ret != ESP_OK && ret != ESP_ERR_ESP_NETIF_DHCP_ALREADY_STOPPED)
    {
        return ret;
    }
    ret = esp_netif_set_ip_info(s_ap, &ip);
    if (ret != ESP_OK)
        return ret;
    uint8_t offer_dns = 1;
    esp_netif_dns_info_t dns = {0};
    dns.ip.type = ESP_IPADDR_TYPE_V4;
    dns.ip.u_addr.ip4.addr = ip.ip.addr;
    ret = esp_netif_dhcps_option(s_ap, ESP_NETIF_OP_SET, ESP_NETIF_DOMAIN_NAME_SERVER, &offer_dns,
                                 sizeof(offer_dns));
    if (ret != ESP_OK)
        return ret;
    ret = esp_netif_set_dns_info(s_ap, ESP_NETIF_DNS_MAIN, &dns);
    if (ret != ESP_OK)
        return ret;
    ret = esp_netif_dhcps_start(s_ap);
    if (ret != ESP_OK)
    {
        return ret;
    }
    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    cfg.nvs_enable = 0;
    ret = esp_wifi_init(&cfg);
    if (ret != ESP_OK)
        return ret;
#if NETWORK_WIFI_WAKE
    s_wifi_wake_registered = true;
#endif
    if ((ret = esp_wifi_set_storage(WIFI_STORAGE_RAM)) != ESP_OK)
        return ret;
    if ((ret = esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, event_handler, NULL)) != ESP_OK)
        return ret;
    if ((ret = esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, event_handler, NULL)) != ESP_OK)
        return ret;
    if ((ret = esp_wifi_set_mode(WIFI_MODE_STA)) != ESP_OK)
        return ret;
    /* Favor reliable, low-latency LAN management while Wi-Fi is awake.
     * System sleep still stops the Wi-Fi driver through CMD_SLEEP. */
    esp_err_t bandwidth = esp_wifi_set_bandwidth(WIFI_IF_STA, WIFI_BW20);
    if (bandwidth != ESP_OK)
    {
        const char *name = esp_err_to_name(bandwidth);
        ESP_LOGW(TAG, "Could not select 20 MHz STA bandwidth: %s", name);
    }
    esp_err_t power_save = esp_wifi_set_ps(WIFI_PS_NONE);
    s_power_mode_known = power_save == ESP_OK;
    s_power_mode = WIFI_PS_NONE;
    if (power_save != ESP_OK)
    {
        const char *name = esp_err_to_name(power_save);
        ESP_LOGW(TAG, "Could not disable Wi-Fi modem sleep: %s", name);
    }
    if ((ret = esp_wifi_start()) != ESP_OK)
        return ret;
    s_wifi_started = true;
    s_initialized = true;
    return ESP_OK;
}
static void close_portal(void)
{
    network_status_t status = read_status();
    if (!status.portal_active)
    {
        return;
    }
    network_portal_stop();
    (void)esp_wifi_set_mode(WIFI_MODE_STA);
    portENTER_CRITICAL(&s_lock);
    s_state.portal_active = false;
    s_state.ap_password[0] = 0;
    memset(s_token, 0, sizeof(s_token));
    portEXIT_CRITICAL(&s_lock);
    s_portal_deadline = s_close_at = 0;
    ui_events_post(UI_EVENT_DATA);
}
static esp_err_t open_portal(void)
{
    if (!s_initialized || s_suspended)
    {
        return ESP_ERR_INVALID_STATE;
    }
    network_status_t status = read_status();
    if (status.portal_active)
    {
        s_portal_deadline = esp_timer_get_time() + 600000000;
        s_close_at = 0;
        return ESP_OK;
    }
    uint8_t mac[6], token_bytes[16];
    esp_err_t ret = esp_read_mac(mac, ESP_MAC_WIFI_SOFTAP);
    if (ret != ESP_OK)
    {
        return ret;
    }
    esp_fill_random(token_bytes, sizeof(token_bytes));
    wifi_config_t cfg = {0};
    snprintf((char *)cfg.ap.ssid, sizeof(cfg.ap.ssid), "AQM-%02X%02X%02X", mac[3], mac[4], mac[5]);
    /* Stable FNV-1a over the six AP MAC bytes; the portal token stays per-session. */
    uint32_t mac_hash = UINT32_C(2166136261);
    for (size_t i = 0; i < sizeof(mac); ++i)
    {
        mac_hash ^= mac[i];
        mac_hash *= UINT32_C(16777619);
    }
    unsigned long suffix = mac_hash % 100000U;
    snprintf((char *)cfg.ap.password, sizeof(cfg.ap.password), "ESP%05lu", suffix);
    cfg.ap.ssid_len = (uint8_t)strlen((char *)cfg.ap.ssid);
    cfg.ap.channel = 6;
    cfg.ap.max_connection = 2;
    cfg.ap.authmode = WIFI_AUTH_WPA2_PSK;
    ret = esp_wifi_set_mode(WIFI_MODE_APSTA);
    if (ret != ESP_OK)
        return ret;
    ret = esp_wifi_set_config(WIFI_IF_AP, &cfg);
    if (ret != ESP_OK) {
        esp_wifi_set_mode(WIFI_MODE_STA);
        return ret;
    }
    portENTER_CRITICAL(&s_lock);
    snprintf(s_state.ap_ssid, sizeof(s_state.ap_ssid), "%s", cfg.ap.ssid);
    snprintf(s_state.ap_password, sizeof(s_state.ap_password), "%.8s", cfg.ap.password);
    snprintf(s_state.setup_url, sizeof(s_state.setup_url), "http://192.168.4.1");
    for (unsigned i = 0; i < 16; i++)
        snprintf(s_token + 2 * i, 3, "%02x", token_bytes[i]);
    s_state.portal_active = true;
    portEXIT_CRITICAL(&s_lock);
    ret = network_portal_start();
    if (ret != ESP_OK) {
        close_portal();
        return ret;
    }
    s_portal_deadline = esp_timer_get_time() + 600000000;
    s_close_at = 0;
    status = read_status();
    network_state_t next = NET_SETUP;
    if (s_attempting)
    {
        next = NET_CONNECTING;
    }
    else if (status.has_ip)
    {
        next = NET_CONNECTED;
    }
    state(next, "连接屏幕显示的热点，在手机填写网络");
    return ESP_OK;
}
static void stop_scan(void)
{
    network_status_t status = read_status();
    if (status.scan_busy)
    {
        (void)esp_wifi_scan_stop();
        esp_wifi_clear_ap_list();
    }
    portENTER_CRITICAL(&s_lock);
    s_state.scan_busy = false;
    if (s_state.scan_state == NET_SCAN_SCANNING)
    {
        s_state.scan_state = NET_SCAN_IDLE;
    }
    s_events &= ~EV_SCAN;
    portEXIT_CRITICAL(&s_lock);
}
static void start_scan(bool wired)
{
    network_status_t status = read_status();
    esp_err_t ret = ESP_ERR_INVALID_STATE;
    if (s_initialized && s_wifi_started && !s_suspended &&
        status.portal_active != wired && !s_attempting && !status.scan_busy)
    {
        wifi_scan_config_t config = {.show_hidden = false, .scan_type = WIFI_SCAN_TYPE_ACTIVE};
        ret = esp_wifi_scan_start(&config, false);
    }
    portENTER_CRITICAL(&s_lock);
    s_state.scan_busy = ret == ESP_OK;
    s_state.scan_state = ret == ESP_OK ? NET_SCAN_SCANNING : NET_SCAN_ERROR;
    portEXIT_CRITICAL(&s_lock);
    ui_events_post(UI_EVENT_DATA);
}
static esp_err_t apply_connection(void) {
    wifi_config_t cfg = {0};
    size_t ssid_len = strlen(s_current.ssid);
    size_t password_len = strlen(s_current.password);
    memcpy(cfg.sta.ssid, s_current.ssid, ssid_len);
    memcpy(cfg.sta.password, s_current.password, password_len);
    cfg.sta.scan_method = WIFI_ALL_CHANNEL_SCAN;
    cfg.sta.listen_interval = s_long_listen_blocked ? 0 : STATION_LISTEN_BEACONS;
    cfg.sta.threshold.authmode = password_len ? WIFI_AUTH_WPA2_PSK : WIFI_AUTH_OPEN;
    cfg.sta.pmf_cfg.capable = true;
    cfg.sta.pmf_cfg.required = false;
    esp_err_t ret = esp_wifi_set_config(WIFI_IF_STA, &cfg);
    memset(&cfg, 0, sizeof(cfg));
    if (ret == ESP_OK)
        ret = esp_wifi_connect();
    if (ret != ESP_OK) {
        s_attempting = false;
        s_have_current = false;
        if (!s_candidate && s_have_saved)
            s_reconnect_at = esp_timer_get_time() + 30000000;
        state(NET_ERROR, "无法启动连接，请重试");
    }
    return ret;
}
static void begin_connection(const network_credentials_t *credentials, bool candidate, bool wired)
{
    stop_scan();
    s_reconnect_at = s_close_at = 0;
    s_pending = *credentials;
    s_candidate = candidate;
    s_pending_save = false;
    s_retries = 0;
    s_retry_at = 0;
    s_attempting = true;
    s_attempt_deadline = esp_timer_get_time() + 45000000;
    s_switch_deadline = esp_timer_get_time() + 500000;
    portENTER_CRITICAL(&s_lock);
    snprintf(s_state.ssid, sizeof(s_state.ssid), "%s", credentials->ssid);
    s_state.ip[0] = 0;
    s_state.disconnect_reason = 0;
    s_state.saved = !candidate;
    s_state.wired_candidate = candidate && wired;
    portEXIT_CRITICAL(&s_lock);
    state(NET_CONNECTING, "正在连接网络");
    esp_err_t ret = esp_wifi_disconnect();
    s_switching = ret == ESP_OK;
    if (!s_switching) {
        s_current = s_pending;
        memset(&s_pending, 0, sizeof(s_pending));
        s_have_current = true;
        apply_connection();
    }
}
static void save_connected(void)
{
    esp_err_t ret = network_store_save(&s_current);
    s_save_at = esp_timer_get_time() + 2000000;
    if (ret == ESP_OK)
    {
        s_candidate = false;
        s_pending_save = false;
        s_saved = s_current;
        s_have_saved = true;
        s_load_pending = false;
        portENTER_CRITICAL(&s_lock);
        s_settings_confirmed_missing = false;
        s_state.saved = true;
        s_state.wired_candidate = false;
        portEXIT_CRITICAL(&s_lock);
        state(NET_CONNECTED, "已连接，网络设置已保存");
        network_status_t status = read_status();
        if (status.portal_active)
        {
            int64_t now = esp_timer_get_time();
            s_close_at = now + 60000000;
        }
    }
    else
    {
        state(NET_CONNECTED, ret == ESP_ERR_INVALID_STATE ? "已连接但未保存：请检查内部配置卷是否已初始化"
                                                          : "已连接但保存失败：检查配置盘是否已格式化");
    }
}
static void scan_done(void) {
    wifi_ap_record_t *records = calloc(NETWORK_SCAN_MAX, sizeof(*records));
    uint16_t count = NETWORK_SCAN_MAX;
    esp_err_t ret = records ? esp_wifi_scan_get_ap_records(&count, records) : ESP_ERR_NO_MEM;
    if (ret != ESP_OK)
        esp_wifi_clear_ap_list();
    portENTER_CRITICAL(&s_lock);
    s_state.scan_count = 0;
    s_state.scan_busy = false;
    s_state.scan_state = ret == ESP_OK ? NET_SCAN_DONE : NET_SCAN_ERROR;
    if (ret == ESP_OK)
        for (unsigned i = 0; i < count; i++) {
            size_t len = strnlen((char *)records[i].ssid, 32);
            if (!len || !net_utf8(records[i].ssid, len))
                continue;
            network_ap_t *ap = &s_state.scan[s_state.scan_count++];
            memcpy(ap->ssid, records[i].ssid, len);
            ap->ssid[len] = 0;
            ap->rssi = records[i].rssi;
            ap->secured = records[i].authmode != WIFI_AUTH_OPEN;
        }
    portEXIT_CRITICAL(&s_lock);
    free(records);
    ui_events_post(UI_EVENT_DATA);
}
static void update_station_power(const network_status_t *status, int64_t now)
{
    portENTER_CRITICAL(&s_lock);
    bool query_active = s_query_power_active;
    bool waiting = s_query_waiting;
    int64_t discovery_until = s_discovery_until;
    bool confirm = query_active && !s_query_power_done;
    uint32_t generation = s_query_power_generation;
    portEXIT_CRITICAL(&s_lock);
    if (!confirm && (!s_wifi_started || now < s_power_retry_at))
    {
        return;
    }
    bool battery = station_on_battery();
    bool standby = query_idle_allowed(battery);
    bool updating = ota_service_busy();
    bool connected = status->has_ip && !status->portal_active && !status->scan_busy && !s_attempting && !updating;
    wifi_ps_type_t wanted = WIFI_PS_NONE;
    s_discovery_wake_at = 0;
    /* Local input raises the CPU and panel rates but needs no continuous RX.
     * A query must first get an awake acknowledgement. Even eligible server
     * waits keep the previous MIN_MODEM policy and interaction guard. */
    if (connected && !query_active && battery && status->saved && status->state == NET_CONNECTED)
    {
        bool discovering = now < discovery_until;
        wanted = (s_long_listen_blocked || discovering) ? WIFI_PS_MIN_MODEM : WIFI_PS_MAX_MODEM;
        if (discovering && !s_long_listen_blocked)
        {
            s_discovery_wake_at = discovery_until;
        }
    }
    else if (connected && standby && (!query_active || waiting))
    {
        wanted = WIFI_PS_MIN_MODEM;
    }
    esp_err_t result = ESP_OK;
    s_power_retry_at = 0;
    if (s_wifi_started && (!s_power_mode_known || wanted != s_power_mode))
    {
        result = esp_wifi_set_ps(wanted);
        if (result != ESP_OK && wanted == WIFI_PS_MAX_MODEM)
        {
            s_long_listen_blocked = true;
            wanted = WIFI_PS_MIN_MODEM;
            result = esp_wifi_set_ps(wanted);
        }
        if (result == ESP_OK)
        {
            s_power_mode = wanted;
            s_power_mode_known = true;
        }
        else
        {
            s_power_retry_at = now + 1000000;
        }
    }
    if (confirm)
    {
        portENTER_CRITICAL(&s_lock);
        bool acknowledge = s_query_power_active && generation == s_query_power_generation;
        if (acknowledge)
        {
            s_query_power_result = result;
            s_query_power_done = true;
        }
        portEXIT_CRITICAL(&s_lock);
        if (acknowledge)
        {
            BaseType_t notified = xSemaphoreGive(s_query_power_ack);
            (void)notified;
        }
    }
}

static TickType_t network_wait_ticks(void)
{
    if (s_suspended)
    {
        return portMAX_DELAY;
    }
    bool standby = board_online_standby();
    network_status_t status = read_status();
    bool idle = standby && !status.portal_active && !status.scan_busy &&
                !s_attempting && !s_pending_save;
    bool updating = ota_service_busy();
    portENTER_CRITICAL(&s_lock);
    bool query_needs_radio = s_query_power_active && !s_query_waiting;
    portEXIT_CRITICAL(&s_lock);
    bool settled = idle && !updating && !query_needs_radio && status.state == NET_CONNECTED && status.has_ip &&
                   status.saved && s_wifi_started && s_power_mode_known && !s_power_retry_at &&
                   (s_power_mode == WIFI_PS_MIN_MODEM || s_power_mode == WIFI_PS_MAX_MODEM) && !s_load_pending &&
                   !s_reconnect_at && !s_close_at;
    if (settled)
    {
        if (s_discovery_wake_at)
        {
            int64_t now = esp_timer_get_time();
            int64_t remaining = s_discovery_wake_at - now;
            uint32_t delay_ms = remaining > 0 ? (uint32_t)((remaining + 999) / 1000) : 0;
            TickType_t ticks = pdMS_TO_TICKS(delay_ms);
            return ticks ? ticks : 1;
        }
        /* Driver events, local standby changes and OTA wake this queue explicitly. */
        return portMAX_DELAY;
    }
    return pdMS_TO_TICKS(idle ? 100 : 30);
}

static void task(void *arg)
{
    (void)arg;
    esp_err_t ret = initialize();
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Wi-Fi init failed: %s", esp_err_to_name(ret));
        state(NET_UNAVAILABLE, "Wi-Fi初始化失败，请重启设备");
    } else {
        network_credentials_t stored;
        esp_err_t load = load_saved_settings(&stored);
        if (load == ESP_OK) {
            s_saved = stored;
            s_have_saved = true;
            begin_connection(&stored, false, false);
        } else {
            s_load_pending = load != ESP_ERR_NOT_FOUND;
            s_load_at = esp_timer_get_time() + 2000000;
            state(NET_UNCONFIGURED, s_load_pending ? "配置盘暂不可读，归还后自动连接" : "点击开始配网");
        }
        memset(&stored, 0, sizeof(stored));
    }
    for (;;) {
        command_t cmd;
        portENTER_CRITICAL(&s_lock);
        bool resume = s_resume_requested;
        s_resume_requested = false;
        portEXIT_CRITICAL(&s_lock);
        bool got;
        if (resume) {
            cmd = (command_t){.kind = CMD_RESUME};
            got = true;
        }
        else
        {
            TickType_t wait = network_wait_ticks();
            BaseType_t received = xQueueReceive(s_commands, &cmd, wait);
            got = received == pdTRUE && cmd.kind != CMD_WAKE;
        }
        if (got)
        {
            bool acquired = ota_service_network_acquire();
            if (!acquired)
            {
                portENTER_CRITICAL(&s_lock);
                if (cmd.kind == CMD_CONNECT)
                {
                    s_connect_queued = false;
                }
                if (cmd.kind == CMD_SCAN)
                {
                    s_state.scan_state = NET_SCAN_ERROR;
                }
                portEXIT_CRITICAL(&s_lock);
                memset(&cmd, 0, sizeof(cmd));
                got = false;
            }
        }
        if (got) {
            if (cmd.kind == CMD_SLEEP) {
                /* Recheck in the owning task: a connect command may have preceded sleep. */
                portENTER_CRITICAL(&s_lock);
                bool requested = s_suspending;
                portEXIT_CRITICAL(&s_lock);
                esp_err_t stopped = ESP_ERR_INVALID_STATE;
                if (requested && !s_attempting && !s_pending_save) {
                    stop_scan();
                    close_portal();
                    stopped = s_wifi_started ? esp_wifi_stop() : ESP_OK;
                    if (stopped == ESP_OK) {
                        s_wifi_started = false;
                        s_power_mode_known = false;
                        s_attempting = s_switching = false;
                        s_candidate = false;
                        s_pending_save = false;
                        s_have_current = s_have_saved;
                        if (s_have_saved)
                            s_current = s_saved;
                        s_suspended = true;
#if NETWORK_WIFI_WAKE
                        stopped = esp_sleep_disable_wifi_wakeup();
#endif
                        portENTER_CRITICAL(&s_lock);
                        s_state.ip[0] = 0;
                        s_state.wired_candidate = false;
                        s_events = 0;
                        portEXIT_CRITICAL(&s_lock);
                        state(NET_PAUSED, "网络已暂停");
                    }
                }
                portENTER_CRITICAL(&s_lock);
                s_sleep_result = stopped;
                portEXIT_CRITICAL(&s_lock);
                xSemaphoreGive(s_sleep_ack);
            } else if (cmd.kind == CMD_RESUME) {
                bool was_suspended = s_suspended;
                portENTER_CRITICAL(&s_lock);
                s_suspending = false;
                portEXIT_CRITICAL(&s_lock);
                if (was_suspended) {
                    esp_err_t started = ESP_ERR_INVALID_STATE;
                    esp_err_t wake_restore = ESP_OK;
#if NETWORK_WIFI_WAKE
                    if (s_wifi_wake_registered)
                    {
                        wake_restore = esp_sleep_enable_wifi_wakeup();
                    }
#endif
                    if (s_initialized && wake_restore == ESP_OK) {
                        started = esp_wifi_set_mode(WIFI_MODE_STA);
                        if (started == ESP_OK)
                            started = esp_wifi_start();
                    }
                    if (started == ESP_OK) {
                        s_wifi_started = true;
                        s_suspended = false;
                        if (s_have_saved)
                            begin_connection(&s_saved, false, false);
                        else
                            state(NET_UNCONFIGURED, "点击开始配网");
                    } else
                        state(NET_UNAVAILABLE, "无线服务恢复失败，请重启设备");
                }
            }
            else if (cmd.kind == CMD_SCAN)
            {
                start_scan(cmd.wired);
            }
            else if (s_initialized && !s_suspended)
            {
                if (cmd.kind == CMD_SETUP) {
                    ret = open_portal();
                    if (ret != ESP_OK)
                        state(NET_ERROR, "热点启动失败，请重试");
                }
                network_status_t status = read_status();
                if (cmd.kind == CMD_STOP && (!cmd.wired || (!status.portal_active && status.wired_candidate)))
                {
                    stop_scan();
                    bool discard = s_candidate || s_pending_save;
                    if (discard) {
                        s_candidate = s_pending_save = s_attempting = s_switching = false;
                        s_have_current = false;
                        s_retry_at = 0;
                        memset(&s_current, 0, sizeof(s_current));
                        memset(&s_pending, 0, sizeof(s_pending));
                        esp_wifi_disconnect();
                        portENTER_CRITICAL(&s_lock);
                        s_state.ip[0] = 0;
                        s_state.saved = false;
                        s_state.wired_candidate = false;
                        s_state.disconnect_reason = 0;
                        portEXIT_CRITICAL(&s_lock);
                    }
                    close_portal();
                    if (discard && s_have_saved)
                    {
                        begin_connection(&s_saved, false, false);
                    }
                    else
                    {
                        status = read_status();
                        network_state_t next = s_have_current && status.has_ip ? NET_CONNECTED : NET_UNCONFIGURED;
                        const char *message = discard ? "已放弃未保存修改，原文件保持不变" : "热点已关闭";
                        state(next, message);
                    }
                }
                if (cmd.kind == CMD_CONNECT && status.portal_active != cmd.wired && !s_attempting)
                {
                    begin_connection(&cmd.credentials, true, cmd.wired);
                }
                if (cmd.kind == CMD_SAVE && s_pending_save && status.has_ip &&
                    (!cmd.wired || (!status.portal_active && status.wired_candidate)))
                {
                    save_connected();
                }
            }
            if (cmd.kind == CMD_CONNECT)
            {
                portENTER_CRITICAL(&s_lock);
                s_connect_queued = false;
                portEXIT_CRITICAL(&s_lock);
            }
            memset(&cmd, 0, sizeof(cmd));
            ota_service_network_release();
        }
        portENTER_CRITICAL(&s_lock);
        uint32_t events = s_events;
        s_events = 0;
        uint32_t reason = s_disconnect_reason;
        uint8_t disconnect_bssid[6];
        memcpy(disconnect_bssid, s_disconnect_bssid, sizeof(disconnect_bssid));
        int8_t disconnect_rssi = s_disconnect_rssi;
        esp_netif_ip_info_t ip = s_ip;
        portEXIT_CRITICAL(&s_lock);
        int64_t now = esp_timer_get_time();
        network_status_t status = read_status();
        bool lost_while_listening = !s_attempting && s_power_mode_known && s_power_mode == WIFI_PS_MAX_MODEM;
        if ((events & EV_DISCONNECT) && !s_switching && (lost_while_listening || reason == WIFI_REASON_ASSOC_FAIL ||
            reason == WIFI_REASON_BEACON_TIMEOUT))
        {
            /* An AP can reject the advertised interval even before the first
             * power mode change. Retry with the IDF default until reboot. */
            s_long_listen_blocked = true;
        }
        update_station_power(&status, now);
        if (s_suspended)
            continue;
        if (s_load_pending && !s_have_current && !s_candidate && !status.portal_active && now >= s_load_at)
        {
            network_credentials_t saved;
            esp_err_t load = load_saved_settings(&saved);
            s_load_at = now + 2000000;
            if (load == ESP_OK) {
                s_load_pending = false;
                s_saved = saved;
                s_have_saved = true;
                begin_connection(&saved, false, false);
            } else if (load == ESP_ERR_NOT_FOUND)
                s_load_pending = false;
            memset(&saved, 0, sizeof(saved));
        }
        if ((events & EV_SCAN) && status.scan_busy)
        {
            scan_done();
        }
        if (s_switching && ((events & EV_DISCONNECT) || now >= s_switch_deadline)) {
            s_switching = false;
            s_current = s_pending;
            memset(&s_pending, 0, sizeof(s_pending));
            s_have_current = true;
            apply_connection();
            events &= ~EV_DISCONNECT;
            events &= ~EV_IP;
        }
        if ((events & EV_IP) && !s_switching && s_have_current) {
            s_attempting = false;
            s_retries = 0;
            s_retry_at = 0;
            char address[sizeof(s_state.ip)];
            snprintf(address, sizeof(address), IPSTR, IP2STR(&ip.ip));
            portENTER_CRITICAL(&s_lock);
            bool address_changed = strcmp(s_state.ip, address) != 0;
            void (*address_callback)(void) = address_changed && status.state == NET_CONNECTED
                ? s_query_ready_callback : NULL;
            snprintf(s_state.ip, sizeof(s_state.ip), "%s", address);
            s_state.disconnect_reason = 0;
            portEXIT_CRITICAL(&s_lock);
            network_log_dns("got IP");
            state(NET_CONNECTED, s_candidate ? "已连接，正在保存设置" : "已连接");
            if (address_callback)
            {
                address_callback();
            }
            if (address_changed && status.state == NET_CONNECTED)
            {
                ui_events_post(UI_EVENT_DATA);
            }
            if (s_candidate) {
                s_pending_save = true;
                save_connected();
            }
        } else if ((events & EV_DISCONNECT) && !s_switching && s_have_current) {
            ESP_LOGW(TAG, "STA disconnect reason=%lu AP=%02x:%02x:%02x:%02x:%02x:%02x RSSI=%d attempt=%u",
                     (unsigned long)reason, (unsigned)disconnect_bssid[0], (unsigned)disconnect_bssid[1],
                     (unsigned)disconnect_bssid[2], (unsigned)disconnect_bssid[3], (unsigned)disconnect_bssid[4],
                     (unsigned)disconnect_bssid[5], (int)disconnect_rssi, s_attempting ? s_retries + 1 : 0);
            portENTER_CRITICAL(&s_lock);
            s_state.ip[0] = 0;
            s_state.failures++;
            s_state.disconnect_reason = reason;
            portEXIT_CRITICAL(&s_lock);
            if (!s_attempting) {
                s_attempting = true;
                s_retries = 0;
                s_attempt_deadline = now + 45000000;
            }
            if (++s_retries <= 3) {
                s_retry_at = now + (int64_t)net_retry_delay_ms(s_retries - 1) * 1000;
                state(NET_CONNECTING, "连接中断，正在重试");
            } else {
                s_attempting = false;
                s_have_current = false;
                if (!s_candidate && s_have_saved)
                    s_reconnect_at = now + 30000000;
                ESP_LOGW(TAG, "Wi-Fi connection failed, disconnect reason: %lu", (unsigned long)reason);
                const char *message = disconnect_message(reason);
                state(NET_ERROR, message);
            }
        }
        if (s_retry_at && now >= s_retry_at && s_attempting) {
            s_retry_at = 0;
            apply_connection();
        }
        if (s_attempting && now >= s_attempt_deadline) {
            s_attempting = false;
            s_retry_at = 0;
            portENTER_CRITICAL(&s_lock);
            uint32_t last_reason = s_state.disconnect_reason;
            portEXIT_CRITICAL(&s_lock);
            ESP_LOGW(TAG, "Wi-Fi connection timed out, last disconnect reason: %lu", (unsigned long)last_reason);
            state(NET_ERROR, "连接超时，请重新配网");
            esp_wifi_disconnect();
            s_have_current = false;
            if (!s_candidate && s_have_saved)
                s_reconnect_at = now + 30000000;
        }
        if (s_reconnect_at && now >= s_reconnect_at && !s_attempting && !s_candidate && s_have_saved)
            begin_connection(&s_saved, false, false);
        status = read_status();
        if (s_pending_save && status.has_ip && now >= s_save_at)
        {
            save_connected();
        }
        if (status.portal_active)
        {
            network_portal_poll_dns();
            if ((s_close_at && now >= s_close_at) || now >= s_portal_deadline)
            {
                stop_scan();
                close_portal();
                if (!s_pending_save && !s_attempting)
                {
                    network_state_t next = status.has_ip ? NET_CONNECTED : NET_UNCONFIGURED;
                    state(next, "配网热点已关闭");
                }
            }
        }
    }
}
esp_err_t network_init(void) {
    if (s_commands)
        return ESP_OK;
    s_commands = xQueueCreate(8, sizeof(command_t));
    s_sleep_ack = xSemaphoreCreateBinary();
    s_query_power_ack = xSemaphoreCreateBinary();
    if (!s_commands || !s_sleep_ack || !s_query_power_ack) {
        if (s_commands)
            vQueueDelete(s_commands);
        if (s_sleep_ack)
            vSemaphoreDelete(s_sleep_ack);
        if (s_query_power_ack)
        {
            vSemaphoreDelete(s_query_power_ack);
        }
        s_commands = NULL;
        s_sleep_ack = NULL;
        s_query_power_ack = NULL;
        return ESP_ERR_NO_MEM;
    }
    if (xTaskCreate(task, "network", 7168, NULL, 5, NULL) != pdPASS) {
        vQueueDelete(s_commands);
        s_commands = NULL;
        vSemaphoreDelete(s_sleep_ack);
        s_sleep_ack = NULL;
        vSemaphoreDelete(s_query_power_ack);
        s_query_power_ack = NULL;
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}
esp_err_t network_quiesce(void)
{
    if (!s_commands)
    {
        return ESP_OK;
    }
    network_status_t status = read_status();
    if (status.state == NET_CONNECTING || (!status.saved && status.has_ip))
    {
        return ESP_ERR_INVALID_STATE;
    }
    xSemaphoreTake(s_sleep_ack, 0);
    portENTER_CRITICAL(&s_lock);
    s_suspending = true;
    portEXIT_CRITICAL(&s_lock);
    if (post(CMD_SLEEP, NULL) != ESP_OK || xSemaphoreTake(s_sleep_ack, pdMS_TO_TICKS(3000)) != pdTRUE) {
        network_resume();
        return ESP_ERR_TIMEOUT;
    }
    portENTER_CRITICAL(&s_lock);
    esp_err_t result = s_sleep_result;
    portEXIT_CRITICAL(&s_lock);
    if (result != ESP_OK)
        network_resume();
    return result;
}
void network_resume(void) {
    if (!s_commands)
        return;
    /* A separate latch cannot be lost when the command queue is full. */
    portENTER_CRITICAL(&s_lock);
    s_resume_requested = true;
    portEXIT_CRITICAL(&s_lock);
    wake_worker();
}
