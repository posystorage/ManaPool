#include "management.h"
#include "aqm_frame.h"
#include "aqm_runtime.h"
#include "battery_run.h"
#include "cJSON.h"
#include "card_capture.h"
#include "device_proxy_internal.h"
#include "device_storage.h"
#ifdef ESP_PLATFORM
#include "desktop_session.h"
#include "board.h"
#include "board_cpu.h"
#include "display_st7305.h"
#include "touch_cst836u.h"
#include "esp_pm.h"
#include "esp_wifi.h"
#include "ui_events.h"
#endif
#include "card_layout.h"
#include "esp_app_desc.h"
#include "esp_mac.h"
#include "esp_timer.h"
#include "esp_heap_caps.h"
#ifdef ESP_PLATFORM
#include "esp_log.h"
#endif
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "lan_service.h"
#include "management_internal.h"
#include "management_cache.h"
#include "management_credential.h"
#include "management_json.h"
#include "management_record_store.h"
#include "network.h"
#include "query_service.h"
#include "usb_device.h"
#include "ota_service.h"
#include "wifi_management.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static unsigned s_account_limit = AQM_ACCOUNT_LIMIT_STANDARD;
static management_account_t *s_accounts;
/* Readers hold s_lock. The random boot value invalidates a cursor across restarts. */
static uint32_t s_account_list_revision;

unsigned management_account_limit(void)
{
  return s_account_limit;
}
typedef enum
{
  ACCOUNT_SLOT_PENDING,
  ACCOUNT_SLOT_RESOLVED,
  ACCOUNT_SLOT_CORRUPT,
  ACCOUNT_SLOT_RESETTING,
} account_slot_state_t;
static account_slot_state_t s_account_slots[AQM_ACCOUNT_MAX];
static int64_t s_account_retry_at[AQM_ACCOUNT_MAX];
/* Display preferences refer to account IDs. Resolve them to live slots only
 * when membership or preferences change, independently of quota updates. */
static struct
{
  char order[AQM_ACCOUNT_MAX][sizeof(s_accounts[0].id)];
  unsigned count;
  char home[2][sizeof(s_accounts[0].id)];
  bool loaded;
} s_display_preferences;
static int64_t s_display_preferences_retry_at;
static management_home_order_t s_home_order;
static bool s_home_order_dirty = true;
static void set_display_preferences(const cJSON *value);
static void invalidate_layout(unsigned account, bool discard);
static char s_id[24];
static SemaphoreHandle_t s_lock;
typedef struct
{
  card_layout_t side, stack;
} card_pair_t;
static card_pair_t *s_layouts;
static bool s_layout_loaded[AQM_ACCOUNT_MAX];
static int64_t s_layout_retry_at[AQM_ACCOUNT_MAX];
#ifdef ESP_PLATFORM
management_desktop_links_t management_desktop_links(bool usb_connected, bool lan_online,
                                                      bool usb_ota, bool lan_ota)
{
  uint32_t generation = usb_device_connection_generation();
  desktop_session_snapshot_t sessions = desktop_session_snapshot(usb_connected, generation,
                                                                 lan_online, usb_ota, lan_ota);
  management_desktop_links_t links = {.usb = sessions.usb, .lan = sessions.lan};
  return links;
}
#endif
static bool request_device_matches(const cJSON *request)
{
  const cJSON *claimed = cJSON_GetObjectItemCaseSensitive(request, "device_id");
  const char *device = management_json_string(request, "device_id");
  int match = strcmp(device, s_id);
  return !claimed || match == 0;
}

static bool snapshot_bundle(const cJSON *bundle)
{
  const cJSON *field = cJSON_GetObjectItemCaseSensitive(bundle, "snapshot_only");
  bool enabled = cJSON_IsTrue(field);
  return enabled;
}

static void account_decode(unsigned slot, const cJSON *v, uint32_t rev)
{
  s_home_order_dirty = true;
  ++s_account_list_revision;
  management_account_t *a = &s_accounts[slot];
  memset(a, 0, sizeof(*a));
  const char *id = management_json_string(v, "id");
  const char *provider = management_json_string(v, "provider");
  const char *name = management_json_string(v, "account_name");
  const char *remark = management_json_string(v, "remark");
  const cJSON *deleted = cJSON_GetObjectItemCaseSensitive(v, "deleted");
  const cJSON *enabled = cJSON_GetObjectItemCaseSensitive(v, "enabled");
  const cJSON *deploy = cJSON_GetObjectItemCaseSensitive(v, "deploy_enabled");
  bool is_deleted = cJSON_IsTrue(deleted);
  bool is_enabled = cJSON_IsTrue(enabled);
  bool deploy_disabled = cJSON_IsFalse(deploy);
  snprintf(a->id, sizeof(a->id), "%s", id);
  a->revision = rev;
  a->present = !is_deleted;
  a->enabled = a->present && is_enabled;
  a->deploy_enabled = !deploy_disabled;
  snprintf(a->provider, sizeof(a->provider), "%s", provider);
  snprintf(a->account_name, sizeof(a->account_name), "%s", name);
  const cJSON *display_item = cJSON_GetObjectItemCaseSensitive(v, "device_display_name");
  a->has_device_display_name = cJSON_IsString(display_item);
  if (a->has_device_display_name)
  {
    snprintf(a->device_display_name, sizeof(a->device_display_name), "%s", display_item->valuestring);
  }
  snprintf(a->remark, sizeof(a->remark), "%s", remark);
}
const char *management_account_display_name(const management_account_t *account)
{
  if (account->has_device_display_name)
  {
    return account->device_display_name;
  }
  return account->account_name;
}
const char *management_account_display_remark(const management_account_t *account)
{
  int same_name = strcmp(account->remark, account->account_name);
  if (account->has_device_display_name && same_name == 0)
  {
    return account->device_display_name;
  }
  return account->remark;
}
static bool account_slot_resolved(unsigned slot)
{
  return s_account_slots[slot] == ACCOUNT_SLOT_RESOLVED;
}

static bool account_slot_pending(unsigned slot)
{
  account_slot_state_t state = s_account_slots[slot];
  return state == ACCOUNT_SLOT_PENDING || state == ACCOUNT_SLOT_RESETTING;
}

static const char *account_directory_error(void)
{
  bool incomplete = false;
  for (unsigned slot = 0; slot < s_account_limit; slot++)
  {
    if (s_account_slots[slot] == ACCOUNT_SLOT_CORRUPT)
    {
      return "RECORD_CORRUPT";
    }
    bool pending = account_slot_pending(slot);
    incomplete = incomplete || pending;
  }
  return incomplete ? "STORAGE_READ_FAILED" : NULL;
}

static bool account_read_due(int64_t now)
{
  for (unsigned slot = 0; slot < s_account_limit; slot++)
  {
    bool pending = account_slot_pending(slot);
    if (pending && now >= s_account_retry_at[slot])
    {
      return true;
    }
  }
  return false;
}

static void begin_account_reset(unsigned slot)
{
  s_account_slots[slot] = ACCOUNT_SLOT_RESETTING;
  s_home_order_dirty = true;
  ++s_account_list_revision;
  query_account_changed(slot, false, NULL, false);
  card_capture_forget(slot);
  invalidate_layout(slot, true);
}

/* The caller holds the management lock and a mounted configuration lease. */
static void load_account(unsigned slot)
{
  bool pending = account_slot_pending(slot);
  if (!pending)
  {
    return;
  }
  int64_t now = esp_timer_get_time();
  if (now < s_account_retry_at[slot])
  {
    return;
  }
  s_account_retry_at[slot] = now + 250000;
  record_read_status_t status = RECORD_MISSING;
  cJSON *record = management_record_store_read_checked(slot, MANAGEMENT_RECORD_ACCOUNT, &status);
  const cJSON *value = cJSON_GetObjectItemCaseSensitive(record, "value");
  const cJSON *revision_item = cJSON_GetObjectItemCaseSensitive(record, "revision");
  uint32_t revision = revision_item ? (uint32_t)revision_item->valuedouble : 0;
  management_account_t *previous = &s_accounts[slot];
  bool resetting = s_account_slots[slot] == ACCOUNT_SLOT_RESETTING;
  if (status == RECORD_MISSING)
  {
    /* The named slots are shared by historical fixed-provider records and modern
     * accounts. Their payload files alone cannot establish an account identity. */
    status = management_record_store_probe_account_data(slot);
  }
  if (status == RECORD_READ_FAILED)
  {
    cJSON_Delete(record);
    return;
  }
  if (previous->present && !resetting && record)
  {
    const char *id = management_json_string(value, "id");
    const char *provider = management_json_string(value, "provider");
    const cJSON *deleted = cJSON_GetObjectItemCaseSensitive(value, "deleted");
    int same_id = strcmp(previous->id, id);
    int same_provider = strcmp(previous->provider, provider);
    bool tombstone = cJSON_IsTrue(deleted);
    if (same_id != 0 || same_provider != 0 || tombstone || revision < previous->revision)
    {
      begin_account_reset(slot);
      resetting = true;
    }
  }
  else if (previous->present && !resetting && status != RECORD_VALID)
  {
    begin_account_reset(slot);
    resetting = true;
  }
  if (resetting)
  {
    /* A job already running for the old identity may still have a result. */
    bool forgotten = query_forget(slot);
    if (!forgotten)
    {
      cJSON_Delete(record);
      return;
    }
  }
  if (record)
  {
    record_read_status_t bundle_status = RECORD_MISSING;
    cJSON *bundle = management_record_store_read_checked(slot, MANAGEMENT_RECORD_BUNDLE, &bundle_status);
    if (bundle_status == RECORD_READ_FAILED)
    {
      cJSON_Delete(bundle);
      cJSON_Delete(record);
      return;
    }
    const cJSON *active = cJSON_GetObjectItemCaseSensitive(bundle, "value");
    account_decode(slot, value, revision);
    bool snapshot_only = snapshot_bundle(active);
    previous->snapshot_only = snapshot_only;
    cJSON_Delete(bundle);
  }
  else if (status != RECORD_VALID)
  {
    if (previous->present)
    {
      ++s_account_list_revision;
    }
    memset(previous, 0, sizeof(*previous));
    s_home_order_dirty = true;
  }
  s_account_slots[slot] = status == RECORD_CORRUPT ? ACCOUNT_SLOT_CORRUPT : ACCOUNT_SLOT_RESOLVED;
  cJSON_Delete(record);
  const char *account_id = previous->present ? previous->id : NULL;
  query_account_changed(slot, previous->enabled, account_id, previous->snapshot_only);
}

static void load_accounts(void)
{
  for (unsigned slot = 0; slot < s_account_limit; slot++)
  {
    load_account(slot);
  }
}

/* Revalidate the slot on disk before an update, deletion or reuse. */
static const char *account_slot_write_error(unsigned slot)
{
  const management_account_t *expected = &s_accounts[slot];
  record_read_status_t status = RECORD_MISSING;
  cJSON *record = management_record_store_read_checked(slot, MANAGEMENT_RECORD_ACCOUNT, &status);
  bool matches = false;
  if (status == RECORD_VALID)
  {
    const cJSON *revision = cJSON_GetObjectItemCaseSensitive(record, "revision");
    const cJSON *value = cJSON_GetObjectItemCaseSensitive(record, "value");
    const cJSON *deleted = cJSON_GetObjectItemCaseSensitive(value, "deleted");
    bool tombstone = cJSON_IsTrue(deleted);
    const char *id = management_json_string(value, "id");
    int same_id = strcmp(id, expected->id);
    matches = tombstone != expected->present && same_id == 0 && revision->valuedouble == expected->revision;
    if (matches && expected->present)
    {
      const char *provider = management_json_string(value, "provider");
      int same_provider = strcmp(provider, expected->provider);
      matches = same_provider == 0;
    }
  }
  else if (status == RECORD_MISSING)
  {
    status = management_record_store_probe_account_data(slot);
    matches = expected->revision == 0 && status == RECORD_MISSING;
  }
  cJSON_Delete(record);
  if (matches)
  {
    return NULL;
  }
  s_account_slots[slot] = ACCOUNT_SLOT_PENDING;
  s_account_retry_at[slot] = 0;
  ++s_account_list_revision;
  const char *error = management_record_read_error(status);
  return error ? error : "REVISION_CONFLICT";
}

static int account_lookup(const char *id, bool display_only)
{
  for (unsigned slot = 0; slot < s_account_limit; slot++)
  {
    bool eligible = display_only ? s_account_slots[slot] != ACCOUNT_SLOT_RESETTING :
                                  s_account_slots[slot] == ACCOUNT_SLOT_RESOLVED;
    if (!eligible || !s_accounts[slot].present)
    {
      continue;
    }
    int same_id = strcmp(id, s_accounts[slot].id);
    if (same_id == 0)
    {
      return (int)slot;
    }
  }
  return -1;
}

