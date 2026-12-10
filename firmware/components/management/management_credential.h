#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "cJSON.h"

typedef enum
{
  CREDENTIAL_ACTIVE,
  CREDENTIAL_FROZEN,
  CREDENTIAL_RECLAIMED,
} credential_state_t;

credential_state_t management_credential_state(const cJSON *value);
bool management_credential_payload_valid(const cJSON *value, bool *read_failed);
bool management_credential_stored_valid(const cJSON *value, uint32_t revision, bool *read_failed);
bool management_credential_cache_identity(const cJSON *value, char identity[65]);
bool management_credential_accepts_legacy_cache(const cJSON *value);
cJSON *management_credential_query_payload(const cJSON *value, char cache_identity[65]);
bool management_credential_add_metadata(cJSON *reply, const cJSON *value);
const char *management_credential_access(const char *account_id, const cJSON *value,
                                          uint32_t revision, cJSON **result);

/* The caller holds the management lock and configuration volume lease. */
const char *management_credential_receive(unsigned id, const char *account, const cJSON *request,
                                           const cJSON *prior, uint32_t revision, bool static_copy,
                                           cJSON **result);
const char *management_credential_handoff(unsigned id, const char *account, const char *op,
                                           const cJSON *request, const cJSON *value,
                                           uint32_t revision, cJSON **result);
bool management_credential_rotate(unsigned id, uint32_t revision, const cJSON *current,
                                  const cJSON *value);
