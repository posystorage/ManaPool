#include "management_record_store.h"
#include "aqm_frame.h"
#include "card_layout.h"
#include "esp_heap_caps.h"
#include "management_cache.h"
#include "management_credential.h"
#include "management_internal.h"
#include "management_json.h"
#if defined(ESP_PLATFORM) || defined(AQM_STORAGE_TEST)
#include "esp_vfs_fat.h"
#endif
#ifdef ESP_PLATFORM
#include "esp_log.h"
#endif
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#ifndef O_BINARY
#define O_BINARY 0
#endif

#ifndef AQM_RECORD_DIR
#define AQM_RECORD_DIR "/cfg/accounts"
#endif
static const char *const s_paths[AQM_ACCOUNT_MAX] = {
  "deepseek", "codex", "claude", "antigravity", "slot04", "slot05", "slot06", "slot07",
  "slot08", "slot09", "slot10", "slot11", "slot12", "slot13", "slot14", "slot15",
  "slot16", "slot17", "slot18", "slot19", "slot20", "slot21", "slot22", "slot23",
  "slot24", "slot25", "slot26", "slot27", "slot28", "slot29", "slot30", "slot31",
};
static const char *const s_kinds[] = {
  [MANAGEMENT_RECORD_LAYOUT] = "layout",
  [MANAGEMENT_RECORD_CREDENTIALS] = "credentials",
  [MANAGEMENT_RECORD_SCRIPT] = "script",
  [MANAGEMENT_RECORD_BUNDLE] = "bundle",
  [MANAGEMENT_RECORD_CANDIDATE] = "candidate",
  [MANAGEMENT_RECORD_ACCOUNT] = "account",
  [MANAGEMENT_RECORD_DISPLAY] = "display",
  [MANAGEMENT_RECORD_CACHE] = "cache",
  [MANAGEMENT_RECORD_SETTINGS] = "settings",
  [MANAGEMENT_RECORD_CARDS] = "cards",
};
static const management_record_kind_t s_account_data_kinds[] = {
  MANAGEMENT_RECORD_LAYOUT, MANAGEMENT_RECORD_CREDENTIALS, MANAGEMENT_RECORD_SCRIPT,
  MANAGEMENT_RECORD_BUNDLE, MANAGEMENT_RECORD_CANDIDATE, MANAGEMENT_RECORD_CACHE,
  MANAGEMENT_RECORD_CARDS,
};
static const char *const s_record_copies[] = {"a", "b", "tmp"};
static bool s_storage_full;

const char *management_record_slot_name(unsigned id)
{
  unsigned limit = management_account_limit();
  return id < limit ? s_paths[id] : NULL;
}

int management_record_request_kind(const char *name)
{
  for (int kind = MANAGEMENT_RECORD_LAYOUT; kind <= MANAGEMENT_RECORD_CANDIDATE; kind++)
  {
    int match = strcmp(name, s_kinds[kind]);
    if (match == 0)
    {
      return kind;
    }
  }
  return -1;
}

void management_record_store_clear_capacity_error(void)
{
  s_storage_full = false;
}

bool management_record_store_capacity_error(void)
{
  return s_storage_full;
}

static bool checksum(uint32_t rev, const cJSON *v, uint32_t *output)
{
  char *bytes = cJSON_PrintUnformatted(v);
  if (!bytes)
  {
    return false;
  }
  uint8_t r[4];
  aqm_put32(r, rev);
  size_t length = strlen(bytes);
  uint32_t revision_crc = aqm_crc_part(0xffffffffU, r, sizeof(r));
  uint32_t crc = aqm_crc_part(revision_crc, (const uint8_t *)bytes, length);
  free(bytes);
  *output = ~crc;
  return true;
}

static bool valid_paired_layout(const cJSON *value, bool *read_failed)
{
  bool object = cJSON_IsObject(value);
  int fields = cJSON_GetArraySize(value);
  const char *schema = management_json_string(value, "schema");
  int schema_match = strcmp(schema, "aqm.layouts/v1");
  if (!object || fields != 3 || schema_match != 0)
  {
    return false;
  }
  const cJSON *side = cJSON_GetObjectItemCaseSensitive(value, "side");
  const cJSON *stack = cJSON_GetObjectItemCaseSensitive(value, "stack");
  card_layout_t *layout = heap_caps_calloc(1, sizeof(*layout), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!layout)
  {
    *read_failed = true;
    return false;
  }
  bool valid_side = card_layout_parse_device(side, false, layout);
  bool valid_stack = card_layout_parse_device(stack, true, layout);
  free(layout);
  return valid_side && valid_stack;
}

static bool valid_settings_value(const cJSON *value)
{
  bool object = cJSON_IsObject(value);
  int fields = cJSON_GetArraySize(value);
  const cJSON *vertical = cJSON_GetObjectItemCaseSensitive(value, "vertical");
  bool has_vertical = cJSON_IsBool(vertical);
  return object && fields == 1 && has_vertical;
}