/* Exact-ID commands need every slot scanned only when the ID is not known. */
static int lookup_command_account(const cJSON *request)
{
  const char *id = management_json_string(request, "id");
  int slot = account_lookup(id, false);
  if (slot < 0 && *id)
  {
    int64_t now = esp_timer_get_time();
    bool due = account_read_due(now);
    if (due)
    {
      esp_err_t volume = device_storage_config_begin(2500);
      if (volume == ESP_OK)
      {
        load_accounts();
        device_storage_config_end();
        slot = account_lookup(id, false);
      }
    }
  }
  return slot;
}
static cJSON *account_json(unsigned slot)
{
  const management_account_t *a = &s_accounts[slot];
  cJSON *o = cJSON_CreateObject();
  cJSON *id = cJSON_AddStringToObject(o, "id", a->id);
  cJSON *provider = cJSON_AddStringToObject(o, "provider", a->provider);
  cJSON *name = cJSON_AddStringToObject(o, "account_name", a->account_name);
  cJSON *remark = cJSON_AddStringToObject(o, "remark", a->remark);
  cJSON *display_field = NULL;
  if (a->has_device_display_name)
  {
    display_field = cJSON_AddStringToObject(o, "device_display_name", a->device_display_name);
  }
  cJSON *enabled = cJSON_AddBoolToObject(o, "enabled", a->enabled);
  cJSON *revision = cJSON_AddNumberToObject(o, "revision", a->revision);
  cJSON *deploy_enabled = cJSON_AddBoolToObject(o, "deploy_enabled", a->deploy_enabled);
  cJSON *slot_field = cJSON_AddNumberToObject(o, "slot", slot);
  if (a->snapshot_only)
  {
    cJSON *snapshot = cJSON_AddBoolToObject(o, "snapshot_only", true);
    if (!snapshot)
    {
      cJSON_Delete(o);
      return NULL;
    }
  }
  if (!id || !provider || !name || !remark || (a->has_device_display_name && !display_field) ||
      !enabled || !revision || !deploy_enabled || !slot_field)
  {
    cJSON_Delete(o);
    return NULL;
  }
  return o;
}

static bool page_number(const cJSON *field, uint32_t max, uint32_t *value)
{
  bool number = cJSON_IsNumber(field);
  if (!number || !(field->valuedouble >= 0 && field->valuedouble <= max))
  {
    return false;
  }
  uint32_t integral = (uint32_t)field->valuedouble;
  if (integral != field->valuedouble)
  {
    return false;
  }
  *value = integral;
  return true;
}

/* Sixteen records fit within the frame even when all bounded strings require escaping. */
enum { ACCOUNT_LIST_PAGE_MAX = 16 };

static cJSON *build_account_list(const cJSON *request, const char **error, bool *paged)
{
  const cJSON *offset_field = cJSON_GetObjectItemCaseSensitive(request, "offset");
  const cJSON *limit_field = cJSON_GetObjectItemCaseSensitive(request, "limit");
  const cJSON *revision_field = cJSON_GetObjectItemCaseSensitive(request, "revision");
  *paged = offset_field || limit_field || revision_field;

  uint32_t offset = 0, limit = *paged ? ACCOUNT_LIST_PAGE_MAX : s_account_limit, revision = 0;
  bool offset_ok = !offset_field;
  bool limit_ok = !limit_field;
  bool revision_ok = !revision_field;
  if (offset_field)
  {
    offset_ok = page_number(offset_field, s_account_limit, &offset);
  }
  if (limit_field)
  {
    limit_ok = page_number(limit_field, ACCOUNT_LIST_PAGE_MAX, &limit);
  }
  if (revision_field)
  {
    revision_ok = page_number(revision_field, UINT32_MAX, &revision);
  }
  if (!offset_ok || !limit_ok || !revision_ok || limit == 0 || (offset != 0 && !revision_field))
  {
    *error = "INVALID_PAGE";
    return NULL;
  }
  if (revision_field && revision != s_account_list_revision)
  {
    *error = "REVISION_CONFLICT";
    return NULL;
  }
  unsigned total = 0;
  for (unsigned slot = 0; slot < s_account_limit; slot++)
  {
    if (s_accounts[slot].present)
    {
      ++total;
    }
  }
  if (offset > total)
  {
    *error = "INVALID_PAGE";
    return NULL;
  }

  cJSON *result = cJSON_CreateObject();
  cJSON *list = cJSON_AddArrayToObject(result, "accounts");
  cJSON *max_enabled = cJSON_AddNumberToObject(result, "max_enabled", s_account_limit);
  bool complete = list && max_enabled;
  unsigned next_offset = offset + limit;
  if (*paged)
  {
    cJSON *result_total = cJSON_AddNumberToObject(result, "total", total);
    cJSON *result_offset = cJSON_AddNumberToObject(result, "offset", offset);
    cJSON *result_revision = cJSON_AddNumberToObject(result, "revision", s_account_list_revision);
    cJSON *next = NULL;
    if (next_offset < total)
    {
      next = cJSON_AddNumberToObject(result, "next_offset", next_offset);
    }
    else
    {
      next = cJSON_AddNullToObject(result, "next_offset");
    }
    complete = complete && result_total && result_offset && result_revision && next;
  }
  unsigned index = 0;
  for (unsigned slot = 0; slot < s_account_limit && complete && index < next_offset; slot++)
  {
    if (!s_accounts[slot].present)
    {
      continue;
    }
    if (index >= offset)
    {
      cJSON *item = account_json(slot);
      complete = cJSON_AddItemToArray(list, item);
      if (!complete)
      {
        cJSON_Delete(item);
      }
    }
    ++index;
  }
  if (!complete)
  {
    cJSON_Delete(result);
    *error = "OUT_OF_MEMORY";
    return NULL;
  }
  return result;
}

static uint32_t config_wait_remaining(int64_t started, uint32_t timeout_ms)
{
  if (timeout_ms == 0)
  {
    return 0;
  }
  int64_t now = esp_timer_get_time();
  int64_t remaining_us = (int64_t)timeout_ms * 1000 - (now - started);
  uint32_t remaining_ms = remaining_us > 0 ? (uint32_t)(remaining_us / 1000) : 0;
  return remaining_ms;
}

static bool copy_account(unsigned slot, management_account_t *out, uint32_t timeout_ms)
{
  if (slot >= s_account_limit || !out || !s_lock)
  {
    return false;
  }
  int locked = xSemaphoreTake(s_lock, pdMS_TO_TICKS(timeout_ms));
  if (locked != pdTRUE)
  {
    return false;
  }
  bool pending = account_slot_pending(slot);
  int64_t now = esp_timer_get_time();
  if (pending && now >= s_account_retry_at[slot])
  {
    esp_err_t volume = device_storage_config_begin(timeout_ms);
    if (volume == ESP_OK)
    {
      load_account(slot);
      device_storage_config_end();
    }
  }
  bool loaded = account_slot_resolved(slot);
  if (loaded)
  {
    *out = s_accounts[slot];
  }
  xSemaphoreGive(s_lock);
  return loaded;
}

bool management_account(unsigned slot, management_account_t *out)
{
  bool loaded = copy_account(slot, out, 0);
  bool present = loaded && out->present;
  return present;
}

bool management_query_account(unsigned slot, management_account_t *out)
{
  bool loaded = copy_account(slot, out, 2500);
  return loaded;
}
static void invalidate_layout(unsigned account, bool discard)
{
  s_layout_loaded[account] = false;
  s_layout_retry_at[account] = 0;
  if (discard)
  {
    memset(&s_layouts[account], 0, sizeof(s_layouts[account]));
  }
}

static void cache_layout(unsigned account, const cJSON *value, uint32_t revision)
{
  card_pair_t *pair = &s_layouts[account];
  const cJSON *side = cJSON_GetObjectItemCaseSensitive(value, "side");
  const cJSON *stack = cJSON_GetObjectItemCaseSensitive(value, "stack");
  bool side_valid = card_layout_parse_device(side, false, &pair->side);
  bool stack_valid = card_layout_parse_device(stack, true, &pair->stack);
  if (side_valid)
  {
    pair->side.revision = revision;
  }
  if (stack_valid)
  {
    pair->stack.revision = revision;
  }
  s_layout_loaded[account] = true;
  s_layout_retry_at[account] = 0;
}

static cJSON *migrate_card_canvas(const cJSON *source, bool stacked)
{
  cJSON *layout = cJSON_Duplicate(source, true);
  if (!layout)
  {
    return NULL;
  }
  cJSON *width = cJSON_GetObjectItemCaseSensitive(layout, "width");
  cJSON *height = cJSON_GetObjectItemCaseSensitive(layout, "height");
  int old_width = width->valueint;
  int old_height = height->valueint;
  int new_width = stacked ? AQM_CARD_WIDE_WIDTH : AQM_CARD_NARROW_WIDTH;
  int new_height = stacked ? AQM_CARD_WIDE_HEIGHT : AQM_CARD_NARROW_HEIGHT;
  cJSON_SetNumberValue(width, new_width);
  cJSON_SetNumberValue(height, new_height);
  cJSON_DeleteItemFromObjectCaseSensitive(layout, "schema");
  cJSON *schema = cJSON_AddStringToObject(layout, "schema", AQM_CARD_DEVICE_SCHEMA);
  if (!schema)
  {
    cJSON_Delete(layout);
    return NULL;
  }
  cJSON *widgets = cJSON_GetObjectItemCaseSensitive(layout, "widgets");
  for (cJSON *widget = widgets->child; widget; widget = widget->next)
  {
    cJSON *x = cJSON_GetObjectItemCaseSensitive(widget, "x");
    cJSON *y = cJSON_GetObjectItemCaseSensitive(widget, "y");
    cJSON *w = cJSON_GetObjectItemCaseSensitive(widget, "width");
    cJSON *h = cJSON_GetObjectItemCaseSensitive(widget, "height");
    int left = x->valueint * new_width / old_width;
    int right = ((x->valueint + w->valueint) * new_width + old_width - 1) / old_width;
    int top = y->valueint * new_height / old_height;
    int bottom = ((y->valueint + h->valueint) * new_height + old_height - 1) / old_height;
    cJSON_SetNumberValue(x, left);
    cJSON_SetNumberValue(y, top);
    cJSON_SetNumberValue(w, right - left);
    cJSON_SetNumberValue(h, bottom - top);
  }
  return layout;
}

static bool save_migrated_layouts(unsigned account, const cJSON *first, const cJSON *second)
{
  const cJSON *side = first ? first : second;
  const cJSON *stack = side;
  if (first && second)
  {
    const cJSON *first_width = cJSON_GetObjectItemCaseSensitive(first, "width");
    const cJSON *second_width = cJSON_GetObjectItemCaseSensitive(second, "width");
    bool first_wide = first_width->valueint >= AQM_CARD_LEGACY_WIDE_WIDTH;
    bool second_wide = second_width->valueint >= AQM_CARD_LEGACY_WIDE_WIDTH;
    if (first_wide != second_wide)
    {
      side = first_wide ? second : first;
      stack = first_wide ? first : second;
    }
  }
  cJSON *pair = cJSON_CreateObject();
  cJSON *schema = cJSON_AddStringToObject(pair, "schema", "aqm.layouts/v1");
  cJSON *scaled_side = migrate_card_canvas(side, false);
  cJSON *scaled_stack = migrate_card_canvas(stack, true);
  bool attached_side = cJSON_AddItemToObject(pair, "side", scaled_side);
  bool attached_stack = cJSON_AddItemToObject(pair, "stack", scaled_stack);
  if (!attached_side)
  {
    cJSON_Delete(scaled_side);
  }
  if (!attached_stack)
  {
    cJSON_Delete(scaled_stack);
  }
  bool saved = false;
  if (schema && attached_side && attached_stack)
  {
    bool valid = management_record_value_valid(MANAGEMENT_RECORD_CARDS, pair);
    if (valid)
    {
      saved = management_record_store_save(account, MANAGEMENT_RECORD_CARDS, 1, pair);
    }
  }
  cJSON_Delete(pair);
  return saved;
}

static cJSON *read_cards(unsigned account, record_read_status_t *status)
{
  cJSON *pair = management_record_store_read_checked(account, MANAGEMENT_RECORD_CARDS, status);
  if (*status != RECORD_MISSING)
  {
    return pair;
  }
  record_read_status_t layout_status = RECORD_MISSING;
  record_read_status_t bundle_status = RECORD_MISSING;
  cJSON *legacy_layout = management_record_store_read_checked(account, 0, &layout_status);
  cJSON *active_bundle = management_record_store_read_checked(account, 3, &bundle_status);
  if (layout_status == RECORD_READ_FAILED || bundle_status == RECORD_READ_FAILED)
  {
    *status = RECORD_READ_FAILED;
  }
  else
  {
    const cJSON *first = cJSON_GetObjectItemCaseSensitive(legacy_layout, "value");
    const cJSON *bundle = cJSON_GetObjectItemCaseSensitive(active_bundle, "value");
    const cJSON *bundled_layout = cJSON_GetObjectItemCaseSensitive(bundle, "layout");
    bool read_failed = false;
    bool valid_bundled = false;
    if (bundled_layout)
    {
      valid_bundled = management_record_value_validate(0, bundled_layout, &read_failed);
    }
    if (read_failed)
    {
      *status = RECORD_READ_FAILED;
    }
    else if (first || valid_bundled)
    {
      const cJSON *second = valid_bundled ? bundled_layout : NULL;
      bool migrated = save_migrated_layouts(account, first, second);
      if (migrated)
      {
        pair = management_record_store_read_checked(account, MANAGEMENT_RECORD_CARDS, status);
      }
      else
      {
        *status = RECORD_READ_FAILED;
      }
    }
  }
  cJSON_Delete(legacy_layout);
  cJSON_Delete(active_bundle);
  return pair;
}

