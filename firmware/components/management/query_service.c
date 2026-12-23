#include "query_service.h"
#include "openai_usage_script.h"
#include "extended_scripts.h"
#include "aqm_runtime.h"
#include "aqm_json_select.h"
#include "card_layout.h"
#include "esp_crt_bundle.h"
#include "esp_http_client.h"
#include "esp_sntp.h"
#include "esp_timer.h"
#include "esp_heap_caps.h"
#ifdef ESP_PLATFORM
#include "board_cpu.h"
#include "query_tls.h"
#include "device_proxy.h"
#include "esp_log.h"
#include "esp_pm.h"
#include "esp_tls_errors.h"
#include "lwip/inet.h"
#include "lwip/netdb.h"
#include "query_proxy_transport.h"
#include "sdkconfig.h"
#endif
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "management_crypto.h"
#include "management_query_store.h"
#include "network.h"
#include "query_evidence.h"
#include "ui_events.h"
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _MSC_VER
#define strcasecmp _stricmp
#else
#include <strings.h>
#endif
#include <time.h>
#define QUERY_CACHE_RETRY_MS 5000
#define QUERY_BOOT_CACHE_WAIT_MS 150
#define QUERY_BOOT_CACHE_RETRY_MS 100
#define QUERY_POWER_RETRY_MS 5000
#define QUERY_PENDING_TIMEOUT_MS 30000
typedef struct
{
  bool enabled, pending, candidate, running, capture, auth_blocked, config_missing;
  bool boot_refresh_pending, snapshot_only;
  bool activating_offline, credential_transition;
  bool power_failed_candidate;
  bool retry_full_power;
  query_transport_diagnostic_t transport_diagnostic;
  unsigned max_http_requests;
  uint32_t job, verified, auth_verified, active_revision, auth_revision, power_failed_job;
  int64_t due, power_retry_at;
  int64_t pending_until;
  uint32_t blocked_job, account_update_generation;
  const char *blocked_reason;
  bool cache_restore, cache_live_card, cache_query_attempted, cache_saving, cache_saved, cache_save_attempted;
  bool cache_preserved, cache_display_provisional, cache_freshness_pending;
  enum
  {
    CACHE_RESTORE_NORMAL,
    CACHE_RESTORE_STARTUP,
    CACHE_RESTORE_SHORT_RETRY
  } cache_restore_retry;
  uint32_t query_context_generation, cache_save_job, cache_display_revision;
  int64_t cache_due, cache_restore_due, cache_queried_at;
  int cache_interval;
  management_cache_snapshot_t checkpoint;
  unsigned failures;
  cJSON *report;
  char *report_json;
  card_compact_t card;
#ifdef ESP_PLATFORM
  query_tls_entry_t *session;
#endif
} slot_t;
static slot_t *s_slots;
typedef struct
{
  card_compact_t scratch_card;
  slot_t slots[];
} query_storage_t;
static query_storage_t *s_storage;
static _Atomic uint32_t s_cache_generation[AQM_ACCOUNT_MAX];
static SemaphoreHandle_t s_mutex;
static SemaphoreHandle_t s_wake;
static bool s_paused, s_busy, s_low_battery;
static uint64_t s_query_finished_ms;
static portMUX_TYPE s_stats_lock = portMUX_INITIALIZER_UNLOCKED;
static query_power_stats_t s_power_stats;
static uint32_t s_jobs;
static uint32_t s_network_generation;
static unsigned s_next_account;
static portMUX_TYPE s_priority_lock = portMUX_INITIALIZER_UNLOCKED;
static uint8_t s_home_priority[AQM_ACCOUNT_MAX];
static uint32_t s_auto_served;
_Static_assert(AQM_ACCOUNT_MAX <= 32, "automatic query round uses one bit per slot");
#if CONFIG_PM_ENABLE
static esp_pm_lock_handle_t s_query_power;
#endif
#ifdef ESP_PLATFORM
typedef struct
{
  size_t internal_free;
  size_t internal_largest;
  size_t psram_free;
  size_t psram_largest;
} query_heap_t;

typedef struct
{
  const char *stage;
  const char *address_class;
  esp_err_t http_error;
  esp_err_t esp_tls_error;
  int tls_error;
  int tls_flags;
  int socket_error;
  int dns_result;
  bool connected;
  bool reported;
  unsigned phase;
  unsigned attempt;
  int http_status;
  bool headers_complete;
  bool deadline_exceeded;
  uint32_t bytes_rx;
  uint32_t elapsed_ms;
  bool heap_measured;
  query_heap_t heap_before;
  query_heap_t heap_failure;
} http_diagnostic_t;
#endif
/* Owned by one aqm_run invocation. Drop all request headers and detach
 * the caller's POST buffer before saving an otherwise reusable handle. */
typedef struct
{
  esp_http_client_handle_t handle;
  char host[254];
  uint8_t headers_digest[32];
  uint32_t auth;
  int tx_capacity;
  bool quota_post;
} query_connection_t;

typedef struct {
  unsigned id;
  uint32_t auth;
  char *body;
  size_t size;
  bool overflow;
  int headers_status;
  aqm_json_selector *selector;
  const char *io_error;
  int64_t deadline;
  cJSON *evidence;
  size_t evidence_size;
  bool evidence_limited;
  query_transport_diagnostic_t transport_diagnostic;
  unsigned max_http_requests;
  unsigned http_attempts;
  bool optimize, may_wait, waiting, conservative;
  bool wait_for_body;
  int64_t wait_start;
  query_power_stats_t power;
  query_connection_t connection;
#ifdef ESP_PLATFORM
  query_tls_scope_t tls;
  bool bulk;
  uint32_t context_generation, account_generation;
  device_proxy_config_t proxy;
  bool http_connected;
  bool http_headers_sent;
  uint32_t http_bytes_rx;
  int64_t http_started_at;
  http_diagnostic_t http_diagnostic;
  char diagnostic_hostname[254];
#endif
} context_t;
#ifdef ESP_PLATFORM
static const char *TAG = "query_service";

static query_heap_t query_heap_snapshot(void)
{
  const uint32_t internal = MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT;
  const uint32_t psram = MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT;
  query_heap_t snapshot;
  snapshot.internal_free = heap_caps_get_free_size(internal);
  snapshot.internal_largest = heap_caps_get_largest_free_block(internal);
  snapshot.psram_free = heap_caps_get_free_size(psram);
  snapshot.psram_largest = heap_caps_get_largest_free_block(psram);
  return snapshot;
}

static void log_https_heap(query_heap_t before)
{
  query_heap_t current = query_heap_snapshot();
  ESP_LOGW(TAG, "HTTPS heap free/largest bytes: internal=%zu/%zu -> %zu/%zu, PSRAM=%zu/%zu -> %zu/%zu",
           before.internal_free, before.internal_largest, current.internal_free, current.internal_largest,
           before.psram_free, before.psram_largest, current.psram_free, current.psram_largest);
}

static const char *dns_address_class(const struct addrinfo *address)
{
  if (address->ai_family == AF_INET)
  {
    const struct sockaddr_in *v4 = (const struct sockaddr_in *)address->ai_addr;
    uint32_t ip = ntohl(v4->sin_addr.s_addr);
    if ((ip >> 24) == 127U)
    {
      return "loopback";
    }
    if ((ip >> 17) == (0xC6120000U >> 17))
    {
      return "benchmark";
    }
    if ((ip >> 24) == 10U || (ip >> 20) == (0xAC100000U >> 20) ||
        (ip >> 16) == 0xC0A8U)
    {
      return "private";
    }
    if ((ip >> 16) == 0xA9FEU)
    {
      return "link_local";
    }
    if ((ip >> 22) == (0x64400000U >> 22))
    {
      return "shared";
    }
    if ((ip >> 24) == 0U || (ip >> 28) >= 14U)
    {
      return "reserved";
    }
    return "public_ipv4";
  }
#if LWIP_IPV6
  if (address->ai_family == AF_INET6)
  {
    const struct sockaddr_in6 *v6 = (const struct sockaddr_in6 *)address->ai_addr;
    const uint8_t *bytes = v6->sin6_addr.s6_addr;
    if ((bytes[0] & 0xFEU) == 0xFCU)
    {
      return "private";
    }
    if (bytes[0] == 0xFEU && (bytes[1] & 0xC0U) == 0x80U)
    {
      return "link_local";
    }
    return "ipv6";
  }
#endif
  return "unknown";
}

static void diagnose_dns(const char *hostname, http_diagnostic_t *diagnostic)
{
  if (!hostname[0])
  {
    return;
  }
  struct addrinfo hints = {.ai_family = AF_UNSPEC, .ai_socktype = SOCK_STREAM};
  struct addrinfo *address = NULL;
  diagnostic->dns_result = getaddrinfo(hostname, NULL, &hints, &address);
  diagnostic->address_class = "none";
  if (address)
  {
    if (diagnostic->dns_result == 0)
    {
      diagnostic->address_class = dns_address_class(address);
    }
    freeaddrinfo(address);
  }
}

static const char *http_failure_stage(const http_diagnostic_t *diagnostic)
{
  esp_err_t error = diagnostic->esp_tls_error;
  if (diagnostic->connected)
  {
    return "http_io";
  }
  if (error == ESP_ERR_ESP_TLS_CANNOT_RESOLVE_HOSTNAME)
  {
    return "dns";
  }
  if (error == ESP_ERR_ESP_TLS_FAILED_CONNECT_TO_HOST ||
      error == ESP_ERR_ESP_TLS_CANNOT_CREATE_SOCKET ||
      error == ESP_ERR_ESP_TLS_SOCKET_SETOPT_FAILED ||
      error == ESP_ERR_ESP_TLS_UNSUPPORTED_PROTOCOL_FAMILY ||
      error == ESP_ERR_ESP_TLS_TCP_CLOSED_FIN)
  {
    return "tcp";
  }
  if (diagnostic->tls_flags)
  {
    return "tls_certificate";
  }
  if (diagnostic->tls_error || error == ESP_ERR_ESP_TLS_SERVER_HANDSHAKE_TIMEOUT ||
      error == ESP_ERR_ESP_TLS_SE_FAILED ||
      (error >= ESP_ERR_MBEDTLS_CERT_PARTLY_OK && error <= ESP_ERR_MBEDTLS_SSL_READ_FAILED))
  {
    return "tls";
  }
  if (error == ESP_ERR_ESP_TLS_CONNECTION_TIMEOUT ||
      diagnostic->http_error == ESP_ERR_HTTP_EAGAIN)
  {
    return "connect_timeout";
  }
  return "connect_unknown";
}

static void record_http_failure(context_t *context, esp_http_client_handle_t client,
                                esp_transport_handle_t proxy_transport,
                                const char *url, esp_err_t error,
                                const query_heap_t *heap_before, int64_t finished_at)
{
  http_diagnostic_t *entry = &context->http_diagnostic;
  bool headers_complete = context->headers_status >= 100 && context->headers_status <= 599;
  *entry = (http_diagnostic_t){.http_error = error,
                               .connected = context->http_connected,
                               .reported = true,
                               .attempt = context->http_attempts,
                               .http_status = headers_complete ? context->headers_status : 0,
                               .headers_complete = headers_complete,
                               .deadline_exceeded = finished_at >= context->deadline,
                               .bytes_rx = context->http_bytes_rx,
                               .elapsed_ms = (uint32_t)((finished_at - context->http_started_at) / 1000),
                               .address_class = "not_probed",
                               .dns_result = -1};
  context->diagnostic_hostname[0] = 0;
  if (heap_before)
  {
    entry->heap_before = *heap_before;
    entry->heap_failure = query_heap_snapshot();
    entry->heap_measured = true;
  }
  if (!client)
  {
    entry->stage = "client_init";
    return;
  }
  /* Client ready (1), connected (2), request headers sent (3), response headers complete (4). */
  if (headers_complete)
  {
    entry->phase = 4;
  }
  else if (context->http_headers_sent)
  {
    entry->phase = 3;
  }
  else if (context->http_connected)
  {
    entry->phase = 2;
  }
  else
  {
    entry->phase = 1;
  }
  if (proxy_transport)
  {
    query_proxy_error_t proxy_error = query_proxy_transport_error(proxy_transport);
    entry->stage = entry->connected ? "http_io" : proxy_error.stage;
    entry->esp_tls_error = proxy_error.esp_tls_error;
    entry->tls_error = proxy_error.tls_error;
    entry->tls_flags = proxy_error.tls_flags;
    entry->socket_error = proxy_error.socket_error;
    return;
  }
  entry->socket_error = esp_http_client_get_errno(client);
  entry->esp_tls_error = esp_http_client_get_and_clear_last_tls_error(
      client, &entry->tls_error, &entry->tls_flags);
  if (context->transport_diagnostic == QUERY_TRANSPORT_DIAGNOSTIC_NONE)
  {
    return;
  }
  entry->stage = http_failure_stage(entry);
  if (!entry->connected)
  {
    /* The runtime already checks the HTTPS scheme and DNS-name authority. */
    const char *authority = url + sizeof("https://") - 1;
    size_t length = strcspn(authority, "/?");
    if (length < sizeof(context->diagnostic_hostname))
    {
      memcpy(context->diagnostic_hostname, authority, length);
      context->diagnostic_hostname[length] = 0;
    }
  }
}

static bool report_heap(cJSON *diagnostic, const char *key, const query_heap_t *snapshot)
{
  cJSON *heap = cJSON_AddObjectToObject(diagnostic, key);
  if (!heap)
  {
    return false;
  }
  cJSON *internal_free = cJSON_AddNumberToObject(heap, "internal_free", snapshot->internal_free);
  cJSON *internal_largest = cJSON_AddNumberToObject(heap, "internal_largest", snapshot->internal_largest);
  cJSON *psram_free = cJSON_AddNumberToObject(heap, "psram_free", snapshot->psram_free);
  cJSON *psram_largest = cJSON_AddNumberToObject(heap, "psram_largest", snapshot->psram_largest);
  return internal_free && internal_largest && psram_free && psram_largest;
}

