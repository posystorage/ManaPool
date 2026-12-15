#include "lan_service.h"
#include "aqm_runtime.h"
#include "desktop_session.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lwip/sockets.h"
#include "mbedtls/base64.h"
#include "mbedtls/platform_util.h"
#include "management_internal.h"
#include "network.h"
#include "nvs.h"
#include "ota_service.h"
#include "ui_events.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static uint8_t s_boot[16];
static uint8_t s_key[32];
static uint64_t s_counter;
static bool s_paired;
static portMUX_TYPE s_lock = portMUX_INITIALIZER_UNLOCKED;
static const char *TAG = "aqm_lan";
static const int64_t BODY_BUDGET_US = 9LL * 1000000;
#define LAN_CIPHER_MAX 32784U
#define LAN_GCM_TAG_SIZE 16U
#define LAN_OTA_OUTER_HEADER 36U
#define LAN_OTA_INNER_HEADER 40U
#define LAN_COUNTER_MAX UINT64_C(9007199254740991)
typedef struct
{
  uint8_t boot[16];
  uint8_t key[32];
  uint64_t counter;
  uint32_t generation;
  bool paired;
} lan_session_snapshot_t;

esp_err_t lan_service_bootstrap(void)
{
  /* No transport can access the LAN session before management completes. */
  bool generated = management_random(s_boot, sizeof(s_boot));
  if (!generated)
  {
    return ESP_FAIL;
  }
  esp_err_t read = management_pair_key_read(s_key);
  s_paired = read == ESP_OK;
  if (read != ESP_OK && read != ESP_ERR_NVS_NOT_FOUND)
  {
    ESP_LOGW(TAG, "Could not load LAN pairing (NVS error %d)", (int)read);
  }
  return ESP_OK;
}

const char *lan_service_pair(uint8_t key[32])
{
  uint8_t material[sizeof(s_key) + sizeof(s_boot)];
  bool generated = management_random(material, sizeof(material));
  if (!generated)
  {
    return "KEY_GENERATION";
  }
  esp_err_t saved = management_pair_key_write(material);
  if (saved != ESP_OK)
  {
    mbedtls_platform_zeroize(material, sizeof(material));
    return "KEY_STORAGE";
  }
  portENTER_CRITICAL(&s_lock);
  memcpy(s_key, material, sizeof(s_key));
  memcpy(s_boot, material + sizeof(s_key), sizeof(s_boot));
  s_counter = 0;
  s_paired = true;
  bool notify = desktop_session_invalidate_lan();
  portEXIT_CRITICAL(&s_lock);
  if (notify)
  {
    ui_events_post(UI_EVENT_DATA);
  }
  memcpy(key, material, sizeof(s_key));
  mbedtls_platform_zeroize(material, sizeof(material));
  return NULL;
}

