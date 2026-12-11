#include "management_cache.h"
#include "card_layout.h"
#include "management_credential.h"
#include "management_json.h"
#include "management_record_store.h"
#include <math.h>
#include <stdio.h>
#include <string.h>

bool management_cache_value_valid(const cJSON *value)
{
  const cJSON *data = cJSON_GetObjectItemCaseSensitive(value, "data");
  const cJSON *account_rev = cJSON_GetObjectItemCaseSensitive(value, "account_revision");
  const char *schema = management_json_string(value, "schema");
  int legacy = strcmp(schema, "aqm.cache/v1");
  int credential_bound = strcmp(schema, "aqm.cache/v2");
  int account_bound = strcmp(schema, "aqm.cache/v3");
  const char *id = management_json_string(value, "id");
  const char *provider = management_json_string(value, "provider");
  bool legacy_revision = false;
  bool account_number = cJSON_IsNumber(account_rev);
  if (account_number)
  {
    double integral = floor(account_rev->valuedouble);
    legacy_revision = account_rev->valuedouble >= 0 && account_rev->valuedouble <= 2147483646.0 &&
        integral == account_rev->valuedouble;
  }
  bool supported = (legacy == 0 && legacy_revision) || credential_bound == 0 || account_bound == 0;
  bool valid_card = card_data_valid(data);
  bool object = cJSON_IsObject(value);
  return object && supported && *id && *provider && valid_card;
}

static bool cache_fields(cJSON *out, const cJSON *in, const char *const *fields, unsigned count)
{
  for (unsigned i = 0; i < count; i++)
  {
    const cJSON *value = cJSON_GetObjectItemCaseSensitive(in, fields[i]);
    bool string = cJSON_IsString(value);
    bool number = cJSON_IsNumber(value);
    bool boolean = cJSON_IsBool(value);
    bool null = cJSON_IsNull(value);
    if (string || number || boolean || null)
    {
      cJSON *copy = cJSON_Duplicate(value, true);
      bool attached = cJSON_AddItemToObject(out, fields[i], copy);
      if (!attached)
      {
        cJSON_Delete(copy);
        return false;
      }
    }
  }
  return true;
}

/* Rebuild the display payload. Reports may include HTTP evidence and auth diagnostics. */
static cJSON *cache_projection(const cJSON *data)
{
  bool object = cJSON_IsObject(data);
  if (!object)
  {
    return NULL;
  }
  const char *const root_fields[] = {
    "value", "unit", "remaining_percent", "status", "updated", "reset_at", "valid",
  };
  const char *const metric_fields[] = {
    "tag", "label", "value", "unit", "remaining_percent", "reset_at", "pool",
    "window", "period_seconds", "status",
  };
  cJSON *out = cJSON_CreateObject();
  if (!out)
  {
    return NULL;
  }
  bool root_copied = cache_fields(out, data, root_fields, sizeof(root_fields) / sizeof(root_fields[0]));
  if (!root_copied)
  {
    goto fail;
  }
  const cJSON *metrics = cJSON_GetObjectItemCaseSensitive(data, "metrics");
  if (metrics)
  {
    bool array = cJSON_IsArray(metrics);
    int count = cJSON_GetArraySize(metrics);
    if (!array || count > CARD_MAX_METRICS)
    {
      goto fail;
    }
    cJSON *projected_metrics = cJSON_AddArrayToObject(out, "metrics");
    if (!projected_metrics)
    {
      goto fail;
    }
    for (const cJSON *metric = metrics->child; metric; metric = metric->next)
    {
      cJSON *entry = cJSON_CreateObject();
      if (!entry)
      {
        goto fail;
      }
      bool metric_copied = cache_fields(entry, metric, metric_fields, sizeof(metric_fields) / sizeof(metric_fields[0]));
      bool attached = false;
      if (metric_copied)
      {
        attached = cJSON_AddItemToArray(projected_metrics, entry);
      }
      if (!attached)
      {
        cJSON_Delete(entry);
        goto fail;
      }
    }
  }
  const cJSON *subscription = cJSON_GetObjectItemCaseSensitive(data, "subscription");
  const cJSON *plan = cJSON_GetObjectItemCaseSensitive(subscription, "plan");
  bool is_plan_string = cJSON_IsString(plan);
  if (is_plan_string)
  {
    cJSON *out_subscription = cJSON_AddObjectToObject(out, "subscription");
    cJSON *copy = cJSON_Duplicate(plan, true);
    bool attached = cJSON_AddItemToObject(out_subscription, "plan", copy);
    if (!attached)
    {
      cJSON_Delete(copy);
      goto fail;
    }
  }
  return out;
fail:
  cJSON_Delete(out);
  return NULL;
}