static void report_transport_failure(cJSON *report, const context_t *context)
{
  const http_diagnostic_t *entry = &context->http_diagnostic;
  if (!entry->reported || context->transport_diagnostic != QUERY_TRANSPORT_DIAGNOSTIC_NONE)
  {
    return;
  }
  cJSON *failure = cJSON_CreateObject();
  if (!failure)
  {
    return;
  }
  cJSON *attempt = cJSON_AddNumberToObject(failure, "attempt", entry->attempt);
  cJSON *phase = cJSON_AddNumberToObject(failure, "phase", entry->phase);
  cJSON *status = cJSON_AddNumberToObject(failure, "http_status", entry->http_status);
  cJSON *headers = cJSON_AddNumberToObject(failure, "headers_complete", entry->headers_complete);
  cJSON *connected = cJSON_AddNumberToObject(failure, "connected", entry->connected);
  cJSON *bytes = cJSON_AddNumberToObject(failure, "bytes_rx", entry->bytes_rx);
  cJSON *http_error = cJSON_AddNumberToObject(failure, "http_error", entry->http_error);
  cJSON *esp_tls_error = cJSON_AddNumberToObject(failure, "esp_tls_error", entry->esp_tls_error);
  cJSON *tls_error = cJSON_AddNumberToObject(failure, "tls_error", entry->tls_error);
  cJSON *socket_error = cJSON_AddNumberToObject(failure, "socket_error", entry->socket_error);
  cJSON *elapsed = cJSON_AddNumberToObject(failure, "elapsed_ms", entry->elapsed_ms);
  cJSON *deadline = cJSON_AddNumberToObject(failure, "deadline_exceeded", entry->deadline_exceeded);
  if (!attempt || !phase || !status || !headers || !connected || !bytes || !http_error ||
      !esp_tls_error || !tls_error || !socket_error || !elapsed || !deadline)
  {
    cJSON_Delete(failure);
    return;
  }
  if (context->proxy.enabled && entry->stage)
  {
    cJSON *stage = cJSON_AddStringToObject(failure, "stage", entry->stage);
    if (!stage)
    {
      cJSON_Delete(failure);
      return;
    }
  }
  if (entry->heap_measured)
  {
    bool before_added = report_heap(failure, "heap_before", &entry->heap_before);
    bool failure_added = report_heap(failure, "heap_failure", &entry->heap_failure);
    if (!before_added || !failure_added)
    {
      cJSON_Delete(failure);
      return;
    }
  }
  bool attached = cJSON_AddItemToObject(report, "transport_failure", failure);
  if (!attached)
  {
    cJSON_Delete(failure);
  }
}

static void report_http_failure(cJSON *report, context_t *context)
{
  http_diagnostic_t *entry = &context->http_diagnostic;
  if (!entry->stage || context->transport_diagnostic == QUERY_TRANSPORT_DIAGNOSTIC_NONE)
  {
    return;
  }
  /* A follow-up DNS lookup must not affect the Lua request/run time budget. */
  diagnose_dns(context->diagnostic_hostname, entry);
  ESP_LOGW(TAG,
           "HTTPS diagnostic stage=%s connect=%d http=%d esp_tls=%d tls=%d flags=%d socket=%d dns=%d address_class=%s",
           entry->stage, entry->connected, entry->http_error, entry->esp_tls_error,
           entry->tls_error, entry->tls_flags, entry->socket_error,
           entry->dns_result, entry->address_class);
  cJSON *diagnostic = cJSON_CreateObject();
  if (!diagnostic)
  {
    return;
  }
  cJSON *stage = cJSON_AddStringToObject(diagnostic, "stage", entry->stage);
  cJSON *address_class = cJSON_AddStringToObject(diagnostic, "address_class", entry->address_class);
  cJSON *http_error = cJSON_AddNumberToObject(diagnostic, "http_error", entry->http_error);
  cJSON *esp_tls_error = cJSON_AddNumberToObject(diagnostic, "esp_tls_error", entry->esp_tls_error);
  cJSON *tls_error = cJSON_AddNumberToObject(diagnostic, "tls_error", entry->tls_error);
  cJSON *tls_flags = cJSON_AddNumberToObject(diagnostic, "tls_flags", entry->tls_flags);
  cJSON *socket_error = cJSON_AddNumberToObject(diagnostic, "socket_error", entry->socket_error);
  cJSON *dns_result = cJSON_AddNumberToObject(diagnostic, "dns_result", entry->dns_result);
  cJSON *connected = cJSON_AddBoolToObject(diagnostic, "connected", entry->connected);
  if (!stage || !address_class || !http_error || !esp_tls_error || !tls_error ||
      !tls_flags || !socket_error || !dns_result || !connected)
  {
    cJSON_Delete(diagnostic);
    return;
  }
  if (entry->heap_measured)
  {
    bool before_added = report_heap(diagnostic, "heap_before", &entry->heap_before);
    bool failure_added = report_heap(diagnostic, "heap_failure", &entry->heap_failure);
    if (!before_added || !failure_added)
    {
      cJSON_Delete(diagnostic);
      return;
    }
  }
  bool attached = cJSON_AddItemToObject(report, "http_diagnostic", diagnostic);
  if (!attached)
  {
    cJSON_Delete(diagnostic);
  }
}
#endif

static uint64_t clock_ms(void *p) {
  (void)p;
  return esp_timer_get_time() / 1000;
}
static const char *text(const cJSON *o, const char *k) {
  const cJSON *v = cJSON_GetObjectItemCaseSensitive(o, k);
  return cJSON_IsString(v) ? v->valuestring : "";
}
static void finish_response_wait(context_t *c)
{
  if (!c->waiting)
  {
    return;
  }
  network_query_wait_end();
#if CONFIG_PM_ENABLE
  esp_err_t locked = esp_pm_lock_acquire(s_query_power);
  if (locked != ESP_OK)
  {
    /* The existing handle is valid for the lifetime of the worker. Keep
     * requesting full radio power and retry the guard on the next event. */
    c->conservative = true;
    ESP_LOGE(TAG, "Could not restore query guard (%d)", locked);
    return;
  }
#endif
  c->waiting = false;
  int64_t now = esp_timer_get_time();
  c->power.wait_us += (uint64_t)(now - c->wait_start);
}

static void begin_response_wait(context_t *c)
{
  if (!c->may_wait || c->waiting || c->conservative)
  {
    return;
  }
  c->may_wait = false;
  bool granted = network_query_wait_begin();
  if (!granted)
  {
    return;
  }
#if CONFIG_PM_ENABLE
  esp_err_t released = esp_pm_lock_release(s_query_power);
  if (released != ESP_OK)
  {
    network_query_wait_end();
    c->conservative = true;
    return;
  }
#endif
  c->waiting = true;
  c->wait_start = esp_timer_get_time();
  c->power.wait_count++;
}

#ifdef ESP_PLATFORM
static void handshake_power(void *user, bool begin)
{
  context_t *c = user;
  if (begin)
  {
    /* The network task owns radio mode. Use its battery, OTA, interaction
     * and link gates. Preserve eligibility for the separate response wait. */
    begin_response_wait(c);
    c->may_wait = !c->conservative;
  }
  else
  {
    finish_response_wait(c);
  }
}

static void request_bulk(context_t *c, bool enabled)
{
  if (c->bulk != enabled)
  {
    c->bulk = enabled;
    board_cpu_request_bulk(enabled);
    ui_events_wake();
  }
}
#endif

static esp_err_t event(esp_http_client_event_t *e)
{
  context_t *c = e->user_data;
  /* perform() may block in the transport read before returning EAGAIN.
   * This event starts the wait only for a GET without a request body. */
  if (e->event_id == HTTP_EVENT_HEADERS_SENT && !c->wait_for_body)
  {
    begin_response_wait(c);
  }
  else if (c->waiting)
  {
    finish_response_wait(c);
  }
#ifdef ESP_PLATFORM
  if (e->event_id == HTTP_EVENT_ON_CONNECTED)
  {
    c->http_connected = true;
  }
  if (e->event_id == HTTP_EVENT_HEADERS_SENT)
  {
    c->http_headers_sent = true;
  }
  if (e->event_id == HTTP_EVENT_ON_DATA && e->data_len > 0)
  {
    uint32_t received = (uint32_t)e->data_len;
    if (received <= UINT32_MAX - c->http_bytes_rx)
    {
      c->http_bytes_rx += received;
      if (c->http_bytes_rx >= 4096 && c->optimize && !c->conservative && !c->proxy.enabled)
      {
        request_bulk(c, true);
      }
    }
    else
    {
      c->http_bytes_rx = UINT32_MAX;
    }
  }
#endif
  if (e->event_id == HTTP_EVENT_ON_HEADERS_COMPLETE)
  {
    c->headers_status = esp_http_client_get_status_code(e->client);
    return ESP_OK;
  }
  if (e->event_id != HTTP_EVENT_ON_DATA && e->event_id != HTTP_EVENT_ON_HEADER)
    return ESP_OK;
  if (esp_timer_get_time() > c->deadline) {
    c->overflow = true;
    if (!c->io_error)
      c->io_error = "HTTP_TIMEOUT";
    esp_http_client_close(e->client);
    return ESP_FAIL;
  }
  if (e->event_id == HTTP_EVENT_ON_DATA) {
    /* With implicit auth disabled, IDF may stop after the 401 headers. */
    if (c->headers_status == 401)
    {
      return ESP_OK;
    }
    if (c->selector) {
      if (e->data_len < 0 ||
          aqm_select_feed(c->selector, e->data, (size_t)e->data_len)) {
        c->io_error = e->data_len < 0 ? "HTTP_SELECT_JSON"
                                     : aqm_select_error(c->selector);
        if (!c->io_error)
          c->io_error = "HTTP_SELECT_JSON";
        c->overflow = true;
        esp_http_client_close(e->client);
        return ESP_FAIL;
      }
      c->size = aqm_select_received(c->selector);
      return ESP_OK;
    }
    if (e->data_len < 0 || c->size + (size_t)e->data_len > 60000) {
      c->overflow = true;
      c->io_error = "HTTP_RESPONSE_LIMIT";
      esp_http_client_close(e->client);
      return ESP_FAIL;
    }
    memcpy(c->body + c->size, e->data, e->data_len);
    c->size += e->data_len;
    c->body[c->size] = 0;
  }
  return ESP_OK;
}
/* Called synchronously by the build-local HTTP client after a complete
 * body write. Do not interpret another HTTP user's callback context. */
void manapool_http_body_sent(http_event_handle_cb handler, void *user_data)
{
  if (handler == event && user_data)
  {
    context_t *c = user_data;
    if (c->wait_for_body)
    {
      begin_response_wait(c);
    }
  }
}

/* Only a direct authenticated JSON POST can share the quota transport.
 * Keep token exchange, form data and credential updates on the normal path. */
static bool quota_post_eligible(const char *url, const cJSON *headers, const cJSON *body)
{
  bool object = cJSON_IsObject(body);
  const char *auth = text(headers, "Authorization");
  const char *key = text(headers, "X-Api-Key");
  if (!object || (!*auth && !*key))
  {
    return false;
  }
  const char *token = strstr(url, "/token");
  const char *refresh = strstr(url, "/refresh");
  const char *oauth = strstr(url, "/oauth");
  if (token || refresh || oauth)
  {
    return false;
  }
  const cJSON *refresh_header = cJSON_GetObjectItem(headers, "X-Refresh-Token");
  if (refresh_header)
  {
    return false;
  }
  const char *const secrets[] = {"grant_type", "client_secret", "refresh_token", "code_verifier",
                                 "grantType", "clientSecret", "refreshToken", "codeVerifier"};
  for (size_t i = 0; i < sizeof(secrets) / sizeof(secrets[0]); i++)
  {
    const cJSON *secret = cJSON_GetObjectItem(body, secrets[i]);
    if (secret)
    {
      return false;
    }
  }
  return true;
}

/* IDF can paginate headers, but it must fit one whole header line. Include
 * the request line because IDF prepends it to the first header page. */
static int request_tx_buffer_size(const char *url, const cJSON *headers)
{
  size_t longest_header = 256; /* Host and the client's built-in fields. */
  const cJSON *field = NULL;
  cJSON_ArrayForEach(field, headers)
  {
    bool has_text = cJSON_IsString(field);
    if (has_text && field->string)
    {
      size_t key_length = strlen(field->string);
      size_t value_length = strlen(field->valuestring);
      size_t length = key_length + value_length + 4; /* ": " and CRLF */
      if (length > longest_header)
      {
        longest_header = length;
      }
    }
  }
  size_t url_length = strlen(url);
  size_t needed = sizeof("POST  HTTP/1.1\r\n") + url_length + longest_header + 3;
  size_t rounded = (needed + 255) & ~(size_t)255;
  return rounded > 2048 ? (int)rounded : 2048;
}

static void discard_connection(context_t *context)
{
  query_connection_t *saved = &context->connection;
  if (saved->handle)
  {
    esp_err_t cleaned = esp_http_client_cleanup(saved->handle);
    (void)cleaned;
    saved->handle = NULL;
  }
}

static bool connection_identity(const char *url, const cJSON *headers, query_connection_t *next)
{
  /* The shared runtime already enforces HTTPS and the exact host allowlist.
   * Reuse is stricter: no explicit port, user info or query-string credentials. */
  int scheme = strncmp(url, "https://", 8);
  const char *query = strchr(url, '?');
  if (scheme != 0 || query)
  {
    return false;
  }
  const char *host = url + 8;
  size_t length = strcspn(host, "/:@#");
  if (length == 0 || length >= sizeof(next->host) || host[length] != '/')
  {
    return false;
  }
  /* Lua object order is not stable. Preserve unknown authentication
   * fields. Client software metadata is rebuilt with every request. */
  const cJSON *sorted[32];
  size_t used = 0;
  const cJSON *field;
  cJSON_ArrayForEach(field, headers)
  {
    if (!field->string || !field->valuestring || used == 32)
    {
      return false;
    }
    int host_header = strcasecmp(field->string, "Host");
    if (host_header == 0)
    {
      return false;
    }
    size_t pos = used;
    while (pos > 0)
    {
      int order = strcasecmp(sorted[pos - 1]->string, field->string);
      if (order == 0)
      {
        return false;
      }
      if (order < 0)
      {
        break;
      }
      sorted[pos] = sorted[pos - 1];
      pos--;
    }
    sorted[pos] = field;
    used++;
  }
  cJSON *canonical = cJSON_CreateObject();
  if (!canonical)
  {
    return false;
  }
  for (size_t i = 0; i < used; i++)
  {
    const char *name = sorted[i]->string;
    int agent = strcasecmp(name, "User-Agent");
    int client = strcasecmp(name, "x-goog-api-client");
    if (!agent || !client)
    {
      continue;
    }
    bool added = cJSON_AddItemReferenceToObject(canonical, name, (cJSON *)sorted[i]);
    if (!added)
    {
      cJSON_Delete(canonical);
      return false;
    }
  }
  char *serialized = cJSON_PrintUnformatted(canonical);
  cJSON_Delete(canonical);
  if (!serialized)
  {
    return false;
  }
  size_t bytes = strlen(serialized);
  bool hashed = management_hash(serialized, bytes, next->headers_digest);
  volatile char *sensitive = serialized;
  for (size_t i = 0; i < bytes; ++i)
  {
    sensitive[i] = 0;
  }
  cJSON_free(serialized);
  if (!hashed)
  {
    return false;
  }
  char *copied = memcpy(next->host, host, length);
  copied[length] = 0;
  return true;
}

