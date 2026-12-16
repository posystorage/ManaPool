#include "management_credential.h"
#include "card_capture.h"
#include "management_internal.h"
#include "management_json.h"
#include "management_record_store.h"
#include "query_service.h"
#include <stdlib.h>
#include <string.h>

bool management_credential_payload_valid(const cJSON *value, bool *read_failed)
{
  bool is_object = cJSON_IsObject(value);
  int fields = cJSON_GetArraySize(value);
  if (!is_object || fields > 32)
  {
    return false;
  }
  for (const cJSON *field = value->child; field; field = field->next)
  {
    size_t key_length = strlen(field->string);
    bool is_string = cJSON_IsString(field);
    bool is_number = cJSON_IsNumber(field);
    bool is_bool = cJSON_IsBool(field);
    if (key_length > 64 || !(is_string || is_number || is_bool))
    {
      return false;
    }
    if (is_string)
    {
      size_t length = strlen(field->valuestring);
      if (length > 3072)
      {
        return false;
      }
    }
  }
  char *encoded = cJSON_PrintUnformatted(value);
  if (!encoded)
  {
    *read_failed = true;
    return false;
  }
  size_t length = strlen(encoded);
  free(encoded);
  return length <= 4096;
}

static const char *const credential_state_key = "_aqm_refresh_state";
static const char *const credential_frozen_revision_key = "_aqm_frozen_revision";
static const char *const credential_cache_binding_key = "_aqm_cache_bound";

credential_state_t management_credential_state(const cJSON *value)
{
  const char *state = management_json_string(value, credential_state_key);
  int frozen = strcmp(state, "frozen");
  if (frozen == 0)
  {
    return CREDENTIAL_FROZEN;
  }
  int reclaimed = strcmp(state, "reclaimed");
  if (reclaimed == 0)
  {
    return CREDENTIAL_RECLAIMED;
  }
  return CREDENTIAL_ACTIVE;
}

static bool valid_transfer_id(const char *id)
{
  size_t length = strlen(id);
  return length > 0 && length <= 64;
}

static cJSON *credential_payload(const cJSON *value)
{
  cJSON *output = cJSON_Duplicate(value, true);
  if (output)
  {
    cJSON_DeleteItemFromObjectCaseSensitive(output, "_transfer_id");
    cJSON_DeleteItemFromObjectCaseSensitive(output, credential_state_key);
    cJSON_DeleteItemFromObjectCaseSensitive(output, credential_frozen_revision_key);
    cJSON_DeleteItemFromObjectCaseSensitive(output, credential_cache_binding_key);
  }
  return output;
}

bool management_credential_stored_valid(const cJSON *value, uint32_t rev, bool *read_failed)
{
  const cJSON *transfer_item = cJSON_GetObjectItemCaseSensitive(value, "_transfer_id");
  const cJSON *state_item = cJSON_GetObjectItemCaseSensitive(value, credential_state_key);
  const cJSON *frozen_item = cJSON_GetObjectItemCaseSensitive(value, credential_frozen_revision_key);
  const cJSON *cache_binding = cJSON_GetObjectItemCaseSensitive(value, credential_cache_binding_key);
  if (!transfer_item && !state_item && !frozen_item && !cache_binding)
  {
    bool valid = management_credential_payload_valid(value, read_failed);
    return valid;
  }
  const char *transfer = management_json_string(value, "_transfer_id");
  bool valid_transfer = valid_transfer_id(transfer);
  bool bound = cJSON_IsTrue(cache_binding);
  bool valid_binding = !cache_binding || bound;
  if (!valid_transfer || !valid_binding)
  {
    return false;
  }
  credential_state_t state = management_credential_state(value);
  const char *refresh = management_json_string(value, "refresh_token");
  uint32_t frozen_revision = 0;
  bool has_frozen_revision = management_json_revision(frozen_item, &frozen_revision);
  if ((state == CREDENTIAL_ACTIVE && (state_item || frozen_item)) ||
      (state == CREDENTIAL_FROZEN && (frozen_item || !*refresh)) ||
      (state == CREDENTIAL_RECLAIMED &&
       (!has_frozen_revision || frozen_revision + 1 != rev || *refresh)))
  {
    return false;
  }
  cJSON *payload = credential_payload(value);
  if (!payload)
  {
    *read_failed = true;
    return false;
  }
  bool valid = management_credential_payload_valid(payload, read_failed);
  cJSON_Delete(payload);
  return valid;
}