static void load_layout(unsigned account)
{
  int64_t now = esp_timer_get_time();
  if (s_layout_loaded[account] || now < s_layout_retry_at[account])
  {
    return;
  }
  s_layout_retry_at[account] = now + 250000;
  esp_err_t volume = device_storage_config_begin(0);
  if (volume != ESP_OK)
  {
    return;
  }
  load_account(account);
  bool known = account_slot_resolved(account);
  if (!known)
  {
    device_storage_config_end();
    return;
  }
  record_read_status_t status = RECORD_MISSING;
  cJSON *record = NULL;
  if (s_accounts[account].present)
  {
    record = read_cards(account, &status);
  }
  /* A transient failure must keep the previous layout and permit another read. */
  if (record)
  {
    const cJSON *value = cJSON_GetObjectItemCaseSensitive(record, "value");
    const cJSON *revision = cJSON_GetObjectItemCaseSensitive(record, "revision");
    cache_layout(account, value, (uint32_t)revision->valuedouble);
  }
  else if (status == RECORD_MISSING)
  {
    memset(&s_layouts[account], 0, sizeof(s_layouts[account]));
    s_layout_loaded[account] = true;
  }
  else if (status == RECORD_CORRUPT)
  {
    s_layout_loaded[account] = true;
  }
  cJSON_Delete(record);
  device_storage_config_end();
}
void management_card_layout(unsigned account, bool stacked, card_layout_t *out)
{
  if (account >= s_account_limit || !s_lock)
  {
    return;
  }
  BaseType_t locked = xSemaphoreTake(s_lock, 0);
  if (locked != pdTRUE)
  {
    return; /* Keep the prior UI snapshot during a write. */
  }
  load_layout(account);
  *out = stacked ? s_layouts[account].stack : s_layouts[account].side;
  xSemaphoreGive(s_lock);
}

bool management_card_layout_read(unsigned account, bool stacked, card_layout_t *out)
{
  if (account >= s_account_limit || !out || !s_lock)
  {
    return false;
  }
  BaseType_t locked = xSemaphoreTake(s_lock, 0);
  if (locked != pdTRUE)
  {
    return false;
  }
  load_layout(account);
  bool loaded = s_layout_loaded[account];
  if (loaded)
  {
    *out = stacked ? s_layouts[account].stack : s_layouts[account].side;
  }
  xSemaphoreGive(s_lock);
  return loaded;
}

static char *reply(cJSON *result, const char *error)
{
  cJSON *o = cJSON_CreateObject();
  cJSON *ok = cJSON_AddBoolToObject(o, "ok", !error);
  bool attached = false;
  if (error)
  {
    cJSON *field = cJSON_AddStringToObject(o, "error", error);
    attached = field != NULL;
  }
  else
  {
    if (!result)
    {
      result = cJSON_CreateObject();
    }
    attached = cJSON_AddItemToObject(o, "result", result);
    if (attached)
    {
      result = NULL;
    }
  }
  char *bytes = NULL;
  if (ok && attached)
  {
    bytes = cJSON_PrintUnformatted(o);
  }
  cJSON_Delete(o);
  cJSON_Delete(result);
  return bytes;
}
static void bound_query_result(cJSON *result) {
  /* Keep all quota metrics. Optional debug evidence and the separately
   * retrievable layout must not make an otherwise valid query unreachable. */
  char *encoded=cJSON_PrintUnformatted(result);
  bool oversized=encoded&&strlen(encoded)>AQM_MESSAGE_MAX-128;free(encoded);
  if(oversized&&cJSON_GetObjectItemCaseSensitive(result,"evidence")) {
    cJSON_DeleteItemFromObject(result,"evidence");
    cJSON_DeleteItemFromObject(result,"evidence_error");
    cJSON_AddStringToObject(result,"evidence_error","RESPONSE_LIMIT");
    encoded=cJSON_PrintUnformatted(result);oversized=encoded&&strlen(encoded)>AQM_MESSAGE_MAX-128;free(encoded);
  }
  if(oversized&&cJSON_GetObjectItemCaseSensitive(result,"layout")) {
    cJSON_DeleteItemFromObject(result,"layout");cJSON_AddBoolToObject(result,"layout_omitted",true);
  }
}

static void refresh_query_account_metadata(cJSON *report, const management_account_t *account)
{
  cJSON *meta = cJSON_GetObjectItemCaseSensitive(report, "account");
  if (!meta)
  {
    return;
  }
  const char *name = management_account_display_name(account);
  const char *remark = management_account_display_remark(account);
  const char *meta_keys[] = {"account_name", "remark"};
  const char *meta_values[] = {name, remark};
  for (size_t i = 0; i < sizeof(meta_keys) / sizeof(meta_keys[0]); i++)
  {
    cJSON_DeleteItemFromObjectCaseSensitive(meta, meta_keys[i]);
    cJSON *field = cJSON_AddStringToObject(meta, meta_keys[i], meta_values[i]);
    (void)field;
  }
  cJSON_DeleteItemFromObjectCaseSensitive(meta, "enabled");
  cJSON_DeleteItemFromObjectCaseSensitive(meta, "revision");
  cJSON *enabled = cJSON_AddBoolToObject(meta, "enabled", account->enabled);
  cJSON *record_revision = cJSON_AddNumberToObject(meta, "revision", account->revision);
  (void)enabled;
  (void)record_revision;

  cJSON *data = cJSON_GetObjectItemCaseSensitive(report, "data");
  if (data)
  {
    cJSON_DeleteItemFromObjectCaseSensitive(data, "account");
    cJSON *copy = cJSON_Duplicate(meta, true);
    bool attached = cJSON_AddItemToObject(data, "account", copy);
    if (!attached)
    {
      cJSON_Delete(copy);
    }
    const char *data_keys[] = {"name", "account_name", "remark"};
    const char *data_values[] = {name, name, remark};
    for (size_t i = 0; i < sizeof(data_keys) / sizeof(data_keys[0]); i++)
    {
      cJSON_DeleteItemFromObjectCaseSensitive(data, data_keys[i]);
      cJSON *field = cJSON_AddStringToObject(data, data_keys[i], data_values[i]);
      (void)field;
    }
  }
}
static cJSON *hello(void)
{
  cJSON *o = cJSON_CreateObject();
  ota_service_add_identity(o);
  cJSON *ota=cJSON_AddObjectToObject(o,"ota");
  ota_service_add_identity(ota);
  cJSON_AddStringToObject(o, "device_id", s_id);
  cJSON_AddStringToObject(o, "firmware", esp_app_get_description()->version);
  cJSON_AddNumberToObject(o, "protocol", 3);
  cJSON *cap = cJSON_AddObjectToObject(o, "capabilities");
  cJSON_AddBoolToObject(cap, "records", true);
  cJSON_AddBoolToObject(cap, "card_layout", true);
  cJSON_AddBoolToObject(cap, "card_layout_v3", true);
  cJSON_AddBoolToObject(cap, "large_card_layout", true);
  cJSON_AddBoolToObject(cap, "kimi_providers", true);
  cJSON_AddBoolToObject(cap, "glm_coding_plan", true);
  cJSON_AddBoolToObject(cap, "openai_org_usage", true);
  cJSON_AddBoolToObject(cap, "card_date_time", true);
  cJSON_AddBoolToObject(cap, "card_date_time_colon", true);
  cJSON_AddBoolToObject(cap, "query_runtime", true);
  cJSON_AddBoolToObject(cap, "json_select", true);
  cJSON_AddBoolToObject(cap, "oauth_refresh", true);
  cJSON_AddBoolToObject(cap, "wifi_management", true);
  cJSON *query_proxy = cJSON_AddBoolToObject(cap, "query_proxy", true);
  (void)query_proxy;
  cJSON_AddBoolToObject(cap, "wifi_provisioning_hid", true);
  cJSON_AddBoolToObject(cap, "atomic_bundle", true);
  cJSON_AddBoolToObject(cap, "credential_copy_static", true);
  cJSON_AddBoolToObject(cap, "deferred_bundle_activation", true);
  cJSON_AddBoolToObject(cap, "msc", false);
  cJSON_AddBoolToObject(cap, "account_registry", true);
  cJSON *pager = cJSON_AddBoolToObject(cap, "account_list_paged", true);
  (void)pager;
  cJSON *snapshots = cJSON_AddBoolToObject(cap, "quota_snapshots", true);
  cJSON *providers = cJSON_AddBoolToObject(cap, "extended_providers", true);
  (void)snapshots;
  (void)providers;
  cJSON *privacy_capability = cJSON_AddBoolToObject(cap, "account_display_privacy", true);
  (void)privacy_capability;
  cJSON_AddBoolToObject(cap, "credential_transfer", true);
  cJSON_AddBoolToObject(cap, "credential_access", true);
  cJSON_AddBoolToObject(cap, "credential_backup", true);
  cJSON_AddBoolToObject(cap, "credential_reclaim", true);
  cJSON_AddBoolToObject(cap, "display_settings", true);
  cJSON_AddBoolToObject(cap, "dual_card_layout", true);
  cJSON_AddBoolToObject(cap, "card_metric_visibility", true);
  cJSON_AddBoolToObject(cap, "storage_repair_job", true);
#ifdef ESP_PLATFORM
  cJSON_AddBoolToObject(cap, "desktop_session", true);
#endif
  cJSON_AddBoolToObject(cap, "app_ota", true);
  cJSON_AddNumberToObject(o, "max_accounts", s_account_limit);
  cJSON_AddNumberToObject(o, "max_metrics", 32);
  cJSON_AddNumberToObject(o, "runtime_abi", 2);
  cJSON_AddNumberToObject(o, "max_message", AQM_MESSAGE_MAX);
  return o;
}

static const char *activate_deferred(unsigned id, uint32_t revision,
                                     const cJSON *candidate, const cJSON *credentials)
{
  const char *api_key = management_json_string(credentials, "api_key");
  const char *access_token = management_json_string(credentials, "access_token");
  const char *refresh_token = management_json_string(credentials, "refresh_token");
  bool snapshot = snapshot_bundle(candidate);
  if (snapshot && credentials)
  {
    return "SNAPSHOT_CREDENTIAL_CONFLICT";
  }
  if (!snapshot && !*api_key && !*access_token && !*refresh_token)
  {
    return "CONFIG_OR_AUTH_MISSING";
  }
  if (revision >= 2147483645)
  {
    return "STORAGE_WRITE_FAILED";
  }
  if (revision)
  {
    /* Retire any embedded layout before the old active bundle is replaced. */
    record_read_status_t cards_status = RECORD_MISSING;
    cJSON *cards = read_cards(id, &cards_status);
    cJSON_Delete(cards);
    if (cards_status == RECORD_READ_FAILED)
    {
      return "STORAGE_READ_FAILED";
    }
  }
  bool reserved = query_offline_activation_begin(id);
  if (!reserved)
  {
    return "QUERY_BUSY";
  }
  uint32_t next_revision = revision + 1;
  bool committed = management_record_store_save(id, 3, next_revision, candidate);
  if (!committed)
  {
    query_offline_activation_finish(id, 0);
    return "STORAGE_WRITE_FAILED";
  }
  card_capture_forget(id);
  management_account_t *account = &s_accounts[id];
  if (account->snapshot_only != snapshot)
  {
    account->snapshot_only = snapshot;
    ++s_account_list_revision;
    query_account_changed(id, account->enabled, account->id, snapshot);
  }
  query_offline_activation_finish(id, next_revision);
  return NULL;
}

static void config_repair_complete(esp_err_t result)
{
  if (result == ESP_OK)
  {
    BaseType_t locked = xSemaphoreTake(s_lock, portMAX_DELAY);
    if (locked == pdTRUE)
    {
      for (unsigned slot = 0; slot < s_account_limit; slot++)
      {
        if (s_account_slots[slot] != ACCOUNT_SLOT_RESETTING)
        {
          s_account_slots[slot] = ACCOUNT_SLOT_PENDING;
        }
        s_account_retry_at[slot] = 0;
        invalidate_layout(slot, false);
      }
      s_display_preferences.loaded = false;
      s_display_preferences_retry_at = 0;
      xSemaphoreGive(s_lock);
    }
  }
  ota_service_power_release();
}

