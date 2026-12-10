#pragma once
#include "management.h"
#include "cJSON.h"
char *management_dispatch(const char *request,bool physical);
/* The LAN handler verifies this pairing generation when accepting the authenticated counter. */
char *management_dispatch_authenticated_lan(const char *request, uint32_t generation);
const char *management_device_id(void);
cJSON *management_seal(const cJSON *value,const char *aad);
cJSON *management_unseal(const cJSON *value,const char *aad);
typedef enum
{
  MANAGEMENT_UNSEAL_OK,
  MANAGEMENT_UNSEAL_CORRUPT,
  MANAGEMENT_UNSEAL_UNAVAILABLE,
} management_unseal_status_t;
management_unseal_status_t management_unseal_checked(const cJSON *value, const char *aad,
                                                     cJSON **output);
cJSON *management_parse_record_json(const char *bytes, size_t length, bool *allocation_failed);
esp_err_t management_pair_key_read(uint8_t out[32]);
esp_err_t management_pair_key_write(const uint8_t key[32]);
bool management_aead(bool encrypt,const uint8_t key[32],const uint8_t nonce[12],const char *aad,
 const uint8_t *input,size_t size,uint8_t *output,size_t cap,size_t *written);
bool management_storage_encrypt(const char *aad, uint8_t nonce[12],
                                const uint8_t *input, size_t size, uint8_t *output,
                                size_t capacity, size_t *written);
management_unseal_status_t management_storage_decrypt(const char *aad, const uint8_t nonce[12],
                                                       const uint8_t *input, size_t size, uint8_t *output,
                                                       size_t capacity, size_t *written);
#include "management_crypto.h"
