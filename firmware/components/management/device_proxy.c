#if defined(ESP_PLATFORM)
#include "lwip/inet.h"
#include "lwip/sockets.h"
#elif defined(_WIN32)
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#endif

#include "device_proxy_internal.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "management_internal.h"
#include "management_json.h"
#include "nvs.h"
#include <stdlib.h>
#include <string.h>

enum
{
  PROXY_MAX_REVISION = 2147483646,
  PROXY_RESET_REVISION_START = 1073741824,
  PROXY_RESET_REVISION_RANGE = 268435456,
  PROXY_WRITE_TIMEOUT_MS = 2500,
  PROXY_GUARD_VERSION = 1,
};

static const char s_namespace[] = "aqm_proxy";
static const char s_key[] = "profile_v1";
static const char s_aad[] = "aqm:device-query-proxy:v1";
static const char s_guard_namespace[] = "aqm_security";
static const char s_guard_key[] = "proxy_guard";
static SemaphoreHandle_t s_lock;
static device_proxy_config_t s_config;
static bool s_seen_profile;
typedef enum
{
  PROXY_STORAGE_UNAVAILABLE,
  PROXY_STORAGE_VALID,
  PROXY_STORAGE_RECOVERY,
} proxy_storage_status_t;
static proxy_storage_status_t s_load_status;

/* All persistent fields use bytes. The AAD binds this format to its own record type. */
typedef struct
{
  uint8_t revision[4];
  uint8_t enabled;
  uint8_t other_http;
  uint8_t scheme;
  uint8_t port[2];
  char host[sizeof(s_config.host)];
  char username[sizeof(s_config.username)];
  char password[sizeof(s_config.password)];
} proxy_payload_t;

typedef struct
{
  uint8_t nonce[12];
  uint8_t ciphertext[sizeof(proxy_payload_t) + 16];
} proxy_envelope_t;

typedef struct
{
  proxy_payload_t payload;
  proxy_envelope_t envelope;
} proxy_storage_buffer_t;

static void wipe(void *bytes, size_t length)
{
  volatile uint8_t *data = bytes;
  for (size_t i = 0; i < length; ++i)
  {
    data[i] = 0;
  }
}

void device_proxy_clear_snapshot(device_proxy_config_t *config)
{
  wipe(config, sizeof(*config));
}

static bool valid_dns_host(const char *host, size_t length)
{
  const char localhost[] = "localhost";
  size_t host_length = length;
  if (host[host_length - 1] == '.')
  {
    --host_length;
  }
  if (host_length >= sizeof(localhost) - 1)
  {
    size_t suffix = host_length - (sizeof(localhost) - 1);
    int match = memcmp(host + suffix, localhost, sizeof(localhost) - 1);
    if (match == 0 && (suffix == 0 || host[suffix - 1] == '.'))
    {
      return false;
    }
  }
  bool numeric = true;
  size_t label_length = 0;
  for (size_t i = 0; i < host_length; ++i)
  {
    char ch = host[i];
    bool letter = ch >= 'a' && ch <= 'z';
    bool digit = ch >= '0' && ch <= '9';
    if (ch == '.')
    {
      if (!label_length || host[i - 1] == '-')
      {
        return false;
      }
      label_length = 0;
    }
    else
    {
      if ((!letter && !digit && ch != '-') || (!label_length && ch == '-') || ++label_length > 63)
      {
        return false;
      }
      numeric = numeric && digit;
    }
  }
  return label_length && host[host_length - 1] != '-' && !numeric;
}