static cJSON *config_repair_command(const char *op, const cJSON *request, bool physical,
                                    const char **error)
{
  if (!physical)
  {
    *error = "USB_REQUIRED";
    return NULL;
  }
  device_config_state_t storage = device_storage_config_state();
  if (storage == DEVICE_CONFIG_RESTART_REQUIRED)
  {
    *error = "STORAGE_RESTART_REQUIRED";
    return NULL;
  }
  int read_status = strcmp(op, "storage.repair.status");
  int start_job = strcmp(op, "storage.repair.start");
  if (read_status != 0 && start_job != 0)
  {
    *error = "STORAGE_ASYNC_CLIENT_REQUIRED";
    return NULL;
  }
  if (start_job == 0)
  {
    const char *confirmation = management_json_string(request, "confirmation");
    int matches = strcmp(confirmation, s_id);
    if (matches != 0)
    {
      *error = "CONFIRM_DEVICE_ID";
      return NULL;
    }
    const cJSON *job_value = cJSON_GetObjectItemCaseSensitive(request, "job");
    bool numeric = cJSON_IsNumber(job_value);
    if (!numeric || job_value->valuedouble < 1 || job_value->valuedouble > UINT32_MAX)
    {
      *error = "INVALID_STORAGE_JOB";
      return NULL;
    }
    uint32_t job = (uint32_t)job_value->valuedouble;
    if (job_value->valuedouble != job)
    {
      *error = "INVALID_STORAGE_JOB";
      return NULL;
    }
    const char *mode = management_json_string(request, "mode");
    int rebuild = strcmp(mode, "rebuild");
    int initialize = strcmp(mode, "initialize");
    if (rebuild != 0 && initialize != 0)
    {
      *error = "INVALID_STORAGE_JOB";
      return NULL;
    }
    BaseType_t locked = xSemaphoreTake(s_lock, 0);
    if (locked != pdTRUE)
    {
      *error = "BUSY";
      return NULL;
    }
    device_config_repair_t current = device_storage_config_repair_status();
    if (current.job != job)
    {
      if (current.running)
      {
        *error = "STORAGE_REPAIR_BUSY";
      }
      else
      {
        bool reserved = ota_service_power_acquire();
        if (!reserved)
        {
          *error = "STORAGE_REPAIR_BUSY";
        }
        else
        {
          esp_err_t started = device_storage_config_repair_start(job, rebuild == 0, config_repair_complete);
          if (started != ESP_OK)
          {
            ota_service_power_release();
            *error = "STORAGE_REPAIR_NOT_STARTED";
          }
          else if (rebuild == 0)
          {
            /* Rebuilding can erase the old identity even if mounting fails. */
            for (unsigned slot = 0; slot < s_account_limit; slot++)
            {
              if (s_accounts[slot].present)
              {
                begin_account_reset(slot);
              }
              else
              {
                s_account_slots[slot] = ACCOUNT_SLOT_PENDING;
                invalidate_layout(slot, true);
              }
              s_account_retry_at[slot] = 0;
            }
            memset(&s_display_preferences, 0, sizeof(s_display_preferences));
            s_display_preferences_retry_at = 0;
            s_home_order_dirty = true;
          }
        }
      }
    }
    xSemaphoreGive(s_lock);
    if (*error)
    {
      return NULL;
    }
  }
  device_config_repair_t repair = device_storage_config_repair_status();
  storage = device_storage_config_state();
  if (storage == DEVICE_CONFIG_RESTART_REQUIRED)
  {
    *error = "STORAGE_RESTART_REQUIRED";
    return NULL;
  }
  cJSON *result = cJSON_CreateObject();
  if (!result)
  {
    *error = "OUT_OF_MEMORY";
    return NULL;
  }
  cJSON *job = cJSON_AddNumberToObject(result, "job", repair.job);
  const char *state = repair.job == 0 ? "idle" : repair.running ? "running" :
                      repair.result == ESP_OK ? "succeeded" : "failed";
  cJSON *label = cJSON_AddStringToObject(result, "state", state);
  if (!job || !label)
  {
    cJSON_Delete(result);
    *error = "OUT_OF_MEMORY";
    return NULL;
  }
  return result;
}

static bool add_history_voltage(cJSON *object, const char *name, uint16_t mv)
{
  cJSON *field;
  if (mv)
  {
    field = cJSON_AddNumberToObject(object, name, mv);
  }
  else
  {
    field = cJSON_AddNullToObject(object, name);
  }
  return field != NULL;
}

static bool add_battery_trace(cJSON *result, const char *name, const battery_trace_t *trace)
{
  if (!trace)
  {
    cJSON *empty = cJSON_AddNullToObject(result, name);
    return empty != NULL;
  }
  cJSON *object = cJSON_AddObjectToObject(result, name);
  if (!object)
  {
    return false;
  }
  const battery_run_t *run = &trace->run;
  cJSON *duration = cJSON_AddNumberToObject(object, "duration_seconds", run->seconds);
  bool start = add_history_voltage(object, "start_mv", run->start_mv);
  bool end = add_history_voltage(object, "end_mv", run->end_mv);
  cJSON *samples = cJSON_AddArrayToObject(object, "samples_mv");
  if (!duration || !start || !end || !samples)
  {
    return false;
  }
  for (unsigned i = 0; i < run->count; ++i)
  {
    cJSON *sample;
    if (trace->mv[i])
    {
      sample = cJSON_CreateNumber(trace->mv[i]);
    }
    else
    {
      sample = cJSON_CreateNull();
    }
    bool added = cJSON_AddItemToArray(samples, sample);
    if (!added)
    {
      cJSON_Delete(sample);
      return false;
    }
  }
  return true;
}

static cJSON *power_history(void)
{
  battery_history_t *history = malloc(sizeof(*history));
  if (!history)
  {
    return NULL;
  }
  board_read_battery_history(history);
  cJSON *result = cJSON_CreateObject();
  if (result)
  {
    cJSON *interval = cJSON_AddNumberToObject(result, "interval_seconds", BATTERY_INTERVAL_SECONDS);
    const battery_trace_t *previous = history->previous.run.seconds ? &history->previous : NULL;
    const battery_trace_t *current = history->on_battery ? &history->current : NULL;
    bool previous_added = add_battery_trace(result, "previous", previous);
    bool current_added = add_battery_trace(result, "current", current);
    if (!interval || !previous_added || !current_added)
    {
      cJSON_Delete(result);
      result = NULL;
    }
  }
  free(history);
  return result;
}

static bool uses_config_records(const char *op)
{
  static const char *const prefixes[] = {
    "account.", "display.", "cards.", "card.", "query.", "candidate.", "record.", "credential.", "snapshot."
  };
  for (unsigned i = 0; i < sizeof(prefixes) / sizeof(prefixes[0]); i++)
  {
    size_t length = strlen(prefixes[i]);
    int match = strncmp(op, prefixes[i], length);
    if (match == 0)
    {
      return true;
    }
  }
  int refresh = strcmp(op, "refresh");
  return refresh == 0;
}

