#pragma once

#include "management_query_store.h"

#define MANAGEMENT_SNAPSHOT_SOURCE "desktop_snapshot"
const char *management_snapshot_read(unsigned id, const management_account_t *account, cJSON **result);
const char *management_snapshot_put(unsigned id, const management_account_t *account, const cJSON *request,
                                    uint32_t active_revision, cJSON **result);

bool management_cache_value_valid(const cJSON *value);
bool management_cache_account_matches(unsigned id, const management_account_t *account,
                                       const cJSON *value);

/* The caller holds the management lock and configuration volume lease. */
const char *management_cache_migrate_account(unsigned id, const management_account_t *account);
management_cache_status_t management_cache_store(unsigned id, const management_account_t *account,
                                                 const management_cache_snapshot_t *snapshot);
management_cache_status_t management_cache_restore(unsigned id, const management_account_t *account,
                                                   management_cache_restore_t *restored, bool display_only);
