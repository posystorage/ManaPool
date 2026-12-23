#pragma once
#include "management.h"
#include "cJSON.h"
typedef enum
{
  QUERY_TRANSPORT_DIAGNOSTIC_NONE,
  QUERY_TRANSPORT_DIAGNOSTIC_ASYNC,
  QUERY_TRANSPORT_DIAGNOSTIC_BLOCKING
} query_transport_diagnostic_t;
esp_err_t query_service_init(void);
/* Stops admission only. In-flight work and the shutdown barrier retain ownership. */
void query_set_low_battery(bool blocked);
typedef struct
{
  uint32_t wait_count, reuse_count, fallback_count;
  uint64_t wait_us;
} query_power_stats_t;
/* Time eligible for sleep, not CPU sleep residency. */
query_power_stats_t query_power_stats(void);
/* Rank automatic queries by the displayed card order and zero-based home page. */
void query_set_home_priority(const unsigned *slots, unsigned count, unsigned page);
bool query_schedule(unsigned account,bool candidate,uint32_t *job);
bool query_schedule_capture(unsigned account, bool candidate, bool capture,
                            query_transport_diagnostic_t diagnostic,
                            unsigned max_http_requests, uint32_t *job);
cJSON *query_result(unsigned account);
void query_card(unsigned account,card_data_t *out);
/* Leave out unchanged when the slot does not belong to expected_id. */
bool query_card_for_account(unsigned account, const char *expected_id, card_data_t *out,
                            uint32_t timeout_ms);
bool query_candidate_passed(unsigned account,uint32_t revision,uint32_t auth_revision);
void query_activated(unsigned account,uint32_t revision);
bool query_offline_activation_begin(unsigned account);
void query_offline_activation_finish(unsigned account, uint32_t revision);
bool query_credential_transition_begin(unsigned account);
void query_credential_transition_end(unsigned account);
void query_auth_changed(unsigned account,uint32_t revision);
void query_auth_replaced(unsigned account, uint32_t revision);
bool query_service_busy(void);
bool query_battery_sample_loaded(int64_t sampled_us, uint32_t recovery_ms);
esp_err_t query_quiesce(void);
void query_resume(void);
bool query_forget(unsigned account);
bool query_cache_generation_matches(unsigned account, uint32_t generation);
void query_account_changed(unsigned account, bool enabled, const char *account_id, bool snapshot_only);