static bool prepare_connection(query_connection_t *saved, const query_connection_t *next,
                               const esp_http_client_config_t *cfg)
{
  if (!saved->handle || saved->auth != next->auth || saved->quota_post != next->quota_post ||
      saved->tx_capacity < cfg->buffer_size_tx)
  {
    return false;
  }
  int host_match = strcmp(saved->host, next->host);
  int headers_match = memcmp(saved->headers_digest, next->headers_digest, sizeof(next->headers_digest));
  if (host_match || headers_match)
  {
    return false;
  }
  esp_http_client_handle_t client = saved->handle;
  esp_err_t result = esp_http_client_set_url(client, cfg->url);
  if (result == ESP_OK)
  {
    result = esp_http_client_set_timeout_ms(client, cfg->timeout_ms);
  }
  if (result == ESP_OK)
  {
    result = esp_http_client_set_header(client, "User-Agent", cfg->user_agent);
  }
  if (result == ESP_OK)
  {
    result = esp_http_client_set_header(client, "Host", next->host);
  }
  if (result == ESP_OK)
  {
    result = esp_http_client_prepare(client);
  }
  return result == ESP_OK;
}

static bool save_connection(context_t *c, query_connection_t *next, esp_http_client_handle_t client)
{
  if (c->headers_status < 200 || c->headers_status >= 300 || c->conservative)
  {
    return false;
  }
  esp_http_state_t state = esp_http_client_get_state(client);
  bool complete = esp_http_client_is_complete_data_received(client);
  bool persistent = esp_http_client_is_persistent_connection(client);
  if (state != HTTP_STATE_CONNECTED || !complete || !persistent)
  {
    return false;
  }
  if (next->quota_post)
  {
    esp_err_t detached = esp_http_client_set_post_field(client, NULL, 0);
    if (detached != ESP_OK)
    {
      return false;
    }
  }
  esp_err_t cleared = esp_http_client_delete_all_headers(client);
  if (cleared != ESP_OK)
  {
    return false;
  }
  next->handle = client;
  c->connection = *next;
  return true;
}

static int platform_io(void *p, const char *request, char *out, size_t cap)
{
  context_t *c = p;
  if (cap)
  {
    out[0] = 0;
  }
  size_t request_size = strlen(request);
  cJSON *q = aqm_json_parse(request, request_size);
  if (!q)
  {
    discard_connection(c);
    return 1;
  }
  const char *kind = text(q, "kind");
  int credentials = strcmp(kind, "credentials");
  if (credentials == 0)
  {
    discard_connection(c);
    cJSON *value = cJSON_GetObjectItemCaseSensitive(q, "value");
    bool ok = management_commit(c->id, 1, c->auth, value);
    if (ok)
    {
      c->auth++;
      int written = snprintf(out, cap, "{\"ok\":true}");
      (void)written;
    }
    cJSON_Delete(q);
    return ok ? 0 : 1;
  }
  if (c->max_http_requests && c->http_attempts >= c->max_http_requests)
  {
    discard_connection(c);
    int written = snprintf(out, cap, "{\"error\":\"HTTP_COUNT_LIMIT\"}");
    (void)written;
    cJSON_Delete(q);
    return 1;
  }
  c->body = NULL;
  c->selector = NULL;
  c->io_error = NULL;
  char *body = NULL;
  esp_http_client_handle_t h = NULL;
  query_connection_t next = {.auth = c->auth};
  bool reusable = false;
  bool reused = false;
  uint32_t initial_wait_count = c->power.wait_count;
  c->may_wait = false;
#ifdef ESP_PLATFORM
  esp_transport_handle_t proxy_transport = NULL;
#endif
  int ret = 1;
  const cJSON *selection = cJSON_GetObjectItemCaseSensitive(q, "response");
  if (selection) {
    char *options = cJSON_PrintUnformatted(selection);
    c->selector = options ? aqm_select_create(options) : NULL;
    free(options);
    if (!c->selector) {
      c->io_error = "HTTP_SELECT_OPTIONS";
      goto cleanup;
    }
  } else {
    c->body = calloc(1, 60001);
  }
  const cJSON *budget = cJSON_GetObjectItemCaseSensitive(q, "timeout_ms");
  int timeout = cJSON_IsNumber(budget) ? budget->valueint : 10000;
  if (timeout < 1)
    timeout = 1;
  if (timeout > 10000)
    timeout = 10000;
  int64_t started_at = esp_timer_get_time();
  c->deadline = started_at + (int64_t)timeout * 1000;
  c->size = 0;
  c->overflow = false;
  c->headers_status = 0;
  if (!c->selector && !c->body)
    goto cleanup;
  const char *url = text(q, "url");
  const cJSON *headers = cJSON_GetObjectItemCaseSensitive(q, "headers");
  const char *method = text(q, "method");
  int get = strcmp(method, "GET");
  int post = strcmp(method, "POST");
  const cJSON *b = cJSON_GetObjectItemCaseSensitive(q, "body");
  bool null_body = cJSON_IsNull(b);
  bool direct_get = c->optimize && !c->conservative && get == 0 && (!b || null_body);
  bool quota_post = false;
  if (c->optimize && !c->conservative && post == 0 && b && !null_body)
  {
    quota_post = quota_post_eligible(url, headers, b);
  }
  int tx_buffer_size = request_tx_buffer_size(url, headers);
  next.tx_capacity = tx_buffer_size;
#ifdef ESP_PLATFORM
  c->http_connected = false;
  c->http_headers_sent = false;
  c->http_bytes_rx = 0;
  c->http_started_at = started_at;
#endif
  esp_http_client_config_t cfg = {.url = url,
                                  .user_agent = "ESP32 HTTP Client/1.0",
                                  .crt_bundle_attach = esp_crt_bundle_attach,
                                  .timeout_ms = timeout,
                                  .is_async = c->transport_diagnostic != QUERY_TRANSPORT_DIAGNOSTIC_BLOCKING,
                                  .disable_auto_redirect = true,
                                  .max_authorization_retries = -1,
                                  .event_handler = event,
                                  .user_data = c,
                                  .buffer_size = 2048,
                                  .buffer_size_tx = tx_buffer_size};
#ifdef ESP_PLATFORM
  if (c->proxy.enabled)
  {
    direct_get = false;
    quota_post = false;
    proxy_transport = query_proxy_transport_create(&c->proxy, c->deadline, cfg.is_async);
    if (!proxy_transport)
    {
      c->io_error = "HTTP_TRANSPORT";
      int64_t finished_at = esp_timer_get_time();
      record_http_failure(c, NULL, NULL, url, ESP_ERR_NO_MEM, NULL, finished_at);
      goto cleanup;
    }
    cfg.transport = proxy_transport;
  }
#endif
  if (direct_get || quota_post)
  {
    next.quota_post = quota_post;
    reusable = connection_identity(url, headers, &next);
    if (reusable)
    {
      reused = prepare_connection(&c->connection, &next, &cfg);
    }
  }
  if (reused)
  {
    h = c->connection.handle;
    c->connection.handle = NULL;
#ifdef ESP_PLATFORM
    c->http_connected = true;
#endif
  }
  else
  {
    /* No request bytes have been sent. Never replay an attempted operation. */
    discard_connection(c);
    h = esp_http_client_init(&cfg);
  }
#ifdef ESP_PLATFORM
  if (!h)
  {
    int64_t finished_at = esp_timer_get_time();
    record_http_failure(c, NULL, proxy_transport, url, ESP_FAIL, NULL, finished_at);
  }
#endif
  if (h)
  {
    esp_err_t selected = esp_http_client_set_method(h, post == 0 ? HTTP_METHOD_POST : HTTP_METHOD_GET);
    if (selected != ESP_OK)
    {
      c->io_error = "HTTP_TRANSPORT";
      goto cleanup;
    }
    const cJSON *field = NULL;
    cJSON_ArrayForEach(field, headers)
    {
      esp_err_t added = esp_http_client_set_header(h, field->string, field->valuestring);
      if (added != ESP_OK)
      {
        c->io_error = "HTTP_TRANSPORT";
        goto cleanup;
      }
    }
    if (b && !null_body)
    {
      bool string_body = cJSON_IsString(b);
      if (string_body)
      {
        body = strdup(b->valuestring);
      }
      else
      {
        body = cJSON_PrintUnformatted(b);
      }
      if (!body)
      {
        if (c->selector)
        {
          c->io_error = "HTTP_SELECT_MEMORY";
        }
        goto cleanup;
      }
      if (!string_body)
      {
        esp_err_t typed = esp_http_client_set_header(h, "Content-Type", "application/json");
        if (typed != ESP_OK)
        {
          c->io_error = "HTTP_TRANSPORT";
          goto cleanup;
        }
      }
      size_t body_size = strlen(body);
      esp_err_t attached = esp_http_client_set_post_field(h, body, (int)body_size);
      if (attached != ESP_OK)
      {
        c->io_error = "HTTP_TRANSPORT";
        goto cleanup;
      }
    }
#ifdef ESP_PLATFORM
    query_heap_t heap_before = query_heap_snapshot();
#endif
    esp_err_t e;
    c->wait_for_body = quota_post;
    c->may_wait = direct_get || quota_post;
    if (reused)
    {
      c->power.reuse_count++;
    }
    c->http_attempts++;
#ifdef ESP_PLATFORM
    if (c->may_wait)
    {
      query_tls_scope_t *tls = &c->tls;
      tls->power = handshake_power;
      tls->user = c;
      tls->cacheable = reusable && !reused && c->http_attempts == 1 && tls->key.identity[0];
      if (tls->cacheable)
      {
        memcpy(tls->key.host, next.host, sizeof(next.host));
        memcpy(tls->key.headers, next.headers_digest, sizeof(next.headers_digest));
        tls->key.auth = next.auth;
        tls->key.post = next.quota_post;
      }
      else if (c->http_attempts == 1)
      {
        query_tls_drop(&tls->entry);
      }
      query_tls_enter(tls);
    }
#endif
    while (true)
    {
      e = esp_http_client_perform(h);
      if ((reused || quota_post) && e == ESP_ERR_HTTP_EAGAIN)
      {
        esp_http_state_t state = esp_http_client_get_state(h);
        if (state == HTTP_STATE_INIT)
        {
          /* An asynchronous write can return EAGAIN after closing the
           * transport. Re-entering perform() would start a new request. */
          e = ESP_ERR_HTTP_CONNECTION_CLOSED;
        }
      }
      if (e != ESP_ERR_HTTP_EAGAIN || c->overflow)
      {
        break;
      }
      int64_t now = esp_timer_get_time();
      if (now >= c->deadline)
      {
        break;
      }
      TickType_t delay = pdMS_TO_TICKS(10);
      vTaskDelay(delay);
    }
#ifdef ESP_PLATFORM
    query_tls_leave();
#endif
    finish_response_wait(c);
    c->may_wait = false;
    int status = esp_http_client_get_status_code(h);
    bool unauthorized = c->headers_status == 401 && status == 401;
    /* IDF returns ESP_FAIL after the parsed 401 when auth retries are disabled. */
    bool auth_stopped = e == ESP_FAIL && unauthorized;
    int64_t finished_at = esp_timer_get_time();
    bool deadline_exceeded = finished_at >= c->deadline;
#ifdef ESP_PLATFORM
    if ((!c->overflow && e != ESP_OK && !auth_stopped) || deadline_exceeded)
    {
      esp_err_t recorded_error = e;
      if (deadline_exceeded && (recorded_error == ESP_OK || auth_stopped))
      {
        recorded_error = ESP_ERR_TIMEOUT;
      }
      record_http_failure(c, h, proxy_transport, url, recorded_error, &heap_before, finished_at);
    }
    if (e != ESP_OK && !auth_stopped && e != ESP_ERR_HTTP_EAGAIN && !c->overflow)
    {
      const char *name = esp_err_to_name(e);
      if (proxy_transport)
      {
        ESP_LOGW(TAG, "HTTPS proxy request failed: %s (%d), stage=%s",
                 name, (int)e, c->http_diagnostic.stage);
      }
      else
      {
        ESP_LOGW(TAG, "HTTPS request failed: %s (%d); see esp-tls log for the failure stage", name, (int)e);
      }
      log_https_heap(heap_before);
      network_log_dns("HTTPS failure");
    }
#endif
    if (deadline_exceeded) {
      if (!c->io_error)
        c->io_error = "HTTP_TIMEOUT";
      e = ESP_ERR_TIMEOUT;
    }
    if (e == ESP_ERR_TIMEOUT && !c->io_error)
      c->io_error = "HTTP_TIMEOUT";
    if (!c->io_error && !c->overflow &&
        (e == ESP_ERR_HTTP_CONNECT || e == ESP_ERR_HTTP_CONNECTION_CLOSED ||
         e == ESP_ERR_HTTP_INCOMPLETE_DATA || e == ESP_ERR_HTTP_READ_TIMEOUT ||
         e == ESP_ERR_HTTP_FETCH_HEADER || e == ESP_ERR_HTTP_WRITE_DATA))
    {
      c->io_error = "HTTP_TRANSPORT";
    }
    if (e == ESP_OK && !unauthorized && !c->overflow && c->selector &&
        aqm_select_finish(c->selector)) {
      c->io_error = aqm_select_error(c->selector);
      if (!c->io_error)
        c->io_error = "HTTP_SELECT_JSON";
      c->overflow = true;
    }
    if ((e == ESP_OK || (auth_stopped && e == ESP_FAIL)) && !c->overflow)
    {
      cJSON *r = cJSON_CreateObject();
      cJSON *data = NULL;
      if (!unauthorized)
      {
        const char *json = c->body;
        size_t length = c->size;
        if (c->selector)
        {
          json = aqm_select_output(c->selector);
          length = aqm_select_output_size(c->selector);
        }
        data = aqm_json_parse(json, length);
      }
      if (!r || (!unauthorized && c->selector && !data))
      {
        c->io_error = !r ? "HTTP_SELECT_MEMORY" : "HTTP_SELECT_JSON";
        cJSON_Delete(r);
        cJSON_Delete(data);
        goto cleanup;
      }
      if (!data)
      {
        data = cJSON_CreateNull();
      }
      cJSON *response_status = cJSON_AddNumberToObject(r, "status", status);
      bool body_added = false;
      if (response_status && data)
      {
        body_added = cJSON_AddItemToObject(r, "body", data);
      }
      if (!response_status || !body_added)
      {
        if (c->selector)
        {
          c->io_error = "HTTP_SELECT_MEMORY";
        }
        cJSON_Delete(data);
        cJSON_Delete(r);
        goto cleanup;
      }
      if (c->evidence && !c->evidence_limited) {
        cJSON *f = cJSON_CreateObject();
        cJSON_AddStringToObject(f, "method", text(q, "method"));
        cJSON_AddStringToObject(f, "url", text(q, "url"));
        cJSON_AddNumberToObject(f, "status", status);
        cJSON_AddItemToObject(
            f, "body",
            query_evidence_body(cJSON_GetObjectItemCaseSensitive(r, "body"),
                                false));
        char *sample = cJSON_PrintUnformatted(f);
        if (!sample || c->evidence_size + strlen(sample) > 8000 ||
            strchr(text(q, "url"), '?')) {
          c->evidence_limited = true;
          cJSON_Delete(f);
        } else {
          c->evidence_size += strlen(sample);
          cJSON_AddItemToArray(c->evidence, f);
        }
        free(sample);
      }
      char *encoded = cJSON_PrintUnformatted(r);
      if (encoded && strlen(encoded) < cap) {
        strcpy(out, encoded);
        ret = 0;
      } else if (c->selector) {
        c->io_error = encoded ? "HTTP_SELECT_OUTPUT_LIMIT" : "HTTP_SELECT_MEMORY";
      }
      if (encoded) {
        memset(encoded, 0, strlen(encoded));
        free(encoded);
      }
      cJSON_Delete(r);
    }
  }
cleanup:
#ifdef ESP_PLATFORM
  request_bulk(c, false);
  if (ret || c->headers_status < 200 || c->headers_status >= 300)
  {
    query_tls_drop(&c->tls.entry);
  }
#endif
  finish_response_wait(c);
  c->may_wait = false;
  c->wait_for_body = false;
  if (ret && (reused || initial_wait_count != c->power.wait_count))
  {
    c->conservative = true;
  }
  if (h && reusable && ret == 0)
  {
    bool saved = save_connection(c, &next, h);
    if (saved)
    {
      h = NULL;
    }
  }
  if (h)
  {
    esp_err_t cleaned = esp_http_client_cleanup(h);
    (void)cleaned;
  }
  if (ret)
  {
    discard_connection(c);
  }
#ifdef ESP_PLATFORM
  if (proxy_transport)
  {
    esp_err_t destroyed = esp_transport_destroy(proxy_transport);
    if (destroyed != ESP_OK)
    {
      ESP_LOGW(TAG, "HTTPS proxy transport cleanup failed");
    }
  }
#endif
  if (body) {
    memset(body, 0, strlen(body));
    free(body);
  }
  if (c->body) {
    memset(c->body, 0, 60001);
    free(c->body);
  }
  c->body = NULL;
  if (ret && c->io_error) {
    const char *safe[] = {"HTTP_SELECT_OPTIONS", "HTTP_SELECT_JSON",
                         "HTTP_SELECT_OUTPUT_LIMIT", "HTTP_SELECT_DOWNLOAD_LIMIT",
                         "HTTP_SELECT_MEMORY", "HTTP_TIMEOUT", "HTTP_TRANSPORT",
                         "HTTP_RESPONSE_LIMIT"};
    for (unsigned i = 0; i < sizeof(safe) / sizeof(safe[0]); i++)
      if (!strcmp(c->io_error, safe[i])) {
        snprintf(out, cap, "{\"error\":\"%s\"}", safe[i]);
        break;
      }
  }
  aqm_select_destroy(c->selector);
  c->selector = NULL;
  c->io_error = NULL;
  cJSON_Delete(q);
  return ret;
}