static bool has_credential_metadata(const cJSON *value)
{
  const cJSON *transfer = cJSON_GetObjectItemCaseSensitive(value, "_transfer_id");
  const cJSON *state = cJSON_GetObjectItemCaseSensitive(value, credential_state_key);
  const cJSON *frozen = cJSON_GetObjectItemCaseSensitive(value, credential_frozen_revision_key);
  const cJSON *cache_binding = cJSON_GetObjectItemCaseSensitive(value, credential_cache_binding_key);
  return transfer || state || frozen || cache_binding;
}

bool management_credential_add_metadata(cJSON *reply, const cJSON *value)
{
  const char *transfer = management_json_string(value, "_transfer_id");
  const char *refresh = management_json_string(value, "refresh_token");
  credential_state_t state = management_credential_state(value);
  cJSON *transfer_field = cJSON_AddStringToObject(reply, "transfer_id", transfer);
  cJSON *refresh_field = cJSON_AddBoolToObject(reply, "has_refresh_token", *refresh != '\0');
  cJSON *frozen_field = cJSON_AddBoolToObject(reply, "frozen", state == CREDENTIAL_FROZEN);
  cJSON *reclaimed_field = cJSON_AddBoolToObject(reply, "reclaimed", state == CREDENTIAL_RECLAIMED);
  return transfer_field && refresh_field && frozen_field && reclaimed_field;
}

const char *management_credential_access(const char *account_id, const cJSON *value,
                                          uint32_t rev, cJSON **result)
{
  const char *token = management_json_string(value, "access_token");
  if (!*token)
  {
    return "ACCESS_TOKEN_UNAVAILABLE";
  }
  cJSON *reply = cJSON_CreateObject();
  const char *device = management_device_id();
  cJSON *device_field = cJSON_AddStringToObject(reply, "device_id", device);
  cJSON *account_field = cJSON_AddStringToObject(reply, "id", account_id);
  cJSON *revision_field = cJSON_AddNumberToObject(reply, "revision", rev);
  cJSON *snapshot = cJSON_AddObjectToObject(reply, "credentials");
  if (!device_field || !account_field || !revision_field || !snapshot)
  {
    cJSON_Delete(reply);
    return "OUT_OF_MEMORY";
  }
  const char *const fields[] = {"access_token", "expires_at", "account_id", "project_id", "model_id"};
  for (unsigned i = 0; i < sizeof(fields) / sizeof(fields[0]); i++)
  {
    const cJSON *field = cJSON_GetObjectItemCaseSensitive(value, fields[i]);
    if (field)
    {
      cJSON *copy = cJSON_Duplicate(field, true);
      bool added = cJSON_AddItemToObject(snapshot, fields[i], copy);
      if (!added)
      {
        cJSON_Delete(copy);
        cJSON_Delete(reply);
        return "OUT_OF_MEMORY";
      }
    }
  }
  *result = reply;
  return NULL;
}

static cJSON *credential_identity(const char *account_id, const char *transfer, uint32_t rev)
{
  cJSON *result = cJSON_CreateObject();
  if (!result)
  {
    return NULL;
  }
  cJSON *account = cJSON_AddStringToObject(result, "id", account_id);
  const char *device_id = management_device_id();
  cJSON *device = cJSON_AddStringToObject(result, "device_id", device_id);
  cJSON *binding = cJSON_AddStringToObject(result, "transfer_id", transfer);
  cJSON *revision_field = cJSON_AddNumberToObject(result, "revision", rev);
  if (!account || !device || !binding || !revision_field)
  {
    cJSON_Delete(result);
    return NULL;
  }
  return result;
}

static cJSON *credential_snapshot(const char *account_id, const char *transfer, uint32_t rev,
                                  const cJSON *value, bool frozen)
{
  cJSON *result = credential_identity(account_id, transfer, rev);
  cJSON *payload = credential_payload(value);
  if (!result || !payload)
  {
    cJSON_Delete(result);
    cJSON_Delete(payload);
    return NULL;
  }
  cJSON *state = cJSON_AddBoolToObject(result, "frozen", frozen);
  bool attached = cJSON_AddItemToObject(result, "credentials", payload);
  if (!attached)
  {
    cJSON_Delete(payload);
  }
  if (!state || !attached)
  {
    cJSON_Delete(result);
    return NULL;
  }
  return result;
}