static void session_snapshot(lan_session_snapshot_t *session)
{
  portENTER_CRITICAL(&s_lock);
  memcpy(session->boot, s_boot, sizeof(s_boot));
  memcpy(session->key, s_key, sizeof(s_key));
  session->counter = s_counter;
  session->generation = desktop_session_lan_generation();
  session->paired = s_paired;
  portEXIT_CRITICAL(&s_lock);
}
static cJSON *hello(void) {
  char boot[33];
  portENTER_CRITICAL(&s_lock);
  management_hex(s_boot, 16, boot);
  double counter = s_counter;
  portEXIT_CRITICAL(&s_lock);
  cJSON *o = cJSON_CreateObject();
  cJSON_AddStringToObject(o, "device_id", management_device_id());
  cJSON_AddStringToObject(o, "boot", boot);
  cJSON_AddNumberToObject(o, "counter", counter);
  cJSON_AddNumberToObject(o, "port", 8765);
  cJSON_AddNumberToObject(o, "protocol", 3);
  cJSON_AddBoolToObject(o, "lan_binary_v1", true);
  return o;
}
static esp_err_t hello_http(httpd_req_t *req) {
  cJSON *o = hello();
  char *bytes = cJSON_PrintUnformatted(o);
  httpd_resp_set_type(req, "application/json");
  esp_err_t e = httpd_resp_sendstr(req, bytes ? bytes : "{}");
  free(bytes);
  cJSON_Delete(o);
  return e;
}
static const char *text(const cJSON *v, const char *k) {
  const cJSON *s = cJSON_GetObjectItemCaseSensitive(v, k);
  return cJSON_IsString(s) ? s->valuestring : "";
}
static bool decode_ciphertext(const char *encoded, uint8_t *cipher, size_t capacity, size_t *length)
{
  size_t encoded_length = strlen(encoded);
  int decoded = mbedtls_base64_decode(cipher, capacity, length, (const unsigned char *)encoded, encoded_length);
  return decoded == 0 && *length >= 16 && *length <= LAN_CIPHER_MAX;
}
static esp_err_t read_command_body(httpd_req_t *req, char *bytes)
{
  size_t used = 0;
  int64_t start = esp_timer_get_time();
  while (used < req->content_len)
  {
    int64_t now = esp_timer_get_time();
    if (now - start >= BODY_BUDGET_US)
    {
      break;
    }
    int n = httpd_req_recv(req, bytes + used, req->content_len - used);
    if (n == HTTPD_SOCK_ERR_TIMEOUT)
    {
      continue;
    }
    if (n <= 0)
    {
      ESP_LOGW(TAG, "LAN request ended before body was complete: %u/%u bytes, recv=%d",
               (unsigned)used, (unsigned)req->content_len, n);
      return ESP_FAIL;
    }
    used += (size_t)n;
  }
  if (used == req->content_len)
  {
    return ESP_OK;
  }
  ESP_LOGW(TAG, "LAN request body timed out: %u/%u bytes",
           (unsigned)used, (unsigned)req->content_len);
  esp_err_t sent = httpd_resp_send_err(req, HTTPD_408_REQ_TIMEOUT, "LAN_REQUEST_BODY_TIMEOUT");
  if (sent != ESP_OK)
  {
    ESP_LOGW(TAG, "Could not send LAN timeout response: %d", (int)sent);
  }
  /* Close this connection with an unread request body. */
  return ESP_FAIL;
}
static bool advance_counter(const uint8_t boot[16], uint64_t counter, uint32_t generation)
{
  portENTER_CRITICAL(&s_lock);
  int boot_diff = memcmp(s_boot, boot, sizeof(s_boot));
  uint32_t current_generation = desktop_session_lan_generation();
  bool fresh = boot_diff == 0 && generation == current_generation && s_counter < counter;
  if (fresh)
  {
    s_counter = counter;
  }
  portEXIT_CRITICAL(&s_lock);
  return fresh;
}

static esp_err_t send_request_allocation_failure(httpd_req_t *req)
{
  esp_err_t sent = httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "LAN_REQUEST_FAILED");
  if (sent != ESP_OK)
  {
    ESP_LOGW(TAG, "Could not send LAN request error: %d", (int)sent);
  }
  /* The request body is still unread. Close the connection. */
  return ESP_FAIL;
}