static const char *query_prerequisite(bool connected, time_t now)
{
  if (!connected)
  {
    return "NETWORK_UNAVAILABLE";
  }
  if (now < 1700000000)
  {
    return "TIME_NOT_SYNCED";
  }
  return NULL;
}

static const char *query_prerequisite_error(time_t now)
{
  bool connected = network_query_ready();
  const char *error = query_prerequisite(connected, now);
  return error;
}

static void wake_query_worker(void)
{
  if (s_wake)
  {
    BaseType_t posted = xSemaphoreGive(s_wake);
    (void)posted;
  }
}

static void query_network_changed(void)
{
  xSemaphoreTake(s_mutex, portMAX_DELAY);
  s_network_generation++;
  xSemaphoreGive(s_mutex);
  wake_query_worker();
}

static void query_time_synced(struct timeval *time)
{
  (void)time;
  wake_query_worker();
  ui_events_post(UI_EVENT_DATA);
}

static void query_sync_network_clock(bool connected, uint32_t generation, uint32_t *handled)
{
  if (!connected || generation == *handled)
  {
    return;
  }
  *handled = generation;
  bool enabled = esp_sntp_enabled();
  if (enabled)
  {
    bool restarted = esp_sntp_restart();
    if (restarted)
    {
      return;
    }
  }
  esp_sntp_setoperatingmode(SNTP_OPMODE_POLL);
  esp_sntp_setservername(0, "pool.ntp.org");
  esp_sntp_init();
}

static void release_query(unsigned id)
{
  xSemaphoreTake(s_mutex, portMAX_DELAY);
  s_slots[id].running = false;
  uint64_t finished_ms = clock_ms(NULL);
  s_query_finished_ms = finished_ms;
  s_busy = false;
  xSemaphoreGive(s_mutex);
  ui_events_post(UI_EVENT_DATA);
}

static void clear_query_report(slot_t *slot)
{
  slot->power_failed_job = 0;
  slot->power_failed_candidate = false;
  slot->power_retry_at = 0;
  slot->blocked_job = 0;
  slot->blocked_reason = NULL;
  cJSON_free(slot->report_json);
  cJSON_Delete(slot->report);
  slot->report_json = NULL;
  slot->report = NULL;
}

/* A captured report can contain hundreds of small JSON allocations. Retain its
 * wire representation so that the internal heap is available for credential
 * decryption immediately after a query. The tree remains usable if encoding
 * cannot allocate a buffer. The caller holds s_mutex. */
static void store_query_report(slot_t *slot, cJSON *report)
{
  char *encoded = cJSON_PrintUnformatted(report);
  clear_query_report(slot);
  slot->report_json = encoded;
  if (encoded)
  {
    cJSON_Delete(report);
  }
  else
  {
    slot->report = report;
  }
}

static cJSON *read_query_record(unsigned id, int kind, uint32_t *revision,
                                const char **error, char credential_identity[65])
{
  const unsigned max_attempts = 3;
  cJSON *record = NULL;
  for (unsigned attempt = 0; attempt < max_attempts; attempt++)
  {
    record = management_record_read(id, kind, revision, error, credential_identity);
    if (record || !*error || attempt + 1 == max_attempts)
    {
      break;
    }
    int read_failed = strcmp(*error, "STORAGE_READ_FAILED");
    int unavailable = strcmp(*error, "STORAGE_UNAVAILABLE");
    if (read_failed != 0 && unavailable != 0)
    {
      break;
    }
    vTaskDelay(pdMS_TO_TICKS(150 * (attempt + 1)));
  }
  return record;
}

static void set_stale_caption(card_data_header_t *card, const char *caption)
{
  int already_stale = strncmp(caption, "STALE / ", 8);
  if (already_stale == 0)
  {
    const int limit = (int)(sizeof(card->caption) - 1);
    snprintf(card->caption, sizeof(card->caption), "%.*s", limit, caption);
  }
  else
  {
    const int limit = (int)(sizeof(card->caption) - sizeof("STALE / "));
    snprintf(card->caption, sizeof(card->caption), "STALE / %.*s", limit, caption);
  }
}

/* query workers and quiescence serialize cache writes; a management callback
 * may still invalidate the slot while the query mutex is released for I/O. */
static bool flush_cache(unsigned id)
{
  xSemaphoreTake(s_mutex, portMAX_DELAY);
  slot_t *slot = &s_slots[id];
  uint32_t generation = atomic_load(&s_cache_generation[id]);
  if (!slot->checkpoint.bundle_revision)
  {
    xSemaphoreGive(s_mutex);
    return true;
  }
  if (!slot->checkpoint.data)
  {
    slot->checkpoint.data = management_cache_capture_card(&slot->card);
  }
  /* Reserve a different-sized buffer before writing. The existing allocation
   * can be updated in place after the checkpoint and generation checks pass. */
  card_compact_t *prepared = &s_storage->scratch_card;
  bool parse_in_place = false;
  bool prepared_card = false;
  if (slot->checkpoint.data)
  {
    parse_in_place = card_compact_can_parse_without_allocation(slot->checkpoint.data, &slot->card);
    prepared_card = parse_in_place;
    if (!parse_in_place)
    {
      prepared->data = slot->card.data;
      prepared->data.metric_count = 0;
      prepared_card = card_compact_parse(slot->checkpoint.data, prepared);
    }
  }
  if (!prepared_card)
  {
    int64_t now = clock_ms(NULL);
    slot->cache_due = now + QUERY_CACHE_RETRY_MS;
    card_compact_clear(prepared);
    xSemaphoreGive(s_mutex);
    return false;
  }
  management_cache_snapshot_t snapshot = slot->checkpoint;
  slot->checkpoint.bundle_revision = 0;
  slot->checkpoint.data = NULL;
  slot->cache_saving = true;
  xSemaphoreGive(s_mutex);
  management_cache_status_t status = management_cache_save(id, generation, &snapshot);
  bool complete = status != MANAGEMENT_CACHE_RETRY;
  bool published = false;
  xSemaphoreTake(s_mutex, portMAX_DELAY);
  uint32_t current_generation = atomic_load(&s_cache_generation[id]);
  if (current_generation != generation)
  {
    complete = true;
  }
  else
  {
    slot->cache_saving = false;
    bool current = snapshot.query_generation == slot->query_context_generation;
    bool committed = status == MANAGEMENT_CACHE_OK && current;
    bool preserved = status == MANAGEMENT_CACHE_PRESERVED && current;
    bool latest_attempt = snapshot.query_job == slot->cache_save_job;
    char previous_caption[sizeof(slot->card.data.caption)];
    if (committed)
    {
      memcpy(previous_caption, slot->card.data.caption, sizeof(previous_caption));
      if (parse_in_place)
      {
        bool fits = card_compact_can_parse_without_allocation(snapshot.data, &slot->card);
        committed = false;
        if (fits)
        {
          committed = card_compact_parse(snapshot.data, &slot->card);
        }
      }
      else
      {
        card_compact_clear(&slot->card);
        slot->card = *prepared;
        prepared->metrics = NULL;
      }
    }
    if (latest_attempt)
    {
      slot->cache_saved = committed;
      slot->cache_preserved = preserved;
    }
    if (committed)
    {
      strcpy(slot->card.data.id, snapshot.account);
      slot->card.data.now = snapshot.queried_at;
      if (!latest_attempt && previous_caption[0])
      {
        set_stale_caption(&slot->card.data, previous_caption);
      }
      else
      {
        int missing_models = strncmp(slot->card.data.caption, "MODELS_HTTP_", 12);
        if (missing_models != 0)
        {
          slot->card.data.caption[0] = '\0';
        }
      }
      snprintf(slot->card.data.updated, sizeof(slot->card.data.updated), "%lld", (long long)snapshot.queried_at);
      slot->cache_live_card = true;
      slot->cache_restore = false;
      slot->cache_freshness_pending = false;
      published = true;
    }
    if (preserved && !slot->card.data.valid)
    {
      slot->cache_restore = true;
      slot->cache_restore_due = 0;
    }
    if (!complete)
    {
      slot->checkpoint = snapshot;
      snapshot.data = NULL;
      int64_t now = clock_ms(NULL);
      slot->cache_due = now + QUERY_CACHE_RETRY_MS;
    }
  }
  card_compact_clear(prepared);
  xSemaphoreGive(s_mutex);
  cJSON_Delete(snapshot.data);
  if (published)
  {
    ui_events_post(UI_EVENT_DATA);
  }
  return complete;
}

