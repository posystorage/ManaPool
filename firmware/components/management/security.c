#include "esp_random.h"
#include "bootloader_random.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "management_internal.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "psa/crypto.h"
#ifdef ESP_PLATFORM
#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "mbedtls/platform_util.h"
#include "mbedtls/private/hmac_drbg.h"
#endif
#include <errno.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>
static uint8_t s_key[32];
static bool s_ready;
static uint8_t s_nonce_base[12];
static uint64_t s_nonce_counter;
static bool s_entropy_ready;
static portMUX_TYPE s_nonce_lock = portMUX_INITIALIZER_UNLOCKED;

#ifdef ESP_PLATFORM
static mbedtls_hmac_drbg_context s_drbg;
static SemaphoreHandle_t s_random_mutex;
static unsigned s_random_generations;

/* ESP-IDF malloc can fail without setting errno. Observe only allocation
 * failures from the task and interval that are parsing a stored record. */
static _Thread_local bool s_record_parse_active;
static _Thread_local bool s_record_parse_oom;

static void IRAM_ATTR record_parse_allocation_failed(size_t size, uint32_t caps,
                                                    const char *allocator)
{
  (void)size;
  (void)caps;
  (void)allocator;
  BaseType_t in_isr = xPortInIsrContext();
  if (!in_isr && s_record_parse_active)
  {
    s_record_parse_oom = true;
  }
}
#endif

cJSON *management_parse_record_json(const char *bytes, size_t length, bool *allocation_failed)
{
#ifdef ESP_PLATFORM
  s_record_parse_oom = false;
  s_record_parse_active = true;
#else
  errno = 0;
#endif
  cJSON *value = cJSON_ParseWithLengthOpts(bytes, length, NULL, true);
#ifdef ESP_PLATFORM
  s_record_parse_active = false;
  *allocation_failed = !value && s_record_parse_oom;
#else
  *allocation_failed = !value && errno == ENOMEM;
#endif
  return value;
}

esp_err_t management_entropy_bootstrap(void)
{
  if (s_entropy_ready)
  {
    return ESP_OK;
  }
#ifdef ESP_PLATFORM
  uint8_t seed[48];
  /* SHA-256 HMAC_DRBG takes 32 bytes of entropy and a 16-byte nonce.
   * Release the bootloader entropy source before initializing ADC or RF. */
  bootloader_random_enable();
  esp_fill_random(seed, sizeof(seed));
  esp_fill_random(s_nonce_base, sizeof(s_nonce_base));
  bootloader_random_disable();

  s_random_mutex = xSemaphoreCreateMutex();
  if (!s_random_mutex)
  {
    mbedtls_platform_zeroize(seed, sizeof(seed));
    return ESP_ERR_NO_MEM;
  }
  mbedtls_hmac_drbg_init(&s_drbg);
  const mbedtls_md_info_t *sha256 = mbedtls_md_info_from_type(MBEDTLS_MD_SHA256);
  int seeded = mbedtls_hmac_drbg_seed_buf(&s_drbg, sha256, seed, sizeof(seed));
  mbedtls_platform_zeroize(seed, sizeof(seed));
  if (seeded != 0)
  {
    mbedtls_hmac_drbg_free(&s_drbg);
    vSemaphoreDelete(s_random_mutex);
    s_random_mutex = NULL;
    return ESP_FAIL;
  }
#else
  esp_fill_random(s_nonce_base, sizeof(s_nonce_base));
#endif
  s_entropy_ready = true;
  return ESP_OK;
}

bool management_random(void *out, size_t size)
{
  if (!s_entropy_ready || !out)
  {
    return false;
  }
  if (size == 0)
  {
    return true;
  }
#ifdef ESP_PLATFORM
  BaseType_t locked = xSemaphoreTake(s_random_mutex, portMAX_DELAY);
  if (locked != pdTRUE)
  {
    return false;
  }
  /* TF-PSA-Crypto counts generation calls in a signed int even without
   * reseeding. Stop before its counter can overflow. */
  bool generated = false;
  if (s_random_generations < INT_MAX - 1 && size <= MBEDTLS_HMAC_DRBG_MAX_REQUEST)
  {
    int status = mbedtls_hmac_drbg_random(&s_drbg, out, size);
    generated = status == 0;
    if (generated)
    {
      ++s_random_generations;
    }
    else
    {
      mbedtls_platform_zeroize(out, size);
    }
  }
  xSemaphoreGive(s_random_mutex);
  return generated;
#else
  esp_fill_random(out, size);
  return true;
#endif
}