static bool normalize_host(const char *input, char host[sizeof(s_config.host)])
{
  size_t length = strlen(input);
  bool bracketed = length >= 2 && input[0] == '[' && input[length - 1] == ']';
  if (bracketed)
  {
    ++input;
    length -= 2;
  }
  if (!length || length >= sizeof(s_config.host))
  {
    return false;
  }
  for (size_t i = 0; i < length; ++i)
  {
    char ch = input[i];
    host[i] = ch >= 'A' && ch <= 'Z' ? (char)(ch + ('a' - 'A')) : ch;
  }
  host[length] = '\0';
  struct in6_addr ipv6_address;
  int ipv6 = inet_pton(AF_INET6, host, &ipv6_address);
  if (ipv6 == 1)
  {
    const uint8_t *address = (const uint8_t *)&ipv6_address;
    static const uint8_t zero[16];
    int unspecified = memcmp(address, zero, sizeof(zero));
    int loopback_prefix = memcmp(address, zero, sizeof(zero) - 1);
    int mapped_prefix = memcmp(address, zero, 10);
    bool mapped = mapped_prefix == 0 && address[10] == 255 && address[11] == 255;
    int mapped_unspecified = memcmp(address + 12, zero, 4);
    bool local = unspecified == 0 || (loopback_prefix == 0 && address[15] == 1) ||
                 (mapped && (address[12] == 127 || mapped_unspecified == 0));
    return !local;
  }
  if (bracketed)
  {
    return false;
  }
  struct in_addr ipv4_address;
  int ipv4 = inet_pton(AF_INET, host, &ipv4_address);
  if (ipv4 == 1)
  {
    const uint8_t *address = (const uint8_t *)&ipv4_address;
    static const uint8_t zero[4];
    int unspecified = memcmp(address, zero, sizeof(zero));
    return unspecified != 0 && address[0] != 127;
  }
  bool valid = valid_dns_host(host, length);
  return valid;
}

static bool credential_text_valid(const char *value)
{
  for (const unsigned char *ch = (const unsigned char *)value; *ch; ++ch)
  {
    if (*ch < 32 || *ch == 127)
    {
      return false;
    }
  }
  return true;
}

static bool credentials_valid(const device_proxy_config_t *config)
{
  bool username_valid = credential_text_valid(config->username);
  bool password_valid = credential_text_valid(config->password);
  const char *colon = strchr(config->username, ':');
  return username_valid && password_valid && (!!config->username[0] == !!config->password[0]) &&
         (config->scheme != DEVICE_PROXY_HTTP || !colon);
}

static bool decode_payload(const proxy_payload_t *payload, device_proxy_config_t *config)
{
  uint32_t revision = ((uint32_t)payload->revision[0] << 24) |
                      ((uint32_t)payload->revision[1] << 16) |
                      ((uint32_t)payload->revision[2] << 8) |
                      (uint32_t)payload->revision[3];
  uint16_t port = (uint16_t)(((uint16_t)payload->port[0] << 8) | payload->port[1]);
  if (!revision || revision > PROXY_MAX_REVISION || payload->enabled > 1 || payload->other_http > 1)
  {
    return false;
  }
  if (payload->scheme == DEVICE_PROXY_UNCONFIGURED)
  {
    /* Recovery writes an empty encrypted profile instead of deleting the key. */
    static const proxy_payload_t empty;
    size_t profile_offset = offsetof(proxy_payload_t, enabled);
    int match = memcmp((const uint8_t *)payload + profile_offset,
                       (const uint8_t *)&empty + profile_offset, sizeof(empty) - profile_offset);
    if (match != 0)
    {
      return false;
    }
    config->revision = revision;
    return true;
  }
  if (!port ||
      (payload->scheme != DEVICE_PROXY_HTTP && payload->scheme != DEVICE_PROXY_SOCKS5) ||
      payload->host[sizeof(payload->host) - 1] || payload->username[sizeof(payload->username) - 1] ||
      payload->password[sizeof(payload->password) - 1])
  {
    return false;
  }
  bool host_valid = normalize_host(payload->host, config->host);
  if (!host_valid)
  {
    return false;
  }
  config->enabled = payload->enabled != 0;
  config->other_http = payload->other_http != 0;
  config->scheme = (device_proxy_scheme_t)payload->scheme;
  config->revision = revision;
  config->port = port;
  memcpy(config->username, payload->username, sizeof(config->username));
  memcpy(config->password, payload->password, sizeof(config->password));
  bool valid = credentials_valid(config);
  return valid;
}

static esp_err_t read_guard(void)
{
  nvs_handle_t handle;
  esp_err_t status = nvs_open(s_guard_namespace, NVS_READONLY, &handle);
  if (status != ESP_OK)
  {
    return status;
  }
  uint8_t version = 0;
  status = nvs_get_u8(handle, s_guard_key, &version);
  nvs_close(handle);
  if (status == ESP_OK && version != PROXY_GUARD_VERSION)
  {
    status = ESP_ERR_NVS_TYPE_MISMATCH;
  }
  return status;
}