static bool valid_display_value(const cJSON *value)
{
  const cJSON *order = cJSON_GetObjectItemCaseSensitive(value, "order");
  const cJSON *left = cJSON_GetObjectItemCaseSensitive(value, "home_left");
  const cJSON *right = cJSON_GetObjectItemCaseSensitive(value, "home_right");
  bool object = cJSON_IsObject(value);
  bool order_array = cJSON_IsArray(order);
  int slots = cJSON_GetArraySize(order);
  bool left_null = cJSON_IsNull(left);
  bool left_string = cJSON_IsString(left);
  bool right_null = cJSON_IsNull(right);
  bool right_string = cJSON_IsString(right);
  unsigned account_limit = management_account_limit();
  if (!object || !order_array || (unsigned)slots > account_limit ||
      !(left_null || left_string) || !(right_null || right_string))
  {
    return false;
  }
  for (const cJSON *slot = order->child; slot; slot = slot->next)
  {
    bool id_string = cJSON_IsString(slot);
    if (!id_string || !*slot->valuestring)
    {
      return false;
    }
    size_t length = strlen(slot->valuestring);
    if (length > 48)
    {
      return false;
    }
    for (const cJSON *other = slot->next; other; other = other->next)
    {
      bool other_string = cJSON_IsString(other);
      if (other_string)
      {
        int same = strcmp(slot->valuestring, other->valuestring);
        if (same == 0)
        {
          return false;
        }
      }
    }
  }
  size_t left_length = left_string ? strlen(left->valuestring) : 0;
  size_t right_length = right_string ? strlen(right->valuestring) : 0;
  return left_length <= 48 && right_length <= 48;
}

static bool valid_account_text(const char *text)
{
  for (const char *character = text; *character; character++)
  {
    if ((unsigned char)*character < 32)
    {
      return false;
    }
  }
  return true;
}

static bool valid_account_value(const cJSON *value)
{
  bool object = cJSON_IsObject(value);
  if (!object)
  {
    return false;
  }
  const cJSON *deleted_field = cJSON_GetObjectItemCaseSensitive(value, "deleted");
  bool deleted = cJSON_IsTrue(deleted_field);
  for (const cJSON *field = value->child; field; field = field->next)
  {
    const char *key = field->string;
    if (!key)
    {
      return false;
    }
    int id_key = strcmp(key, "id");
    int deleted_key = strcmp(key, "deleted");
    if (id_key == 0 || deleted_key == 0)
    {
      continue;
    }
    int provider_key = strcmp(key, "provider");
    int name_key = strcmp(key, "account_name");
    int display_key = strcmp(key, "device_display_name");
    int remark_key = strcmp(key, "remark");
    int enabled_key = strcmp(key, "enabled");
    int deploy_key = strcmp(key, "deploy_enabled");
    if (deleted || (provider_key && name_key && display_key && remark_key && enabled_key && deploy_key))
    {
      return false;
    }
  }
  const char *id = management_json_string(value, "id");
  size_t id_length = strlen(id);
  size_t valid_chars = strspn(id, "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_-");
  if (!id_length || id_length > 48 || valid_chars != id_length)
  {
    return false;
  }
  if (deleted)
  {
    return true;
  }
  const cJSON *display = cJSON_GetObjectItemCaseSensitive(value, "device_display_name");
  if (display)
  {
    bool display_string = cJSON_IsString(display);
    if (!display_string || !display->valuestring || !*display->valuestring)
    {
      return false;
    }
    size_t length = strlen(display->valuestring);
    bool valid_text = valid_account_text(display->valuestring);
    if (length > 192 || !valid_text)
    {
      return false;
    }
  }
  const char *provider = management_json_string(value, "provider");
  const char *name = management_json_string(value, "account_name");
  const char *remark = management_json_string(value, "remark");
  size_t provider_length = strlen(provider);
  size_t name_length = strlen(name);
  size_t remark_length = strlen(remark);
  bool valid_name = valid_account_text(name);
  bool valid_remark = valid_account_text(remark);
  const cJSON *remark_field = cJSON_GetObjectItemCaseSensitive(value, "remark");
  const cJSON *enabled = cJSON_GetObjectItemCaseSensitive(value, "enabled");
  const cJSON *deploy = cJSON_GetObjectItemCaseSensitive(value, "deploy_enabled");
  bool remark_string = cJSON_IsString(remark_field);
  bool enabled_bool = cJSON_IsBool(enabled);
  bool deploy_bool = cJSON_IsBool(deploy);
  return provider_length > 0 && provider_length < 32 && name_length > 0 && name_length <= 192 &&
      remark_length <= 192 && valid_name && valid_remark && remark_string && enabled_bool &&
      (!deploy || deploy_bool);
}

static bool valid_script_value(const cJSON *value)
{
  bool string = cJSON_IsString(value);
  if (!string)
  {
    return false;
  }
  size_t length = strlen(value->valuestring);
  return length > 0 && length <= 8192;
}