static bool quota_unavailable(const cJSON *data)
{
  const char *status = management_json_string(data, "status");
  int unavailable = strcmp(status, "unavailable");
  int failed = strcmp(status, "error");
  return unavailable == 0 || failed == 0;
}

static bool display_value_available(const cJSON *data)
{
  const cJSON *value = cJSON_GetObjectItemCaseSensitive(data, "value");
  const cJSON *percent = cJSON_GetObjectItemCaseSensitive(data, "remaining_percent");
  bool number = cJSON_IsNumber(value);
  bool numeric = number && isfinite(value->valuedouble);
  bool string = cJSON_IsString(value);
  bool amount = false;
  if (string)
  {
    const char *text = value->valuestring;
    size_t whitespace = strspn(text, " \t\n\v\f\r");
    int placeholder = strcmp(text, "--");
    amount = text[whitespace] && placeholder != 0;
  }
  bool percentage = cJSON_IsNumber(percent);
  bool has_percent = percentage && percent->valuedouble >= 0 && percent->valuedouble <= 100;
  bool unavailable = quota_unavailable(data);
  return (numeric || amount || has_percent) && !unavailable;
}

bool management_cache_has_quota(const cJSON *data)
{
  bool unavailable = quota_unavailable(data);
  if (unavailable)
  {
    return false;
  }
  bool available = display_value_available(data);
  if (available)
  {
    return true;
  }
  const cJSON *metrics = cJSON_GetObjectItemCaseSensitive(data, "metrics");
  const cJSON *metric;
  cJSON_ArrayForEach(metric, metrics)
  {
    available = display_value_available(metric);
    if (available)
    {
      return true;
    }
  }
  return false;
}

const char *management_cache_partial_status(const cJSON *data)
{
  const char *status = management_json_string(data, "status");
  int models = strncmp(status, "MODELS_", 7);
  int summary = strncmp(status, "SUMMARY_", 8);
  int credits = strncmp(status, "RESET_CREDITS_", 14);
  int partial = strcmp(status, "partial");
  int truncated = strcmp(status, "METRICS_TRUNCATED");
  return models == 0 || summary == 0 || credits == 0 || partial == 0 || truncated == 0 ? status : NULL;
}

typedef enum
{
  QUOTA_SCHEMA_OTHER,
  QUOTA_SCHEMA_CODEX,
  QUOTA_SCHEMA_ANTIGRAVITY,
  QUOTA_SCHEMA_CLAUDE,
} quota_schema_t;

static quota_schema_t quota_schema(const char *provider)
{
  int codex = strcmp(provider, "codex");
  int antigravity = strcmp(provider, "antigravity");
  int claude = strcmp(provider, "claude");
  if (codex == 0)
  {
    return QUOTA_SCHEMA_CODEX;
  }
  if (antigravity == 0)
  {
    return QUOTA_SCHEMA_ANTIGRAVITY;
  }
  if (claude == 0)
  {
    return QUOTA_SCHEMA_CLAUDE;
  }
  return QUOTA_SCHEMA_OTHER;
}

static bool primary_quota_tag(quota_schema_t schema, const char *tag)
{
  switch (schema)
  {
    case QUOTA_SCHEMA_CODEX:
    {
      int primary = strcmp(tag, "general.primary_window");
      int secondary = strcmp(tag, "general.secondary_window");
      return primary == 0 || secondary == 0;
    }
    case QUOTA_SCHEMA_ANTIGRAVITY:
    {
      int quota = strncmp(tag, "quota.", 6);
      return quota == 0;
    }
    case QUOTA_SCHEMA_CLAUDE:
    {
      int five_hour = strcmp(tag, "five_hour");
      int seven_day = strcmp(tag, "seven_day");
      return five_hour == 0 || seven_day == 0;
    }
    default:
    {
      return false;
    }
  }
}