static bool nonce_next(uint8_t out[12])
{
  portENTER_CRITICAL(&s_nonce_lock);
  bool ok = s_entropy_ready && s_nonce_counter != UINT64_MAX;
  if (ok)
  {
    uint64_t counter = ++s_nonce_counter;
    memcpy(out, s_nonce_base, sizeof(s_nonce_base));
    for (size_t i = 0; i < sizeof(counter); ++i)
    {
      out[sizeof(s_nonce_base) - 1 - i] ^= (uint8_t)(counter >> (i * 8));
    }
  }
  portEXIT_CRITICAL(&s_nonce_lock);
  return ok;
}
void management_hex(const uint8_t *b, size_t n, char *out) {
  static const char h[] = "0123456789abcdef";
  for (size_t i = 0; i < n; i++) {
    out[i * 2] = h[b[i] >> 4];
    out[i * 2 + 1] = h[b[i] & 15];
  }
  out[n * 2] = 0;
}
bool management_unhex(const char *s, uint8_t *b, size_t n) {
  if (!s || strlen(s) != n * 2)
    return false;
  for (size_t i = 0; i < n; i++) {
    unsigned v = 0;
    for (int j = 0; j < 2; j++) {
      char c = s[2 * i + j];
      unsigned d = c >= '0' && c <= '9'   ? c - '0'
                   : c >= 'a' && c <= 'f' ? c - 'a' + 10
                                          : 16;
      if (d > 15)
        return false;
      v = v * 16 + d;
    }
    b[i] = v;
  }
  return true;
}
bool management_hash(const void *b, size_t n, uint8_t out[32]) {
  size_t written = 0;
  memset(out,0,32);
  if(psa_hash_compute(PSA_ALG_SHA_256,b,n,out,32,&written)!=PSA_SUCCESS||written!=32){memset(out,0,32);return false;}return true;
}
static esp_err_t stored_key_read(const char *name, uint8_t key[32])
{
  nvs_handle_t h;
  esp_err_t opened = nvs_open("aqm_security", NVS_READWRITE, &h);
  if (opened != ESP_OK)
  {
    return opened;
  }
  size_t n = 32;
  esp_err_t read = nvs_get_blob(h, name, key, &n);
  nvs_close(h);
  if (read == ESP_OK && n != 32)
  {
    return ESP_FAIL;
  }
  return read;
}

static esp_err_t stored_key_write(const char *name, const uint8_t key[32])
{
  nvs_handle_t h;
  esp_err_t opened = nvs_open("aqm_security", NVS_READWRITE, &h);
  if (opened != ESP_OK)
  {
    return opened;
  }
  esp_err_t status = nvs_set_blob(h, name, key, 32);
  if (status == ESP_OK)
  {
    status = nvs_commit(h);
  }
  nvs_close(h);
  return status;
}

esp_err_t management_security_init(void)
{
  if (s_ready)
  {
    return ESP_OK;
  }
  if (!s_entropy_ready)
  {
    return ESP_FAIL;
  }
  esp_err_t e = nvs_flash_init();
  if (e != ESP_OK)
  {
    return e;
  }
  psa_status_t initialized = psa_crypto_init();
  if (initialized != PSA_SUCCESS)
  {
    return ESP_FAIL;
  }
  esp_err_t stored = stored_key_read("storage", s_key);
  if (stored == ESP_ERR_NVS_NOT_FOUND)
  {
    bool generated = management_random(s_key, sizeof(s_key));
    if (!generated)
    {
      return ESP_FAIL;
    }
    stored = stored_key_write("storage", s_key);
  }
  if (stored != ESP_OK)
  {
    return stored;
  }
#ifdef ESP_PLATFORM
  esp_err_t hook = heap_caps_register_failed_alloc_callback(record_parse_allocation_failed);
  if (hook != ESP_OK)
  {
    return hook;
  }
#endif
  s_ready = true;
  return ESP_OK;
}
esp_err_t management_pair_key_read(uint8_t out[32])
{
  if (!s_ready)
  {
    return ESP_FAIL;
  }
  esp_err_t status = stored_key_read("lan", out);
  return status;
}