static bool valid_bundle_value(const cJSON *value)
{
  const cJSON *snapshot = cJSON_GetObjectItemCaseSensitive(value, "snapshot_only");
  bool is_bool = cJSON_IsBool(snapshot);
  if (snapshot && !is_bool)
  {
    return false;
  }
  const cJSON *abi = cJSON_GetObjectItemCaseSensitive(value, "runtime_abi");
  const cJSON *interval = cJSON_GetObjectItemCaseSensitive(value, "interval_seconds");
  const cJSON *hosts = cJSON_GetObjectItemCaseSensitive(value, "hosts");
  bool object = cJSON_IsObject(value);
  bool abi_number = cJSON_IsNumber(abi);
  bool interval_number = cJSON_IsNumber(interval);
  bool hosts_array = cJSON_IsArray(hosts);
  int host_count = cJSON_GetArraySize(hosts);
  if (!object || !abi_number || (abi->valuedouble != 1 && abi->valuedouble != 2) ||
      !interval_number || interval->valuedouble < 60 || interval->valuedouble > 86400 ||
      !hosts_array || host_count < 1 || host_count > 8)
  {
    return false;
  }
  for (const cJSON *host = hosts->child; host; host = host->next)
  {
    bool is_string = cJSON_IsString(host);
    if (!is_string)
    {
      return false;
    }
    size_t length = strlen(host->valuestring);
    const char *dot = strchr(host->valuestring, '.');
    size_t valid_chars = strspn(host->valuestring, "abcdefghijklmnopqrstuvwxyz0123456789.-");
    if (length > 253 || !dot || valid_chars != length)
    {
      return false;
    }
  }
  /* Query bundles are independent of the card format stored by past firmware. */
  const cJSON *script = cJSON_GetObjectItemCaseSensitive(value, "script");
  bool script_valid = valid_script_value(script);
  return script_valid;
}

static bool valid_legacy_layout(const cJSON *value, bool *read_failed)
{
  card_layout_t *layout = malloc(sizeof(*layout));
  if (!layout)
  {
    *read_failed = true;
    return false;
  }
  bool valid = card_layout_parse(value, layout);
  free(layout);
  return valid;
}

bool management_record_value_validate(int kind, const cJSON *value, bool *read_failed)
{
  bool valid = false;
  switch (kind)
  {
  case MANAGEMENT_RECORD_CARDS:
    valid = valid_paired_layout(value, read_failed);
    break;
  case MANAGEMENT_RECORD_SETTINGS:
    valid = valid_settings_value(value);
    break;
  case MANAGEMENT_RECORD_CACHE:
    valid = management_cache_value_valid(value);
    break;
  case MANAGEMENT_RECORD_DISPLAY:
    valid = valid_display_value(value);
    break;
  case MANAGEMENT_RECORD_ACCOUNT:
    valid = valid_account_value(value);
    break;
  case MANAGEMENT_RECORD_BUNDLE:
  case MANAGEMENT_RECORD_CANDIDATE:
    valid = valid_bundle_value(value);
    break;
  case MANAGEMENT_RECORD_LAYOUT:
    valid = valid_legacy_layout(value, read_failed);
    break;
  case MANAGEMENT_RECORD_SCRIPT:
    valid = valid_script_value(value);
    break;
  case MANAGEMENT_RECORD_CREDENTIALS:
    valid = management_credential_payload_valid(value, read_failed);
    break;
  }
  return valid;
}

bool management_record_value_valid(int kind, const cJSON *value)
{
  bool read_failed = false;
  bool valid = management_record_value_validate(kind, value, &read_failed);
  return valid;
}

static void path(char out[128], int id, int kind, const char *suffix)
{
  int formatted = snprintf(out, 128, AQM_RECORD_DIR "/%s-%s.%s", s_paths[id], s_kinds[kind], suffix);
  (void)formatted;
}
static void log_record_read_failure(int kind, const char *stage, int error)
{
#ifdef ESP_PLATFORM
  ESP_LOGW("management", "Record read unavailable (kind=%s, stage=%s, errno=%d)",
           s_kinds[kind], stage, error);
#else
  (void)kind;
  (void)stage;
  (void)error;
#endif
}

static record_read_status_t probe_record_file(unsigned id, management_record_kind_t kind,
                                               const char *copy)
{
  char file[128];
  path(file, id, kind, copy);
  struct stat info;
  int found = stat(file, &info);
  if (found == 0)
  {
    return RECORD_CORRUPT;
  }
  if (errno == ENOENT)
  {
    return RECORD_MISSING;
  }
  log_record_read_failure(kind, "account slot probe", errno);
  return RECORD_READ_FAILED;
}

record_read_status_t management_record_store_probe_account_data(unsigned id)
{
  unsigned limit = management_account_limit();
  if (id >= limit)
  {
    return RECORD_READ_FAILED;
  }
  /* An interrupted account write can leave the only metadata in the temp file. */
  record_read_status_t status = probe_record_file(id, MANAGEMENT_RECORD_ACCOUNT, "tmp");
  for (unsigned kind = 0; status == RECORD_MISSING &&
       kind < sizeof(s_account_data_kinds) / sizeof(s_account_data_kinds[0]); kind++)
  {
    for (unsigned copy = 0; copy < sizeof(s_record_copies) / sizeof(s_record_copies[0]); copy++)
    {
      status = probe_record_file(id, s_account_data_kinds[kind], s_record_copies[copy]);
      if (status != RECORD_MISSING)
      {
        break;
      }
    }
  }
  return status;
}

