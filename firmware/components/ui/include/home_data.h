#pragma once

#include "aqm_ui.h"
#include "management.h"
#include "cJSON.h"

/* Minute-aligned Unix time for card countdowns, or zero before clock sync. */
int64_t aqm_home_display_now(int64_t wall_time);

/* Keep accounts and order between collections so a busy writer leaves the last
 * published home identities in place. Pass zero-initialized state on boot. */
bool aqm_home_collect(aqm_snapshot_t *snapshot,
                      management_account_t *accounts,
                      management_home_order_t *order, bool stacked,
                      int64_t wall_time, uint32_t timeout_ms);
void aqm_home_collect_layouts(aqm_snapshot_t *snapshot, bool stacked);
bool aqm_home_collect_preview(aqm_snapshot_t *snapshot, const management_account_t *account,
                              unsigned slot, bool stacked, int64_t wall_time,
                              card_status_icon_t status_icon, const cJSON *preview);