static esp_err_t send_encrypted_response(httpd_req_t *req, uint8_t seed[49],
                                         const uint8_t nonce[12], const char *boothex,
                                         uint64_t counter, const char *response)
{
  if (!response)
  {
    esp_err_t sent = httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "LAN_RESPONSE_FAILED");
    return sent;
  }
  uint8_t derived[32];
  seed[48] = 1;
  bool derived_ok = management_hash(seed, 49, derived);
  if (!derived_ok)
  {
    esp_err_t sent = httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "LAN_RESPONSE_FAILED");
    return sent;
  }
  char aad[96];
  const char *device_id = management_device_id();
  snprintf(aad, sizeof(aad), "aqm-lan/3:%s:response:%llu",
           device_id, (unsigned long long)counter);
  size_t length = strlen(response);
  uint8_t *cipher = malloc(length + LAN_GCM_TAG_SIZE);
  char *hex = malloc((length + LAN_GCM_TAG_SIZE) * 2 + 1);
  size_t written = 0;
  bool encrypted = false;
  if (cipher && hex)
  {
    encrypted = management_aead(true, derived, nonce, aad, (const uint8_t *)response,
                                length, cipher, length + LAN_GCM_TAG_SIZE, &written);
  }
  mbedtls_platform_zeroize(derived, sizeof(derived));
  char *encoded = NULL;
  if (encrypted)
  {
    management_hex(cipher, written, hex);
    cJSON *r = cJSON_CreateObject();
    if (r)
    {
      cJSON *boot_field = cJSON_AddStringToObject(r, "boot", boothex);
      cJSON *counter_field = cJSON_AddNumberToObject(r, "counter", counter);
      cJSON *cipher_field = cJSON_AddStringToObject(r, "ciphertext", hex);
      if (boot_field && counter_field && cipher_field)
      {
        encoded = cJSON_PrintUnformatted(r);
      }
      cJSON_Delete(r);
    }
  }
  free(cipher);
  free(hex);
  esp_err_t sent;
  esp_err_t type_set = ESP_FAIL;
  if (encoded)
  {
    type_set = httpd_resp_set_type(req, "application/json");
  }
  if (type_set == ESP_OK)
  {
    /* A socket failure may follow a partial send. Leave recovery to the peer. */
    sent = httpd_resp_sendstr(req, encoded);
  }
  else
  {
    sent = httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "LAN_RESPONSE_FAILED");
  }
  cJSON_free(encoded);
  return sent;
}

static uint32_t read_le32(const uint8_t *data)
{
  return (uint32_t)data[0] | (uint32_t)data[1] << 8 |
         (uint32_t)data[2] << 16 | (uint32_t)data[3] << 24;
}

static void append_block_timing(cJSON *result, uint32_t offset, size_t length,
                                int64_t recv_us, int64_t auth_us, int64_t queue_us)
{
  cJSON *timing = cJSON_CreateObject();
  if (!timing)
  {
    return;
  }
  cJSON *offset_field = cJSON_AddNumberToObject(timing, "offset", offset);
  cJSON *length_field = cJSON_AddNumberToObject(timing, "length", (double)length);
  cJSON *recv_field = cJSON_AddNumberToObject(timing, "recv_us", (double)recv_us);
  cJSON *auth_field = cJSON_AddNumberToObject(timing, "auth_us", (double)auth_us);
  cJSON *queue_field = cJSON_AddNumberToObject(timing, "queue_us", (double)queue_us);
  bool added = false;
  if (offset_field && length_field && recv_field && auth_field && queue_field)
  {
    added = cJSON_AddItemToObject(result, "timing", timing);
  }
  if (!added)
  {
    cJSON_Delete(timing);
  }
}

static char *ota_block_reply(const char *token, uint32_t offset, uint32_t crc,
                             uint8_t **data, size_t length, int64_t recv_us,
                             int64_t auth_us, int64_t *queue_us, uint32_t generation)
{
  const char *error = NULL;
  int64_t queue_start = esp_timer_get_time();
  cJSON *result = ota_service_lan_block(token, offset, crc, data, length, &error);
  int64_t queue_end = esp_timer_get_time();
  *queue_us = queue_end - queue_start;
  if (result && !error)
  {
    desktop_session_activity(false, generation, NULL);
    append_block_timing(result, offset, length, recv_us, auth_us, *queue_us);
  }
  cJSON *reply = cJSON_CreateObject();
  if (!reply)
  {
    cJSON_Delete(result);
    return NULL;
  }
  cJSON *ok = cJSON_AddBoolToObject(reply, "ok", error == NULL);
  char *encoded = NULL;
  if (ok && error)
  {
    cJSON *field = cJSON_AddStringToObject(reply, "error", error);
    if (field)
    {
      encoded = cJSON_PrintUnformatted(reply);
    }
  }
  else if (ok && result)
  {
    bool added = cJSON_AddItemToObject(reply, "result", result);
    if (added)
    {
      result = NULL;
      encoded = cJSON_PrintUnformatted(reply);
    }
  }
  cJSON_Delete(reply);
  cJSON_Delete(result);
  return encoded;
}