static record_read_status_t read_record_bytes(const char *name, int kind, char **bytes, size_t *length)
{
  /* Picolibc allocates a recursive task lock when a FILE is first used.
   * The configuration mutex already serializes these file descriptors. */
  int fd = open(name, O_RDONLY | O_BINARY);
  if (fd < 0)
  {
    if (errno == ENOENT)
    {
      return RECORD_MISSING;
    }
    log_record_read_failure(kind, "open", errno);
    return RECORD_READ_FAILED;
  }

  struct stat info;
  int stat_result = fstat(fd, &info);
  record_read_status_t status = RECORD_READ_FAILED;
  if (stat_result != 0)
  {
    log_record_read_failure(kind, "stat", errno);
  }
  else if (info.st_size <= 0 || info.st_size > AQM_MESSAGE_MAX)
  {
    status = RECORD_CORRUPT;
  }
  else
  {
    *length = (size_t)info.st_size;
    *bytes = malloc(*length + 1);
    if (!*bytes)
    {
      log_record_read_failure(kind, "read allocation", ENOMEM);
    }
    else
    {
      (*bytes)[*length] = '\0';
      size_t offset = 0;
      while (offset < *length)
      {
        unsigned remaining = (unsigned)(*length - offset);
        int received = read(fd, *bytes + offset, remaining);
        if (received < 0 && errno == EINTR)
        {
          continue;
        }
        if (received <= 0)
        {
          int error = received == 0 ? EIO : errno;
          log_record_read_failure(kind, "read", error);
          break;
        }
        offset += (size_t)received;
      }
      if (offset == *length)
      {
        status = RECORD_VALID;
      }
    }
  }

  int closed = close(fd);
  if (closed != 0)
  {
    log_record_read_failure(kind, "close", errno);
    status = RECORD_READ_FAILED;
  }
  return status;
}

static bool write_record_bytes(const char *name, const char *bytes, size_t length)
{
  int fd = open(name, O_WRONLY | O_CREAT | O_TRUNC | O_BINARY, 0600);
  if (fd < 0)
  {
    return false;
  }
  size_t offset = 0;
  int error = 0;
  while (offset < length)
  {
    unsigned remaining = (unsigned)(length - offset);
    int written = write(fd, bytes + offset, remaining);
    if (written < 0 && errno == EINTR)
    {
      continue;
    }
    if (written <= 0)
    {
      error = written == 0 ? ENOSPC : errno;
      break;
    }
    offset += (size_t)written;
  }
  bool ok = offset == length;
  if (ok)
  {
    int synced = fsync(fd);
    if (synced != 0)
    {
      error = errno;
      ok = false;
    }
  }
  int closed = close(fd);
  if (error)
  {
    errno = error;
  }
  return ok && closed == 0;
}

static record_read_status_t decode_record_credentials(cJSON *record, const cJSON *value,
                                                       const char *name, uint32_t rev)
{
  char aad[160];
  const char *device_id = management_device_id();
  int aad_length = snprintf(aad, sizeof(aad), "%s:%s:%u", device_id, name, (unsigned)rev);
  if (aad_length < 0 || (size_t)aad_length >= sizeof(aad))
  {
    return RECORD_READ_FAILED;
  }
  /* The temporary file and the two slot names share the account prefix. */
  char *dot = strrchr(aad, '.');
  if (dot)
  {
    char *colon = strchr(dot, ':');
    if (colon)
    {
      size_t tail_length = strlen(colon);
      memmove(dot, colon, tail_length + 1);
    }
  }
  cJSON *plain = NULL;
  management_unseal_status_t unseal = management_unseal_checked(value, aad, &plain);
  if (unseal == MANAGEMENT_UNSEAL_CORRUPT)
  {
    return RECORD_CORRUPT;
  }
  if (unseal != MANAGEMENT_UNSEAL_OK)
  {
    log_record_read_failure(MANAGEMENT_RECORD_CREDENTIALS, "decrypt or parse credentials", 0);
    return RECORD_READ_FAILED;
  }

  bool read_failed = false;
  bool valid = management_credential_stored_valid(plain, rev, &read_failed);
  if (valid)
  {
    bool replaced = cJSON_ReplaceItemInObjectCaseSensitive(record, "value", plain);
    if (replaced)
    {
      return RECORD_VALID;
    }
    read_failed = true;
  }
  cJSON_Delete(plain);
  if (read_failed)
  {
    log_record_read_failure(MANAGEMENT_RECORD_CREDENTIALS, "validate credentials", ENOMEM);
    return RECORD_READ_FAILED;
  }
  return RECORD_CORRUPT;
}