static management_cache_status_t restore_cache_with_timeout(unsigned id, uint32_t timeout_ms,
                                                           bool display_only, bool boot)
{
  xSemaphoreTake(s_mutex, portMAX_DELAY);
  slot_t *slot = &s_slots[id];
  bool restore = slot->cache_restore;
  bool freshness_pending = slot->cache_freshness_pending;
  uint32_t generation = atomic_load(&s_cache_generation[id]);
  uint32_t query_generation = slot->query_context_generation;
  uint32_t account_generation = slot->account_update_generation;
  xSemaphoreGive(s_mutex);
  if (!restore && (display_only || !freshness_pending))
  {
    return MANAGEMENT_CACHE_ABSENT;
  }
  management_cache_restore_t disk;
  management_cache_status_t status;
  if (display_only)
  {
    status = management_cache_load_display(id, &disk, timeout_ms);
  }
  else
  {
    status = management_cache_load(id, &disk, timeout_ms);
  }
  bool retry = status == MANAGEMENT_CACHE_RETRY || status == MANAGEMENT_CACHE_BUSY;
  bool restored = false;
  xSemaphoreTake(s_mutex, portMAX_DELAY);
  uint32_t current_generation = atomic_load(&s_cache_generation[id]);
  if (current_generation == generation)
  {
    bool same_query_context = slot->query_context_generation == query_generation;
    bool same_account = slot->account_update_generation == account_generation;
    if (same_account && disk.account_known && slot->enabled != disk.account_enabled)
    {
      slot->enabled = disk.account_enabled;
      restored = true;
    }
    if (restore)
    {
      slot->cache_restore = !slot->cache_live_card && (retry || !same_query_context);
    }
    bool needs_freshness = disk.freshness_pending || (retry && freshness_pending);
    slot->cache_freshness_pending = !slot->cache_live_card && !slot->cache_restore &&
        same_query_context && !slot->cache_query_attempted && needs_freshness;
    if (slot->cache_freshness_pending && disk.freshness_pending)
    {
      slot->cache_restore_due = 0;
      slot->cache_restore_retry = CACHE_RESTORE_STARTUP;
    }
    else if (slot->cache_restore || slot->cache_freshness_pending)
    {
      int64_t now = clock_ms(NULL);
      if (status == MANAGEMENT_CACHE_BUSY && slot->cache_restore_retry == CACHE_RESTORE_STARTUP)
      {
        /* Boot gets one bounded retry before painting, then hands off to the worker. */
        slot->cache_restore_due = boot ? 0 : now + QUERY_BOOT_CACHE_RETRY_MS;
        if (!boot)
        {
          slot->cache_restore_retry = CACHE_RESTORE_SHORT_RETRY;
        }
      }
      else
      {
        slot->cache_restore_retry = CACHE_RESTORE_NORMAL;
        slot->cache_restore_due = now + QUERY_CACHE_RETRY_MS;
      }
    }
    else
    {
      slot->cache_restore_retry = CACHE_RESTORE_NORMAL;
    }
    if (disk.data && !slot->cache_live_card)
    {
      /* A checkpoint supplies display data and scheduling age only. */
      bool changed = disk.record_revision != slot->cache_display_revision;
      bool resolved_fallback = status == MANAGEMENT_CACHE_OK && slot->cache_display_provisional;
      if (!slot->card.data.valid || disk.record_revision > slot->cache_display_revision ||
          (resolved_fallback && changed))
      {
        char caption[sizeof(slot->card.data.caption)];
        memcpy(caption, slot->card.data.caption, sizeof(caption));
        bool parsed = card_compact_parse(disk.data, &slot->card);
        if (parsed)
        {
          slot->cache_display_revision = disk.record_revision;
          if (slot->cache_query_attempted && caption[0])
          {
            set_stale_caption(&slot->card.data, caption);
          }
          restored = true;
        }
        else
        {
          int64_t now = clock_ms(NULL);
          status = MANAGEMENT_CACHE_RETRY;
          retry = true;
          slot->cache_restore = true;
          slot->cache_freshness_pending = false;
          slot->cache_restore_due = now + QUERY_CACHE_RETRY_MS;
          slot->cache_restore_retry = CACHE_RESTORE_NORMAL;
        }
      }
      if (disk.record_revision == slot->cache_display_revision)
      {
        slot->cache_display_provisional = retry;
      }
      if (!display_only && !retry && same_query_context && !slot->cache_query_attempted)
      {
        slot->active_revision = disk.bundle_revision;
        slot->cache_queried_at = disk.queried_at;
        slot->cache_interval = disk.interval_seconds;
      }
    }
  }
  xSemaphoreGive(s_mutex);
  cJSON_Delete(disk.data);
  if (restored)
  {
    ui_events_post(UI_EVENT_DATA);
  }
  return status;
}

static void restore_cache(unsigned id)
{
  management_cache_status_t status = restore_cache_with_timeout(id, 0, false, false);
  (void)status;
}

static void restore_cache_display(unsigned id)
{
  management_cache_status_t status = restore_cache_with_timeout(id, 0, true, false);
  (void)status;
}

/* Wait for a trustworthy wall clock before computing the remaining freshness.
 * A clock correction into the past defers the refresh by at most one interval. */
static void apply_cache_deadline(slot_t *slot, time_t wall_now, int64_t monotonic_now)
{
  /* Show the restored reading immediately, but the first live query of this
   * boot is due as soon as its network and clock prerequisites are met. */
  if (slot->boot_refresh_pending || !slot->cache_queried_at)
  {
    return;
  }
  int64_t age = (int64_t)wall_now - slot->cache_queried_at;
  if (age < 0)
  {
    if (!slot->due)
    {
      slot->due = monotonic_now + (int64_t)slot->cache_interval * 1000;
    }
    return;
  }
  int64_t remaining = slot->cache_interval - age;
  slot->due = remaining > 0 ? monotonic_now + remaining * 1000 : monotonic_now;
}

static void mark_query_report_failed(cJSON *report, const char *error)
{
  cJSON *ok = cJSON_GetObjectItemCaseSensitive(report, "ok");
  int failed = cJSON_SetBoolValue(ok, false);
  if (failed == cJSON_Invalid)
  {
    cJSON_DeleteItemFromObjectCaseSensitive(report, "ok");
    cJSON_AddBoolToObject(report, "ok", false);
  }
  cJSON_DeleteItemFromObjectCaseSensitive(report, "error");
  cJSON_AddStringToObject(report, "error", error);
}

/* Keep manual retry available, but wait for authorization before retrying automatically. */
static bool needs_authorization(const char *code)
{
  static const char *const errors[] = {
    "AUTH_REQUIRED", "AUTH_RELOGIN_REQUIRED", "AUTH_EXPIRED", "AUTH_METHOD_MISMATCH",
    "AUTH_BINDING_REQUIRED", "AUTH_REFRESH_DEVICE_REQUIRED", "ACCOUNT_FORBIDDEN"
  };
  for (size_t i = 0; i < sizeof(errors) / sizeof(errors[0]); i++)
  {
    int match = strcmp(code, errors[i]);
    if (match == 0)
    {
      return true;
    }
  }
  return false;
}

/* The paired desktop can narrow the host list. The firmware script constructs
 * the actual endpoints from its own closed set of providers and regions. */
static const char *extended_script(const char *provider)
{
  static const struct
  {
    const char *provider;
    const char *script;
  } builtins[] = {
    {"copilot", builtin_copilot}, {"kiro", builtin_kiro}, {"grok", builtin_grok},
    {"codebuddy", builtin_codebuddy}, {"codebuddy-cn", builtin_codebuddy}, {"workbuddy", builtin_codebuddy},
    {"zcode", builtin_zcode}, {"trae", builtin_trae}, {"trae-cn", builtin_trae},
    {"trae-solo", builtin_trae}, {"trae-solo-cn", builtin_trae}
  };
  for (unsigned i = 0; i < sizeof(builtins) / sizeof(builtins[0]); i++)
  {
    int same = strcmp(builtins[i].provider, provider);
    if (same == 0)
    {
      return builtins[i].script;
    }
  }
  return NULL;
}