static bool has_primary_quota(quota_schema_t schema, const cJSON *metrics)
{
  if (schema == QUOTA_SCHEMA_OTHER)
  {
    return false;
  }
  const cJSON *metric;
  cJSON_ArrayForEach(metric, metrics)
  {
    const char *tag = management_json_string(metric, "tag");
    bool primary = primary_quota_tag(schema, tag);
    if (!primary)
    {
      continue;
    }
    bool available = display_value_available(metric);
    if (available)
    {
      return true;
    }
  }
  return false;
}

bool management_cache_loses_quota(const char *provider, const cJSON *previous, const cJSON *next)
{
  const cJSON *prior_metrics = cJSON_GetObjectItemCaseSensitive(previous, "metrics");
  const cJSON *next_metrics = cJSON_GetObjectItemCaseSensitive(next, "metrics");
  const char *status = management_cache_partial_status(next);
  quota_schema_t schema = quota_schema(provider);
  bool prior_primary = has_primary_quota(schema, prior_metrics);
  bool next_primary = has_primary_quota(schema, next_metrics);
  bool compare_primary = prior_primary || next_primary;
  if (prior_primary && !next_primary)
  {
    return true;
  }

  /* These errors describe auxiliary endpoints whose rows cannot invalidate
   * the primary windows. Templates with other tags retain the generic check. */
  bool partial = status != NULL;
  if (compare_primary && partial)
  {
    int models = strncmp(status, "MODELS_", 7);
    int reset_credits = strncmp(status, "RESET_CREDITS_", 14);
    bool auxiliary_failure = (schema == QUOTA_SCHEMA_ANTIGRAVITY && models == 0) ||
                             (schema == QUOTA_SCHEMA_CODEX && reset_credits == 0);
    partial = !auxiliary_failure;
  }
  if (!compare_primary && partial)
  {
    bool prior_available = display_value_available(previous);
    bool next_available = display_value_available(next);
    if (prior_available && !next_available)
    {
      return true;
    }
  }
  const cJSON *prior_metric;
  cJSON_ArrayForEach(prior_metric, prior_metrics)
  {
    bool prior_available = display_value_available(prior_metric);
    if (!prior_available)
    {
      continue;
    }
    const char *tag = management_json_string(prior_metric, "tag");
    bool primary = primary_quota_tag(schema, tag);
    if (compare_primary && !primary)
    {
      continue;
    }
    const cJSON *next_metric;
    cJSON_ArrayForEach(next_metric, next_metrics)
    {
      const char *next_tag = management_json_string(next_metric, "tag");
      int matches = strcmp(tag, next_tag);
      if (matches == 0)
      {
        break;
      }
    }
    bool next_available = display_value_available(next_metric);
    if (!next_available && (next_metric || partial))
    {
      return true;
    }
  }
  return false;
}

static bool cache_matches_account(const management_account_t *account, const cJSON *value)
{
  const char *cache_id = management_json_string(value, "id");
  const char *cache_provider = management_json_string(value, "provider");
  int same_account = strcmp(cache_id, account->id);
  int same_provider = strcmp(cache_provider, account->provider);
  return account->present && same_account == 0 && same_provider == 0;
}

static bool cache_matches_query(const management_account_t *account, const cJSON *value,
                                uint32_t br, const char *identity)
{
  bool matches = cache_matches_account(account, value);
  const cJSON *bundle_revision = cJSON_GetObjectItemCaseSensitive(value, "bundle_revision");
  double stored_bundle = cJSON_GetNumberValue(bundle_revision);
  const char *stored_identity = management_json_string(value, "credential_identity");
  int same_identity = strcmp(stored_identity, identity);
  return matches && br && stored_bundle == br && same_identity == 0;
}

static bool legacy_cache_matches(unsigned id, const management_account_t *account, const cJSON *value)
{
  bool matches = cache_matches_account(account, value);
  const cJSON *account_revision = cJSON_GetObjectItemCaseSensitive(value, "account_revision");
  double stored_account = cJSON_GetNumberValue(account_revision);
  const char *schema = management_json_string(value, "schema");
  int legacy = strcmp(schema, "aqm.cache/v1");
  const char *slot_name = management_record_slot_name(id);
  int old_slot_name = strcmp(slot_name, account->id);
  bool migrated_slot = id < 4 && account->revision == 1 && old_slot_name == 0;
  return matches && legacy == 0 && (stored_account == account->revision ||
      (stored_account == 0 && migrated_slot));
}