static record_read_status_t validate_record(cJSON *record, const char *name, int kind)
{
  const char *schema = management_json_string(record, "schema");
  int schema_match = strcmp(schema, "aqm.record/v1");
  const cJSON *stored_revision = cJSON_GetObjectItemCaseSensitive(record, "revision");
  const cJSON *value = cJSON_GetObjectItemCaseSensitive(record, "value");
  const cJSON *sum = cJSON_GetObjectItemCaseSensitive(record, "checksum");
  uint32_t rev = 0;
  bool rev_valid = management_json_revision(stored_revision, &rev);
  bool sum_valid = cJSON_IsNumber(sum);
  if (schema_match != 0 || !rev_valid || !value || !sum_valid)
  {
    return RECORD_CORRUPT;
  }

  uint32_t expected = 0;
  bool computed = checksum(rev, value, &expected);
  if (!computed)
  {
    log_record_read_failure(kind, "checksum", ENOMEM);
    return RECORD_READ_FAILED;
  }
  if (sum->valuedouble != expected)
  {
    return RECORD_CORRUPT;
  }
  if (kind == MANAGEMENT_RECORD_CREDENTIALS)
  {
    record_read_status_t status = decode_record_credentials(record, value, name, rev);
    return status;
  }

  bool read_failed = false;
  bool valid = management_record_value_validate(kind, value, &read_failed);
  if (read_failed)
  {
    log_record_read_failure(kind, "validate", ENOMEM);
    return RECORD_READ_FAILED;
  }
  return valid ? RECORD_VALID : RECORD_CORRUPT;
}

static record_read_status_t load_file(const char *name, int kind, cJSON **record)
{
  *record = NULL;
  char *bytes = NULL;
  size_t length = 0;
  record_read_status_t status = read_record_bytes(name, kind, &bytes, &length);
  cJSON *value = NULL;
  bool allocation_failed = false;
  if (status == RECORD_VALID)
  {
    value = management_json_parse(bytes, length, &allocation_failed);
  }
  if (bytes)
  {
    memset(bytes, 0, length + 1);
    free(bytes);
  }
  if (status != RECORD_VALID)
  {
    return status;
  }
  if (!value)
  {
    if (allocation_failed)
    {
      log_record_read_failure(kind, "parse", ENOMEM);
      return RECORD_READ_FAILED;
    }
    return RECORD_CORRUPT;
  }
  status = validate_record(value, name, kind);
  if (status == RECORD_VALID)
  {
    *record = value;
  }
  else
  {
    cJSON_Delete(value);
  }
  return status;
}

static bool cache_prefers_previous(const management_account_t *account, const cJSON *newer,
                                   const cJSON *older)
{
  const cJSON *newer_value = cJSON_GetObjectItemCaseSensitive(newer, "value");
  const cJSON *older_value = cJSON_GetObjectItemCaseSensitive(older, "value");
  const cJSON *next = cJSON_GetObjectItemCaseSensitive(newer_value, "data");
  const cJSON *previous = cJSON_GetObjectItemCaseSensitive(older_value, "data");
  bool previous_usable = management_cache_has_quota(previous);
  bool next_usable = management_cache_has_quota(next);
  bool drops_quota = management_cache_loses_quota(account->provider, previous, next);
  return previous_usable && (!next_usable || drops_quota);
}

static record_read_status_t account_tombstone_status(unsigned id, const cJSON *selected,
                                                     const cJSON *alternate, bool corrupt)
{
  const cJSON *value = cJSON_GetObjectItemCaseSensitive(selected, "value");
  const cJSON *deleted_field = cJSON_GetObjectItemCaseSensitive(value, "deleted");
  bool deleted = cJSON_IsTrue(deleted_field);
  if (!deleted)
  {
    return RECORD_VALID;
  }
  if (corrupt)
  {
    return RECORD_CORRUPT;
  }
  if (alternate)
  {
    const cJSON *prior = cJSON_GetObjectItemCaseSensitive(alternate, "value");
    const cJSON *prior_deleted_field = cJSON_GetObjectItemCaseSensitive(prior, "deleted");
    bool prior_deleted = cJSON_IsTrue(prior_deleted_field);
    const cJSON *revision = cJSON_GetObjectItemCaseSensitive(selected, "revision");
    const cJSON *prior_revision = cJSON_GetObjectItemCaseSensitive(alternate, "revision");
    const char *current_id = management_json_string(value, "id");
    const char *prior_id = management_json_string(prior, "id");
    int same_id = strcmp(current_id, prior_id);
    if (!prior_deleted && same_id == 0 && prior_revision->valuedouble + 1 == revision->valuedouble)
    {
      /* The old live metadata corroborates the deletion and the owner of any residue. */
      return RECORD_VALID;
    }
  }
  /* A lone tombstone could precede a newer account whose metadata was lost. */
  record_read_status_t status = management_record_store_probe_account_data(id);
  return status == RECORD_MISSING ? RECORD_VALID : status;
}

/* A proven corrupt or missing slot can be skipped. If either slot cannot be
 * evaluated, the other slot may contain an obsolete revision. */