esp_err_t management_pair_key_write(const uint8_t key[32])
{
  if (!s_ready)
  {
    return ESP_FAIL;
  }
  esp_err_t status = stored_key_write("lan", key);
  return status;
}
static psa_status_t aead_status(bool encrypt, const uint8_t key[32],
                                const uint8_t nonce[12], const char *aad,
                                const uint8_t *in, size_t n, uint8_t *out, size_t cap,
                                size_t *written)
{
  psa_key_attributes_t a = PSA_KEY_ATTRIBUTES_INIT;
  psa_key_id_t id = 0;
  psa_set_key_type(&a, PSA_KEY_TYPE_AES);
  psa_set_key_bits(&a, 256);
  psa_set_key_algorithm(&a, PSA_ALG_GCM);
  psa_set_key_usage_flags(&a, PSA_KEY_USAGE_ENCRYPT | PSA_KEY_USAGE_DECRYPT);
  psa_status_t status = psa_import_key(&a, key, 32, &id);
  if (status != PSA_SUCCESS)
  {
    return status;
  }
  size_t aad_length = strlen(aad);
  if (encrypt)
  {
    status = psa_aead_encrypt(id, PSA_ALG_GCM, nonce, 12, (const uint8_t *)aad,
                              aad_length, in, n, out, cap, written);
  }
  else
  {
    status = psa_aead_decrypt(id, PSA_ALG_GCM, nonce, 12, (const uint8_t *)aad,
                              aad_length, in, n, out, cap, written);
  }
  psa_destroy_key(id);
  return status;
}

bool management_aead(bool encrypt, const uint8_t key[32],
                     const uint8_t nonce[12], const char *aad,
                     const uint8_t *in, size_t n, uint8_t *out, size_t cap,
                     size_t *written)
{
  psa_status_t status = aead_status(encrypt, key, nonce, aad, in, n, out, cap, written);
  return status == PSA_SUCCESS;
}

bool management_storage_encrypt(const char *aad, uint8_t nonce[12],
                                const uint8_t *input, size_t size, uint8_t *output,
                                size_t capacity, size_t *written)
{
  if (!s_ready)
  {
    return false;
  }
  bool generated = nonce_next(nonce);
  if (!generated)
  {
    return false;
  }
  bool encrypted = management_aead(true, s_key, nonce, aad, input, size, output, capacity, written);
  return encrypted;
}

management_unseal_status_t management_storage_decrypt(const char *aad, const uint8_t nonce[12],
                                                       const uint8_t *input, size_t size, uint8_t *output,
                                                       size_t capacity, size_t *written)
{
  if (!s_ready)
  {
    return MANAGEMENT_UNSEAL_UNAVAILABLE;
  }
  psa_status_t status = aead_status(false, s_key, nonce, aad, input, size, output, capacity, written);
  if (status == PSA_SUCCESS)
  {
    return MANAGEMENT_UNSEAL_OK;
  }
  return status == PSA_ERROR_INVALID_SIGNATURE ? MANAGEMENT_UNSEAL_CORRUPT : MANAGEMENT_UNSEAL_UNAVAILABLE;
}