bool management_cache_account_matches(unsigned id, const management_account_t *account,
                                       const cJSON *value)
{
  const char *schema = management_json_string(value, "schema");
  int legacy = strcmp(schema, "aqm.cache/v1");
  bool matches = legacy == 0 ? legacy_cache_matches(id, account, value) : cache_matches_account(account, value);
  return matches;
}

static uint32_t cache_record_revision(const cJSON *record)
{
  const cJSON *revision = cJSON_GetObjectItemCaseSensitive(record, "revision");
  double number = cJSON_GetNumberValue(revision);
  return (uint32_t)number;
}

/* Keep the selected account history in the other slot even when it precedes
 * a newer partial result or a record for a different account. */
static uint32_t next_cache_revision(uint32_t latest, uint32_t kept_revision)
{
  uint32_t next = latest + 1;
  if (kept_revision && next % 2 == kept_revision % 2)
  {
    next++;
  }
  return next;
}

static bool migrate_legacy_cache(unsigned id, const management_account_t *account, const cJSON *record,
                                 uint32_t latest, const char *identity)
{
  uint32_t kept_revision = cache_record_revision(record);
  uint32_t next_revision = next_cache_revision(latest, kept_revision);
  if (next_revision > 2147483646U)
  {
    return false;
  }
  const cJSON *old = cJSON_GetObjectItemCaseSensitive(record, "value");
  const cJSON *old_data = cJSON_GetObjectItemCaseSensitive(old, "data");
  cJSON *next = cJSON_Duplicate(old, true);
  cJSON *display = cache_projection(old_data);
  bool replaced = display && cJSON_ReplaceItemInObjectCaseSensitive(next, "data", display);
  if (!replaced)
  {
    cJSON_Delete(display);
    cJSON_Delete(next);
    return false;
  }
  cJSON_DeleteItemFromObjectCaseSensitive(next, "account_revision");
  cJSON_DeleteItemFromObjectCaseSensitive(next, "schema");
  cJSON *schema = cJSON_AddStringToObject(next, "schema", "aqm.cache/v3");
  bool binding_added = true;
  if (identity)
  {
    cJSON *binding = cJSON_AddStringToObject(next, "credential_identity", identity);
    binding_added = binding != NULL;
  }
  bool saved = false;
  if (schema && binding_added)
  {
    saved = management_record_store_save_cache(id, account, next_revision, kept_revision, next);
  }
  cJSON_Delete(next);
  return saved;
}

/* Migrate while the old account revision still matches. The account write must
 * fail if a readable matching checkpoint cannot be carried forward safely. */
const char *management_cache_migrate_account(unsigned id, const management_account_t *account)
{
  record_read_status_t status = RECORD_MISSING;
  uint32_t latest = 0;
  cJSON *cache = management_record_store_read_cache(id, account, &latest, &status);
  const cJSON *value = cJSON_GetObjectItemCaseSensitive(cache, "value");
  bool matches = legacy_cache_matches(id, account, value);
  const char *error = status == RECORD_READ_FAILED ? "STORAGE_READ_FAILED" : NULL;
  if (cache && matches && !error)
  {
    record_read_status_t bundle_status = RECORD_MISSING;
    record_read_status_t auth_status = RECORD_MISSING;
    cJSON *bundle = management_record_store_read_checked(id, MANAGEMENT_RECORD_BUNDLE, &bundle_status);
    cJSON *auth = management_record_store_read_checked(id, MANAGEMENT_RECORD_CREDENTIALS, &auth_status);
    const cJSON *active_revision = cJSON_GetObjectItemCaseSensitive(bundle, "revision");
    uint32_t active = 0;
    bool valid_revision = management_json_revision(active_revision, &active);
    char identity[65];
    const cJSON *auth_value = cJSON_GetObjectItemCaseSensitive(auth, "value");
    bool bound = management_credential_cache_identity(auth_value, identity);
    credential_state_t auth_state = management_credential_state(auth_value);
    bool legacy_credential = management_credential_accepts_legacy_cache(auth_value);
    const cJSON *bundle_revision = cJSON_GetObjectItemCaseSensitive(value, "bundle_revision");
    double cached_revision = cJSON_GetNumberValue(bundle_revision);
    bool known_query = valid_revision && cached_revision == active && bound && legacy_credential &&
        auth_state == CREDENTIAL_ACTIVE;
    bool migrated = migrate_legacy_cache(id, account, cache, latest, known_query ? identity : NULL);
    if (!migrated)
    {
      error = "STORAGE_WRITE_FAILED";
    }
    cJSON_Delete(bundle);
    cJSON_Delete(auth);
  }
  cJSON_Delete(cache);
  return error;
}