static cJSON *load_record_slots(int id, int kind, const management_account_t *account,
                                uint32_t *latest_revision, record_read_status_t *status)
{
  bool display_fallback = account != NULL;
  if (latest_revision)
  {
    *latest_revision = 0;
  }
  unsigned limit = management_account_limit();
  if (id < 0 || (unsigned)id >= limit)
  {
    *status = RECORD_READ_FAILED;
    return NULL;
  }
  char a[128], b[128];
  path(a, id, kind, "a");
  path(b, id, kind, "b");
  cJSON *x = NULL;
  record_read_status_t left = load_file(a, kind, &x);
  if (left == RECORD_READ_FAILED && !display_fallback)
  {
    *status = RECORD_READ_FAILED;
    return NULL;
  }
  cJSON *y = NULL;
  record_read_status_t right = load_file(b, kind, &y);
  if (right == RECORD_READ_FAILED && !display_fallback)
  {
    cJSON_Delete(x);
    *status = RECORD_READ_FAILED;
    return NULL;
  }
  bool unreadable = left == RECORD_READ_FAILED || right == RECORD_READ_FAILED;
  if (unreadable)
  {
    *status = RECORD_READ_FAILED;
  }
  else if (!x && !y)
  {
    *status = left == RECORD_CORRUPT || right == RECORD_CORRUPT ? RECORD_CORRUPT : RECORD_MISSING;
    return NULL;
  }
  else
  {
    bool corrupt = left == RECORD_CORRUPT || right == RECORD_CORRUPT;
    *status = display_fallback && corrupt ? RECORD_CORRUPT : RECORD_VALID;
  }
  const cJSON *x_revision = cJSON_GetObjectItemCaseSensitive(x, "revision");
  const cJSON *y_revision = cJSON_GetObjectItemCaseSensitive(y, "revision");
  uint32_t left_revision = x ? (uint32_t)x_revision->valuedouble : 0;
  uint32_t right_revision = y ? (uint32_t)y_revision->valuedouble : 0;
  if (kind == MANAGEMENT_RECORD_ACCOUNT)
  {
    bool prefer_left = x && (!y || left_revision >= right_revision);
    bool corrupt = left == RECORD_CORRUPT || right == RECORD_CORRUPT;
    *status = account_tombstone_status(id, prefer_left ? x : y, prefer_left ? y : x, corrupt);
    if (*status != RECORD_VALID)
    {
      cJSON_Delete(x);
      cJSON_Delete(y);
      return NULL;
    }
  }
  if (latest_revision)
  {
    *latest_revision = left_revision >= right_revision ? left_revision : right_revision;
  }
  if (display_fallback)
  {
    const cJSON *x_value = cJSON_GetObjectItemCaseSensitive(x, "value");
    const cJSON *y_value = cJSON_GetObjectItemCaseSensitive(y, "value");
    bool left_matches = management_cache_account_matches(id, account, x_value);
    bool right_matches = management_cache_account_matches(id, account, y_value);
    if (!left_matches)
    {
      cJSON_Delete(x);
      x = NULL;
    }
    if (!right_matches)
    {
      cJSON_Delete(y);
      y = NULL;
    }
  }
  if (!x)
  {
    return y;
  }
  if (!y)
  {
    return x;
  }
  bool prefer_left = left_revision >= right_revision;
  if (display_fallback)
  {
    /* Older firmware could commit a partial result before restoring history.
     * Keep the other usable copy while preserving the new revision for writes. */
    const cJSON *newer = prefer_left ? x : y;
    const cJSON *older = prefer_left ? y : x;
    bool keep_older = cache_prefers_previous(account, newer, older);
    if (keep_older)
    {
      prefer_left = !prefer_left;
    }
  }
  if (prefer_left)
  {
    cJSON_Delete(y);
    return x;
  }
  cJSON_Delete(x);
  return y;
}

cJSON *management_record_store_read_checked(int id, int kind, record_read_status_t *status)
{
  cJSON *record = load_record_slots(id, kind, NULL, NULL, status);
  return record;
}

cJSON *management_record_store_read(int id, int kind, bool *exists)
{
  record_read_status_t status = RECORD_MISSING;
  cJSON *record = management_record_store_read_checked(id, kind, &status);
  if (status != RECORD_MISSING)
  {
    *exists = true;
  }
  return record;
}

const char *management_record_read_error(record_read_status_t status)
{
  if (status == RECORD_READ_FAILED)
  {
    return "STORAGE_READ_FAILED";
  }
  if (status == RECORD_CORRUPT)
  {
    return "RECORD_CORRUPT";
  }
  return NULL;
}

static void log_cache_write(const char *stage, int error)
{
#ifdef ESP_PLATFORM
  ESP_LOGW("management", "Cache checkpoint write unavailable (stage=%s, error=%d)", stage, error);
#else
  (void)stage;
  (void)error;
#endif
}

#if defined(ESP_PLATFORM) || defined(AQM_STORAGE_TEST)
enum
{
  CONFIG_CLUSTER_BYTES = 4096,
  CONFIG_RECORD_RESERVE_BYTES = 65536,
  CONFIG_CACHE_RESERVE_BYTES = 16384,
};

static bool verify_cache_copy(const char *file, unsigned id, const management_account_t *account,
                              uint32_t expected)
{
  cJSON *record = NULL;
  record_read_status_t status = load_file(file, MANAGEMENT_RECORD_CACHE, &record);
  if (status != RECORD_VALID)
  {
    return false;
  }
  const cJSON *revision = cJSON_GetObjectItemCaseSensitive(record, "revision");
  double current = cJSON_GetNumberValue(revision);
  const cJSON *value = cJSON_GetObjectItemCaseSensitive(record, "value");
  const cJSON *data = cJSON_GetObjectItemCaseSensitive(value, "data");
  bool matches = management_cache_account_matches(id, account, value);
  bool usable = management_cache_has_quota(data);
  cJSON_Delete(record);
  return current == expected && matches && usable;
}