static char *dispatch(const char *bytes, bool physical, bool authenticated_lan, uint32_t generation)
{
#ifndef ESP_PLATFORM
  (void)generation;
#endif
  size_t request_length = strlen(bytes);
  bool allocation_failed = false;
  cJSON *q = management_json_parse(bytes, request_length, &allocation_failed);
  if (allocation_failed)
  {
    return NULL;
  }
  cJSON *result = NULL;
  const char *error = NULL;
  bool lease = false;
  bool account_listing = false;
  bool account_paged = false;
  if (!q || !cJSON_IsObject(q)) {
    cJSON_Delete(q);
    return reply(NULL, "INVALID_JSON");
  }
  const char *op = management_json_string(q, "op");
  int access_match = strcmp(op, "credential.access");
  int transfer_match = strcmp(op, "credential.transfer");
  int static_match = strcmp(op, "credential.copy_static");
  int backup_match = strcmp(op, "credential.backup");
  int reclaim_match = strcmp(op, "credential.reclaim");
  int reclaim_commit_match = strcmp(op, "credential.reclaim.commit");
  bool credential_command = access_match == 0 || transfer_match == 0 || static_match == 0 || backup_match == 0 ||
                            reclaim_match == 0 || reclaim_commit_match == 0;
  if (credential_command)
  {
    bool device_matches = request_device_matches(q);
    const char *device_id = management_json_string(q, "device_id");
    if (!physical && !authenticated_lan)
    {
      error = "CREDENTIAL_SECURE_TRANSPORT_REQUIRED";
    }
    else if (!device_matches || (static_match == 0 && !*device_id))
    {
      error = "DEVICE_ID_MISMATCH";
    }
    if (error)
    {
      cJSON_Delete(q);
      char *response = reply(NULL, error);
      return response;
    }
  }
  int snapshot_match = strcmp(op, "snapshot.put");
  bool device_matches = request_device_matches(q);
  const char *target_device = management_json_string(q, "device_id");
  bool secure_target = (physical || authenticated_lan) && device_matches && *target_device;
  if (snapshot_match == 0 && !secure_target)
  {
    cJSON_Delete(q);
    const char *reason = physical || authenticated_lan ? "DEVICE_ID_MISMATCH" : "SNAPSHOT_SECURE_TRANSPORT_REQUIRED";
    char *response = reply(NULL, reason);
    return response;
  }
  int activation_match = strcmp(op, "candidate.activate");
  if (activation_match == 0)
  {
    const cJSON *offline = cJSON_GetObjectItemCaseSensitive(q, "offline");
    const cJSON *deferred = cJSON_GetObjectItemCaseSensitive(q, "deferred");
    bool deferred_requested = cJSON_IsTrue(deferred);
    if (offline || !deferred_requested)
    {
      cJSON_Delete(q);
      char *response = reply(NULL, "INVALID_ACTIVATION_MODE");
      return response;
    }
  }
#ifdef ESP_PLATFORM
  int desktop_connect = strcmp(op, "desktop.connect");
  int desktop_disconnect = strcmp(op, "desktop.disconnect");
  int desktop_presence = strcmp(op, "desktop.presence");
  if (desktop_connect == 0 || desktop_disconnect == 0 || desktop_presence == 0)
  {
    bool matches = request_device_matches(q);
    if (!physical && !authenticated_lan)
    {
      cJSON_Delete(q);
      char *response = reply(NULL, "DESKTOP_SECURE_TRANSPORT_REQUIRED");
      return response;
    }
    if (!matches)
    {
      cJSON_Delete(q);
      char *response = reply(NULL, "DEVICE_ID_MISMATCH");
      return response;
    }
    const char *session_id = management_json_string(q, "session_id");
    desktop_session_result_t session;
    if (desktop_connect == 0)
    {
      session = desktop_session_connect(physical, generation, session_id);
    }
    else if (desktop_disconnect == 0)
    {
      session = desktop_session_disconnect(physical, generation, session_id);
    }
    else
    {
      session = desktop_session_heartbeat(physical, generation, session_id);
    }
    cJSON_Delete(q);
    if (session != DESKTOP_SESSION_OK)
    {
      const char *code = session == DESKTOP_SESSION_INVALID ? "INVALID_DESKTOP_SESSION" : "DESKTOP_SESSION_MISSING";
      char *response = reply(NULL, code);
      return response;
    }
    cJSON *present = cJSON_CreateObject();
    char *response = reply(present, NULL);
    return response;
  }
  int display_spans = strcmp(op, "display.spans");
  if (display_spans == 0)
  {
    if (!physical)
    {
      cJSON_Delete(q);
      char *response = reply(NULL, "USB_REQUIRED");
      return response;
    }
    const cJSON *after = cJSON_GetObjectItemCaseSensitive(q, "after");
    bool numeric = cJSON_IsNumber(after);
    uint32_t cursor = numeric && after->valuedouble >= 0 && after->valuedouble <= UINT32_MAX
                          ? (uint32_t)after->valuedouble : 0;
    st7305_trace_span_t spans[16];
    uint32_t latest;
    unsigned count = st7305_read_trace_spans(cursor, spans, 16, &latest);
    result = cJSON_CreateObject();
    cJSON *rows = cJSON_AddArrayToObject(result, "rows");
    if (!rows)
    {
      cJSON_Delete(q);
      cJSON_Delete(result);
      char *response = reply(NULL, "OUT_OF_MEMORY");
      return response;
    }
    cJSON_AddNumberToObject(result, "latest", latest);
    for (unsigned i = 0; i < count; i++)
    {
      const st7305_trace_span_t *span = &spans[i];
      double values[] = {span->sequence, span->kind, span->start_us, span->duration_us, span->detail};
      cJSON *row = cJSON_CreateDoubleArray(values, sizeof(values) / sizeof(values[0]));
      if (!row)
      {
        break;
      }
      cJSON_AddItemToArray(rows, row);
    }
    cJSON_Delete(q);
    char *response = reply(result, NULL);
    return response;
  }
  int display_trace = strcmp(op, "display.trace");
  if (display_trace == 0)
  {
    if (!physical)
    {
      cJSON_Delete(q);
      char *response = reply(NULL, "USB_REQUIRED");
      return response;
    }
    const cJSON *after = cJSON_GetObjectItemCaseSensitive(q, "after");
    bool numeric = cJSON_IsNumber(after);
    uint32_t cursor = numeric && after->valuedouble >= 0 && after->valuedouble <= UINT32_MAX
                          ? (uint32_t)after->valuedouble : 0;
    st7305_frame_sample_t samples[12];
    unsigned count = st7305_read_frame_samples(cursor, samples, 12);
    st7305_stats_t stats = st7305_stats();
    result = cJSON_CreateObject();
    cJSON *rows = cJSON_AddArrayToObject(result, "rows");
    if (!rows)
    {
      cJSON_Delete(q);
      cJSON_Delete(result);
      char *response = reply(NULL, "OUT_OF_MEMORY");
      return response;
    }
    cJSON_AddNumberToObject(result, "frames", stats.frames);
    cJSON_AddNumberToObject(result, "requested", stats.requested);
    cJSON_AddNumberToObject(result, "duplicates", stats.skipped);
    cJSON_AddNumberToObject(result, "failures", stats.failures);
    cJSON_AddNumberToObject(result, "timeouts", stats.timeouts);
    cJSON_AddNumberToObject(result, "fallback_frames", stats.fallback_frames);
    cJSON_AddNumberToObject(result, "late_te", stats.late_te);
    cJSON_AddNumberToObject(result, "stale_te", stats.stale_te);
    cJSON_AddNumberToObject(result, "te_edges", stats.te_edges);
    cJSON_AddNumberToObject(result, "te_period_us", stats.te_period_us);
    cJSON_AddNumberToObject(result, "spi_khz", stats.actual_spi_khz);
    for (unsigned i = 0; i < count; i++)
    {
      const st7305_frame_sample_t *sample = &samples[i];
      double values[] = {sample->sequence, sample->finished_us, sample->te_edge,
                         sample->request, sample->render_us, sample->pack_us,
                         sample->te_to_spi_us, sample->spi_us, sample->bitmap, sample->epoch,
                         sample->ready_us, sample->pixels, sample->regions};
      cJSON *row = cJSON_CreateDoubleArray(values, sizeof(values) / sizeof(values[0]));
      if (!row)
      {
        break;
      }
      cJSON_AddItemToArray(rows, row);
    }
    cJSON_Delete(q);
    char *response = reply(result, NULL);
    return response;
  }
#endif
  int ota_prefix = strncmp(op, "ota.", 4);
  if (ota_prefix == 0)
  {
    ota_source_t source = {.usb = physical, .generation = physical ? generation : 0};
    result = ota_service_command(q, source, &error);
#ifdef ESP_PLATFORM
    if (!error && (physical || authenticated_lan))
    {
      desktop_session_activity(physical, generation, NULL);
    }
#endif
    cJSON_Delete(q);
    if (!result && !error)
    {
      /* The operation may have committed before its status could be built. */
      return NULL;
    }
    char *response = reply(result, error);
    return response;
  }
  int storage_repair = strncmp(op, "storage.repair.", 15);
  int old_rebuild = strcmp(op, "storage.rebuild");
  int old_initialize = strcmp(op, "storage.initialize");
  if (storage_repair == 0 || old_rebuild == 0 || old_initialize == 0)
  {
    result = config_repair_command(op, q, physical, &error);
    cJSON_Delete(q);
    char *response = reply(result, error);
    return response;
  }
  int proxy_get = strcmp(op, "proxy.get");
  int proxy_put = strcmp(op, "proxy.put");
  int proxy_reset = strcmp(op, "proxy.reset");
  if (proxy_get == 0 || proxy_put == 0 || proxy_reset == 0)
  {
    bool reset = proxy_reset == 0;
    device_proxy_operation_t operation = reset ? DEVICE_PROXY_RESET
                                               : proxy_put == 0 ? DEVICE_PROXY_WRITE : DEVICE_PROXY_READ;
    bool matches = request_device_matches(q);
    const char *claimed_device = management_json_string(q, "device_id");
    bool ota_busy = ota_service_busy();
    if (!physical && !authenticated_lan)
    {
      error = "PROXY_SECURE_TRANSPORT_REQUIRED";
    }
    else if (!matches || (reset && !*claimed_device))
    {
      error = "DEVICE_ID_MISMATCH";
    }
    else if (operation != DEVICE_PROXY_READ && ota_busy)
    {
      error = "OTA_BUSY";
    }
    else
    {
      result = device_proxy_command(operation, q, &error);
#ifdef ESP_PLATFORM
      if (!error)
      {
        desktop_session_activity(physical, generation, NULL);
      }
      ui_events_post(UI_EVENT_DATA);
#endif
    }
    device_proxy_clear_request(q);
    cJSON_Delete(q);
    char *response = reply(result, error);
    return response;
  }
  if(ota_service_busy() && strcmp(op,"hello") && strcmp(op,"status") &&
      strcmp(op,"account.list") && strcmp(op,"display.get") && strcmp(op,"record.get") && strcmp(op,"query.result")) {
    cJSON_Delete(q);return reply(NULL,"OTA_BUSY");
  }
  int history_match = strcmp(op, "power.history");
  if (history_match == 0)
  {
    if (!physical && !authenticated_lan)
    {
      error = "POWER_SECURE_TRANSPORT_REQUIRED";
    }
    else if (!device_matches)
    {
      error = "DEVICE_ID_MISMATCH";
    }
    else
    {
      result = power_history();
      if (!result)
      {
        error = "OUT_OF_MEMORY";
      }
    }
    cJSON_Delete(q);
    char *response = reply(result, error);
    return response;
  }
  int wifi_prefix = strncmp(op, "wifi.", 5);
  if (wifi_prefix == 0)
  {
    result = wifi_management_command(op, q, physical, &error);
    cJSON_Delete(q);
    char *response = reply(result, error);
    return response;
  }
  if (xSemaphoreTake(s_lock, pdMS_TO_TICKS(2500)) != pdTRUE) {
    cJSON_Delete(q);
    return reply(NULL, "BUSY");
  }
  management_record_store_clear_capacity_error();
  bool config_records = uses_config_records(op);
  if (config_records)
  {
    device_config_repair_t repair = device_storage_config_repair_status();
    device_config_state_t storage = device_storage_config_state();
    if (storage == DEVICE_CONFIG_RESTART_REQUIRED)
    {
      error = "STORAGE_RESTART_REQUIRED";
      goto done;
    }
    if (repair.running)
    {
      error = "STORAGE_UNAVAILABLE";
      goto done;
    }
  }
  if(ota_service_busy() && strcmp(op,"hello") && strcmp(op,"status") &&
      strcmp(op,"account.list") && strcmp(op,"display.get") && strcmp(op,"record.get") && strcmp(op,"query.result")) {
    error="OTA_BUSY";goto done;
  }
  if(!strcmp(op,"display.get")||!strcmp(op,"display.put")){
    if(device_storage_config_begin(2500)!=ESP_OK){error="STORAGE_UNAVAILABLE";goto done;}lease=true;
    record_read_status_t display_status = RECORD_MISSING;
    cJSON *old = management_record_store_read_checked(0, 6, &display_status);
    error = management_record_read_error(display_status);
    if (error)
    {
      goto done;
    }
    uint32_t rev=old?(uint32_t)cJSON_GetObjectItemCaseSensitive(old,"revision")->valuedouble:0;
    cJSON *value=old?cJSON_Duplicate(cJSON_GetObjectItemCaseSensitive(old,"value"),true):cJSON_Parse("{\"order\":[],\"home_left\":null,\"home_right\":null}");
    if(!strcmp(op,"display.put")){
      const cJSON *expect=cJSON_GetObjectItemCaseSensitive(q,"revision"),*next=cJSON_GetObjectItemCaseSensitive(q,"value");
      if(!cJSON_IsNumber(expect)||expect->valuedouble!=rev)error="REVISION_CONFLICT";
      else if(!management_record_value_valid(6,next)||rev>=2147483645)error="INVALID_VALUE";
      else if(!management_record_store_save(0,6,rev+1,next))error="STORAGE_WRITE_FAILED";
      else
      {
        set_display_preferences(next);
        rev++;
        cJSON_Delete(value);
        value = cJSON_Duplicate(next, true);
      }
    }
    if(!error){result=cJSON_CreateObject();cJSON_AddNumberToObject(result,"revision",rev);cJSON_AddItemToObject(result,"value",value);value=NULL;}
    cJSON_Delete(value);cJSON_Delete(old);goto done;
  }
  int card_read = strcmp(op, "cards.get");
  int card_write = strcmp(op, "cards.put");
  if (card_read == 0 || card_write == 0)
  {
    if (!physical && !authenticated_lan)
    {
      error = "SECURE_TRANSPORT_REQUIRED";
      goto done;
    }
    int id = lookup_command_account(q);
    if (id < 0)
    {
      error = "INVALID_RECORD";
      goto done;
    }
    esp_err_t storage = device_storage_config_begin(2500);
    if (storage != ESP_OK)
    {
      error = "STORAGE_UNAVAILABLE";
      goto done;
    }
    lease = true;
    record_read_status_t status = RECORD_MISSING;
    cJSON *old = read_cards(id, &status);
    if (status == RECORD_READ_FAILED)
    {
      error = "STORAGE_READ_FAILED";
    }
    const cJSON *saved_revision = cJSON_GetObjectItemCaseSensitive(old, "revision");
    uint32_t revision = saved_revision ? (uint32_t)saved_revision->valuedouble : 0;
    const cJSON *active = cJSON_GetObjectItemCaseSensitive(old, "value");
    if (!error && card_write == 0)
    {
      const cJSON *expected = cJSON_GetObjectItemCaseSensitive(q, "revision");
      const cJSON *next = cJSON_GetObjectItemCaseSensitive(q, "value");
      bool expected_number = cJSON_IsNumber(expected);
      bool same = false;
      if (active)
      {
        same = cJSON_Compare(active, next, true);
      }
      if (!expected_number)
      {
        error = "INVALID_REVISION";
      }
      else if (!same)
      {
        bool read_failed = false;
        bool valid = management_record_value_validate(MANAGEMENT_RECORD_CARDS, next, &read_failed);
        if (expected->valuedouble != revision)
        {
          error = "REVISION_CONFLICT";
        }
        else if (!valid || revision >= 2147483645U)
        {
          error = read_failed ? "OUT_OF_MEMORY" : "INVALID_CARD_LAYOUTS";
        }
        else
        {
          bool saved = management_record_store_save(id, MANAGEMENT_RECORD_CARDS, revision + 1, next);
          if (saved)
          {
            revision++;
            cache_layout(id, next, revision);
            card_capture_forget(id);
          }
          else
          {
            error = "STORAGE_WRITE_FAILED";
          }
        }
      }
    }
    if (!error)
    {
      result = cJSON_CreateObject();
      cJSON_AddNumberToObject(result, "revision", revision);
      if (card_read == 0)
      {
        cJSON *value;
        if (active)
        {
          value = cJSON_Duplicate(active, true);
        }
        else
        {
          value = cJSON_CreateNull();
        }
        cJSON_AddItemToObject(result, "value", value);
      }
    }
    cJSON_Delete(old);
    goto done;
  }
  int account_list = strcmp(op, "account.list");
  int account_put = strcmp(op, "account.put");
  int account_delete = strcmp(op, "account.delete");
  if (account_list == 0 || account_put == 0 || account_delete == 0)
  {
    esp_err_t volume = device_storage_config_begin(2500);
    if (volume != ESP_OK)
    {
      error = "STORAGE_UNAVAILABLE";
      goto done;
    }
    lease = true;
    const char *idstr = management_json_string(q, "id");
    int id = account_lookup(idstr, false);
    if (account_list == 0 || id < 0)
    {
      load_accounts();
      id = account_lookup(idstr, false);
      if (account_list == 0 || id < 0)
      {
        /* The desktop interprets absence in account.list as deletion. */
        error = account_directory_error();
        if (error)
        {
          goto done;
        }
      }
    }
    if (account_list == 0)
    {
      account_listing = true;
      result = build_account_list(q, &error, &account_paged);
      goto done;
    }
    const cJSON *expect=cJSON_GetObjectItemCaseSensitive(q,"revision"), *value=cJSON_GetObjectItemCaseSensitive(q,"value");
    bool deleting = account_delete == 0;
    if(id<0&&deleting) {error="ACCOUNT_NOT_FOUND";goto done;}
    if(id<0) {
      for (unsigned slot = 0; slot < 4; slot++)
      {
        const char *slot_name = management_record_slot_name(slot);
        int match = strcmp(idstr, slot_name);
        bool resolved = account_slot_resolved(slot);
        if (match == 0 && resolved && !s_accounts[slot].present && s_accounts[slot].revision != UINT32_MAX)
        {
          id = (int)slot;
          break;
        }
      }
      for (unsigned slot = 0; slot < s_account_limit && id < 0; slot++)
      {
        bool resolved = account_slot_resolved(slot);
        if (resolved && !s_accounts[slot].present && s_accounts[slot].revision != UINT32_MAX)
        {
          id = (int)slot;
        }
      }
      if(id<0) {error="ACCOUNT_LIMIT";goto done;}
    }
    management_account_t *a=&s_accounts[id];
    uint32_t expected=a->present?a->revision:0;
    if(!cJSON_IsNumber(expect)||expect->valuedouble!=expected) {error="REVISION_CONFLICT";goto done;}
    error = account_slot_write_error(id);
    if (error)
    {
      goto done;
    }
    if (deleting)
    {
      bool device_matches = request_device_matches(q);
      if (!device_matches)
      {
        error = "DEVICE_ID_MISMATCH";
        goto done;
      }
      const cJSON *expected_credentials = cJSON_GetObjectItemCaseSensitive(q, "credential_revision");
      if (expected_credentials)
      {
        record_read_status_t credential_status = RECORD_MISSING;
        cJSON *credentials = management_record_store_read_checked(id, 1, &credential_status);
        error = management_record_read_error(credential_status);
        if (error)
        {
          goto done;
        }
        const cJSON *stored_revision = cJSON_GetObjectItemCaseSensitive(credentials, "revision");
        double actual_revision = stored_revision ? stored_revision->valuedouble : 0;
        cJSON_Delete(credentials);
        bool has_revision = cJSON_IsNumber(expected_credentials);
        if (!has_revision || expected_credentials->valuedouble != actual_revision)
        {
          error = "REVISION_CONFLICT";
          goto done;
        }
      }
    }
    if(!deleting&&(!management_record_value_valid(5,value)||cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(value,"deleted"))||strcmp(idstr,management_json_string(value,"id")))) {error="INVALID_ACCOUNT";goto done;}
    if(a->present&&!deleting&&strcmp(a->provider,management_json_string(value,"provider"))) {error="PROVIDER_IMMUTABLE";goto done;}
    bool had_account = a->present;
    bool identity_changes = deleting || !had_account;
    if (identity_changes)
    {
      bool reserved = query_credential_transition_begin(id);
      if (!reserved)
      {
        error = "QUERY_BUSY";
        goto done;
      }
      if (!had_account && a->revision != 0)
      {
        bool cleared = management_record_store_remove_account(id);
        if (!cleared)
        {
          query_credential_transition_end(id);
          error = "STORAGE_DELETE_FAILED";
          goto done;
        }
      }
    }
    else
    {
      error = management_cache_migrate_account(id, &s_accounts[id]);
      if (error)
      {
        goto done;
      }
    }
    cJSON *tomb=NULL;
    if(deleting) {tomb=cJSON_CreateObject();cJSON_AddStringToObject(tomb,"id",idstr);cJSON_AddBoolToObject(tomb,"deleted",true);value=tomb;}
    uint32_t next=a->revision+1;
    bool saved = false;
    if (next < 2147483646U)
    {
      if (deleting)
      {
        saved = management_record_store_tombstone(id, next, value);
      }
      else
      {
        saved = management_record_store_save(id, MANAGEMENT_RECORD_ACCOUNT, next, value);
      }
    }
    if (!saved)
    {
      if (identity_changes)
      {
        query_credential_transition_end(id);
      }
      error = "STORAGE_WRITE_FAILED";
      cJSON_Delete(tomb);
      goto done;
    }
    /* Tombstone is durable before clearing old records. A reused slot is only
     * published after all previous credential/config files have been removed. */
    bool snapshot_only = a->snapshot_only && !identity_changes;
    account_decode(id, value, next);
    a->snapshot_only = snapshot_only;
    if (deleting)
    {
      bool cleared = management_record_store_remove_account(id);
      if (!cleared)
      {
        error = "STORAGE_DELETE_FAILED";
      }
    }
    cJSON_Delete(tomb);
    card_capture_forget(id);
    if (identity_changes)
    {
      bool forgotten = query_forget(id);
      (void)forgotten;
      invalidate_layout(id, true);
    }
    const char *account_id = a->present ? a->id : NULL;
    query_account_changed(id, a->enabled, account_id, a->snapshot_only);
    if(!error) {result=cJSON_CreateObject();cJSON_AddNumberToObject(result,"revision",next);}
    goto done;
  }
  if (!strcmp(op, "card.show") || !strcmp(op, "card.capture")) {
    int id = lookup_command_account(q);
    if (id < 0)
      error = "INVALID_RECORD";
    else if (!strcmp(op, "card.show")) {
      const cJSON *candidate_value = cJSON_GetObjectItemCaseSensitive(q, "candidate");
      bool candidate = cJSON_IsTrue(candidate_value);
      card_status_icon_t icon = card_status_icon_parse(q);
      card_capture_show(id, candidate, icon);
    } else {
      result = card_capture_get(id);
      if (!result)
        error = "CARD_NOT_RENDERED";
      else if(!strcmp(management_json_string(result,"error"),"FRAME_TOO_LARGE")) {
        cJSON_Delete(result);result=NULL;error="FRAME_TOO_LARGE";
      }
    }
    goto done;
  }
  int pair_op = strcmp(op, "lan.pair");
  if (pair_op == 0)
  {
    if (!physical)
    {
      error = "PHYSICAL_PAIR_REQUIRED";
    }
    else
    {
      /* Reserve the pairing response field before changing the stored key. */
      static const uint8_t zero_key[32];
      char hex[65];
      management_hex(zero_key, sizeof(zero_key), hex);
      result = hello();
      cJSON *key_field = cJSON_AddStringToObject(result, "key", hex);
      if (!key_field)
      {
        error = "OUT_OF_MEMORY";
        goto done;
      }
      uint8_t key[32];
      error = lan_service_pair(key);
      if (!error)
      {
        management_hex(key, sizeof(key), key_field->valuestring);
      }
      memset(key, 0, sizeof(key));
    }
    goto done;
  }
  if (!strcmp(op, "hello")) {
    result = hello();
    goto done;
  }
  if (!strcmp(op, "status")) {
    result = hello();
#ifdef ESP_PLATFORM
    cJSON *power = cJSON_AddObjectToObject(result, "power");
    bool standby = board_online_standby();
    bool rail = board_battery_rail_enabled();
    bool charger = board_charger_active();
    bool usb_power = board_vbus_present();
    board_voltage_t battery = board_battery_voltage();
    board_voltage_t vbus = board_vbus_voltage();
    cJSON_AddBoolToObject(power, "online_standby", standby);
    bool woke_from_sleep = board_boot_from_deep_sleep();
    bool woke_by_key = board_boot_from_power_key();
    board_light_sleep_stats_t sleep = board_cpu_light_sleep_stats();
    bool usb_clock = usb_device_light_sleep_blocked();
    cJSON_AddBoolToObject(power, "auto_light_sleep_enabled", sleep.enabled);
    cJSON_AddBoolToObject(power, "usb_prevents_light_sleep", usb_clock);
    cJSON_AddNumberToObject(power, "light_sleep_count", sleep.count);
    cJSON_AddNumberToObject(power, "light_sleep_total_us", (double)sleep.total_us);
    cJSON_AddNumberToObject(power, "light_sleep_rejected", sleep.rejected);
    cJSON_AddNumberToObject(power, "last_light_sleep_wake_mask", sleep.last_wake_causes);
    cJSON_AddBoolToObject(power, "woke_from_deep_sleep", woke_from_sleep);
    cJSON_AddBoolToObject(power, "woke_from_power_key", woke_by_key);
    cJSON_AddBoolToObject(power, "bat_en", rail);
    cJSON_AddBoolToObject(power, "charging", charger && usb_power);
    cJSON_AddNumberToObject(power, "battery_mv", battery.valid ? battery.input_mv : -1);
    cJSON_AddNumberToObject(power, "vbus_mv", vbus.valid ? vbus.input_mv : -1);
    query_power_stats_t query = query_power_stats();
    st7305_stats_t panel = st7305_stats();
    touch_power_stats_t touch = touch_power_stats();
    cJSON *waits = cJSON_AddNumberToObject(power, "query_waits", query.wait_count);
    cJSON *wait_us = cJSON_AddNumberToObject(power, "query_wait_us", (double)query.wait_us);
    cJSON *reuse = cJSON_AddNumberToObject(power, "https_reused", query.reuse_count);
    cJSON *fallbacks = cJSON_AddNumberToObject(power, "query_fallbacks", query.fallback_count);
    cJSON *hz = cJSON_AddNumberToObject(power, "lcd_hz", panel.scan_hz);
    cJSON *changes = cJSON_AddNumberToObject(power, "lcd_switches", panel.rate_changes);
    cJSON *faults = cJSON_AddNumberToObject(power, "lcd_faults", panel.rate_faults);
    cJSON *guard = cJSON_AddNumberToObject(power, "te_guard_us", (double)panel.te_guard_us);
    cJSON *ack = cJSON_AddBoolToObject(power, "touch_d0_ack", touch.gesture_ack);
    cJSON *disabled = cJSON_AddBoolToObject(power, "touch_d0_disabled", touch.disabled);
    cJSON *entered = cJSON_AddNumberToObject(power, "touch_d0_entries", touch.entered);
    cJSON *exits = cJSON_AddNumberToObject(power, "touch_d0_exits", touch.exits);
    cJSON *points = cJSON_AddNumberToObject(power, "touch_first_points", touch.first_points);
    cJSON *errors = cJSON_AddNumberToObject(power, "touch_d0_errors", touch.failures);
    cJSON *deep = cJSON_AddBoolToObject(power, "touch_deep_ack", touch.deep_ack);
    cJSON *cycles = cJSON_AddNumberToObject(power, "touch_deep_entries", touch.deep_entries);
    if (!deep || !cycles || !waits || !wait_us || !reuse || !fallbacks || !hz || !changes || !faults || !guard ||
        !ack || !disabled || !entered || !exits || !points || !errors)
    {
        cJSON_Delete(result);
        result = NULL;
        error = "OUT_OF_MEMORY";
        goto done;
    }
    if (touch.identity_valid)
    {
        char identity[24];
        int size = snprintf(identity, sizeof(identity), "%04X-%04X-%02X-%02X", (unsigned)touch.chip,
                            (unsigned)touch.firmware, (unsigned)touch.module, (unsigned)touch.project);
        if (size > 0 && size < (int)sizeof(identity))
        {
            cJSON *chip = cJSON_AddStringToObject(power, "touch_identity", identity);
            (void)chip;
        }
        /* Keep touch_identity stable for older desktop clients. These fields
         * are snapshots from the touch worker; status never polls the bus. */
        char checksum[5];
        int count = snprintf(checksum, sizeof(checksum), "%04X", (unsigned)touch.checksum);
        const char *kind = "unknown";
        switch (touch.kind)
        {
            case TOUCH_FW_0015_F0B5:
                kind = "0015/F0B5";
                break;
            case TOUCH_FW_0016_F4B1:
                kind = "0016/F4B1";
                break;
            default:
                break;
        }
        cJSON *sum = cJSON_AddStringToObject(power, "touch_checksum", checksum);
        cJSON *revision = cJSON_AddStringToObject(power, "touch_kind", kind);
        cJSON *rate = cJSON_AddBoolToObject(power, "touch_rate_valid", touch.rate_valid);
        cJSON *failures = cJSON_AddNumberToObject(power, "touch_rate_errors", touch.rate_failures);
        if (count != 4 || !sum || !revision || !rate || !failures)
        {
            cJSON_Delete(result);
            result = NULL;
            error = "OUT_OF_MEMORY";
            goto done;
        }
        if (touch.rate_valid)
        {
            cJSON *requested = cJSON_AddNumberToObject(power, "touch_requested_ms", touch.requested_ms);
            cJSON *loaded = cJSON_AddNumberToObject(power, "touch_loaded_ms", touch.loaded_ms);
            if (!requested || !loaded)
            {
                cJSON_Delete(result);
                result = NULL;
                error = "OUT_OF_MEMORY";
                goto done;
            }
        }
    }
#if CONFIG_PM_ENABLE
    esp_pm_config_t cpu = {0};
    esp_err_t cpu_status = esp_pm_get_configuration(&cpu);
    if (cpu_status == ESP_OK)
    {
      cJSON *minimum = cJSON_AddNumberToObject(power, "cpu_min_mhz", cpu.min_freq_mhz);
      cJSON *maximum = cJSON_AddNumberToObject(power, "cpu_max_mhz", cpu.max_freq_mhz);
      (void)minimum;
      (void)maximum;
    }
#endif
    wifi_ps_type_t mode;
    esp_err_t wifi_status = esp_wifi_get_ps(&mode);
    if (wifi_status == ESP_OK)
    {
      const char *name = "unknown";
      switch (mode)
      {
        case WIFI_PS_NONE:
          name = "none";
          break;
        case WIFI_PS_MIN_MODEM:
          name = "min_modem";
          break;
        case WIFI_PS_MAX_MODEM:
          name = "max_modem";
          break;
        default:
          break;
      }
      cJSON *wifi_ps = cJSON_AddStringToObject(power, "wifi_ps", name);
      (void)wifi_ps;
    }
#endif
    device_config_state_t storage = device_storage_config_state();
    const char *storage_state = "unavailable";
    switch (storage)
    {
      case DEVICE_CONFIG_READY:
        storage_state = "ready";
        break;
      case DEVICE_CONFIG_INITIALIZATION_PENDING:
        storage_state = "initialization_pending";
        break;
      case DEVICE_CONFIG_RECOVERY_REQUIRED:
        storage_state = "recovery_required";
        break;
      case DEVICE_CONFIG_RESTART_REQUIRED:
        storage_state = "restart_required";
        break;
      default:
        break;
    }
    cJSON_AddBoolToObject(result, "storage_ready", storage == DEVICE_CONFIG_READY);
    cJSON_AddStringToObject(result, "storage_state", storage_state);
#ifdef ESP_PLATFORM
    device_config_capacity_t capacity = device_storage_config_capacity();
    if (capacity.flash_physical_bytes > 0)
    {
      cJSON *physical = cJSON_AddNumberToObject(result, "flash_physical_bytes", capacity.flash_physical_bytes);
      (void)physical;
    }
    cJSON *partition = cJSON_AddNumberToObject(result, "cfg_partition_bytes", capacity.cfg_partition_bytes);
    (void)partition;
    if (capacity.cfg_total_bytes > 0)
    {
      cJSON *total = cJSON_AddNumberToObject(result, "cfg_total_bytes", (double)capacity.cfg_total_bytes);
      cJSON *available = cJSON_AddNumberToObject(result, "cfg_free_bytes", (double)capacity.cfg_free_bytes);
      (void)total;
      (void)available;
    }
#endif
    cJSON_AddNumberToObject(result, "uptime_seconds",
                            esp_timer_get_time() / 1000000);
    goto done;
  }
  int refresh_match = strcmp(op, "refresh");
  int candidate_match = strcmp(op, "candidate.test");
  int result_match = strcmp(op, "query.result");
  if (refresh_match == 0 || candidate_match == 0 || result_match == 0)
  {
    int id = lookup_command_account(q);
    uint32_t job = 0;
    if (id < 0)
    {
      error = "INVALID_RECORD";
    }
    else if (s_accounts[id].snapshot_only)
    {
      if (result_match != 0)
      {
        error = "SNAPSHOT_ONLY";
        goto done;
      }
      esp_err_t volume = device_storage_config_begin(2500);
      if (volume != ESP_OK)
      {
        error = "STORAGE_UNAVAILABLE";
        goto done;
      }
      lease = true;
      error = management_snapshot_read(id, &s_accounts[id], &result);
    }
    else if (result_match == 0)
    {
      result = query_result(id);
      refresh_query_account_metadata(result, &s_accounts[id]);
      bound_query_result(result);
    }
    else
    {
      bool candidate = candidate_match == 0;
      const cJSON *requested = cJSON_GetObjectItemCaseSensitive(q, "transport_diagnostic");
      query_transport_diagnostic_t diagnostic = QUERY_TRANSPORT_DIAGNOSTIC_NONE;
      if (requested)
      {
        bool is_string = cJSON_IsString(requested);
        const char *mode = is_string ? requested->valuestring : "";
        int async_match = strcmp(mode, "async");
        int blocking_match = strcmp(mode, "blocking");
        if (candidate && async_match == 0)
        {
          diagnostic = QUERY_TRANSPORT_DIAGNOSTIC_ASYNC;
        }
        else if (candidate && blocking_match == 0)
        {
          diagnostic = QUERY_TRANSPORT_DIAGNOSTIC_BLOCKING;
        }
        else
        {
          error = "INVALID_TRANSPORT_DIAGNOSTIC";
          goto done;
        }
      }
      const cJSON *capture_value = cJSON_GetObjectItemCaseSensitive(q, "capture");
      bool capture = cJSON_IsTrue(capture_value);
      unsigned max_http_requests = 0;
      const cJSON *limit = cJSON_GetObjectItemCaseSensitive(q, "max_http_requests");
      if (limit)
      {
        bool numeric = cJSON_IsNumber(limit);
        if (!candidate || !numeric || limit->valueint < 1 ||
            limit->valueint > AQM_MAX_HTTP_REQUESTS ||
            limit->valuedouble != limit->valueint)
        {
          error = "INVALID_HTTP_REQUEST_LIMIT";
          goto done;
        }
        max_http_requests = (unsigned)limit->valueint;
      }
      bool scheduled = query_schedule_capture(id, candidate, capture, diagnostic,
                                              max_http_requests, &job);
      if (!scheduled)
      {
        error = "QUERY_BUSY";
      }
      else
      {
        result = cJSON_CreateObject();
        cJSON *job_field = cJSON_AddNumberToObject(result, "job", job);
        if (!job_field)
        {
          error = "OUT_OF_MEMORY";
        }
      }
    }
    goto done;
  }
  int record_read = strcmp(op, "record.get");
  int record_write = strcmp(op, "record.put");
  if (record_read != 0 && record_write != 0 && !credential_command &&
      activation_match != 0 && snapshot_match != 0)
  {
    error = "UNKNOWN_OPERATION";
    goto done;
  }
  int id = lookup_command_account(q);
  const char *kind_name = management_json_string(q, "kind");
  int kind = management_record_request_kind(kind_name);
  if (credential_command)
  {
    kind = MANAGEMENT_RECORD_CREDENTIALS;
  }
  else if (activation_match == 0 || snapshot_match == 0)
  {
    kind = MANAGEMENT_RECORD_BUNDLE;
  }
  if (id < 0 || kind < 0)
  {
    error = "INVALID_RECORD";
    goto done;
  }
  if (kind == 0)
  {
    error = "USE_CARDS_RECORD";
    goto done;
  }
  esp_err_t record_volume = device_storage_config_begin(2500);
  if (record_volume != ESP_OK)
  {
    error = "STORAGE_UNAVAILABLE";
    goto done;
  }
  lease = true;
  record_read_status_t read_status = RECORD_MISSING;
  cJSON *old = management_record_store_read_checked(id, kind, &read_status);
  error = management_record_read_error(read_status);
  if (error)
  {
    goto done;
  }
  const cJSON *stored_revision = cJSON_GetObjectItemCaseSensitive(old, "revision");
  uint32_t rev = stored_revision ? (uint32_t)stored_revision->valuedouble : 0;
  const cJSON *current_value = cJSON_GetObjectItemCaseSensitive(old, "value");
  if (snapshot_match == 0)
  {
    bool snapshot = snapshot_bundle(current_value);
    if (!snapshot || !s_accounts[id].snapshot_only)
    {
      error = "SNAPSHOT_NOT_ACTIVE";
    }
    else
    {
      error = management_snapshot_put(id, &s_accounts[id], q, rev, &result);
      if (!error)
      {
        query_account_changed(id, s_accounts[id].enabled, s_accounts[id].id, true);
      }
    }
  }
  else if (access_match == 0)
  {
    error = management_credential_access(s_accounts[id].id, current_value, rev, &result);
  }
  else if (transfer_match == 0 || static_match == 0)
  {
    if (s_accounts[id].snapshot_only)
    {
      record_read_status_t status = RECORD_MISSING;
      cJSON *candidate = management_record_store_read_checked(id, MANAGEMENT_RECORD_CANDIDATE, &status);
      const cJSON *value = cJSON_GetObjectItemCaseSensitive(candidate, "value");
      bool snapshot = snapshot_bundle(value);
      if (!candidate || snapshot || status != RECORD_VALID)
      {
        error = "SNAPSHOT_ONLY";
      }
      cJSON_Delete(candidate);
    }
    if (!error)
    {
      error = management_credential_receive(id, s_accounts[id].id, q, current_value, rev, static_match == 0, &result);
    }
  }
  else if (credential_command)
  {
    error = management_credential_handoff(id, s_accounts[id].id, op, q, current_value, rev, &result);
  }
  else if (activation_match == 0)
  {
    record_read_status_t candidate_status = RECORD_MISSING;
    record_read_status_t auth_status = RECORD_MISSING;
    cJSON *candidate = management_record_store_read_checked(id, 4, &candidate_status);
    cJSON *auth = management_record_store_read_checked(id, 1, &auth_status);
    const cJSON *candidate_rev = cJSON_GetObjectItemCaseSensitive(candidate, "revision");
    const cJSON *auth_rev = cJSON_GetObjectItemCaseSensitive(auth, "revision");
    uint32_t cr = candidate_rev ? (uint32_t)candidate_rev->valuedouble : 0;
    uint32_t ar = auth_rev ? (uint32_t)auth_rev->valuedouble : 0;
    const cJSON *expect = cJSON_GetObjectItemCaseSensitive(q, "revision");
    const cJSON *cv = cJSON_GetObjectItemCaseSensitive(q, "candidate_revision");
    const cJSON *value = cJSON_GetObjectItemCaseSensitive(candidate, "value");
    bool expect_number = cJSON_IsNumber(expect);
    bool cv_number = cJSON_IsNumber(cv);
    if (candidate_status == RECORD_READ_FAILED || auth_status == RECORD_READ_FAILED)
    {
      error = "STORAGE_READ_FAILED";
    }
    else if (!expect_number || expect->valuedouble != rev || !cv_number || cv->valuedouble != cr)
    {
      error = "REVISION_CONFLICT";
    }
    else if (!candidate)
    {
      error = "CANDIDATE_NOT_FOUND";
    }
    else
    {
      const cJSON *expected_account = cJSON_GetObjectItemCaseSensitive(q, "account_revision");
      const cJSON *expected_auth = cJSON_GetObjectItemCaseSensitive(q, "auth_revision");
      bool account_number = cJSON_IsNumber(expected_account);
      bool auth_number = cJSON_IsNumber(expected_auth);
      if (!account_number || expected_account->valuedouble != s_accounts[id].revision ||
          !auth_number || expected_auth->valuedouble != ar)
      {
        error = "REVISION_CONFLICT";
      }
      else
      {
        const cJSON *credentials = cJSON_GetObjectItemCaseSensitive(auth, "value");
        credential_state_t state = management_credential_state(credentials);
        bool snapshot = snapshot_bundle(value);
        if (snapshot && !secure_target)
        {
          error = physical || authenticated_lan ? "DEVICE_ID_MISMATCH" : "SNAPSHOT_SECURE_TRANSPORT_REQUIRED";
        }
        else if (snapshot && auth_status != RECORD_MISSING)
        {
          error = "SNAPSHOT_CREDENTIAL_CONFLICT";
        }
        else if (!snapshot && state != CREDENTIAL_ACTIVE)
        {
          error = "CONFIG_OR_AUTH_MISSING";
        }
        else
        {
          error = activate_deferred(id, rev, value, credentials);
          if (!error)
          {
            rev++;
          }
        }
      }
    }
    if (!error)
    {
      result = cJSON_CreateObject();
      cJSON_AddNumberToObject(result, "revision", rev);
    }
    cJSON_Delete(candidate);
    cJSON_Delete(auth);
  }
  else if (record_read == 0)
  {
    result = cJSON_CreateObject();
    cJSON_AddStringToObject(result,"device_id",s_id);
    cJSON_AddNumberToObject(result, "revision", rev);
    cJSON_AddBoolToObject(result, "present", old != NULL);
    cJSON_AddBoolToObject(result, "redacted", kind == 1);
    if (kind == MANAGEMENT_RECORD_CREDENTIALS)
    {
      bool added = management_credential_add_metadata(result, current_value);
      if (!added)
      {
        error = "OUT_OF_MEMORY";
      }
    }
    cJSON_AddItemToObject(
        result, "value",
        old && kind != 1
            ? cJSON_Duplicate(cJSON_GetObjectItemCaseSensitive(old, "value"),
                              true)
            : cJSON_CreateNull());
  } else {
    const cJSON *expect = cJSON_GetObjectItemCaseSensitive(q, "revision");
    const cJSON *value = cJSON_GetObjectItemCaseSensitive(q, "value");
    if (!cJSON_IsNumber(expect) || expect->valuedouble != rev)
      error = "REVISION_CONFLICT";
    else if (rev >= 2147483645)
      error = "REVISION_EXHAUSTED";
    else if (kind == 3)
      error = "USE_CANDIDATE_ACTIVATE";
    else if (kind == 1)
    {
      error = "USE_CREDENTIAL_HANDOFF";
    }
    else if (!management_record_value_valid(kind, value))
      error = "INVALID_VALUE";
    else if(kind==4&&cJSON_GetObjectItemCaseSensitive(value,"account")&&
      (strcmp(management_json_string(cJSON_GetObjectItemCaseSensitive(value,"account"),"id"),s_accounts[id].id)||
       strcmp(management_json_string(cJSON_GetObjectItemCaseSensitive(value,"account"),"provider"),s_accounts[id].provider)))
      error="ACCOUNT_MISMATCH";
    else if (!management_record_store_save(id, kind, rev + 1, value))
      error = "STORAGE_WRITE_FAILED";
    else {
      result = cJSON_CreateObject();
      cJSON_AddNumberToObject(result, "revision", rev + 1);
      usb_device_debug_write("AQM record committed\r\n");
    }
  }
  cJSON_Delete(old);