bool management_cache_capture(const cJSON *data, int64_t queried_at, const char *credential_identity,
                              const management_account_t *account, uint32_t bundle_revision,
                              management_cache_snapshot_t *snapshot)
{
  const cJSON *valid_field = cJSON_GetObjectItemCaseSensitive(data, "valid");
  bool object = cJSON_IsObject(data);
  bool invalid = cJSON_IsFalse(valid_field);
  bool valid_data = object && !invalid;
  bool valid_time = queried_at >= INT64_C(1700000000) && queried_at <= INT64_C(253402300799);
  if (!account->present || !bundle_revision || !valid_data || !valid_time || !*credential_identity)
  {
    return false;
  }
  snapshot->data = cache_projection(data);
  snapshot->bundle_revision = bundle_revision;
  snapshot->queried_at = queried_at;
  strcpy(snapshot->account, account->id);
  strcpy(snapshot->provider, account->provider);
  strcpy(snapshot->credential_identity, credential_identity);
  return true;
}

static bool cache_card_text(cJSON *out, const char *key, const char *value)
{
  if (!*value)
  {
    return true;
  }
  cJSON *field = cJSON_AddStringToObject(out, key, value);
  return field != NULL;
}

/* Rebuild the display-only projection when the provider tree could not be
 * copied under peak query memory pressure. The card's text is already the
 * same representation used by the local renderer. */
cJSON *management_cache_capture_card(const card_compact_t *card)
{
  const card_data_header_t *header = &card->data;
  cJSON *data = cJSON_CreateObject();
  bool amount = cache_card_text(data, "value", header->value);
  bool unit = cache_card_text(data, "unit", header->unit);
  bool caption = cache_card_text(data, "status", header->caption);
  cJSON *percent = cJSON_AddNumberToObject(data, "remaining_percent", header->remaining_percent);
  cJSON *metrics = cJSON_AddArrayToObject(data, "metrics");
  if (!amount || !unit || !caption || !percent || !metrics)
  {
    goto fail;
  }
  for (unsigned i = 0; i < header->metric_count; i++)
  {
    const card_metric_t *metric = &card->metrics[i];
    cJSON *entry = cJSON_CreateObject();
    bool attached = cJSON_AddItemToArray(metrics, entry);
    if (!attached)
    {
      cJSON_Delete(entry);
      goto fail;
    }
    bool tag = cache_card_text(entry, "tag", metric->tag);
    bool label = cache_card_text(entry, "label", metric->label);
    bool value = cache_card_text(entry, "value", metric->value);
    bool units = cache_card_text(entry, "unit", metric->unit);
    bool reset = cache_card_text(entry, "reset_at", metric->reset_at);
    bool pool = cache_card_text(entry, "pool", metric->pool);
    bool window = cache_card_text(entry, "window", metric->window);
    bool has_quota = metric->available || metric->remaining_percent >= 0;
    const char *status = has_quota ? metric->status : "unavailable";
    bool availability = cache_card_text(entry, "status", status);
    cJSON *remaining = cJSON_AddNumberToObject(entry, "remaining_percent", metric->remaining_percent);
    bool period_added = true;
    if (metric->period_seconds)
    {
      cJSON *period = cJSON_AddNumberToObject(entry, "period_seconds", metric->period_seconds);
      period_added = period != NULL;
    }
    if (!tag || !label || !value || !units || !reset || !pool || !window ||
        !availability || !remaining || !period_added)
    {
      goto fail;
    }
  }
  if (header->plan_name[0])
  {
    cJSON *subscription = cJSON_AddObjectToObject(data, "subscription");
    bool plan = cache_card_text(subscription, "plan", header->plan_name);
    if (!plan)
    {
      goto fail;
    }
  }
  return data;
fail:
  cJSON_Delete(data);
  return NULL;
}

