#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "cJSON.h"
#include "management.h"

typedef enum
{
  MANAGEMENT_RECORD_LAYOUT,
  MANAGEMENT_RECORD_CREDENTIALS,
  MANAGEMENT_RECORD_SCRIPT,
  MANAGEMENT_RECORD_BUNDLE,
  MANAGEMENT_RECORD_CANDIDATE,
  MANAGEMENT_RECORD_ACCOUNT,
  MANAGEMENT_RECORD_DISPLAY,
  MANAGEMENT_RECORD_CACHE,
  MANAGEMENT_RECORD_SETTINGS,
  MANAGEMENT_RECORD_CARDS,
} management_record_kind_t;

typedef enum
{
  RECORD_MISSING,
  RECORD_VALID,
  RECORD_CORRUPT,
  RECORD_READ_FAILED,
} record_read_status_t;

const char *management_record_slot_name(unsigned id);
int management_record_request_kind(const char *name);
bool management_record_value_valid(int kind, const cJSON *value);
bool management_record_value_validate(int kind, const cJSON *value, bool *read_failed);
const char *management_record_read_error(record_read_status_t status);

/* Call with the management lock and a configuration volume lease held.
 * Loaded objects belong to the caller. */
cJSON *management_record_store_read(int id, int kind, bool *exists);
cJSON *management_record_store_read_checked(int id, int kind, record_read_status_t *status);
/* Probe files that may belong to an account whose committed metadata is missing.
 * RECORD_MISSING means none exist. RECORD_CORRUPT means their identity is unknown. */
record_read_status_t management_record_store_probe_account_data(unsigned id);
/* The display can fall back to a matching alternate when the newest record
 * belongs to a different account or one of the slots cannot be read. */
cJSON *management_record_store_read_cache(unsigned id, const management_account_t *account,
                                          uint32_t *latest_revision, record_read_status_t *status);
bool management_record_store_save(int id, int kind, uint32_t revision, const cJSON *value);
/* Use the selected matching record revision as the alternate-slot guard for
 * space reclamation. A zero revision means there is no account history. */
bool management_record_store_save_cache(unsigned id, const management_account_t *account,
                                        uint32_t revision, uint32_t kept_revision, const cJSON *value);
bool management_record_store_tombstone(int id, uint32_t revision, const cJSON *value);
bool management_record_store_remove_account(unsigned id);
bool management_record_store_remove_prior_credentials(unsigned id, uint32_t revision);

void management_record_store_clear_capacity_error(void);
bool management_record_store_capacity_error(void);
