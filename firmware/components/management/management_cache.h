#pragma once

#include "management_query_store.h"

bool management_cache_value_valid(const cJSON *value);
bool management_cache_account_matches(unsigned id, const management_account_t *account,
                                       const cJSON *value);

/* The caller holds the management lock and configuration volume lease. */
const char *management_cache_migrate_account(unsigned id, const management_account_t *account);
management_cache_status_t management_cache_store(unsigned id, const management_account_t *account,
                                                 const management_cache_snapshot_t *snapshot);
management_cache_status_t management_cache_restore(unsigned id, const management_account_t *account,
                                                   management_cache_restore_t *restored, bool display_only);
