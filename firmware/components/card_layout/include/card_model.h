#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "device-card-geometry.h"
#define CARD_MAX_WIDGETS 24
#define CARD_MAX_METRICS 32
#define AQM_CARD_STATUS_PHASE_COUNT 12
#define AQM_CARD_LEGACY_NARROW_WIDTH 178
#define AQM_CARD_LEGACY_NARROW_HEIGHT 138
#define AQM_CARD_LEGACY_WIDE_WIDTH 366
#define AQM_CARD_LEGACY_WIDE_HEIGHT 66
typedef enum
{
  CARD_STATUS_ICON_NONE,
  CARD_STATUS_ICON_RIGHT,
  CARD_STATUS_ICON_LEFT
} card_status_icon_t;
typedef struct {
  char tag[97],label[97],value[64],unit[64],reset_at[97],status[97],pool[97],window[97];
  int remaining_percent;
  uint32_t period_seconds;
  bool available;
} card_metric_t;
#define CARD_DATA_HEADER_FIELDS \
  char name[193], value[64], unit[64], caption[128], updated[64]; \
  bool valid; \
  card_status_icon_t status_icon; \
  uint8_t status_phase; \
  int remaining_percent; \
  char id[49], provider[32], account_name[193], remark[193], provider_name[97]; \
  uint8_t metric_count; \
  char plan_name[97]; \
  int64_t now;

typedef struct
{
  CARD_DATA_HEADER_FIELDS
} card_data_header_t;

typedef struct
{
  union
  {
    card_data_header_t data;
    struct
    {
      CARD_DATA_HEADER_FIELDS
    };
  };
  card_metric_t metrics[CARD_MAX_METRICS];
} card_data_t;

typedef struct
{
  card_data_header_t data;
  card_metric_t *metrics;
} card_compact_t;
#undef CARD_DATA_HEADER_FIELDS
typedef enum { CARD_TEXT, CARD_VALUE, CARD_BAR, CARD_LINE, CARD_BADGE } card_widget_type_t;
typedef enum {
  CARD_STATIC,
  CARD_NAME,
  CARD_AMOUNT,
  CARD_UNIT,
  CARD_STATUS,
  CARD_UPDATED,
  CARD_PERCENT,
  CARD_ACCOUNT_NAME,
  CARD_REMARK,
  CARD_PROVIDER_NAME,
  CARD_METRIC_LABEL,
  CARD_RESET_AT,
  CARD_PLAN_NAME,
  CARD_RESET_IN,
  CARD_DISPLAY_NAME,
  CARD_VALUE_UNIT,
  CARD_DATE_TIME
} card_binding_t;
typedef struct {
  char id[33], text[97];
  uint16_t x, y, width, height;
  uint8_t font, type, binding;
  char metric_tag[97];
  bool visible;
  bool hide_when_unavailable;
  int16_t utc_offset_minutes;
  char visible_when_positive[97];
} card_widget_t;
typedef struct {
  uint32_t revision;
  uint16_t width, height;
  uint8_t count;
  bool valid;
  uint8_t schema_version;
  card_widget_t widgets[CARD_MAX_WIDGETS];
} card_layout_t;