static esp_err_t write_guard(void)
{
  nvs_handle_t handle;
  esp_err_t status = nvs_open(s_guard_namespace, NVS_READWRITE, &handle);
  if (status != ESP_OK)
  {
    return status;
  }
  status = nvs_set_u8(handle, s_guard_key, PROXY_GUARD_VERSION);
  if (status == ESP_OK)
  {
    status = nvs_commit(handle);
  }
  nvs_close(handle);
  if (status == ESP_OK)
  {
    status = read_guard();
  }
  return status;
}

static proxy_storage_status_t load_locked(void)
{
  device_proxy_clear_snapshot(&s_config);
  esp_err_t guard = read_guard();
  bool readable_guard = guard == ESP_OK || guard == ESP_ERR_NVS_NOT_FOUND ||
                        guard == ESP_ERR_NVS_TYPE_MISMATCH;
  if (!readable_guard)
  {
    return PROXY_STORAGE_UNAVAILABLE;
  }
  s_seen_profile = s_seen_profile || guard != ESP_ERR_NVS_NOT_FOUND;
  nvs_handle_t handle;
  esp_err_t status = nvs_open(s_namespace, NVS_READONLY, &handle);
  if (status == ESP_ERR_NVS_NOT_FOUND)
  {
    /* Firmware 0.15.7 created this namespace only when saving a profile. */
    return s_seen_profile ? PROXY_STORAGE_RECOVERY : PROXY_STORAGE_VALID;
  }
  if (status != ESP_OK)
  {
    return PROXY_STORAGE_UNAVAILABLE;
  }
  s_seen_profile = true;
  proxy_storage_buffer_t *buffer = malloc(sizeof(*buffer));
  if (!buffer)
  {
    nvs_close(handle);
    return PROXY_STORAGE_UNAVAILABLE;
  }
  size_t length = sizeof(buffer->envelope);
  status = nvs_get_blob(handle, s_key, &buffer->envelope, &length);
  nvs_close(handle);
  proxy_storage_status_t result = PROXY_STORAGE_UNAVAILABLE;
  if (status == ESP_ERR_NVS_NOT_FOUND || status == ESP_ERR_NVS_INVALID_LENGTH ||
      status == ESP_ERR_NVS_TYPE_MISMATCH)
  {
    /* NVS can drop a blob after a CRC failure and report NOT_FOUND. */
    result = PROXY_STORAGE_RECOVERY;
  }
  else if (status == ESP_OK)
  {
    management_unseal_status_t decrypted = MANAGEMENT_UNSEAL_CORRUPT;
    size_t written = 0;
    if (length == sizeof(buffer->envelope))
    {
      decrypted = management_storage_decrypt(s_aad, buffer->envelope.nonce,
                                            buffer->envelope.ciphertext, sizeof(buffer->envelope.ciphertext),
                                            (uint8_t *)&buffer->payload, sizeof(buffer->payload), &written);
    }
    if (decrypted == MANAGEMENT_UNSEAL_OK && written == sizeof(buffer->payload))
    {
      bool valid = decode_payload(&buffer->payload, &s_config);
      result = valid ? PROXY_STORAGE_VALID : PROXY_STORAGE_RECOVERY;
    }
    else if (decrypted != MANAGEMENT_UNSEAL_UNAVAILABLE)
    {
      result = PROXY_STORAGE_RECOVERY;
    }
  }
  wipe(&buffer->payload, sizeof(buffer->payload));
  free(buffer);
  if (result == PROXY_STORAGE_VALID && guard != ESP_OK)
  {
    /* Adopt existing authenticated v1 profiles before serving their state. */
    status = write_guard();
    if (status != ESP_OK)
    {
      result = PROXY_STORAGE_UNAVAILABLE;
    }
  }
  if (result != PROXY_STORAGE_VALID)
  {
    device_proxy_clear_snapshot(&s_config);
  }
  return result;
}

esp_err_t device_proxy_init(void)
{
  if (s_lock)
  {
    return ESP_OK;
  }
  s_lock = xSemaphoreCreateMutex();
  if (!s_lock)
  {
    return ESP_ERR_NO_MEM;
  }
  s_load_status = load_locked();
  return ESP_OK;
}