static void run(unsigned id, bool candidate, bool capture, uint32_t job, bool automatic,
                query_transport_diagnostic_t transport_diagnostic, unsigned max_http_requests)
{
  int64_t started = time(NULL);
  uint32_t rev = 0, auth = 0;
  char credential_identity[65] = {0};
  cJSON *bundle = NULL, *credentials = NULL, *report = NULL;
  int interval = 300;
  const char *prerequisite_error = query_prerequisite_error(started);
  if (automatic && prerequisite_error)
  {
    return;
  }
  const char *error = prerequisite_error;
  management_account_t account = {0};
  bool account_loaded = management_query_account(id, &account);
  bool account_present = account_loaded && account.present;
  if (!error && !account_loaded)
  {
    error = "STORAGE_UNAVAILABLE";
  }
  if (!error && account.snapshot_only)
  {
    error = "SNAPSHOT_ONLY";
  }
  if (!error && (!account_present || (!candidate && !account.enabled)))
  {
    error = "ACCOUNT_UNAVAILABLE";
  }
  if (!error)
  {
    bundle = read_query_record(id, candidate ? 4 : 3, &rev, &error, NULL);
    if (!bundle && !error)
    {
      error = candidate ? "CONFIG_OR_AUTH_MISSING" : "CONFIG_NOT_ACTIVE";
    }
  }
  if (!error)
  {
    const cJSON *mode = cJSON_GetObjectItemCaseSensitive(bundle, "snapshot_only");
    bool snapshot = cJSON_IsTrue(mode);
    if (snapshot)
    {
      error = "SNAPSHOT_ONLY";
    }
  }
  if (!error)
  {
    credentials = read_query_record(id, 1, &auth, &error, candidate ? NULL : credential_identity);
    if (!credentials && !error)
    {
      if (candidate && transport_diagnostic != QUERY_TRANSPORT_DIAGNOSTIC_NONE)
      {
        credentials = cJSON_CreateObject();
      }
      if (!credentials)
      {
        error = "CONFIG_OR_AUTH_MISSING";
      }
    }
  }
  const char *pinned = extended_script(account.provider);
  if (!error && pinned)
  {
    const char *binding = text(credentials, "provider");
    int same = strcmp(binding, account.provider);
    if (*binding && same != 0)
    {
      error = "PROVIDER_MISMATCH";
    }
  }
  if (!error && transport_diagnostic != QUERY_TRANSPORT_DIAGNOSTIC_NONE)
  {
    bool credentials_object = cJSON_IsObject(credentials);
    if (!credentials_object || credentials->child)
    {
      error = "TRANSPORT_DIAGNOSTIC_REQUIRES_EMPTY_CREDENTIALS";
    }
  }
  context_t c = {.id = id, .auth = auth, .transport_diagnostic = transport_diagnostic,
                 .max_http_requests = max_http_requests};
  if (automatic && !candidate && !capture && transport_diagnostic == QUERY_TRANSPORT_DIAGNOSTIC_NONE)
  {
    BaseType_t locked = xSemaphoreTake(s_mutex, portMAX_DELAY);
    if (locked == pdTRUE)
    {
      c.optimize = !s_slots[id].retry_full_power && !s_slots[id].failures;
#ifdef ESP_PLATFORM
      /* Move, never borrow, the slot's session while the scheduler mutex
       * is released. A concurrent edit invalidates the return path. */
      c.tls.entry = s_slots[id].session;
      s_slots[id].session = NULL;
      c.context_generation = s_slots[id].query_context_generation;
      c.account_generation = s_slots[id].account_update_generation;
      c.tls.key.network = s_network_generation;
      c.tls.key.bundle = rev;
      memcpy(c.tls.key.identity, credential_identity, sizeof(credential_identity));
#endif
      BaseType_t unlocked = xSemaphoreGive(s_mutex);
      (void)unlocked;
    }
  }
#ifdef ESP_PLATFORM
  if (!error)
  {
    esp_err_t loaded = device_proxy_get_snapshot(&c.proxy);
    if (loaded != ESP_OK)
    {
      error = "DEVICE_PROXY_CONFIG_UNAVAILABLE";
    }
    else
    {
      /* The snapshot, including its enabled flag, is wiped after HTTP. */
      query_tls_set_route(&c.tls, c.proxy.enabled, c.proxy.revision);
    }
  }
#endif
  if (capture)
    c.evidence = cJSON_CreateArray();
  if (!error)
  {
    const cJSON *interval_item = cJSON_GetObjectItemCaseSensitive(bundle, "interval_seconds");
    interval = interval_item->valueint;
    int organization_usage = strcmp(account.provider, "openai-usage");
    const char *script = openai_usage_script;
    const char *hosts = "[\"api.openai.com\"]";
    char *bundle_hosts = NULL;
    if (organization_usage != 0)
    {
      const cJSON *host_list = cJSON_GetObjectItemCaseSensitive(bundle, "hosts");
      bundle_hosts = cJSON_PrintUnformatted(host_list);
      hosts = bundle_hosts;
      script = pinned;
      if (!script)
      {
        script = text(bundle, "script");
      }
    }
    char *creds = cJSON_PrintUnformatted(credentials);
    char *out = calloc(1, 32000);
    if (creds && hosts && out)
    {
      int result = aqm_run(script, creds, hosts, started, platform_io, clock_ms, &c, out, 32000);
      discard_connection(&c);
      /* No more requests in this job. Park Wi-Fi before parsing and
       * checkpointing, including for manual, proxy and fallback jobs.
       * The separate CPU sleep guard remains held through durable writes. */
      bool parked = network_query_wait_begin();
      (void)parked;
      if (result == 0)
      {
        size_t length = strlen(out);
        report = aqm_json_parse(out, length);
      }
    }
    if (creds) {
      memset(creds, 0, strlen(creds));
      free(creds);
    }
    free(bundle_hosts);
    free(out);
    if (!report)
      error = "RUNTIME_FAILED";
  }
  if (!report) {
    report = cJSON_CreateObject();
    cJSON_AddBoolToObject(report, "ok", false);
    cJSON_AddStringToObject(report, "error", error ? error : "RUNTIME_FAILED");
  }
  cJSON_AddStringToObject(report, "source", "device_live");
  cJSON_AddNumberToObject(report, "http_attempts", c.http_attempts);
#ifdef ESP_PLATFORM
  report_transport_failure(report, &c);
  report_http_failure(report, &c);
  device_proxy_clear_snapshot(&c.proxy);
#endif
  cJSON_AddNumberToObject(report, "job", job);
  cJSON_AddBoolToObject(report, "candidate", candidate);
  cJSON_AddNumberToObject(report, "bundle_revision", rev);
  cJSON_AddNumberToObject(report, "auth_revision", c.auth);
  int64_t queried_at = time(NULL);
  if (queried_at < INT64_C(1700000000) || queried_at > INT64_C(253402300799))
  {
    queried_at = started;
  }
  cJSON_AddNumberToObject(report, "queried_at", (double)queried_at);
  cJSON_DeleteItemFromObject(report,"account");
  cJSON *reported_data=cJSON_GetObjectItemCaseSensitive(report,"data");
  if(cJSON_IsObject(reported_data)) {
    cJSON_DeleteItemFromObject(reported_data,"account");
    cJSON_DeleteItemFromObject(reported_data,"now");
    cJSON_AddNumberToObject(reported_data,"now",started);
  }
  if(account_present) {
    const char *display_name = management_account_display_name(&account);
    const char *display_remark = management_account_display_remark(&account);
    cJSON *meta=cJSON_CreateObject();
    cJSON_AddStringToObject(meta,"id",account.id); cJSON_AddStringToObject(meta,"provider",account.provider);
    cJSON_AddStringToObject(meta,"account_name",display_name); cJSON_AddStringToObject(meta,"remark",display_remark);
    cJSON_AddBoolToObject(meta,"enabled",account.enabled);
    cJSON_AddNumberToObject(meta,"revision",account.revision);
    cJSON_DeleteItemFromObject(report,"account"); cJSON_AddItemToObject(report,"account",meta);
    cJSON *data=cJSON_GetObjectItemCaseSensitive(report,"data");
    if(cJSON_IsObject(data)) {
      cJSON_DeleteItemFromObject(data,"account");cJSON_AddItemToObject(data,"account",cJSON_Duplicate(meta,true));
      const char *keys[]={"name","account_name","remark","provider_name"};
      const char *values[]={display_name,display_name,display_remark,account.provider};
      for(unsigned i=0;i<4;i++){cJSON_DeleteItemFromObject(data,keys[i]);cJSON_AddStringToObject(data,keys[i],values[i]);}
    }
  }
  if (c.evidence) {
    if (!c.evidence_limited) {
      cJSON *e = cJSON_AddObjectToObject(report, "evidence");
      cJSON_AddStringToObject(
          e, "policy", "provider-field-projection/v1; not arbitrary raw HTTP");
      cJSON_AddItemToObject(e, "responses", c.evidence);
      cJSON_AddItemToObject(e, "credentials",
                            query_evidence_credentials(credentials));
      cJSON_AddNumberToObject(e, "now", started);
    } else {
      cJSON_Delete(c.evidence);
      cJSON_AddStringToObject(report, "evidence_error",
                              "LIMIT_OR_QUERY_STRING");
    }
  }
  if (bundle)
  {
    uint8_t hash[32];
    char hex[65];
    int organization = strcmp(account.provider, "openai-usage");
    const char *script = organization == 0 ? openai_usage_script : pinned;
    if (!script)
    {
      script = text(bundle, "script");
    }
    size_t script_size = strlen(script);
    bool hashed = management_hash(script, script_size, hash);
    if (hashed)
    {
      management_hex(hash, 32, hex);
      cJSON *digest = cJSON_AddStringToObject(report, "script_sha256", hex);
      (void)digest;
    }
    if (candidate)
    {
      const cJSON *layout = cJSON_GetObjectItemCaseSensitive(bundle, "layout");
      cJSON *copy = cJSON_Duplicate(layout, true);
      if (copy)
      {
        bool attached = cJSON_AddItemToObject(report, "layout", copy);
        if (!attached)
        {
          cJSON_Delete(copy);
        }
      }
    }
  }
  bool had_bundle = bundle != NULL;
  bool had_credentials = credentials != NULL;
  cJSON_Delete(bundle);
  cJSON_Delete(credentials);

  const cJSON *ok_value = cJSON_GetObjectItemCaseSensitive(report, "ok");
  bool ok = cJSON_IsTrue(ok_value);
  const cJSON *data = cJSON_GetObjectItemCaseSensitive(report, "data");
  bool valid_data = card_data_valid(data);
  if (ok && !valid_data)
  {
    ok = false;
    mark_query_report_failed(report, "RUNTIME_FAILED");
  }
  xSemaphoreTake(s_mutex, portMAX_DELAY);
  slot_t *s = &s_slots[id];
  if (had_credentials && s->auth_revision && s->auth_revision != c.auth)
  {
    ok = false;
    mark_query_report_failed(report, "AUTH_CHANGED");
    cJSON_DeleteItemFromObjectCaseSensitive(report, "data");
  }
  if (!candidate && ok && s->active_revision && s->active_revision != rev)
  {
    ok = false;
    mark_query_report_failed(report, "CONFIG_CHANGED");
    cJSON_DeleteItemFromObjectCaseSensitive(report, "data");
  }
  const char *code = text(report, "error");
  if (automatic && !candidate && !prerequisite_error)
  {
    bool tried = c.power.wait_count != 0 || c.power.reuse_count != 0;
    bool fallback = c.conservative || (tried && !ok);
    s->retry_full_power = fallback;
    if (fallback)
    {
      c.power.fallback_count++;
    }
    portENTER_CRITICAL(&s_stats_lock);
    s_power_stats.wait_count += c.power.wait_count;
    s_power_stats.wait_us += c.power.wait_us;
    s_power_stats.reuse_count += c.power.reuse_count;
    s_power_stats.fallback_count += c.power.fallback_count;
    portEXIT_CRITICAL(&s_stats_lock);
  }
  if (!candidate)
  {
    s->cache_query_attempted = true;
    s->cache_freshness_pending = false;
    s->cache_save_attempted = false;
    s->cache_save_job = job;
    s->cache_saved = false;
    s->cache_preserved = false;
  }
  if (candidate)
  {
    s->verified = ok ? rev : 0;
    s->auth_verified = ok ? c.auth : 0;
  }
  else if (ok)
  {
    s->active_revision = rev;
    s->auth_blocked = false;
    s->config_missing = false;
    bool has_quota = management_cache_has_quota(data);
    bool loses_pending_quota = management_cache_loses_quota(account.provider, s->checkpoint.data, data);
    if (!has_quota)
    {
      ok = false;
      code = "QUOTA_UNAVAILABLE";
      mark_query_report_failed(report, code);
      cJSON_DeleteItemFromObjectCaseSensitive(report, "data");
    }
    else if (!loses_pending_quota)
    {
      s->cache_save_attempted = true;
      management_cache_snapshot_t checkpoint = {0};
      bool captured = management_cache_capture(data, queried_at, credential_identity, &account, rev, &checkpoint);
      if (captured && !checkpoint.data)
      {
        card_compact_t *fallback = &s_storage->scratch_card;
        bool parsed = card_compact_parse(data, fallback);
        if (parsed)
        {
          checkpoint.data = management_cache_capture_card(fallback);
        }
        card_compact_clear(fallback);
      }
      bool saved = false;
      if (checkpoint.data)
      {
        uint32_t context_generation = s->query_context_generation;
        uint32_t cache_generation = atomic_load(&s_cache_generation[id]);
        checkpoint.query_generation = context_generation;
        checkpoint.query_job = job;
        cJSON_Delete(s->checkpoint.data);
        s->checkpoint = checkpoint;
        /* Storage callbacks take the management lock before the query mutex. */
        xSemaphoreGive(s_mutex);
        bool complete = flush_cache(id);
        xSemaphoreTake(s_mutex, portMAX_DELAY);
        uint32_t current_generation = atomic_load(&s_cache_generation[id]);
        saved = complete && s->cache_saved && s->query_context_generation == context_generation &&
                current_generation == cache_generation;
      }
      if (!saved && !s->cache_preserved)
      {
        ok = false;
        code = "CACHE_NOT_SAVED";
        mark_query_report_failed(report, code);
        cJSON_DeleteItemFromObjectCaseSensitive(report, "data");
      }
    }
    else
    {
      s->cache_preserved = true;
    }
    if (s->cache_preserved)
    {
      const char *partial = management_cache_partial_status(data);
      const char *status = partial ? partial : "QUOTA_INCOMPLETE";
      snprintf(s->card.data.caption, sizeof(s->card.data.caption), "%s%s",
               s->card.data.valid ? "STALE / " : "", status);
    }
  }
  /* A valid Lua result can still fail quota validation or cache persistence. */
  if (!candidate && ok)
  {
    s->failures = 0;
  }
  if (!candidate && !ok)
  {
    int not_active = strcmp(code, "CONFIG_NOT_ACTIVE");
    bool auth_required = needs_authorization(code);
    s->config_missing = not_active == 0;
    s->auth_blocked = s->auth_blocked || auth_required;
    if (!prerequisite_error && s->failures < 6)
    {
      s->failures++;
    }
    snprintf(s->card.data.caption, sizeof(s->card.data.caption), "%s%s",
             s->card.data.valid ? "STALE / " : "", *code ? code : "RUNTIME_FAILED");
  }
  if (!candidate && !prerequisite_error)
  {
    if (s->boot_refresh_pending)
    {
      s->boot_refresh_pending = false;
      s_auto_served |= UINT32_C(1) << id;
    }
    s->cache_queried_at = 0;
    static const int retry_seconds[] = {10, 10, 30, 60, 120, 240, 300};
    int backoff = retry_seconds[s->failures];
    int rate_limited = strcmp(code, "RATE_LIMIT");
    int refresh_limited = strcmp(code, "AUTH_REFRESH_RATE_LIMITED");
    if ((rate_limited == 0 || refresh_limited == 0) && backoff < 60)
    {
      backoff = 60;
    }
    uint64_t scheduled_at = clock_ms(NULL);
    s->due = scheduled_at + (int64_t)(ok ? interval : backoff) * 1000;
  }
  if (had_bundle && !candidate && s->active_revision && s->active_revision != rev)
    s->due = 0;
  if (!candidate && had_credentials && s->auth_revision && s->auth_revision != c.auth)
    s->due = 0;
#ifdef ESP_PLATFORM
  if (c.tls.entry && ok && c.optimize && !c.conservative && !c.tls.proxied &&
      c.http_attempts && auth == c.auth && c.context_generation == s->query_context_generation &&
      c.account_generation == s->account_update_generation && c.tls.key.network == s_network_generation &&
      (!s->auth_revision || s->auth_revision == auth))
  {
    s->session = c.tls.entry;
    c.tls.entry = NULL;
  }
  query_tls_drop(&c.tls.entry);
#endif
  store_query_report(s, report);
  xSemaphoreGive(s_mutex);
}

static esp_err_t query_power_acquire(void)
{
#if CONFIG_PM_ENABLE
  if (!s_query_power)
  {
    esp_err_t created = esp_pm_lock_create(ESP_PM_NO_LIGHT_SLEEP, 0, "query", &s_query_power);
    if (created != ESP_OK)
    {
      return created;
    }
  }
  esp_err_t result = esp_pm_lock_acquire(s_query_power);
  return result;
#else
  return ESP_OK;
#endif
}

static void query_power_release(void)
{
#if CONFIG_PM_ENABLE
  esp_err_t result = esp_pm_lock_release(s_query_power);
  if (result != ESP_OK)
  {
    ESP_LOGE(TAG, "Could not release query power lock (%d)", result);
  }
#endif
}

static cJSON *query_unstarted_report(uint32_t job, bool candidate, const char *reason)
{
  cJSON *report = cJSON_CreateObject();
  if (report)
  {
    cJSON_AddBoolToObject(report, "ok", false);
    cJSON_AddStringToObject(report, "error", reason);
    cJSON_AddStringToObject(report, "source", "device_live");
    cJSON_AddNumberToObject(report, "http_attempts", 0);
    cJSON_AddNumberToObject(report, "job", job);
    cJSON_AddBoolToObject(report, "candidate", candidate);
  }
  return report;
}

static void query_power_failed(unsigned id, bool candidate, uint32_t job)
{
  int64_t now = clock_ms(NULL);
  int64_t retry_at = now + QUERY_POWER_RETRY_MS;
  xSemaphoreTake(s_mutex, portMAX_DELAY);
  slot_t *slot = &s_slots[id];
  slot->power_retry_at = retry_at;
  slot->power_failed_job = job;
  slot->power_failed_candidate = candidate;
  slot->blocked_job = 0;
  slot->blocked_reason = NULL;
  if (candidate)
  {
    slot->verified = 0;
    slot->auth_verified = 0;
  }
  else
  {
    slot->cache_query_attempted = true;
    snprintf(slot->card.data.caption, sizeof(slot->card.data.caption), "%sQUERY_POWER_UNAVAILABLE",
             slot->card.data.valid ? "STALE / " : "");
  }
  xSemaphoreGive(s_mutex);
}

static void execute_query_job(unsigned id, bool candidate, bool capture, uint32_t job, bool automatic,
                              query_transport_diagnostic_t diagnostic, unsigned max_http_requests)
{
  esp_err_t power = query_power_acquire();
  if (power == ESP_OK)
  {
    power = network_query_power_acquire();
    if (power == ESP_OK)
    {
      ui_events_post(UI_EVENT_DATA);
      run(id, candidate, capture, job, automatic, diagnostic, max_http_requests);
      network_query_power_release();
    }
    query_power_release();
  }
  if (power != ESP_OK)
  {
    query_power_failed(id, candidate, job);
  }
  release_query(id);
}

static TickType_t query_wait_ticks(int64_t now, int64_t due)
{
  if (due == INT64_MAX)
  {
    return portMAX_DELAY;
  }
  int64_t milliseconds = due - now;
  TickType_t delay = milliseconds > 0 ? pdMS_TO_TICKS(milliseconds) : 0;
  /* A positive deadline may round down on some FreeRTOS tick rates. */
  return delay ? delay : 1;
}

static const char *pending_query_wait(const slot_t *slot, const char *prerequisite)
{
  if (s_paused)
  {
    return "QUERY_PAUSED";
  }
  if (s_low_battery)
  {
    return "LOW_BATTERY";
  }
  if (slot->activating_offline || slot->credential_transition)
  {
    return "QUERY_BUSY";
  }
  if (slot->candidate)
  {
    return NULL;
  }
  if (!slot->enabled)
  {
    return "ACCOUNT_UNAVAILABLE";
  }
  return prerequisite;
}

/* Called with the query mutex held, including while query execution is paused. */
static bool expire_pending_queries(int64_t now, const char *prerequisite, int64_t *next_deadline)
{
  bool expired = false;
  unsigned limit = management_account_limit();
  for (unsigned i = 0; i < limit; i++)
  {
    slot_t *slot = &s_slots[i];
    if (!slot->pending || slot->candidate)
    {
      continue;
    }
    const char *reason = pending_query_wait(slot, prerequisite);
    if (!reason)
    {
      continue;
    }
    if (now >= slot->pending_until)
    {
      slot->blocked_job = slot->job;
      slot->blocked_reason = reason;
      slot->pending = false;
      expired = true;
    }
    else if (slot->pending_until < *next_deadline)
    {
      *next_deadline = slot->pending_until;
    }
  }
  return expired;
}