static esp_err_t ota_block_http(httpd_req_t *req)
{
  size_t overhead = LAN_OTA_OUTER_HEADER + LAN_OTA_INNER_HEADER + LAN_GCM_TAG_SIZE;
  if (req->content_len <= overhead || req->content_len > overhead + AQM_OTA_LAN_BLOCK_SIZE)
  {
    esp_err_t rejected = httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "SIZE");
    return rejected;
  }
  uint8_t *body = malloc(req->content_len);
  if (!body)
  {
    esp_err_t rejected = send_request_allocation_failure(req);
    return rejected;
  }
  int64_t recv_start = esp_timer_get_time();
  esp_err_t sent = read_command_body(req, (char *)body);
  if (sent != ESP_OK)
  {
    free(body);
    return sent;
  }
  int64_t recv_end = esp_timer_get_time();

  uint32_t counter_low = read_le32(body + 16);
  uint32_t counter_high = read_le32(body + 20);
  uint64_t counter = (uint64_t)counter_low | (uint64_t)counter_high << 32;
  uint8_t nonce[12], seed[49] = {0}, derived[32] = {0};
  memcpy(nonce, body + 24, sizeof(nonce));
  lan_session_snapshot_t session;
  session_snapshot(&session);
  int boot_diff = memcmp(session.boot, body, sizeof(session.boot));
  bool authenticated = false;
  bool request_failed = false;
  uint8_t *plain = NULL;
  size_t plain_size = req->content_len - LAN_OTA_OUTER_HEADER - LAN_GCM_TAG_SIZE;
  if (!session.paired || boot_diff || counter <= session.counter || counter > LAN_COUNTER_MAX)
  {
    goto done;
  }
  memcpy(seed, session.key, sizeof(session.key));
  memcpy(seed + 32, session.boot, sizeof(session.boot));
  bool derived_ok = management_hash(seed, sizeof(seed), derived);
  if (!derived_ok)
  {
    request_failed = true;
    goto done;
  }
  plain = malloc(plain_size);
  if (!plain)
  {
    request_failed = true;
    goto done;
  }
  char aad[96];
  const char *device_id = management_device_id();
  snprintf(aad, sizeof(aad), "aqm-lan/3:%s:request:%llu", device_id, (unsigned long long)counter);
  size_t written = 0;
  bool decrypted = management_aead(false, derived, nonce, aad, body + LAN_OTA_OUTER_HEADER,
                                   plain_size + LAN_GCM_TAG_SIZE, plain, plain_size, &written);
  if (!decrypted || written != plain_size)
  {
    goto done;
  }
  authenticated = advance_counter(session.boot, counter, session.generation);
  if (!authenticated)
  {
    goto done;
  }

  free(body);
  body = NULL;
  char token[33];
  memcpy(token, plain, 32);
  token[32] = '\0';
  uint32_t offset = read_le32(plain + 32);
  uint32_t crc = read_le32(plain + 36);
  size_t length = plain_size - LAN_OTA_INNER_HEADER;
  memmove(plain, plain + LAN_OTA_INNER_HEADER, length);
  int64_t auth_end = esp_timer_get_time();
  int64_t recv_us = recv_end - recv_start;
  int64_t auth_us = auth_end - recv_end;
  int64_t queue_us = 0;
  char *response = ota_block_reply(token, offset, crc, &plain, length, recv_us, auth_us,
                                   &queue_us, session.generation);
  char boothex[33];
  management_hex(session.boot, sizeof(session.boot), boothex);
  /* Include response encryption and local socket send; no peer RTT here. */
  int64_t ack_start = esp_timer_get_time();
  sent = send_encrypted_response(req, seed, nonce, boothex, counter, response);
  int64_t ack_end = esp_timer_get_time();
  int64_t ack_send_us = ack_end - ack_start;
  if (offset < 4 * AQM_OTA_LAN_BLOCK_SIZE || recv_us >= 200000 ||
      ack_send_us >= 200000 || !response || sent != ESP_OK)
  {
    ESP_LOGI(TAG, "LAN block offset=%u length=%u recv_us=%lld auth_us=%lld queue_us=%lld ack_send_us=%lld send_result=%d",
             (unsigned)offset, (unsigned)length, (long long)recv_us,
             (long long)auth_us, (long long)queue_us, (long long)ack_send_us, (int)sent);
  }
  cJSON_free(response);