static esp_err_t lock_proxy(TickType_t timeout)
{
  if (!s_lock)
  {
    return ESP_FAIL;
  }
  BaseType_t taken = xSemaphoreTake(s_lock, timeout);
  return taken == pdTRUE ? ESP_OK : ESP_ERR_TIMEOUT;
}

esp_err_t device_proxy_get_snapshot(device_proxy_config_t *out)
{
  device_proxy_clear_snapshot(out);
  esp_err_t status = lock_proxy(pdMS_TO_TICKS(PROXY_WRITE_TIMEOUT_MS));
  if (status != ESP_OK)
  {
    return status;
  }
  status = s_load_status == PROXY_STORAGE_VALID ? ESP_OK : ESP_FAIL;
  if (status == ESP_OK)
  {
    *out = s_config;
  }
  xSemaphoreGive(s_lock);
  return status;
}

esp_err_t device_proxy_get_status(device_proxy_status_t *out)
{
  esp_err_t status = lock_proxy(0);
  if (status != ESP_OK)
  {
    return status;
  }
  status = s_load_status == PROXY_STORAGE_VALID ? ESP_OK : ESP_FAIL;
  if (status == ESP_OK)
  {
    out->enabled = s_config.enabled;
    out->scheme = s_config.scheme;
    out->revision = s_config.scheme == DEVICE_PROXY_UNCONFIGURED ? 0 : s_config.revision;
    out->port = s_config.port;
    memcpy(out->host, s_config.host, sizeof(out->host));
  }
  xSemaphoreGive(s_lock);
  return status;
}

static esp_err_t save_locked(const device_proxy_config_t *next)
{
  proxy_storage_buffer_t *buffer = calloc(1, sizeof(*buffer));
  if (!buffer)
  {
    return ESP_ERR_NO_MEM;
  }
  proxy_payload_t *payload = &buffer->payload;
  payload->revision[0] = (uint8_t)(next->revision >> 24);
  payload->revision[1] = (uint8_t)(next->revision >> 16);
  payload->revision[2] = (uint8_t)(next->revision >> 8);
  payload->revision[3] = (uint8_t)next->revision;
  payload->enabled = next->enabled;
  payload->other_http = next->other_http;
  payload->scheme = (uint8_t)next->scheme;
  payload->port[0] = (uint8_t)(next->port >> 8);
  payload->port[1] = (uint8_t)next->port;
  memcpy(payload->host, next->host, sizeof(payload->host));
  memcpy(payload->username, next->username, sizeof(payload->username));
  memcpy(payload->password, next->password, sizeof(payload->password));
  size_t written = 0;
  bool encrypted = management_storage_encrypt(s_aad, buffer->envelope.nonce,
                                             (const uint8_t *)payload, sizeof(*payload),
                                             buffer->envelope.ciphertext, sizeof(buffer->envelope.ciphertext), &written);
  wipe(payload, sizeof(*payload));
  esp_err_t status = ESP_FAIL;
  if (encrypted && written == sizeof(buffer->envelope.ciphertext))
  {
    status = read_guard();
    if (status == ESP_ERR_NVS_NOT_FOUND || status == ESP_ERR_NVS_TYPE_MISMATCH)
    {
      status = write_guard();
    }
    if (status == ESP_OK)
    {
      s_seen_profile = true;
    }
    else
    {
      s_load_status = load_locked();
      free(buffer);
      return status;
    }
    nvs_handle_t handle;
    status = nvs_open(s_namespace, NVS_READWRITE, &handle);
    if (status == ESP_OK)
    {
      status = nvs_set_blob(handle, s_key, &buffer->envelope, sizeof(buffer->envelope));
      if (status == ESP_OK)
      {
        status = nvs_commit(handle);
      }
      nvs_close(handle);
    }
    /* A failed update can leave a new NVS item visible. Publish only the state
     * read and authenticated from the store, including after failed writes. */
    s_load_status = load_locked();
    if (status == ESP_OK &&
        (s_load_status != PROXY_STORAGE_VALID || s_config.revision != next->revision))
    {
      status = ESP_FAIL;
    }
  }
  free(buffer);
  return status;
}