done:
  if (config_records && !lease)
  {
    device_config_state_t storage = device_storage_config_state();
    if (storage == DEVICE_CONFIG_RESTART_REQUIRED)
    {
      error = "STORAGE_RESTART_REQUIRED";
    }
  }
#ifdef ESP_PLATFORM
  if (!error && (physical || authenticated_lan))
  {
    desktop_session_activity(physical, generation, NULL);
  }
#endif
  bool capacity_error = management_record_store_capacity_error();
  int write_error = error ? strcmp(error, "STORAGE_WRITE_FAILED") : -1;
  if (capacity_error && write_error == 0)
  {
    error = "STORAGE_FULL";
  }
  if (lease)
    device_storage_config_end();
  xSemaphoreGive(s_lock);
#ifdef ESP_PLATFORM
  if (!error)
  {
    static const char *const visible_writes[] = {
      "account.put", "account.delete", "display.put", "cards.put", "card.show",
      "candidate.activate", "record.put", "snapshot.put"
    };
    for (size_t i = 0; i < sizeof(visible_writes) / sizeof(visible_writes[0]); ++i)
    {
      int match = strcmp(op, visible_writes[i]);
      if (match == 0)
      {
        ui_events_post(UI_EVENT_DATA);
        break;
      }
    }
  }