management_cache_status_t management_cache_store(unsigned id, const management_account_t *account,
                                                 const management_cache_snapshot_t *snapshot)
{
  int account_match = strcmp(account->id, snapshot->account);
  int provider_match = strcmp(account->provider, snapshot->provider);
  bool matching_account = account->present &&
      account_match == 0 && provider_match == 0;
  if (!matching_account)
  {
    return MANAGEMENT_CACHE_ABSENT;
  }
  record_read_status_t cache_status = RECORD_MISSING;
  uint32_t latest = 0;
  cJSON *old = management_record_store_read_cache(id, account, &latest, &cache_status);
  if (cache_status == RECORD_READ_FAILED)
  {
    cJSON_Delete(old);
    return MANAGEMENT_CACHE_RETRY;
  }
  management_cache_status_t result = MANAGEMENT_CACHE_RETRY;
  const cJSON *prior = cJSON_GetObjectItemCaseSensitive(old, "value");
  const cJSON *prior_time = cJSON_GetObjectItemCaseSensitive(prior, "queried_at");
  const cJSON *prior_data = cJSON_GetObjectItemCaseSensitive(prior, "data");
  bool quota = management_cache_has_quota(snapshot->data);
  bool loses_quota = management_cache_loses_quota(account->provider, prior_data, snapshot->data);
  if (!quota || loses_quota)
  {
    result = MANAGEMENT_CACHE_PRESERVED;
    goto done;
  }
  double previous_time = cJSON_GetNumberValue(prior_time);
  bool same_binding = cache_matches_query(account, prior, snapshot->bundle_revision,
                                         snapshot->credential_identity);
  int snapshot_source = strcmp(snapshot->credential_identity, MANAGEMENT_SNAPSHOT_SOURCE);
  if (snapshot_source == 0 && previous_time >= (double)snapshot->queried_at)
  {
    bool identical = cJSON_Compare(prior_data, snapshot->data, true);
    if (previous_time > (double)snapshot->queried_at || !identical)
    {
      result = MANAGEMENT_CACHE_STALE;
      goto done;
    }
  }
  if (same_binding && previous_time == (double)snapshot->queried_at)
  {
    bool same_data = cJSON_Compare(prior_data, snapshot->data, true);
    if (same_data)
    {
      result = MANAGEMENT_CACHE_OK;
      goto done;
    }
  }
  uint32_t kept_revision = cache_record_revision(old);
  uint32_t rev = next_cache_revision(latest, kept_revision);
  cJSON *value = cJSON_CreateObject();
  cJSON *schema = cJSON_AddStringToObject(value, "schema", "aqm.cache/v3");
  cJSON *account_field = cJSON_AddStringToObject(value, "id", snapshot->account);
  cJSON *provider = cJSON_AddStringToObject(value, "provider", snapshot->provider);
  cJSON *binding = cJSON_AddStringToObject(value, "credential_identity", snapshot->credential_identity);
  cJSON *revision_field = cJSON_AddNumberToObject(value, "bundle_revision", snapshot->bundle_revision);
  cJSON *timestamp = cJSON_AddNumberToObject(value, "queried_at", (double)snapshot->queried_at);
  bool attached = cJSON_AddItemReferenceToObject(value, "data", snapshot->data);
  if (schema && account_field && provider && binding && revision_field && timestamp && attached &&
      rev <= 2147483646U)
  {
    bool saved = management_record_store_save_cache(id, account, rev, kept_revision, value);
    if (saved)
    {
      result = MANAGEMENT_CACHE_OK;
    }
  }
  cJSON_Delete(value);
done:
  cJSON_Delete(old);
  return result;
}

