#pragma once
#include "esp_err.h"
#include "network_policy.h"
#include <stdbool.h>
#include <stdint.h>
#define NETWORK_SCAN_MAX 12
typedef enum {
    NET_UNAVAILABLE,
    NET_UNCONFIGURED,
    NET_SETUP,
    NET_CONNECTING,
    NET_CONNECTED,
    NET_ERROR,
    NET_PAUSED
} network_state_t;
typedef enum
{
    NET_SCAN_IDLE,
    NET_SCAN_QUEUED,
    NET_SCAN_SCANNING,
    NET_SCAN_DONE,
    NET_SCAN_ERROR
} network_scan_state_t;
typedef struct {
    char ssid[33];
    int rssi;
    bool secured;
} network_ap_t;
typedef struct {
    network_state_t state;
    bool portal_active, saved, scan_busy;
    network_scan_state_t scan_state;
    bool connect_pending, wired_candidate;
    uint32_t failures, disconnect_reason;
    char ssid[33], ip[24], ap_ssid[33], ap_password[17], setup_url[40], message[128];
    unsigned scan_count;
    network_ap_t scan[NETWORK_SCAN_MAX];
} network_snapshot_t;
esp_err_t network_init(void);
network_snapshot_t network_snapshot(void);
bool network_query_ready(void);
/* Called in task context after STA readiness changes. */
void network_set_query_ready_callback(void (*callback)(void));
/* Local standby transitions and OTA state changes can alter STA modem policy. */
void network_power_policy_changed(void);
/* An actual UDP discovery probe, independent of the desktop heartbeat. */
void network_discovery_seen(void);
/* Single query worker acquires before network I/O and releases at completion. */
esp_err_t network_query_power_acquire(void);
/* Nonblocking hints from the query worker. Only an idle battery-powered STA
 * may enter modem sleep while an already sent request awaits its response. */
bool network_query_wait_begin(void);
void network_query_wait_end(void);
void network_query_power_release(void);
bool network_offline_activation_available(void);
void network_log_dns(const char *context);
esp_err_t network_start_setup(void);
esp_err_t network_stop_setup(void);
esp_err_t network_submit_credentials(const network_credentials_t *credentials);
esp_err_t network_scan(void);
esp_err_t network_retry_save(void);
/* Wired setup uses the station interface and does not open the portal. */
esp_err_t network_wired_scan(void);
esp_err_t network_wired_connect(const network_credentials_t *credentials);
esp_err_t network_wired_cancel(void);
esp_err_t network_wired_save(void);
esp_err_t network_quiesce(void);
void network_resume(void);
/* Portal handlers use only copied state. Station credentials are never returned. */
bool network_portal_authorize(const char *token);
void network_portal_token(char out[33]);