esp_err_t device_proxy_set_enabled(uint32_t expected_revision, bool enabled)
{
  esp_err_t status = lock_proxy(pdMS_TO_TICKS(PROXY_WRITE_TIMEOUT_MS));
  if (status != ESP_OK)
  {
    return status;
  }
  s_load_status = load_locked();
  status = s_load_status == PROXY_STORAGE_VALID ? ESP_OK : ESP_FAIL;
  if (status == ESP_OK)
  {
    if (!expected_revision || expected_revision != s_config.revision || s_config.scheme == DEVICE_PROXY_UNCONFIGURED)
    {
      status = ESP_ERR_INVALID_STATE;
    }
    else if (s_config.enabled != enabled)
    {
      status = ESP_FAIL;
      if (s_config.revision < PROXY_MAX_REVISION)
      {
        device_proxy_config_t next = s_config;
        next.enabled = enabled;
        ++next.revision;
        status = save_locked(&next);
        device_proxy_clear_snapshot(&next);
      }
    }
  }
  xSemaphoreGive(s_lock);
  return status;
}

static cJSON *proxy_response(const device_proxy_config_t *config)
{
  cJSON *reply = cJSON_CreateObject();
  cJSON *proxy = cJSON_AddObjectToObject(reply, "proxy");
  cJSON *revision = cJSON_AddNumberToObject(proxy, "revision", config->revision);
  cJSON *enabled = cJSON_AddBoolToObject(proxy, "enabled", config->enabled);
  cJSON *other_http = cJSON_AddBoolToObject(proxy, "other_http", config->other_http);
  cJSON *host = cJSON_AddStringToObject(proxy, "host", config->host);
  cJSON *port = cJSON_AddNumberToObject(proxy, "port", config->port);
  cJSON *username = cJSON_AddStringToObject(proxy, "username", config->username);
  cJSON *has_credentials = cJSON_AddBoolToObject(proxy, "has_credentials", config->password[0] != '\0');
  cJSON *scheme;
  if (config->scheme == DEVICE_PROXY_UNCONFIGURED)
  {
    scheme = cJSON_AddNullToObject(proxy, "scheme");
  }
  else
  {
    const char *name = config->scheme == DEVICE_PROXY_HTTP ? "http" : "socks5";
    scheme = cJSON_AddStringToObject(proxy, "scheme", name);
  }
  if (!proxy || !revision || !enabled || !other_http || !host || !port || !scheme || !username || !has_credentials)
  {
    cJSON_Delete(reply);
    return NULL;
  }
  return reply;
}

static bool read_credentials(const cJSON *request, device_proxy_config_t *next)
{
  const cJSON *user_field = cJSON_GetObjectItemCaseSensitive(request, "username");
  const cJSON *pass_field = cJSON_GetObjectItemCaseSensitive(request, "password");
  const char *action = management_json_string(request, "credential_action");
  int keep = strcmp(action, "keep");
  int clear = strcmp(action, "clear");
  int replace = strcmp(action, "replace");
  if (keep == 0 && !user_field && !pass_field)
  {
    memcpy(next->username, s_config.username, sizeof(next->username));
    memcpy(next->password, s_config.password, sizeof(next->password));
    bool valid = credentials_valid(next);
    return valid;
  }
  if (clear == 0 && !user_field && !pass_field)
  {
    return true;
  }
  if (replace != 0)
  {
    return false;
  }
  const char *username = management_json_string(request, "username");
  const char *password = management_json_string(request, "password");
  size_t user_length = strlen(username);
  size_t pass_length = strlen(password);
  if (!user_length || !pass_length || user_length >= sizeof(next->username) ||
      pass_length >= sizeof(next->password))
  {
    return false;
  }
  memcpy(next->username, username, user_length + 1);
  memcpy(next->password, password, pass_length + 1);
  bool valid = credentials_valid(next);
  return valid;
}