management_cache_status_t management_cache_restore(unsigned id, const management_account_t *account,
                                                   management_cache_restore_t *restored, bool display_only)
{
  record_read_status_t cache_status = RECORD_MISSING;
  cJSON *cache = management_record_store_read_cache(id, account, NULL, &cache_status);
  bool incomplete = cache_status == RECORD_READ_FAILED;
  if (!cache)
  {
    return incomplete ? MANAGEMENT_CACHE_RETRY : MANAGEMENT_CACHE_ABSENT;
  }
  const cJSON *value = cJSON_GetObjectItemCaseSensitive(cache, "value");
  const char *schema = management_json_string(value, "schema");
  int legacy_schema = strcmp(schema, "aqm.cache/v1");
  bool legacy = legacy_schema == 0;
  const cJSON *record_revision = cJSON_GetObjectItemCaseSensitive(cache, "revision");
  const cJSON *time_field = cJSON_GetObjectItemCaseSensitive(value, "queried_at");
  const cJSON *cached_data = cJSON_GetObjectItemCaseSensitive(value, "data");
  bool numeric_time = cJSON_IsNumber(time_field);
  bool has_timestamp = numeric_time && time_field->valuedouble >= 1700000000.0 &&
      time_field->valuedouble <= 253402300799.0;
  int64_t timestamp = has_timestamp ? (int64_t)time_field->valuedouble : 0;
  cJSON *display = cache_projection(cached_data);
  cJSON_DeleteItemFromObjectCaseSensitive(display, "updated");
  cJSON_DeleteItemFromObjectCaseSensitive(display, "status");
  bool added_time = true;
  if (has_timestamp)
  {
    char updated[32];
    snprintf(updated, sizeof(updated), "%lld", (long long)timestamp);
    cJSON *updated_field = cJSON_AddStringToObject(display, "updated", updated);
    added_time = updated_field != NULL;
  }
  const char *binding = management_json_string(value, "credential_identity");
  int desktop = strcmp(binding, MANAGEMENT_SNAPSHOT_SOURCE);
  const char *caption = desktop == 0 ? "STALE / DESKTOP_SNAPSHOT" : "STALE / OFFLINE CACHE";
  cJSON *status_field = cJSON_AddStringToObject(display, "status", caption);
  cJSON *owner = cJSON_AddStringToObject(display, "id", account->id);
  if (!added_time || !status_field || !owner)
  {
    cJSON_Delete(display);
    cJSON_Delete(cache);
    return MANAGEMENT_CACHE_RETRY;
  }
  restored->data = display;
  restored->record_revision = (uint32_t)record_revision->valuedouble;
  if (incomplete || cache_status == RECORD_CORRUPT || !has_timestamp)
  {
    cJSON_Delete(cache);
    return incomplete ? MANAGEMENT_CACHE_RETRY : MANAGEMENT_CACHE_OK;
  }
  if (account->snapshot_only)
  {
    cJSON_Delete(cache);
    return MANAGEMENT_CACHE_OK;
  }
  if (display_only)
  {
    restored->freshness_pending = true;
    cJSON_Delete(cache);
    return MANAGEMENT_CACHE_OK;
  }
  /* The account owns the displayed data. Current authorization and the active
   * query configuration determine whether its timestamp can defer a refresh. */
  record_read_status_t bundle_status = RECORD_MISSING;
  record_read_status_t auth_status = RECORD_MISSING;
  cJSON *bundle = management_record_store_read_checked(id, MANAGEMENT_RECORD_BUNDLE, &bundle_status);
  cJSON *auth = management_record_store_read_checked(id, MANAGEMENT_RECORD_CREDENTIALS, &auth_status);
  const cJSON *rev = cJSON_GetObjectItemCaseSensitive(bundle, "revision");
  uint32_t active = rev ? (uint32_t)rev->valuedouble : 0;
  const cJSON *credentials = cJSON_GetObjectItemCaseSensitive(auth, "value");
  char identity[65];
  bool bound = management_credential_cache_identity(credentials, identity);
  const cJSON *bundle_value = cJSON_GetObjectItemCaseSensitive(bundle, "value");
  const cJSON *interval = cJSON_GetObjectItemCaseSensitive(bundle_value, "interval_seconds");
  const cJSON *bundle_field = cJSON_GetObjectItemCaseSensitive(value, "bundle_revision");
  double cached_revision = cJSON_GetNumberValue(bundle_field);
  bool same_legacy_lineage = management_credential_accepts_legacy_cache(credentials);
  bool known_legacy = active && cached_revision == active && same_legacy_lineage;
  credential_state_t auth_state = management_credential_state(credentials);
  bool same_query = false;
  if (bound && auth_state == CREDENTIAL_ACTIVE)
  {
    same_query = known_legacy;
    if (!legacy)
    {
      same_query = cache_matches_query(account, value, active, identity);
    }
  }
  restored->bundle_revision = active;
  if (same_query)
  {
    restored->queried_at = timestamp;
    restored->interval_seconds = interval->valueint;
  }
  cJSON_Delete(bundle);
  cJSON_Delete(auth);
  cJSON_Delete(cache);
  return MANAGEMENT_CACHE_OK;
}