#endif
  cJSON_Delete(q);
  char *response = reply(result, error);
  if (account_listing && response)
  {
    size_t length = strlen(response);
    if (length > AQM_MESSAGE_MAX)
    {
      free(response);
      error = account_paged ? "RESPONSE_LIMIT" : "PAGINATION_REQUIRED";
      response = reply(NULL, error);
    }
  }
  return response;
}

char *management_dispatch(const char *bytes, bool physical)
{
  uint32_t generation = 0;
  if (physical)
  {
    generation = usb_device_connection_generation();
  }
  char *response = dispatch(bytes, physical, false, generation);
  return response;
}

char *management_dispatch_authenticated_lan(const char *bytes, uint32_t generation)
{
  char *response = dispatch(bytes, false, true, generation);
  return response;
}

static char *handle(const char *bytes) {
  return management_dispatch(bytes, true);
}
const char *management_device_id(void) { return s_id; }

cJSON *management_record_read(unsigned id, int kind, uint32_t *rev, const char **error,
                              char cache_identity[65])
{
  if (rev)
  {
    *rev = 0;
  }
  if (cache_identity)
  {
    cache_identity[0] = '\0';
  }
  *error = "STORAGE_UNAVAILABLE";
  if (id >= s_account_limit || kind < 0 || kind >= 5 || !s_lock)
  {
    return NULL;
  }
  int locked = xSemaphoreTake(s_lock, pdMS_TO_TICKS(2500));
  if (locked != pdTRUE)
  {
    return NULL;
  }
  cJSON *out = NULL;
  esp_err_t volume = device_storage_config_begin(2500);
  if (volume == ESP_OK)
  {
    load_account(id);
    record_read_status_t status = RECORD_MISSING;
    cJSON *o = NULL;
    if (s_account_slots[id] == ACCOUNT_SLOT_CORRUPT)
    {
      status = RECORD_CORRUPT;
    }
    else if (s_account_slots[id] != ACCOUNT_SLOT_RESOLVED)
    {
      status = RECORD_READ_FAILED;
    }
    else if (s_accounts[id].present)
    {
      o = management_record_store_read_checked(id, kind, &status);
    }
    *error = management_record_read_error(status);
    if (o)
    {
      if (rev)
      {
        const cJSON *revision = cJSON_GetObjectItemCaseSensitive(o, "revision");
        *rev = (uint32_t)revision->valuedouble;
      }
      const cJSON *value = cJSON_GetObjectItemCaseSensitive(o, "value");
      if (kind == MANAGEMENT_RECORD_CREDENTIALS)
      {
        out = management_credential_query_payload(value, cache_identity);
      }
      else
      {
        out = cJSON_DetachItemFromObjectCaseSensitive(o, "value");
      }
      if (!out)
      {
        *error = "STORAGE_READ_FAILED";
      }
    }
    cJSON_Delete(o);
    device_storage_config_end();
  }
  xSemaphoreGive(s_lock);
  return out;
}
cJSON *management_record(unsigned id, int kind, uint32_t *rev)
{
  const char *error = NULL;
  cJSON *record = management_record_read(id, kind, rev, &error, NULL);
  return record;
}
bool management_commit(unsigned id, int kind, uint32_t expected,
                       const cJSON *value)
{
  if (id >= s_account_limit || kind != MANAGEMENT_RECORD_CREDENTIALS || !s_lock)
  {
    return false;
  }
  bool valid = management_record_value_valid(kind, value);
  if (!valid)
  {
    return false;
  }
  BaseType_t locked = xSemaphoreTake(s_lock, pdMS_TO_TICKS(2500));
  if (locked != pdTRUE)
  {
    return false;
  }
  bool ok = false;
  esp_err_t volume = device_storage_config_begin(2500);
  if (volume == ESP_OK)
  {
    load_account(id);
    bool resolved = account_slot_resolved(id);
    if (resolved && s_accounts[id].present)
    {
      bool exists = false;
      cJSON *record = management_record_store_read(id, kind, &exists);
      const cJSON *revision = cJSON_GetObjectItemCaseSensitive(record, "revision");
      const cJSON *current = cJSON_GetObjectItemCaseSensitive(record, "value");
      uint32_t stored = revision ? (uint32_t)revision->valuedouble : 0;
      if ((record || !exists) && stored == expected && stored < 2147483645U)
      {
        ok = management_credential_rotate(id, stored, current, value);
      }
      cJSON_Delete(record);
    }
    device_storage_config_end();
  }
  if (ok)
  {
    query_auth_changed(id, expected + 1);
  }
  xSemaphoreGive(s_lock);
  return ok;
}
management_cache_status_t management_cache_save(unsigned id, uint32_t generation,
                                               const management_cache_snapshot_t *snapshot)
{
  if (id >= s_account_limit || !snapshot->data)
  {
    return MANAGEMENT_CACHE_ABSENT;
  }
  if (!s_lock)
  {
    return MANAGEMENT_CACHE_RETRY;
  }
  BaseType_t locked = xSemaphoreTake(s_lock, pdMS_TO_TICKS(2500));
  if (locked != pdTRUE)
  {
    return MANAGEMENT_CACHE_RETRY;
  }
  management_cache_status_t result = MANAGEMENT_CACHE_RETRY;
  esp_err_t volume = device_storage_config_begin(2500);
  if (volume == ESP_OK)
  {
    load_account(id);
    bool same_account = query_cache_generation_matches(id, generation);
    if (!same_account || s_account_slots[id] == ACCOUNT_SLOT_CORRUPT ||
        s_account_slots[id] == ACCOUNT_SLOT_RESETTING)
    {
      result = MANAGEMENT_CACHE_ABSENT;
    }
    else if (s_account_slots[id] == ACCOUNT_SLOT_RESOLVED)
    {
      result = management_cache_store(id, &s_accounts[id], snapshot);
    }
    device_storage_config_end();
  }
  xSemaphoreGive(s_lock);
  return result;
}