done:
  mbedtls_platform_zeroize(session.key, sizeof(session.key));
  mbedtls_platform_zeroize(seed, sizeof(seed));
  mbedtls_platform_zeroize(derived, sizeof(derived));
  free(body);
  free(plain);
  if (request_failed)
  {
    sent = httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "LAN_REQUEST_FAILED");
  }
  else if (!authenticated)
  {
    sent = httpd_resp_send_err(req, HTTPD_403_FORBIDDEN, "AUTH_OR_REPLAY");
  }
  return sent;
}

static esp_err_t command(httpd_req_t *req)
{
  if (req->content_len < 1 || req->content_len > 66000)
  {
    esp_err_t rejected = httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "SIZE");
    return rejected;
  }
  char *bytes = calloc(1, req->content_len + 1);
  if (!bytes)
  {
    esp_err_t rejected = send_request_allocation_failure(req);
    return rejected;
  }
  esp_err_t received = read_command_body(req, bytes);
  if (received != ESP_OK)
  {
    free(bytes);
    return received;
  }
  cJSON *q = aqm_json_parse(bytes, req->content_len);
  free(bytes);
  uint8_t nonce[12] = {0}, derived[32] = {0}, seed[49] = {0};
  lan_session_snapshot_t session;
  session_snapshot(&session);
  char boothex[33];
  management_hex(session.boot, sizeof(session.boot), boothex);
  cJSON *num = cJSON_GetObjectItemCaseSensitive(q, "counter");
  const char *encoded_cipher = text(q, "ciphertext_b64");
  size_t encoded_size = strlen(encoded_cipher);
  size_t capacity = (encoded_size / 4) * 3;
  size_t n = 0, written = 0;
  uint8_t *cipher = NULL, *plain = NULL;
  char *response = NULL;
  bool authenticated = false;
  bool request_failed = false;
  esp_err_t sent = ESP_OK;
  const char *request_boot = text(q, "boot");
  const char *requested_id = text(q, "device_id");
  const char *device_id = management_device_id();
  int boot_diff = strcmp(request_boot, boothex);
  int device_diff = strcmp(requested_id, device_id);
  bool numeric = cJSON_IsNumber(num);
  if (!session.paired || boot_diff || device_diff || !numeric ||
      capacity < LAN_GCM_TAG_SIZE || capacity > LAN_CIPHER_MAX + 2 || encoded_size % 4 != 0)
  {
    goto done;
  }
  double whole_counter = floor(num->valuedouble);
  const char *request_nonce = text(q, "nonce");
  bool valid_nonce = management_unhex(request_nonce, nonce, sizeof(nonce));
  if (whole_counter != num->valuedouble || whole_counter <= session.counter ||
      whole_counter > LAN_COUNTER_MAX || !valid_nonce)
  {
    goto done;
  }
  uint64_t counter = (uint64_t)num->valuedouble;
  memcpy(seed, session.key, sizeof(session.key));
  memcpy(seed + 32, session.boot, sizeof(session.boot));
  bool derived_ok = management_hash(seed, sizeof(seed), derived);
  if (!derived_ok)
  {
    request_failed = true;
    goto done;
  }
  cipher = malloc(capacity);
  plain = calloc(1, capacity + 1);
  if (!cipher || !plain)
  {
    request_failed = true;
    goto done;
  }
  char aad[96];
  snprintf(aad, sizeof(aad), "aqm-lan/3:%s:request:%llu", device_id, (unsigned long long)counter);
  bool decoded = decode_ciphertext(encoded_cipher, cipher, capacity, &n);
  if (!decoded)
  {
    goto done;
  }
  bool decrypted = management_aead(false, derived, nonce, aad, cipher, n, plain, n, &written);
  if (!decrypted)
  {
    goto done;
  }
  const void *embedded_nul = memchr(plain, 0, written);
  if (embedded_nul)
  {
    goto done;
  }
  authenticated = advance_counter(session.boot, counter, session.generation);
  if (authenticated)
  {
    cJSON_Delete(q);
    q = NULL;
    free(cipher);
    cipher = NULL;
    response = management_dispatch_authenticated_lan((char *)plain, session.generation);
    mbedtls_platform_zeroize(plain, capacity + 1);
    free(plain);
    plain = NULL;
    sent = send_encrypted_response(req, seed, nonce, boothex, counter, response);
  }