void query_set_home_priority(const unsigned *slots, unsigned count, unsigned page)
{
  if (count > AQM_ACCOUNT_MAX || (count && !slots))
  {
    return;
  }
  uint8_t priority[AQM_ACCOUNT_MAX] = {0};
  if (count)
  {
    unsigned last_page = (count - 1) / 2;
    unsigned start = 2 * (page <= last_page ? page : last_page);
    for (unsigned offset = 0; offset < count; offset++)
    {
      unsigned slot = slots[(start + offset) % count];
      if (slot < AQM_ACCOUNT_MAX)
      {
        priority[slot] = (uint8_t)(offset + 1);
      }
    }
  }
  portENTER_CRITICAL(&s_priority_lock);
  memcpy(s_home_priority, priority, sizeof(priority));
  portEXIT_CRITICAL(&s_priority_lock);
}

/* Called under the query mutex. Preserve round-robin ties for slots not on the display. */
static int select_automatic_query(time_t now, int64_t monotonic_now, int64_t *next_deadline, unsigned limit)
{
  int next = -1;
  unsigned best_rank = UINT32_MAX;
  uint8_t priority[AQM_ACCOUNT_MAX];
  portENTER_CRITICAL(&s_priority_lock);
  memcpy(priority, s_home_priority, sizeof(priority));
  portEXIT_CRITICAL(&s_priority_lock);
  for (unsigned offset = 0; offset < limit; offset++)
  {
    unsigned i = (s_next_account + offset) % limit;
    slot_t *slot = &s_slots[i];
    if (slot->snapshot_only || !slot->enabled || slot->auth_blocked || slot->config_missing ||
        slot->activating_offline || slot->credential_transition)
    {
      continue;
    }
    apply_cache_deadline(slot, now, monotonic_now);
    int64_t due = slot->due > slot->power_retry_at ? slot->due : slot->power_retry_at;
    if (due > monotonic_now)
    {
      if (due < *next_deadline)
      {
        *next_deadline = due;
      }
      continue;
    }
    unsigned rank = priority[i] ? priority[i] : AQM_ACCOUNT_MAX + 1;
    if (s_auto_served & (UINT32_C(1) << i))
    {
      /* A slow batch can outlast the refresh interval of its first card. */
      rank += AQM_ACCOUNT_MAX + 1;
    }
    if (rank < best_rank)
    {
      best_rank = rank;
      next = (int)i;
    }
  }
  if (next < 0)
  {
    s_auto_served = 0;
  }
  else
  {
    uint32_t bit = UINT32_C(1) << (unsigned)next;
    if (s_auto_served & bit)
    {
      s_auto_served = 0;
    }
    s_auto_served |= bit;
  }
  return next;
}

static void worker(void *p)
{
  (void)p;
  unsigned limit = management_account_limit();
  uint32_t clock_connection = UINT32_MAX;
  for (;;)
  {
    int next = -1;
    int cache_account = -1;
    int freshness_account = -1;
    bool cache_read = false;
    bool cache_display = false;
    bool cache_short_retry = false;
    bool candidate = false, capture = false;
    bool automatic = false;
    query_transport_diagnostic_t transport_diagnostic = QUERY_TRANSPORT_DIAGNOSTIC_NONE;
    unsigned max_http_requests = 0;
    uint32_t job = 0;
    time_t now = time(NULL);
    bool connected = network_query_ready();
    const char *prerequisite = query_prerequisite(connected, now);
    bool ready = prerequisite == NULL;
    int64_t monotonic_now = clock_ms(NULL);
    int64_t next_deadline = INT64_MAX;
    xSemaphoreTake(s_mutex, portMAX_DELAY);
    uint32_t network_generation = s_network_generation;
#ifdef ESP_PLATFORM
    int64_t now_us = esp_timer_get_time();
    for (unsigned i = 0; i < limit; i++)
    {
      int64_t expiry = query_tls_expire(&s_slots[i].session, now_us, network_generation);
      if (expiry < next_deadline)
      {
        next_deadline = expiry;
      }
    }
#endif
    if (!ready)
    {
      s_auto_served = 0;
    }
    bool expired = expire_pending_queries(monotonic_now, prerequisite, &next_deadline);
    if (!s_paused)
    {
      for (unsigned offset = 0; offset < limit; offset++)
      {
        unsigned i = (s_next_account + offset) % limit;
        slot_t *slot = &s_slots[i];
        int64_t save_due = slot->checkpoint.bundle_revision ? slot->cache_due : INT64_MAX;
        int64_t restore_due = slot->cache_restore ? slot->cache_restore_due : INT64_MAX;
        int64_t due = save_due <= restore_due ? save_due : restore_due;
        if (due <= monotonic_now)
        {
          cache_account = i;
          cache_read = restore_due < save_due;
          cache_display = cache_read;
          break;
        }
        bool needs_freshness = ready && slot->enabled && slot->cache_freshness_pending;
        if (needs_freshness)
        {
          int64_t freshness_due = slot->cache_restore_due;
          if (freshness_due <= monotonic_now && freshness_account < 0)
          {
            freshness_account = i;
          }
          if (freshness_due < due)
          {
            due = freshness_due;
          }
        }
        if ((slot->cache_restore || needs_freshness) && slot->cache_restore_retry == CACHE_RESTORE_SHORT_RETRY)
        {
          cache_short_retry = true;
        }
        if (due < next_deadline)
        {
          next_deadline = due;
        }
      }
      if (cache_account < 0 && freshness_account >= 0)
      {
        cache_account = freshness_account;
        cache_read = true;
      }
      if (cache_account >= 0)
      {
        s_next_account = ((unsigned)cache_account + 1) % limit;
        s_busy = true;
      }
    }
    /* A network request could occupy this worker beyond the short storage retry. */
    if (!s_paused && !s_low_battery && cache_account < 0 && !cache_short_retry)
    {
      for (unsigned offset = 0; offset < limit; offset++)
      {
        unsigned i = (s_next_account + offset) % limit;
        slot_t *slot = &s_slots[i];
        if (!slot->pending)
        {
          continue;
        }
        const char *wait = pending_query_wait(slot, prerequisite);
        if (!wait)
        {
          next = i;
          break;
        }
      }
      if (next < 0 && ready)
      {
        next = select_automatic_query(now, monotonic_now, &next_deadline, limit);
        automatic = next >= 0;
      }
      if (next >= 0)
      {
        slot_t *s = &s_slots[next];
        s_next_account = ((unsigned)next + 1) % limit;
        candidate = s->pending && s->candidate;
        s->candidate = candidate;
        capture = s->pending && s->capture;
        if (candidate)
        {
          transport_diagnostic = s->transport_diagnostic;
          max_http_requests = s->max_http_requests;
        }
        job = s->pending ? s->job : ++s_jobs;
        s->job = job;
        s->pending = false;
        s->running = true;
        s_busy = true;
      }
    }
    xSemaphoreGive(s_mutex);
    query_sync_network_clock(connected, network_generation, &clock_connection);
    if (expired)
    {
      ui_events_post(UI_EVENT_DATA);
    }
    if (cache_account >= 0)
    {
      esp_err_t power = query_power_acquire();
      if (power == ESP_OK)
      {
        if (cache_display)
        {
          restore_cache_display(cache_account);
        }
        else if (cache_read)
        {
          restore_cache(cache_account);
        }
        else
        {
          bool saved = flush_cache(cache_account);
          (void)saved;
        }
        query_power_release();
      }
      else
      {
        int64_t now_ms = clock_ms(NULL);
        xSemaphoreTake(s_mutex, portMAX_DELAY);
        int64_t retry_at = now_ms + QUERY_POWER_RETRY_MS;
        if (cache_read)
        {
          s_slots[cache_account].cache_restore_retry = CACHE_RESTORE_NORMAL;
          s_slots[cache_account].cache_restore_due = retry_at;
        }
        else
        {
          s_slots[cache_account].cache_due = retry_at;
        }
        xSemaphoreGive(s_mutex);
      }
      xSemaphoreTake(s_mutex, portMAX_DELAY);
      s_busy = false;
      xSemaphoreGive(s_mutex);
    }
    else if (next >= 0)
    {
      execute_query_job(next, candidate, capture, job, automatic, transport_diagnostic, max_http_requests);
    }
    else
    {
      int64_t before_wait = clock_ms(NULL);
      TickType_t delay = query_wait_ticks(before_wait, next_deadline);
      BaseType_t signaled = xSemaphoreTake(s_wake, delay);
      (void)signaled;
    }
  }
}
esp_err_t query_service_init(void)
{
  if (s_mutex)
  {
    return ESP_OK;
  }
  s_mutex = xSemaphoreCreateMutex();
  if (!s_mutex)
  {
    return ESP_ERR_NO_MEM;
  }
  unsigned limit = management_account_limit();
  size_t storage_bytes = sizeof(*s_storage) + (size_t)limit * sizeof(*s_slots);
  s_storage = heap_caps_calloc(1, storage_bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!s_storage)
  {
    s_storage = calloc(1, storage_bytes);
  }
  if (!s_storage)
  {
    vSemaphoreDelete(s_mutex);
    s_mutex = NULL;
    return ESP_ERR_NO_MEM;
  }
  s_slots = s_storage->slots;
  s_wake = xSemaphoreCreateBinary();
  if (!s_wake)
  {
    free(s_storage);
    s_storage = NULL;
    s_slots = NULL;
    vSemaphoreDelete(s_mutex);
    s_mutex = NULL;
    return ESP_ERR_NO_MEM;
  }
  esp_err_t power = query_power_acquire();
  uint64_t start = clock_ms(NULL);
  uint64_t cache_deadline = start + QUERY_BOOT_CACHE_WAIT_MS;
  bool cache_busy[AQM_ACCOUNT_MAX] = {0};
  for (unsigned i = 0; i < limit; i++)
  {
    atomic_store(&s_cache_generation[i], 0);
    management_account_t account = {0};
    bool present = management_account(i, &account);
    if (present)
    {
      strcpy(s_slots[i].card.data.id, account.id);
      s_slots[i].snapshot_only = account.snapshot_only;
    }
    const char *display_name = management_account_display_name(&account);
    snprintf(s_slots[i].card.data.name, sizeof(s_slots[i].card.data.name), "%s", display_name);
    s_slots[i].card.data.remaining_percent = -1;
    s_slots[i].boot_refresh_pending = true;
    s_slots[i].cache_restore = true;
    s_slots[i].cache_restore_retry = CACHE_RESTORE_STARTUP;
    if (power == ESP_OK)
    {
      management_cache_status_t status = restore_cache_with_timeout(i, 0, true, true);
      uint64_t now = clock_ms(NULL);
      if (status == MANAGEMENT_CACHE_BUSY && now < cache_deadline)
      {
        uint32_t remaining = (uint32_t)(cache_deadline - now);
        status = restore_cache_with_timeout(i, remaining, true, true);
      }
      cache_busy[i] = status == MANAGEMENT_CACHE_BUSY;
    }
  }
  if (power == ESP_OK)
  {
    /* One additional shared lock budget for slots still contended before the first frame. */
    uint64_t retry_start = clock_ms(NULL);
    uint64_t retry_deadline = retry_start + QUERY_BOOT_CACHE_RETRY_MS;
    for (unsigned i = 0; i < limit; i++)
    {
      if (cache_busy[i])
      {
        uint64_t now = clock_ms(NULL);
        uint32_t remaining = now < retry_deadline ? (uint32_t)(retry_deadline - now) : 0;
        management_cache_status_t status = restore_cache_with_timeout(i, remaining, true, true);
        (void)status;
      }
    }
    management_home_order_t order = {0};
    /* Seed the first selection without extending the boot storage lock budget. */
    bool collected = management_home_snapshot(NULL, &order, 0);
    if (collected)
    {
      query_set_home_priority(order.slots, order.count, 0);
    }
    query_power_release();
  }
  esp_sntp_set_time_sync_notification_cb(query_time_synced);
  BaseType_t started = xTaskCreate(worker, "quota", 16384, NULL, 3, NULL);
  if (started != pdPASS)
  {
    vSemaphoreDelete(s_wake);
    s_wake = NULL;
    for (unsigned i = 0; i < limit; i++)
    {
      card_compact_clear(&s_slots[i].card);
    }
    free(s_storage);
    s_storage = NULL;
    s_slots = NULL;
    vSemaphoreDelete(s_mutex);
    s_mutex = NULL;
    return ESP_ERR_NO_MEM;
  }
  network_set_query_ready_callback(query_network_changed);
  wake_query_worker();
  return ESP_OK;
}
bool query_schedule(unsigned id, bool candidate, uint32_t *job)
{
  bool scheduled = query_schedule_capture(id, candidate, false,
                                         QUERY_TRANSPORT_DIAGNOSTIC_NONE, 0, job);
  return scheduled;
}
bool query_schedule_capture(unsigned id, bool candidate, bool capture,
                            query_transport_diagnostic_t diagnostic,
                            unsigned max_http_requests, uint32_t *job)
{
  unsigned limit = management_account_limit();
  if (id >= limit || !s_mutex)
  {
    return false;
  }
  xSemaphoreTake(s_mutex, portMAX_DELAY);
  slot_t *s = &s_slots[id];
  bool join_active = s->running && !candidate && !s->candidate;
  bool same_pending = s->candidate == candidate && s->capture == capture &&
                      s->transport_diagnostic == diagnostic &&
                      s->max_http_requests == max_http_requests;
  bool ok =
      (s->enabled || candidate) && !s->snapshot_only && !s_paused && !s_low_battery &&
      !s->activating_offline && !s->credential_transition &&
      (join_active || (!s->running && (!s->pending || same_pending)));
  bool queued = false;
  if (ok)
  {
    if (!s->pending && !join_active)
    {
      s->job = ++s_jobs;
      s->pending = true;
      int64_t now = clock_ms(NULL);
      s->pending_until = now + QUERY_PENDING_TIMEOUT_MS;
      s->candidate = candidate;
      s->capture = capture;
      s->transport_diagnostic = diagnostic;
      s->max_http_requests = max_http_requests;
      queued = true;
      if (!candidate)
      {
        s->auth_blocked = false;
      }
    }
    *job = s->job;
  }
  xSemaphoreGive(s_mutex);
  if (queued)
  {
    wake_query_worker();
    ui_events_post(UI_EVENT_DATA);
  }
  return ok;
}
cJSON *query_result(unsigned id)
{
  unsigned limit = management_account_limit();
  if (id >= limit || !s_mutex)
  {
    return NULL;
  }
  time_t wall_now = time(NULL);
  const char *prerequisite = query_prerequisite_error(wall_now);
  xSemaphoreTake(s_mutex, portMAX_DELAY);
  slot_t *s = &s_slots[id];
  cJSON *r = NULL;
  if (s->blocked_job)
  {
    r = query_unstarted_report(s->blocked_job, false, s->blocked_reason);
  }
  else if (s->power_failed_job)
  {
    r = query_unstarted_report(s->power_failed_job, s->power_failed_candidate, "QUERY_POWER_UNAVAILABLE");
  }
  else if (s->report_json)
  {
    r = cJSON_Parse(s->report_json);
  }
  else if (s->report)
  {
    r = cJSON_Duplicate(s->report, true);
  }
  else
  {
    r = cJSON_CreateObject();
  }
  cJSON_AddBoolToObject(r, "running", s->running);
  cJSON_AddBoolToObject(r, "pending", s->pending);
  cJSON_AddNumberToObject(r, "requested_job", s->job);
  bool cache_pending = s->checkpoint.bundle_revision || s->cache_saving;
  cJSON_AddBoolToObject(r, "cache_checkpoint_pending", cache_pending);
  if (s->cache_save_attempted)
  {
    cJSON_AddBoolToObject(r, "cache_checkpoint_saved", s->cache_saved);
  }
  if (s->cache_preserved)
  {
    cJSON_AddBoolToObject(r, "cache_checkpoint_preserved", true);
  }
  if (s->pending)
  {
    const char *waiting = pending_query_wait(s, prerequisite);
    if (waiting)
    {
      cJSON_AddStringToObject(r, "wait_reason", waiting);
    }
  }
  if (!s->running && !s->pending && !s->auth_blocked && !s->config_missing)
  {
    int64_t now = clock_ms(NULL);
    int64_t due = s->due > s->power_retry_at ? s->due : s->power_retry_at;
    if (due > now)
    {
      cJSON_AddNumberToObject(r, "retry_in_ms", due - now);
    }
  }
  xSemaphoreGive(s_mutex);
  return r;
}
bool query_card_for_account(unsigned id, const char *expected_id, card_data_t *out,
                            uint32_t timeout_ms)
{
  unsigned limit = management_account_limit();
  if (id >= limit || !s_mutex)
  {
    return false;
  }
  time_t now = time(NULL);
  const char *waiting = query_prerequisite_error(now);
  int locked = xSemaphoreTake(s_mutex, pdMS_TO_TICKS(timeout_ms));
  if (locked != pdTRUE)
  {
    return false;
  }
  const slot_t *slot = &s_slots[id];
  if (expected_id)
  {
    int owner_match = strcmp(slot->card.data.id, expected_id);
    if (owner_match != 0)
    {
      xSemaphoreGive(s_mutex);
      return false;
    }
  }
  card_compact_expand(&slot->card, out);
  if (slot->snapshot_only)
  {
    waiting = out->valid ? NULL : "WAITING_SNAPSHOT";
  }
  else if (slot->auth_blocked)
  {
    waiting = NULL;
  }
  else if (slot->config_missing)
  {
    waiting = "CONFIG_NOT_ACTIVE";
  }
  else if (slot->running && !slot->candidate)
  {
    waiting = "QUERY_RUNNING";
  }
  else if (!waiting && slot->pending && !slot->candidate)
  {
    waiting = pending_query_wait(slot, NULL);
    if (!waiting)
    {
      waiting = "QUERY_QUEUED";
    }
  }
  else if (!waiting && !out->valid && !out->caption[0])
  {
    waiting = "WAITING_FIRST_QUERY";
  }
  if (waiting)
  {
    snprintf(out->caption, sizeof(out->caption), "%s%s",
             out->valid && !slot->running && !slot->pending ? "STALE / " : "", waiting);
  }
  xSemaphoreGive(s_mutex);
  return true;
}

