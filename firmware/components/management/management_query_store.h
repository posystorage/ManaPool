#pragma once

#include "management.h"
#include "cJSON.h"

bool management_query_account(unsigned slot, management_account_t *out);

/* Returned objects belong to the caller. These calls take only short storage locks. */
cJSON *management_record(unsigned id, int kind, uint32_t *revision);
cJSON *management_record_read(unsigned id, int kind, uint32_t *revision, const char **error,
                              char credential_identity[65]);
bool management_commit(unsigned id, int kind, uint32_t expected, const cJSON *value);

/* Cache snapshots contain only the display projection and its identity. */
typedef struct
{
  cJSON *data;
  uint32_t bundle_revision;
  uint32_t query_generation;
  uint32_t query_job;
  int64_t queried_at;
  char account[49];
  char provider[32];
  char credential_identity[65];
} management_cache_snapshot_t;

typedef enum
{
  MANAGEMENT_CACHE_OK,
  MANAGEMENT_CACHE_ABSENT,
  MANAGEMENT_CACHE_RETRY,
  MANAGEMENT_CACHE_PRESERVED,
  MANAGEMENT_CACHE_BUSY,
  MANAGEMENT_CACHE_STALE,
} management_cache_status_t;

typedef struct
{
  cJSON *data;
  uint32_t record_revision;
  uint32_t bundle_revision;
  int64_t queried_at;
  int interval_seconds;
  bool account_known;
  bool account_enabled;
  bool freshness_pending;
} management_cache_restore_t;

bool management_cache_capture(const cJSON *data, int64_t queried_at, const char *credential_identity,
                              const management_account_t *account, uint32_t bundle_revision,
                              management_cache_snapshot_t *snapshot);
cJSON *management_cache_capture_card(const card_compact_t *card);
bool management_cache_has_quota(const cJSON *data);
bool management_cache_loses_quota(const char *provider, const cJSON *previous, const cJSON *next);
const char *management_cache_partial_status(const cJSON *data);
management_cache_status_t management_cache_save(unsigned id, uint32_t generation,
                                                const management_cache_snapshot_t *snapshot);
/* A readable alternate can supply display data while a newer record is retried. */
management_cache_status_t management_cache_load(unsigned id, management_cache_restore_t *restored,
                                                uint32_t timeout_ms);
/* Restores account-owned display data without validating query freshness. */
management_cache_status_t management_cache_load_display(unsigned id, management_cache_restore_t *restored,
                                                        uint32_t timeout_ms);