const char *management_credential_receive(unsigned id, const char *account_id, const cJSON *request,
                                           const cJSON *prior, uint32_t rev, bool static_copy,
                                           cJSON **result)
{
  const char *transfer = management_json_string(request, "transfer_id");
  bool valid_binding = valid_transfer_id(transfer);
  if (!valid_binding)
  {
    return "TRANSFER_ID";
  }
  credential_state_t state = management_credential_state(prior);
  if (state == CREDENTIAL_FROZEN)
  {
    return "CREDENTIAL_FROZEN";
  }
  const cJSON *value = cJSON_GetObjectItemCaseSensitive(request, "value");
  const cJSON *refresh_field = cJSON_GetObjectItemCaseSensitive(value, "refresh_token");
  const char *refresh = management_json_string(value, "refresh_token");
  const char *api_key = management_json_string(value, "api_key");
  const char *access_token = management_json_string(value, "access_token");
  const char *previous_refresh = management_json_string(prior, "refresh_token");
  bool read_failed = false;
  bool valid = management_credential_payload_valid(value, &read_failed);
  bool reserved_fields = has_credential_metadata(value);
  bool valid_mode = static_copy ? !refresh_field && (*api_key || *access_token) : *refresh != '\0';
  if (!valid || reserved_fields || !valid_mode)
  {
    return "INVALID_VALUE";
  }
  if (static_copy && *previous_refresh)
  {
    return "DEVICE_REFRESH_TOKEN_PROTECTED";
  }
  const char *current_transfer = management_json_string(prior, "_transfer_id");
  int binding_match = strcmp(transfer, current_transfer);
  if (binding_match == 0)
  {
    if (state == CREDENTIAL_RECLAIMED)
    {
      return "CREDENTIAL_RECLAIMED";
    }
    *result = credential_identity(account_id, transfer, rev);
    return *result ? NULL : "OUT_OF_MEMORY";
  }
  const cJSON *expected = cJSON_GetObjectItemCaseSensitive(request, "revision");
  bool has_revision = cJSON_IsNumber(expected);
  if (!has_revision || expected->valuedouble != rev)
  {
    return "REVISION_CONFLICT";
  }
  if (rev >= 2147483645U)
  {
    return "INVALID_VALUE";
  }
  cJSON *next = credential_payload(value);
  cJSON *binding = cJSON_AddStringToObject(next, "_transfer_id", transfer);
  cJSON *cache_binding = cJSON_AddBoolToObject(next, credential_cache_binding_key, true);
  if (!binding || !cache_binding)
  {
    cJSON_Delete(next);
    return "OUT_OF_MEMORY";
  }
  bool reserved = query_credential_transition_begin(id);
  if (!reserved)
  {
    cJSON_Delete(next);
    return "QUERY_BUSY";
  }
  bool old_gone = true;
  if (state == CREDENTIAL_RECLAIMED)
  {
    old_gone = management_record_store_remove_prior_credentials(id, rev);
  }
  bool saved = false;
  if (old_gone)
  {
    saved = management_record_store_save(id, MANAGEMENT_RECORD_CREDENTIALS, rev + 1, next);
  }
  cJSON_Delete(next);
  if (saved)
  {
    query_auth_replaced(id, rev + 1);
    card_capture_forget(id);
  }
  query_credential_transition_end(id);
  if (!old_gone)
  {
    return "STORAGE_DELETE_FAILED";
  }
  if (!saved)
  {
    return "STORAGE_WRITE_FAILED";
  }
  *result = credential_identity(account_id, transfer, rev + 1);
  return *result ? NULL : "OUT_OF_MEMORY";
}

static const char *credential_reclaim_begin(unsigned id, const char *account_id, const char *transfer,
                                            uint32_t rev, const cJSON *prior, cJSON **result)
{
  /* Leave room for both the freeze and its completion at the revision ceiling. */
  if (rev > 2147483644U)
  {
    return "REVISION_EXHAUSTED";
  }
  cJSON *next = cJSON_Duplicate(prior, true);
  cJSON *state = cJSON_AddStringToObject(next, credential_state_key, "frozen");
  if (!state)
  {
    cJSON_Delete(next);
    return "OUT_OF_MEMORY";
  }
  /* No Lua invocation may hold the previous RT while we freeze it. The
   * caller retries after the existing query has committed any rotation. */
  bool reserved = query_credential_transition_begin(id);
  if (!reserved)
  {
    cJSON_Delete(next);
    return "QUERY_BUSY";
  }
  bool saved = management_record_store_save(id, MANAGEMENT_RECORD_CREDENTIALS, rev + 1, next);
  cJSON_Delete(next);
  if (saved)
  {
    query_auth_replaced(id, rev + 1);
    card_capture_forget(id);
  }
  query_credential_transition_end(id);
  if (!saved)
  {
    return "STORAGE_WRITE_FAILED";
  }
  *result = credential_snapshot(account_id, transfer, rev + 1, prior, true);
  return *result ? NULL : "OUT_OF_MEMORY";
}