cJSON *management_seal(const cJSON *value, const char *aad)
{
  if (!s_ready)
  {
    return NULL;
  }
  char *p = cJSON_PrintUnformatted(value);
  if (!p)
  {
    return NULL;
  }
  size_t n = strlen(p), written = 0;
  uint8_t nonce[12];
  uint8_t *cipher = malloc(n + 16);
  char *hex = malloc(2 * (n + 16) + 1);
  cJSON *o = NULL;
  bool encrypted = false;
  if (cipher && hex)
  {
    encrypted = management_storage_encrypt(aad, nonce, (uint8_t *)p, n, cipher, n + 16, &written);
  }
  volatile char *plain = p;
  for (size_t i = 0; i < n; ++i)
  {
    plain[i] = 0;
  }
  cJSON_free(p);
  if (encrypted)
  {
    char nh[25];
    management_hex(nonce, 12, nh);
    management_hex(cipher, written, hex);
    o = cJSON_CreateObject();
    if (o)
    {
      cJSON *iv = cJSON_AddStringToObject(o, "nonce", nh);
      cJSON *data = cJSON_AddStringToObject(o, "ciphertext", hex);
      if (!iv || !data)
      {
        cJSON_Delete(o);
        o = NULL;
      }
    }
  }
  free(cipher);
  free(hex);
  return o;
}
management_unseal_status_t management_unseal_checked(const cJSON *value, const char *aad,
                                                      cJSON **output)
{
  *output = NULL;
  if (!s_ready)
  {
    return MANAGEMENT_UNSEAL_UNAVAILABLE;
  }
  const cJSON *stored_nonce = cJSON_GetObjectItemCaseSensitive(value, "nonce");
  const cJSON *stored_cipher = cJSON_GetObjectItemCaseSensitive(value, "ciphertext");
  bool nonce_string = cJSON_IsString(stored_nonce);
  bool cipher_string = cJSON_IsString(stored_cipher);
  if (!nonce_string || !cipher_string)
  {
    return MANAGEMENT_UNSEAL_CORRUPT;
  }
  size_t hex_length = strlen(stored_cipher->valuestring);
  size_t len = hex_length / 2;
  if (len < 16 || len > 8208)
  {
    return MANAGEMENT_UNSEAL_CORRUPT;
  }

  uint8_t nonce[12];
  bool nonce_valid = management_unhex(stored_nonce->valuestring, nonce, sizeof(nonce));
  if (!nonce_valid || hex_length % 2 != 0)
  {
    return MANAGEMENT_UNSEAL_CORRUPT;
  }
  uint8_t *cipher = malloc(len);
  if (!cipher)
  {
    return MANAGEMENT_UNSEAL_UNAVAILABLE;
  }
  bool cipher_valid = management_unhex(stored_cipher->valuestring, cipher, len);
  if (!cipher_valid)
  {
    free(cipher);
    return MANAGEMENT_UNSEAL_CORRUPT;
  }
  uint8_t *plain = malloc(len + 1);
  if (!plain)
  {
    free(cipher);
    return MANAGEMENT_UNSEAL_UNAVAILABLE;
  }
  size_t written = 0;
  psa_status_t decrypt = aead_status(false, s_key, nonce, aad, cipher, len, plain, len, &written);
  free(cipher);

  management_unseal_status_t status = MANAGEMENT_UNSEAL_UNAVAILABLE;
  if (decrypt == PSA_SUCCESS && written <= len)
  {
    plain[written] = '\0';
    bool allocation_failed = false;
    *output = management_parse_record_json((char *)plain, written + 1, &allocation_failed);
    if (*output)
    {
      status = MANAGEMENT_UNSEAL_OK;
    }
    else if (!allocation_failed)
    {
      status = MANAGEMENT_UNSEAL_CORRUPT;
    }
  }
  else if (decrypt == PSA_ERROR_INVALID_SIGNATURE)
  {
    status = MANAGEMENT_UNSEAL_CORRUPT;
  }
#ifdef ESP_PLATFORM
  else
  {
    ESP_LOGW("management", "Credential decryption unavailable (PSA status %ld)", (long)decrypt);
  }
#endif
  memset(plain, 0, len + 1);
  free(plain);
  return status;
}

cJSON *management_unseal(const cJSON *value, const char *aad)
{
  cJSON *output = NULL;
  management_unseal_status_t status = management_unseal_checked(value, aad, &output);
  if (status != MANAGEMENT_UNSEAL_OK)
  {
    return NULL;
  }
  return output;
}