done:
  mbedtls_platform_zeroize(session.key, sizeof(session.key));
  mbedtls_platform_zeroize(seed, sizeof(seed));
  mbedtls_platform_zeroize(derived, sizeof(derived));
  if (plain)
  {
    mbedtls_platform_zeroize(plain, capacity + 1);
  }
  free(plain);
  free(cipher);
  if (response)
  {
    size_t response_length = strlen(response);
    mbedtls_platform_zeroize(response, response_length);
    cJSON_free(response);
  }
  cJSON_Delete(q);
  if (request_failed)
  {
    sent = httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "LAN_REQUEST_FAILED");
  }
  else if (!authenticated)
  {
    sent = httpd_resp_send_err(req, HTTPD_403_FORBIDDEN, "AUTH_OR_REPLAY");
  }
  return sent;
}
static void discovery(void *p) {
  (void)p;
  int fd = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
  if (fd < 0) {
    vTaskDelete(NULL);
    return;
  }
  struct sockaddr_in local = {.sin_family = AF_INET,
                              .sin_port = htons(8766),
                              .sin_addr.s_addr = htonl(INADDR_ANY)};
  if (bind(fd, (struct sockaddr *)&local, sizeof(local)) < 0) {
    close(fd);
    vTaskDelete(NULL);
    return;
  }
  for (;;) {
    char input[32];
    struct sockaddr_in peer;
    socklen_t len = sizeof(peer);
    int n =
        recvfrom(fd, input, sizeof(input), 0, (struct sockaddr *)&peer, &len);
    if (n == 13 && !memcmp(input, "AQM_DISCOVER3", 13)) {
      network_discovery_seen();
      cJSON *o = hello();
      char *data = cJSON_PrintUnformatted(o);
      if (data) {
        sendto(fd, data, strlen(data), 0, (struct sockaddr *)&peer, len);
        free(data);
      }
      cJSON_Delete(o);
      vTaskDelay(pdMS_TO_TICKS(100));
    }
  }
}
esp_err_t lan_service_init(void) {
  httpd_config_t config = HTTPD_DEFAULT_CONFIG();
  config.server_port = 8765;
  config.ctrl_port = 32769;
  config.stack_size = 8192;
  config.max_open_sockets = 2;
  config.lru_purge_enable = true;
  config.recv_wait_timeout = 3;
  config.send_wait_timeout = 3;
  httpd_handle_t server = NULL;
  esp_err_t e = httpd_start(&server, &config);
  if (e != ESP_OK)
    return e;
  httpd_uri_t h = {.uri = "/v3/hello", .method = HTTP_GET, .handler = hello_http},
              c = {.uri = "/v3/command", .method = HTTP_POST, .handler = command},
              ota = {.uri = "/v3/ota/block", .method = HTTP_POST, .handler = ota_block_http};
  e = httpd_register_uri_handler(server, &h);
  if (e == ESP_OK)
    e = httpd_register_uri_handler(server, &c);
  if (e == ESP_OK)
  {
    e = httpd_register_uri_handler(server, &ota);
  }
  if (e != ESP_OK) {
    httpd_stop(server);
    return e;
  }
  return xTaskCreate(discovery, "aqm-discovery", 4096, NULL, 2, NULL) == pdPASS
             ? ESP_OK
             : ESP_ERR_NO_MEM;
}