static bool cache_reclaim_destination(int id, uint32_t rev, const char *dest,
                                      const management_account_t *account, uint32_t kept_revision)
{
  if (!account || !kept_revision || kept_revision >= rev)
  {
    return false;
  }
  char kept[128];
  path(kept, id, MANAGEMENT_RECORD_CACHE, rev % 2 ? "b" : "a");
  bool verified = verify_cache_copy(kept, id, account, kept_revision);
  if (!verified)
  {
    return false;
  }
  int removed = remove(dest);
  return removed == 0;
}

static bool record_has_space(int id, int kind, uint32_t rev, const char *dest,
                             size_t bytes, bool deleting, const management_account_t *cache_account,
                             uint32_t kept_revision, bool *prune_cache_backup)
{
  uint64_t volume_bytes = 0, free_bytes = 0;
  const uint64_t cluster = CONFIG_CLUSTER_BYTES;
  uint64_t allocation = ((bytes + cluster - 1) / cluster + 2) * cluster;
  uint64_t reserve = deleting ? 0 : CONFIG_RECORD_RESERVE_BYTES;
  bool cache = kind == MANAGEMENT_RECORD_CACHE;
  if (cache)
  {
    reserve = CONFIG_CACHE_RESERVE_BYTES;
  }
  esp_err_t capacity = esp_vfs_fat_info("/cfg", &volume_bytes, &free_bytes);
  if (cache && capacity == ESP_OK && free_bytes < reserve + allocation)
  {
    bool reclaimed = cache_reclaim_destination(id, rev, dest, cache_account, kept_revision);
    if (reclaimed)
    {
      capacity = esp_vfs_fat_info("/cfg", &volume_bytes, &free_bytes);
    }
  }
  if (capacity != ESP_OK || free_bytes < reserve + allocation)
  {
    if (cache)
    {
      int reason = capacity == ESP_OK ? ENOSPC : capacity;
      log_cache_write("admission", reason);
    }
    return false;
  }
  *prune_cache_backup = cache_account && free_bytes < CONFIG_RECORD_RESERVE_BYTES + allocation;
  return true;
}

static void cache_prune_backup(int id, uint32_t rev, const char *dest,
                               const management_account_t *account)
{
  bool verified = verify_cache_copy(dest, id, account, rev);
  if (!verified)
  {
    log_cache_write("backup retained", EIO);
    return;
  }
  char alternate[128];
  path(alternate, id, MANAGEMENT_RECORD_CACHE, rev % 2 ? "b" : "a");
  int removed = remove(alternate);
  if (removed != 0 && errno != ENOENT)
  {
    log_cache_write("backup cleanup", errno);
  }
}
#endif