void query_card(unsigned id, card_data_t *out)
{
  bool read = query_card_for_account(id, NULL, out, 0);
  (void)read;
}
bool query_candidate_passed(unsigned id, uint32_t rev, uint32_t auth)
{
  unsigned limit = management_account_limit();
  if (id >= limit || !s_mutex)
  {
    return false;
  }
  xSemaphoreTake(s_mutex, portMAX_DELAY);
  bool ok = rev && s_slots[id].verified == rev &&
            s_slots[id].auth_verified == auth && !s_slots[id].running &&
            !s_slots[id].pending;
  xSemaphoreGive(s_mutex);
  return ok;
}
void query_set_low_battery(bool blocked)
{
  if (!s_mutex)
  {
    s_low_battery = blocked;
    return;
  }
  BaseType_t locked = xSemaphoreTake(s_mutex, portMAX_DELAY);
  if (locked != pdTRUE)
  {
    return;
  }
  bool changed = s_low_battery != blocked;
  s_low_battery = blocked;
  BaseType_t unlocked = xSemaphoreGive(s_mutex);
  (void)unlocked;
  if (changed)
  {
    wake_query_worker();
  }
}

query_power_stats_t query_power_stats(void)
{
  portENTER_CRITICAL(&s_stats_lock);
  query_power_stats_t result = s_power_stats;
  portEXIT_CRITICAL(&s_stats_lock);
  return result;
}

bool query_battery_sample_loaded(int64_t sampled_us, uint32_t recovery_ms)
{
    if (!s_mutex)
    {
        return false;
    }
    BaseType_t locked = xSemaphoreTake(s_mutex, 0);
    if (locked != pdTRUE)
    {
        return true;
    }
    uint64_t finished = s_query_finished_ms;
    bool busy = s_busy;
    BaseType_t released = xSemaphoreGive(s_mutex);
    (void)released;
    return busy || (finished != 0 && (uint64_t)sampled_us < (finished + recovery_ms) * 1000);
}

bool query_service_busy(void)
{
  if (!s_mutex)
  {
    return false;
  }
  BaseType_t locked = xSemaphoreTake(s_mutex, 0);
  if (locked != pdTRUE)
  {
    return true;
  }
  bool busy = s_busy;
  xSemaphoreGive(s_mutex);
  return busy;
}

esp_err_t query_quiesce(void)
{
  if (!s_mutex)
  {
    return ESP_OK;
  }
  for (int i = 0; i < 350; i++)
  {
    xSemaphoreTake(s_mutex, portMAX_DELAY);
    s_paused = true;
    bool idle = !s_busy;
    if (idle)
    {
      s_busy = true;
    }
    xSemaphoreGive(s_mutex);
    if (idle)
    {
      /* Shutdown can detach storage as soon as this barrier succeeds. */
      bool saved = true;
      unsigned limit = management_account_limit();
      for (unsigned id = 0; id < limit && saved; id++)
      {
        saved = flush_cache(id);
      }
      xSemaphoreTake(s_mutex, portMAX_DELAY);
      s_busy = false;
      xSemaphoreGive(s_mutex);
      if (saved)
      {
        return ESP_OK;
      }
      query_resume();
      return ESP_FAIL;
    }
    vTaskDelay(pdMS_TO_TICKS(100));
  }
  query_resume();
  return ESP_ERR_TIMEOUT;
}
void query_resume(void) {
  if (s_mutex) {
    xSemaphoreTake(s_mutex, portMAX_DELAY);
    s_paused = false;
    xSemaphoreGive(s_mutex);
    wake_query_worker();
  }
}
void query_activated(unsigned id, uint32_t revision)
{
  unsigned limit = management_account_limit();
  if (id >= limit || !s_mutex)
  {
    return;
  }
  xSemaphoreTake(s_mutex, portMAX_DELAY);
#ifdef ESP_PLATFORM
  query_tls_drop(&s_slots[id].session);
#endif
  slot_t *s = &s_slots[id];
  s->query_context_generation++;
  clear_query_report(s);
  s->cache_queried_at = 0;
  s->cache_freshness_pending = false;
  s->active_revision = revision;
  int64_t now = clock_ms(NULL);
  s->due = now + 600;
  s->verified = 0;
  s->auth_blocked = false;
  s->config_missing = false;
  s->failures = 0;
  snprintf(s->card.data.caption, sizeof(s->card.data.caption), "%sWAITING_FIRST_QUERY",
           s->card.data.valid ? "STALE / " : "");
  xSemaphoreGive(s_mutex);
  wake_query_worker();
}
bool query_offline_activation_begin(unsigned id)
{
  unsigned limit = management_account_limit();
  if (id >= limit || !s_mutex || !s_slots)
  {
    return false;
  }
  xSemaphoreTake(s_mutex, portMAX_DELAY);
  slot_t *s = &s_slots[id];
  bool idle = !s_paused && !s->running && !s->pending &&
              !s->activating_offline && !s->credential_transition;
  if (idle)
  {
    s->activating_offline = true;
  }
  xSemaphoreGive(s_mutex);
  return idle;
}

void query_offline_activation_finish(unsigned id, uint32_t revision)
{
  xSemaphoreTake(s_mutex, portMAX_DELAY);
#ifdef ESP_PLATFORM
  query_tls_drop(&s_slots[id].session);
#endif
  slot_t *s = &s_slots[id];
  if (revision)
  {
    s->query_context_generation++;
    s->cache_queried_at = 0;
    s->cache_freshness_pending = false;
    clear_query_report(s);
    s->job = 0;
    s->active_revision = revision;
    s->due = 0;
    s->verified = 0;
    s->auth_verified = 0;
    s->auth_blocked = false;
    s->config_missing = false;
    s->failures = 0;
    if (!s->snapshot_only)
    {
      int formatted = snprintf(s->card.data.caption, sizeof(s->card.data.caption), "%sWAITING_FIRST_QUERY",
                               s->card.data.valid ? "STALE / " : "");
      (void)formatted;
    }
  }
  s->activating_offline = false;
  xSemaphoreGive(s_mutex);
  wake_query_worker();
}

bool query_credential_transition_begin(unsigned id)
{
  unsigned limit = management_account_limit();
  if (id >= limit || !s_mutex || !s_slots)
  {
    return false;
  }
  xSemaphoreTake(s_mutex, portMAX_DELAY);
  slot_t *slot = &s_slots[id];
  bool idle = !s_paused && !slot->running && !slot->activating_offline &&
              !slot->credential_transition;
  if (idle)
  {
    slot->credential_transition = true;
  }
  xSemaphoreGive(s_mutex);
  return idle;
}

void query_credential_transition_end(unsigned id)
{
  xSemaphoreTake(s_mutex, portMAX_DELAY);
  s_slots[id].credential_transition = false;
  xSemaphoreGive(s_mutex);
  wake_query_worker();
}

void query_auth_changed(unsigned id, uint32_t revision)
{
  unsigned limit = management_account_limit();
  if (id >= limit || !s_mutex)
  {
    return;
  }
  xSemaphoreTake(s_mutex, portMAX_DELAY);
#ifdef ESP_PLATFORM
  query_tls_drop(&s_slots[id].session);
#endif
  s_slots[id].auth_revision = revision;
  s_slots[id].auth_blocked = false;
  s_slots[id].failures = 0;
  s_slots[id].verified = 0;
  s_slots[id].due = 0;
  xSemaphoreGive(s_mutex);
  wake_query_worker();
}

void query_auth_replaced(unsigned id, uint32_t revision)
{
  unsigned limit = management_account_limit();
  if (id >= limit || !s_mutex || !s_slots)
  {
    return;
  }
  xSemaphoreTake(s_mutex, portMAX_DELAY);
#ifdef ESP_PLATFORM
  query_tls_drop(&s_slots[id].session);
#endif
  slot_t *slot = &s_slots[id];
  slot->query_context_generation++;
  slot->cache_queried_at = 0;
  slot->cache_freshness_pending = false;
  clear_query_report(slot);
  slot->auth_revision = revision;
  slot->auth_blocked = false;
  slot->failures = 0;
  slot->verified = 0;
  slot->auth_verified = 0;
  slot->due = 0;
  snprintf(slot->card.data.caption, sizeof(slot->card.data.caption), "%sWAITING_FIRST_QUERY",
           slot->card.data.valid ? "STALE / " : "");
  xSemaphoreGive(s_mutex);
  wake_query_worker();
}
bool query_forget(unsigned id)
{
  unsigned limit = management_account_limit();
  if (id >= limit)
  {
    return false;
  }
  if (!s_mutex || !s_slots)
  {
    return true;
  }
  xSemaphoreTake(s_mutex, portMAX_DELAY);
#ifdef ESP_PLATFORM
  query_tls_drop(&s_slots[id].session);
#endif
  slot_t *s = &s_slots[id];
  bool ok = !s->running;
  if (ok)
  {
    uint32_t generation = atomic_load(&s_cache_generation[id]);
    atomic_store(&s_cache_generation[id], generation + 1);
    cJSON_Delete(s->checkpoint.data);
    clear_query_report(s);
    card_compact_clear(&s->card);
    memset(s, 0, sizeof(*s));
    s_auto_served &= ~(UINT32_C(1) << id);
    s->card.data.remaining_percent = -1;
  }
  xSemaphoreGive(s_mutex);
  return ok;
}

/* The caller holds the management lock across validation and persistence.
 * Account deletion advances the generation under the same management lock. */
bool query_cache_generation_matches(unsigned id, uint32_t generation)
{
  unsigned limit = management_account_limit();
  if (!s_mutex || id >= limit)
  {
    return false;
  }
  uint32_t current_generation = atomic_load(&s_cache_generation[id]);
  bool matches = current_generation == generation;
  return matches;
}
void query_account_changed(unsigned id, bool enabled, const char *account_id, bool snapshot_only)
{
  unsigned limit = management_account_limit();
  if (id >= limit || !s_mutex || !s_slots)
  {
    return;
  }
  xSemaphoreTake(s_mutex, portMAX_DELAY);
#ifdef ESP_PLATFORM
  query_tls_drop(&s_slots[id].session);
#endif
  slot_t *slot = &s_slots[id];
  slot->enabled = enabled;
  slot->snapshot_only = snapshot_only;
  if (snapshot_only)
  {
    slot->cache_restore = true;
    slot->cache_restore_due = 0;
    slot->cache_live_card = false;
    slot->cache_query_attempted = false;
    slot->cache_freshness_pending = false;
  }
  slot->account_update_generation++;
  if (!account_id)
  {
    slot->card.data.id[0] = '\0';
  }
  else if (!slot->card.data.valid)
  {
    strcpy(slot->card.data.id, account_id);
  }
  xSemaphoreGive(s_mutex);
  wake_query_worker();
}