static bool read_profile(const cJSON *request, device_proxy_config_t *next)
{
  const char *scheme = management_json_string(request, "scheme");
  int http = strcmp(scheme, "http");
  int socks5 = strcmp(scheme, "socks5");
  const cJSON *port = cJSON_GetObjectItemCaseSensitive(request, "port");
  uint32_t port_number = 0;
  bool port_valid = management_json_revision(port, &port_number);
  const cJSON *enabled = cJSON_GetObjectItemCaseSensitive(request, "enabled");
  bool enable_bool = cJSON_IsBool(enabled);
  const cJSON *other_http = cJSON_GetObjectItemCaseSensitive(request, "other_http");
  bool other_http_bool = cJSON_IsBool(other_http);
  if ((http != 0 && socks5 != 0) || !port_valid || port_number > UINT16_MAX ||
      (enabled && !enable_bool) || (other_http && !other_http_bool))
  {
    return false;
  }
  const char *host = management_json_string(request, "host");
  bool host_valid = normalize_host(host, next->host);
  if (!host_valid)
  {
    return false;
  }
  next->scheme = http == 0 ? DEVICE_PROXY_HTTP : DEVICE_PROXY_SOCKS5;
  next->port = (uint16_t)port_number;
  next->other_http = s_config.other_http;
  if (other_http)
  {
    next->other_http = cJSON_IsTrue(other_http);
  }
  if (enabled)
  {
    next->enabled = cJSON_IsTrue(enabled);
  }
  else
  {
    next->enabled = s_config.enabled;
  }
  bool valid = read_credentials(request, next);
  return valid;
}

cJSON *device_proxy_command(device_proxy_operation_t operation, cJSON *request, const char **error)
{
  esp_err_t status = lock_proxy(pdMS_TO_TICKS(PROXY_WRITE_TIMEOUT_MS));
  if (status != ESP_OK)
  {
    *error = "PROXY_STORAGE_ERROR";
    return NULL;
  }
  cJSON *response = NULL;
  device_proxy_config_t next = {0};
  s_load_status = load_locked();
  if (s_load_status == PROXY_STORAGE_UNAVAILABLE)
  {
    *error = "PROXY_STORAGE_ERROR";
    goto done;
  }
  if (operation == DEVICE_PROXY_RESET)
  {
    const cJSON *confirm = cJSON_GetObjectItemCaseSensitive(request, "confirm");
    bool confirmed = cJSON_IsTrue(confirm);
    if (!confirmed)
    {
      *error = "PROXY_RESET_CONFIRM_REQUIRED";
      goto done;
    }
    if (s_load_status != PROXY_STORAGE_RECOVERY)
    {
      *error = "PROXY_RECOVERY_NOT_REQUIRED";
      goto done;
    }
    uint32_t random = 0;
    bool generated = management_random(&random, sizeof(random));
    if (!generated)
    {
      *error = "PROXY_STORAGE_ERROR";
      goto done;
    }
    /* Preserve revision checks across recovery, even when the old version is unreadable. */
    next.revision = PROXY_RESET_REVISION_START + random % PROXY_RESET_REVISION_RANGE;
  }
  else if (s_load_status == PROXY_STORAGE_RECOVERY)
  {
    *error = "PROXY_STORAGE_RECOVERY_REQUIRED";
    goto done;
  }
  else if (operation == DEVICE_PROXY_READ)
  {
    response = proxy_response(&s_config);
    if (!response)
    {
      *error = "OUT_OF_MEMORY";
    }
    goto done;
  }
  else
  {
    const cJSON *expected = cJSON_GetObjectItemCaseSensitive(request, "expected_revision");
    bool number = cJSON_IsNumber(expected);
    if (!number || expected->valuedouble != s_config.revision)
    {
      *error = "REVISION_CONFLICT";
      goto done;
    }
    if (s_config.revision >= PROXY_MAX_REVISION)
    {
      *error = "REVISION_EXHAUSTED";
      goto done;
    }
    bool valid = read_profile(request, &next);
    if (!valid)
    {
      *error = "INVALID_PROXY";
      goto done;
    }
    next.revision = s_config.revision + 1;
  }
  response = proxy_response(&next);
  if (!response)
  {
    *error = "OUT_OF_MEMORY";
    goto done;
  }
  status = save_locked(&next);
  if (status != ESP_OK)
  {
    cJSON_Delete(response);
    response = NULL;
    *error = "PROXY_STORAGE_ERROR";
  }

done:
  device_proxy_clear_snapshot(&next);
  xSemaphoreGive(s_lock);
  return response;
}

void device_proxy_clear_request(cJSON *request)
{
  const char *const keys[] = {"username", "password"};
  for (unsigned i = 0; i < sizeof(keys) / sizeof(keys[0]); ++i)
  {
    cJSON *field = cJSON_GetObjectItemCaseSensitive(request, keys[i]);
    bool string = cJSON_IsString(field);
    if (string)
    {
      size_t length = strlen(field->valuestring);
      wipe(field->valuestring, length);
    }
  }
}
