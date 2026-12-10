#pragma once
#include "card_model.h"
#include "cJSON.h"
bool card_layout_parse(const cJSON *json, card_layout_t *out);
bool card_layout_parse_device(const cJSON *json, bool stacked, card_layout_t *out);
const card_metric_t *card_layout_metric(const card_data_t *data, const char *tag);
card_status_icon_t card_status_icon_parse(const cJSON *json);
void card_data_parse(const cJSON *json,card_data_t *out);
bool card_data_valid(const cJSON *json);
/* A successful check guarantees parsing can proceed without allocating metrics. */
bool card_compact_can_parse_without_allocation(const cJSON *json, const card_compact_t *card);
/* Compact cards own an exact-count metric allocation. Initialize with {0}.
 * Failed writes leave the destination unchanged. */
bool card_compact_parse(const cJSON *json, card_compact_t *out);
bool card_compact_store(card_compact_t *out, const card_data_header_t *data, const card_metric_t *metrics);
/* Only the metric_count entries read by renderers are copied. */
void card_compact_expand(const card_compact_t *source, card_data_t *out);
void card_compact_clear(card_compact_t *card);
/* now and reset are Unix seconds; ISO8601 reset strings may include an offset. */
void card_reset_in(const char *reset,int64_t now,char *out,size_t capacity);
void card_reset_in_zh(const char *reset,int64_t now,char *out,size_t capacity);
const char *card_brand_name(const char *provider);
const char *card_plan_tag(const char *provider,const char *plan);
void card_value_unit(const char *value,const char *unit,bool available,char *out,size_t capacity);
/* Fixed UTC offset; output MM/DD HH:mm with an optional literal prefix. */
bool card_date_time(const char *value,int offset_minutes,const char *prefix,char *out,size_t capacity);