static bool save_record_with_reserve(int id, int kind, uint32_t rev, const cJSON *value, bool deleting,
                                     const management_account_t *cache_account, uint32_t kept_revision)
{
  s_storage_full = false;
  unsigned limit = management_account_limit();
  if (id < 0 || (unsigned)id >= limit)
  {
    return false;
  }
  /* Only the account deletion transaction may spend recovery headroom. Its
   * validated tombstone must be durable before any account files are removed. */
  if (deleting)
  {
    bool account_valid = management_record_value_valid(MANAGEMENT_RECORD_ACCOUNT, value);
    const cJSON *deleted_field = cJSON_GetObjectItemCaseSensitive(value, "deleted");
    bool deleted = cJSON_IsTrue(deleted_field);
    if (kind != MANAGEMENT_RECORD_ACCOUNT || !account_valid || !deleted)
    {
      return false;
    }
  }
  /* External writes are gated in dispatch. An already running query must still
   * durably commit a rotated credential before the worker's quiesce completes. */
  int created = mkdir(AQM_RECORD_DIR, 0700);
  if (created != 0 && errno != EEXIST)
  {
    return false;
  }
  char dest[128], tmp[128];
  path(dest, id, kind, rev % 2 ? "a" : "b");
  path(tmp, id, kind, "tmp");
  cJSON *o = cJSON_CreateObject();
  cJSON *schema = cJSON_AddStringToObject(o, "schema", "aqm.record/v1");
  cJSON *revision_field = cJSON_AddNumberToObject(o, "revision", rev);
  cJSON *stored = NULL;
  if (kind == MANAGEMENT_RECORD_CREDENTIALS)
  {
    char aad[160];
    char base[128];
    const char *device_id = management_device_id();
    path(base, id, kind, "");
    size_t base_length = strlen(base);
    base[base_length - 1] = '\0';
    int aad_length = snprintf(aad, sizeof(aad), "%s:%s:%u", device_id, base, (unsigned)rev);
    if (aad_length >= 0 && (size_t)aad_length < sizeof(aad))
    {
      stored = management_seal(value, aad);
    }
  }
  else
  {
    stored = cJSON_Duplicate(value, true);
  }
  if (!stored || !schema || !revision_field)
  {
    cJSON_Delete(stored);
    cJSON_Delete(o);
    return false;
  }
  uint32_t crc = 0;
  bool computed = checksum(rev, stored, &crc);
  if (!computed)
  {
    cJSON_Delete(stored);
    cJSON_Delete(o);
    return false;
  }
  cJSON *sum = cJSON_AddNumberToObject(o, "checksum", crc);
  bool attached = cJSON_AddItemToObject(o, "value", stored);
  if (!sum || !attached)
  {
    if (!attached)
    {
      cJSON_Delete(stored);
    }
    cJSON_Delete(o);
    return false;
  }
  char *bytes = cJSON_PrintUnformatted(o);
  cJSON_Delete(o);
  if (!bytes)
  {
    return false;
  }
  size_t length = strlen(bytes);
  if (kind == MANAGEMENT_RECORD_CACHE && length > AQM_MESSAGE_MAX)
  {
    log_cache_write("record size", EFBIG);
    free(bytes);
    return false;
  }
#if defined(ESP_PLATFORM) || defined(AQM_STORAGE_TEST)
  bool prune_cache_backup = false;
  bool capacity = record_has_space(id, kind, rev, dest, length, deleting, cache_account, kept_revision,
                                   &prune_cache_backup);
  if (!capacity)
  {
    s_storage_full = true;
    memset(bytes, 0, length);
    free(bytes);
    return false;
  }
#else
  (void)cache_account;
  (void)kept_revision;
#endif
  bool ok = write_record_bytes(tmp, bytes, length);
  if (!ok && kind == MANAGEMENT_RECORD_CACHE)
  {
    log_cache_write("temp write or sync", errno);
  }
  memset(bytes, 0, length);
  free(bytes);
  cJSON *check = NULL;
  if (ok)
  {
    record_read_status_t verified = load_file(tmp, kind, &check);
    ok = verified == RECORD_VALID;
    if (!ok && kind == MANAGEMENT_RECORD_CACHE)
    {
      log_cache_write("temp verification", (int)verified);
    }
  }
  cJSON_Delete(check);
  if (ok)
  {
    int removed = remove(dest);
    if (removed != 0 && errno != ENOENT)
    {
      if (kind == MANAGEMENT_RECORD_CACHE)
      {
        log_cache_write("replace", errno);
      }
      ok = false;
    }
  }
  if (ok)
  {
    int renamed = rename(tmp, dest);
    if (renamed != 0)
    {
      if (kind == MANAGEMENT_RECORD_CACHE)
      {
        log_cache_write("commit", errno);
      }
      ok = false;
    }
  }
  if (!ok)
  {
    int removed = remove(tmp);
    (void)removed;
  }
#if defined(ESP_PLATFORM) || defined(AQM_STORAGE_TEST)
  else if (prune_cache_backup)
  {
    cache_prune_backup(id, rev, dest, cache_account);
  }
#endif
  return ok;
}
/* The current slot already holds a durable completion record. A duplicate
 * commit can finish removing the old encrypted record after a power failure. */
bool management_record_store_remove_prior_credentials(unsigned id, uint32_t rev)
{
  unsigned limit = management_account_limit();
  if (id >= limit)
  {
    return false;
  }
  char prior[128], temporary[128];
  path(prior, id, MANAGEMENT_RECORD_CREDENTIALS, rev % 2 ? "b" : "a");
  path(temporary, id, MANAGEMENT_RECORD_CREDENTIALS, "tmp");
  int old_removed = remove(prior);
  bool old_gone = old_removed == 0 || errno == ENOENT;
  int temp_removed = remove(temporary);
  bool temp_gone = temp_removed == 0 || errno == ENOENT;
  return old_gone && temp_gone;
}

bool management_record_store_remove_account(unsigned account)
{
  unsigned limit = management_account_limit();
  if (account >= limit)
  {
    return false;
  }
  bool cleared = true;
  for (unsigned k = 0; k < sizeof(s_account_data_kinds) / sizeof(s_account_data_kinds[0]); k++)
  {
    for (unsigned copy = 0; copy < sizeof(s_record_copies) / sizeof(s_record_copies[0]); copy++)
    {
      char file[128];
      path(file, account, s_account_data_kinds[k], s_record_copies[copy]);
      int removed = remove(file);
      if (removed != 0 && errno != ENOENT)
      {
        cleared = false;
      }
    }
  }
  return cleared;
}

cJSON *management_record_store_read_cache(unsigned id, const management_account_t *account,
                                          uint32_t *latest_revision, record_read_status_t *status)
{
  cJSON *record = load_record_slots(id, MANAGEMENT_RECORD_CACHE, account, latest_revision, status);
  return record;
}

bool management_record_store_save(int id, int kind, uint32_t rev, const cJSON *value)
{
  bool saved = save_record_with_reserve(id, kind, rev, value, false, NULL, 0);
  return saved;
}

bool management_record_store_save_cache(unsigned id, const management_account_t *account,
                                        uint32_t rev, uint32_t kept_revision, const cJSON *value)
{
  bool saved = save_record_with_reserve(id, MANAGEMENT_RECORD_CACHE, rev, value, false,
                                        account, kept_revision);
  return saved;
}

bool management_record_store_tombstone(int id, uint32_t rev, const cJSON *value)
{
  bool saved = save_record_with_reserve(id, MANAGEMENT_RECORD_ACCOUNT, rev, value, true, NULL, 0);
  return saved;
}