/* The caller holds the same lock and volume lease as candidate activation. */
const char *management_snapshot_put(unsigned id, const management_account_t *account, const cJSON *request,
                                    uint32_t active_revision, cJSON **result)
{
  const cJSON *account_rev = cJSON_GetObjectItemCaseSensitive(request, "account_revision");
  const cJSON *bundle_rev = cJSON_GetObjectItemCaseSensitive(request, "bundle_revision");
  double expected_account = cJSON_GetNumberValue(account_rev);
  double expected_bundle = cJSON_GetNumberValue(bundle_rev);
  if (!active_revision || expected_account != account->revision || expected_bundle != active_revision)
  {
    return "REVISION_CONFLICT";
  }
  const cJSON *value = cJSON_GetObjectItemCaseSensitive(request, "value");
  const cJSON *timestamp = cJSON_GetObjectItemCaseSensitive(value, "queried_at");
  const cJSON *data = cJSON_GetObjectItemCaseSensitive(value, "data");
  double seconds = cJSON_GetNumberValue(timestamp);
  double integral = floor(seconds);
  bool valid = card_data_valid(data);
  bool quota = management_cache_has_quota(data);
  if (!valid || !quota || !(seconds >= 1700000000.0 && seconds <= 253402300799.0) || integral != seconds)
  {
    return "INVALID_SNAPSHOT";
  }
  management_cache_snapshot_t snapshot = {0};
  bool captured = management_cache_capture(data, (int64_t)seconds, MANAGEMENT_SNAPSHOT_SOURCE,
                                           account, active_revision, &snapshot);
  if (!captured || !snapshot.data)
  {
    return "OUT_OF_MEMORY";
  }
  /* The desktop clock is authoritative even when the device cannot use SNTP. */
  cJSON_DeleteItemFromObjectCaseSensitive(snapshot.data, "updated");
  management_cache_status_t saved = management_cache_store(id, account, &snapshot);
  cJSON_Delete(snapshot.data);
  if (saved == MANAGEMENT_CACHE_STALE)
  {
    return "SNAPSHOT_STALE";
  }
  if (saved == MANAGEMENT_CACHE_PRESERVED)
  {
    return "SNAPSHOT_INCOMPLETE";
  }
  if (saved != MANAGEMENT_CACHE_OK)
  {
    return "STORAGE_WRITE_FAILED";
  }
  cJSON *reply = cJSON_CreateObject();
  *result = reply;
  cJSON *source = cJSON_AddStringToObject(*result, "source", MANAGEMENT_SNAPSHOT_SOURCE);
  cJSON *queried = cJSON_AddNumberToObject(*result, "queried_at", seconds);
  if (!source || !queried)
  {
    return "OUT_OF_MEMORY";
  }
  return NULL;
}

const char *management_snapshot_read(unsigned id, const management_account_t *account, cJSON **result)
{
  record_read_status_t status = RECORD_MISSING;
  cJSON *cache = management_record_store_read_cache(id, account, NULL, &status);
  const char *error = management_record_read_error(status);
  const cJSON *value = cJSON_GetObjectItemCaseSensitive(cache, "value");
  const char *identity = management_json_string(value, "credential_identity");
  int snapshot = strcmp(identity, MANAGEMENT_SNAPSHOT_SOURCE);
  const cJSON *timestamp = cJSON_GetObjectItemCaseSensitive(value, "queried_at");
  double seconds = cJSON_GetNumberValue(timestamp);
  if (!error && (snapshot != 0 || !(seconds >= 1700000000.0 && seconds <= 253402300799.0)))
  {
    error = "SNAPSHOT_MISSING";
  }
  if (!error)
  {
    cJSON *reply = cJSON_CreateObject();
    *result = reply;
    cJSON *source = cJSON_AddStringToObject(*result, "source", MANAGEMENT_SNAPSHOT_SOURCE);
    cJSON *queried = cJSON_AddNumberToObject(*result, "queried_at", seconds);
    cJSON *ok = cJSON_AddBoolToObject(*result, "ok", true);
    cJSON *name = cJSON_AddStringToObject(*result, "id", account->id);
    const cJSON *data = cJSON_GetObjectItemCaseSensitive(value, "data");
    cJSON *display = cache_projection(data);
    bool attached = cJSON_AddItemToObject(*result, "data", display);
    if (!attached)
    {
      cJSON_Delete(display);
    }
    if (!source || !queried || !ok || !name || !attached)
    {
      error = "OUT_OF_MEMORY";
    }
  }
  cJSON_Delete(cache);
  return error;
}