static const char *credential_reclaim_commit(unsigned id, const char *account_id, const cJSON *request,
                                             const char *transfer, uint32_t rev,
                                             const cJSON *prior, credential_state_t state,
                                             cJSON **result)
{
  if (state == CREDENTIAL_ACTIVE)
  {
    return "CREDENTIAL_NOT_FROZEN";
  }
  uint32_t frozen_revision = rev;
  if (state == CREDENTIAL_RECLAIMED)
  {
    const cJSON *stored = cJSON_GetObjectItemCaseSensitive(prior, credential_frozen_revision_key);
    bool valid = management_json_revision(stored, &frozen_revision);
    if (!valid)
    {
      return "RECORD_CORRUPT";
    }
  }
  const cJSON *expected = cJSON_GetObjectItemCaseSensitive(request, "revision");
  bool has_revision = cJSON_IsNumber(expected);
  if (!has_revision || expected->valuedouble != frozen_revision)
  {
    return "REVISION_CONFLICT";
  }
  if (state == CREDENTIAL_FROZEN)
  {
    if (rev >= 2147483646U)
    {
      return "REVISION_EXHAUSTED";
    }
    cJSON *next = credential_payload(prior);
    cJSON_DeleteItemFromObjectCaseSensitive(next, "refresh_token");
    cJSON *binding = cJSON_AddStringToObject(next, "_transfer_id", transfer);
    cJSON *marker = cJSON_AddStringToObject(next, credential_state_key, "reclaimed");
    cJSON *stamp = cJSON_AddNumberToObject(next, credential_frozen_revision_key, frozen_revision);
    if (!binding || !marker || !stamp)
    {
      cJSON_Delete(next);
      return "OUT_OF_MEMORY";
    }
    bool saved = management_record_store_save(id, MANAGEMENT_RECORD_CREDENTIALS, rev + 1, next);
    cJSON_Delete(next);
    if (!saved)
    {
      return "STORAGE_WRITE_FAILED";
    }
    ++rev;
    query_auth_replaced(id, rev);
    card_capture_forget(id);
  }
  bool old_gone = management_record_store_remove_prior_credentials(id, rev);
  if (!old_gone)
  {
    return "STORAGE_DELETE_FAILED";
  }
  cJSON *reply = credential_identity(account_id, transfer, rev);
  cJSON *frozen = cJSON_AddBoolToObject(reply, "frozen", false);
  cJSON *committed = cJSON_AddBoolToObject(reply, "reclaimed", true);
  cJSON *stamp = cJSON_AddNumberToObject(reply, "frozen_revision", frozen_revision);
  if (!frozen || !committed || !stamp)
  {
    cJSON_Delete(reply);
    return "OUT_OF_MEMORY";
  }
  *result = reply;
  return NULL;
}

/* Only an authenticated, bound backup can request this comparison. Hash the
 * actual record so falling back to another storage slot cannot hide a fork. */
static cJSON *conditional_backup(const char *account, const char *transfer, uint32_t rev,
                                 const cJSON *request, const cJSON *value)
{
  char *plain = cJSON_PrintUnformatted(value);
  if (!plain)
  {
    return NULL;
  }
  size_t size = strlen(plain);
  uint8_t digest[32];
  bool hashed = management_hash(plain, size, digest);
  volatile char *wipe = plain;
  for (size_t i = 0; i < size; ++i)
  {
    wipe[i] = 0;
  }
  cJSON_free(plain);
  if (!hashed)
  {
    cJSON *full = credential_snapshot(account, transfer, rev, value, false);
    return full;
  }
  char tag[65];
  management_hex(digest, sizeof(digest), tag);
  const char *known = management_json_string(request, "known_tag");
  const cJSON *revision = cJSON_GetObjectItemCaseSensitive(request, "known_revision");
  bool number = cJSON_IsNumber(revision);
  int match = strcmp(known, tag);
  cJSON *reply = NULL;
  if (number && revision->valuedouble == rev && match == 0)
  {
    reply = credential_identity(account, transfer, rev);
    cJSON *frozen = cJSON_AddBoolToObject(reply, "frozen", false);
    cJSON *unchanged = cJSON_AddBoolToObject(reply, "unchanged", true);
    if (!frozen || !unchanged)
    {
      cJSON_Delete(reply);
      return NULL;
    }
  }
  else
  {
    reply = credential_snapshot(account, transfer, rev, value, false);
  }
  cJSON *added = cJSON_AddStringToObject(reply, "backup_tag", tag);
  if (!added)
  {
    cJSON_Delete(reply);
    return NULL;
  }
  return reply;
}