static management_cache_status_t load_cache(unsigned id, management_cache_restore_t *restored,
                                            uint32_t timeout_ms, bool display_only)
{
  *restored = (management_cache_restore_t){0};
  if (id >= s_account_limit || !s_lock)
  {
    return MANAGEMENT_CACHE_ABSENT;
  }
  int64_t started = esp_timer_get_time();
  BaseType_t locked = xSemaphoreTake(s_lock, pdMS_TO_TICKS(timeout_ms));
  if (locked != pdTRUE)
  {
    return MANAGEMENT_CACHE_BUSY;
  }
  management_cache_status_t result = MANAGEMENT_CACHE_RETRY;
  uint32_t remaining = config_wait_remaining(started, timeout_ms);
  esp_err_t volume = device_storage_config_begin(remaining);
  if (volume == ESP_OK)
  {
    load_account(id);
    if (s_account_slots[id] == ACCOUNT_SLOT_RESOLVED)
    {
      restored->account_known = true;
      restored->account_enabled = s_accounts[id].present && s_accounts[id].enabled;
      result = MANAGEMENT_CACHE_ABSENT;
      if (s_accounts[id].present)
      {
        result = management_cache_restore(id, &s_accounts[id], restored, display_only);
      }
    }
    else if (s_account_slots[id] == ACCOUNT_SLOT_CORRUPT)
    {
      restored->account_known = true;
      result = MANAGEMENT_CACHE_ABSENT;
    }
    device_storage_config_end();
  }
  else if (volume == ESP_ERR_TIMEOUT)
  {
    result = MANAGEMENT_CACHE_BUSY;
  }
  xSemaphoreGive(s_lock);
  return result;
}

management_cache_status_t management_cache_load(unsigned id, management_cache_restore_t *restored,
                                                uint32_t timeout_ms)
{
  management_cache_status_t result = load_cache(id, restored, timeout_ms, false);
  return result;
}

management_cache_status_t management_cache_load_display(unsigned id, management_cache_restore_t *restored,
                                                        uint32_t timeout_ms)
{
  management_cache_status_t result = load_cache(id, restored, timeout_ms, true);
  return result;
}
bool management_settings_load(bool *vertical){
  if(!vertical||!s_lock||xSemaphoreTake(s_lock,pdMS_TO_TICKS(2500))!=pdTRUE)return false;
  bool ok=false;
  if(device_storage_config_begin(2500)==ESP_OK){bool exists=false;cJSON *o=management_record_store_read(0,8,&exists);ok=o||!exists;
    if(ok)*vertical=cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(o,"value"),"vertical"));
    cJSON_Delete(o);device_storage_config_end();}
  xSemaphoreGive(s_lock);return ok;
}
bool management_settings_save(bool vertical){
  if(!s_lock||xSemaphoreTake(s_lock,pdMS_TO_TICKS(2500))!=pdTRUE)return false;
  bool ok=false;
  if(device_storage_config_begin(2500)==ESP_OK){bool exists=false;cJSON *o=management_record_store_read(0,8,&exists);
    uint32_t rev=o?(uint32_t)cJSON_GetNumberValue(cJSON_GetObjectItemCaseSensitive(o,"revision")):0;
    cJSON *v=cJSON_CreateObject();cJSON_AddBoolToObject(v,"vertical",vertical);
    if(o&&cJSON_Compare(v,cJSON_GetObjectItemCaseSensitive(o,"value"),true))ok=true;
    else if((o||!exists)&&rev<2147483645)ok=management_record_store_save(0,8,rev+1,v);
    cJSON_Delete(o);cJSON_Delete(v);device_storage_config_end();}
  xSemaphoreGive(s_lock);return ok;
}
static void set_display_preferences(const cJSON *value)
{
  memset(&s_display_preferences, 0, sizeof(s_display_preferences));
  const cJSON *order = cJSON_GetObjectItemCaseSensitive(value, "order");
  const cJSON *entry;
  cJSON_ArrayForEach(entry, order)
  {
    unsigned index = s_display_preferences.count++;
    strcpy(s_display_preferences.order[index], entry->valuestring);
  }
  const char *left = management_json_string(value, "home_left");
  const char *right = management_json_string(value, "home_right");
  snprintf(s_display_preferences.home[0], sizeof(s_display_preferences.home[0]), "%s", left);
  snprintf(s_display_preferences.home[1], sizeof(s_display_preferences.home[1]), "%s", right);
  s_display_preferences.loaded = true;
  s_home_order_dirty = true;
}

static void append_home_slot(management_home_order_t *order, bool used[AQM_ACCOUNT_MAX], int slot)
{
  if (slot >= 0 && !used[slot] && s_account_slots[slot] != ACCOUNT_SLOT_RESETTING &&
      s_accounts[slot].present && s_accounts[slot].enabled)
  {
    order->slots[order->count++] = (unsigned)slot;
    used[slot] = true;
  }
}

static void resolve_home_order(void)
{
  management_home_order_t ranked = {0};
  bool used[AQM_ACCOUNT_MAX] = {false};
  for (unsigned i = 0; i < s_display_preferences.count; i++)
  {
    int slot = account_lookup(s_display_preferences.order[i], true);
    append_home_slot(&ranked, used, slot);
  }
  for (unsigned slot = 0; slot < s_account_limit; slot++)
  {
    append_home_slot(&ranked, used, slot);
  }
  memset(&s_home_order, 0, sizeof(s_home_order));
  memset(used, 0, sizeof(used));
  int right = account_lookup(s_display_preferences.home[1], true);
  for (unsigned side = 0; side < 2; side++)
  {
    unsigned before = s_home_order.count;
    int slot = account_lookup(s_display_preferences.home[side], true);
    append_home_slot(&s_home_order, used, slot);
    for (unsigned i = 0; i < ranked.count && s_home_order.count == before; i++)
    {
      int fallback = (int)ranked.slots[i];
      if (side != 0 || fallback != right)
      {
        append_home_slot(&s_home_order, used, fallback);
      }
    }
  }
  for (unsigned i = 0; i < ranked.count; i++)
  {
    append_home_slot(&s_home_order, used, (int)ranked.slots[i]);
  }
  s_home_order_dirty = false;
}

bool management_home_snapshot(management_account_t *accounts, management_home_order_t *order,
                              uint32_t timeout_ms)
{
  if (!order || !s_lock)
  {
    return false;
  }
  int64_t started = esp_timer_get_time();
  BaseType_t locked = xSemaphoreTake(s_lock, pdMS_TO_TICKS(timeout_ms));
  if (locked != pdTRUE)
  {
    return false;
  }
  int64_t now = esp_timer_get_time();
  bool account_due = account_read_due(now);
  bool preferences_due = !s_display_preferences.loaded && now >= s_display_preferences_retry_at;
  if (account_due || preferences_due)
  {
    uint32_t remaining = config_wait_remaining(started, timeout_ms);
    esp_err_t volume = device_storage_config_begin(remaining);
    if (volume == ESP_OK)
    {
      if (account_due)
      {
        load_accounts();
      }
      if (preferences_due)
      {
        s_display_preferences_retry_at = now + 250000;
        record_read_status_t status = RECORD_MISSING;
        cJSON *record = management_record_store_read_checked(0, 6, &status);
        if (status == RECORD_VALID || status == RECORD_MISSING || status == RECORD_CORRUPT)
        {
          const cJSON *value = cJSON_GetObjectItemCaseSensitive(record, "value");
          set_display_preferences(value);
        }
        cJSON_Delete(record);
      }
      device_storage_config_end();
    }
  }
  if (s_home_order_dirty)
  {
    resolve_home_order();
  }
  if (accounts)
  {
    memcpy(accounts, s_accounts, s_account_limit * sizeof(*s_accounts));
    for (unsigned slot = 0; slot < s_account_limit; slot++)
    {
      if (s_account_slots[slot] == ACCOUNT_SLOT_RESETTING)
      {
        memset(&accounts[slot], 0, sizeof(accounts[slot]));
      }
    }
  }
  *order = s_home_order;
  xSemaphoreGive(s_lock);
  return true;
}
esp_err_t management_init(void)
{
  if (s_lock)
  {
    return ESP_OK;
  }
  esp_err_t secure = management_security_init();
  if (secure != ESP_OK)
  {
    return secure;
  }
  esp_err_t proxy_ready = device_proxy_init();
  if (proxy_ready != ESP_OK)
  {
    return proxy_ready;
  }
  bool generated = management_random(&s_account_list_revision, sizeof(s_account_list_revision));
  if (!generated)
  {
    return ESP_FAIL;
  }
  uint8_t mac[6];
  esp_err_t mac_result = esp_read_mac(mac, ESP_MAC_WIFI_STA);
  if (mac_result != ESP_OK)
  {
    return mac_result;
  }
  snprintf(s_id, sizeof(s_id), "AQM-%02X%02X%02X%02X%02X%02X", mac[0], mac[1],
           mac[2], mac[3], mac[4], mac[5]);
  esp_err_t lan_ready = lan_service_bootstrap();
  if (lan_ready != ESP_OK)
  {
    return lan_ready;
  }
  esp_err_t capture_ready = card_capture_init();
  if (capture_ready != ESP_OK)
  {
    return capture_ready;
  }
  bool extended = device_storage_config_select_boot_geometry();
  unsigned count = extended ? AQM_ACCOUNT_MAX : AQM_ACCOUNT_LIMIT_STANDARD;
  management_account_t *accounts = heap_caps_calloc(count, sizeof(*accounts),
                                                    MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  card_pair_t *layouts = heap_caps_calloc(count, sizeof(*layouts), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!accounts)
  {
    accounts = calloc(count, sizeof(*accounts));
  }
  if (!layouts)
  {
    layouts = calloc(count, sizeof(*layouts));
  }
  SemaphoreHandle_t lock = xSemaphoreCreateMutex();
  if (!accounts || !layouts || !lock)
  {
    free(accounts);
    free(layouts);
    if (lock)
    {
      vSemaphoreDelete(lock);
    }
    return ESP_ERR_NO_MEM;
  }
  s_account_limit = count;
  s_accounts = accounts;
  s_layouts = layouts;
  s_lock = lock;
  usb_device_set_request_handler(handle);
  return ESP_OK;
}