const char *management_credential_handoff(unsigned id, const char *account_id, const char *op,
                                           const cJSON *request, const cJSON *value, uint32_t rev,
                                           cJSON **result)
{
  const char *transfer = management_json_string(request, "transfer_id");
  bool valid_binding = valid_transfer_id(transfer);
  if (!valid_binding)
  {
    return "TRANSFER_ID";
  }
  const char *expected = management_json_string(value, "_transfer_id");
  int binding_match = strcmp(transfer, expected);
  if (binding_match != 0)
  {
    return "TRANSFER_MISMATCH";
  }
  credential_state_t state = management_credential_state(value);
  int commit = strcmp(op, "credential.reclaim.commit");
  if (commit == 0)
  {
    const char *error = credential_reclaim_commit(id, account_id, request, transfer, rev, value, state, result);
    return error;
  }
  if (state == CREDENTIAL_RECLAIMED)
  {
    return "CREDENTIAL_RECLAIMED";
  }
  const char *refresh = management_json_string(value, "refresh_token");
  if (!*refresh)
  {
    return "REFRESH_TOKEN_UNAVAILABLE";
  }
  int reclaim = strcmp(op, "credential.reclaim");
  if (reclaim == 0 && state == CREDENTIAL_ACTIVE)
  {
    const char *error = credential_reclaim_begin(id, account_id, transfer, rev, value, result);
    return error;
  }
  const cJSON *check = cJSON_GetObjectItemCaseSensitive(request, "check_backup");
  bool conditional = cJSON_IsTrue(check);
  int backup = strcmp(op, "credential.backup");
  if (backup == 0 && conditional && state == CREDENTIAL_ACTIVE)
  {
    *result = conditional_backup(account_id, transfer, rev, request, value);
  }
  else
  {
    *result = credential_snapshot(account_id, transfer, rev, value, state == CREDENTIAL_FROZEN);
  }
  return *result ? NULL : "OUT_OF_MEMORY";
}

bool management_credential_cache_identity(const cJSON *value, char identity[65])
{
  if (!value)
  {
    return false;
  }
  const char *transfer = management_json_string(value, "_transfer_id");
  if (!*transfer)
  {
    strcpy(identity, "legacy");
    return true;
  }
  uint8_t digest[32];
  size_t length = strlen(transfer);
  bool hashed = management_hash(transfer, length, digest);
  if (!hashed)
  {
    return false;
  }
  management_hex(digest, sizeof(digest), identity);
  return true;
}

bool management_credential_accepts_legacy_cache(const cJSON *value)
{
  const cJSON *binding = cJSON_GetObjectItemCaseSensitive(value, credential_cache_binding_key);
  return value && !binding;
}

cJSON *management_credential_query_payload(const cJSON *value, char cache_identity[65])
{
  cJSON *payload = credential_payload(value);
  if (!payload)
  {
    return NULL;
  }
  if (cache_identity)
  {
    bool bound = management_credential_cache_identity(value, cache_identity);
    if (!bound)
    {
      cJSON_Delete(payload);
      return NULL;
    }
  }
  credential_state_t state = management_credential_state(value);
  if (state != CREDENTIAL_ACTIVE)
  {
    cJSON_DeleteItemFromObjectCaseSensitive(payload, "refresh_token");
    cJSON_DeleteItemFromObjectCaseSensitive(payload, "refresh_owner");
    cJSON *owner = cJSON_AddStringToObject(payload, "refresh_owner", "device");
    (void)owner;
  }
  return payload;
}

bool management_credential_rotate(unsigned id, uint32_t rev, const cJSON *current,
                                  const cJSON *value)
{
  credential_state_t state = management_credential_state(current);
  if (state != CREDENTIAL_ACTIVE)
  {
    return false;
  }
  cJSON *next = credential_payload(value);
  const char *transfer = management_json_string(current, "_transfer_id");
  const cJSON *cache_binding = cJSON_GetObjectItemCaseSensitive(current, credential_cache_binding_key);
  cJSON *binding = NULL;
  cJSON *copied_binding = NULL;
  if (*transfer)
  {
    binding = cJSON_AddStringToObject(next, "_transfer_id", transfer);
  }
  if (cache_binding)
  {
    copied_binding = cJSON_AddBoolToObject(next, credential_cache_binding_key, true);
  }
  bool saved = false;
  if (next && (!*transfer || binding) && (!cache_binding || copied_binding))
  {
    saved = management_record_store_save(id, MANAGEMENT_RECORD_CREDENTIALS, rev + 1, next);
  }
  cJSON_Delete(next);
  return saved;
}
