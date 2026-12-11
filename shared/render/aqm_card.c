#include "aqm_card.h"
#include "card_layout.h"
#include <stdio.h>
#include <string.h>
#include <ctype.h>
#include <stdlib.h>
#include <math.h>
LV_FONT_DECLARE(ui_font_10);
LV_FONT_DECLARE(ui_font_12);
LV_FONT_DECLARE(ui_font_14);
LV_FONT_DECLARE(ui_font_18);
LV_FONT_DECLARE(ui_font_24);
LV_FONT_DECLARE(ui_font_40);
static const lv_font_t *font(unsigned size) {
  return size == 40   ? &ui_font_40
         : size == 24 ? &ui_font_24
         : size == 18 ? &ui_font_18
         : size == 12 ? &ui_font_12
         : size == 10 ? &ui_font_10
                      : &ui_font_14;
}
static int text_width(const char *s,const lv_font_t *f) {
  lv_point_t size;lv_text_get_size(&size,s,f,0,0,32767,LV_TEXT_FLAG_EXPAND);return size.x;
}
static void single_line(char *out,size_t capacity,const char *s,const lv_font_t *f,int width) {
  size_t n=0;
  while(*s&&n+1<capacity){
    char c=*s++;out[n++]=((unsigned char)c<32)?' ':c;
  }
  /* Do not retain a partial UTF-8 code point at the buffer boundary. */
  if(*s&&((unsigned char)*s&0xc0)==0x80){while(n&&((unsigned char)out[n-1]&0xc0)==0x80)n--;if(n)n--;}
  out[n]=0;
  if(text_width(out,f)<=width)return;
  while(n) {
    n--;while(n&&((unsigned char)out[n]&0xc0)==0x80)n--;
    out[n]=0;
    if(n+4<=capacity){memcpy(out+n,"...",4);if(text_width(out,f)<=width)return;out[n]=0;}
  }
  strcpy(out,"...");while(out[0]&&text_width(out,f)>width)out[strlen(out)-1]=0;
}
static bool nonblank(const char *s){while(*s){if(!isspace((unsigned char)*s))return true;s++;}return false;}
enum { STATUS_SIZE = 11, STATUS_GAP = 5, STATUS_LEFT_INSET = 4 };
static const uint16_t status_waiting[STATUS_SIZE] = {
  0x0000, 0x0000, 0x3f80, 0x1100, 0x0a00, 0x0400, 0x0a00, 0x1100, 0x3f80, 0x0000, 0x0000
};
static const uint16_t status_cached[STATUS_SIZE] = {
  0x1f00, 0x2080, 0x4440, 0x4440, 0x8420, 0x8720, 0x8020, 0x4040, 0x4040, 0x2080, 0x1f00
};
static const uint16_t status_live[STATUS_SIZE] = {
  0x0000, 0x0040, 0x00c0, 0x0180, 0x4300, 0x6600, 0x3c00, 0x1800, 0x0000, 0x0000, 0x0000
};
static const uint16_t status_warning[STATUS_SIZE] = {
  0x1f00, 0x2080, 0x4440, 0x4440, 0x8420, 0x8420, 0x8020, 0x4440, 0x4040, 0x2080, 0x1f00
};
static const uint16_t status_spinner[AQM_CARD_STATUS_PHASE_COUNT][STATUS_SIZE] = {
  {0x1f00, 0x3180, 0x4000, 0xc000, 0x8000, 0x8020, 0x0020, 0x0060, 0x60c0, 0x3f80, 0x0400},
  {0x0e00, 0x3f80, 0x60c0, 0x4040, 0xc060, 0xc060, 0xc000, 0x4000, 0x6000, 0x3c00, 0x0c00},
  {0x0e00, 0x3f80, 0x60c0, 0x4040, 0xc060, 0xc060, 0xc060, 0x4040, 0x6000, 0x2000, 0x0000},
  {0x0e00, 0x3f80, 0x60c0, 0x4040, 0xc060, 0xc060, 0xc060, 0x4040, 0x00c0, 0x0180, 0x0000},
  {0x0e00, 0x3f80, 0x60c0, 0x4040, 0xc060, 0xc060, 0x0060, 0x0040, 0x00c0, 0x0780, 0x0600},
  {0x0e00, 0x3f80, 0x60c0, 0x0040, 0x0060, 0x0060, 0x0060, 0x0040, 0x00c0, 0x1f80, 0x0e00},
  {0x0e00, 0x1f80, 0x00c0, 0x0040, 0x0060, 0x0060, 0x0060, 0x4040, 0x60c0, 0x3f80, 0x0e00},
  {0x0600, 0x0780, 0x00c0, 0x0040, 0x0060, 0xc060, 0xc060, 0x4040, 0x60c0, 0x3f80, 0x0e00},
  {0x0000, 0x0080, 0x00c0, 0x4040, 0xc060, 0xc060, 0xc060, 0x4040, 0x60c0, 0x3f80, 0x0e00},
  {0x0000, 0x3000, 0x6000, 0x4040, 0xc060, 0xc060, 0xc060, 0x4040, 0x60c0, 0x3f80, 0x0e00},
  {0x0c00, 0x3c00, 0x6000, 0x4000, 0xc000, 0xc060, 0xc060, 0x4040, 0x60c0, 0x3f80, 0x0e00},
  {0x0e00, 0x3f00, 0x6000, 0x4000, 0xc000, 0xc000, 0xc000, 0x4000, 0x60c0, 0x3f80, 0x0e00},
};

bool aqm_card_status_spinning(const card_data_t *data)
{
  if (data->status_icon == CARD_STATUS_ICON_NONE)
  {
    return false;
  }
  int running = strcmp(data->caption, "QUERY_RUNNING");
  int queued = strcmp(data->caption, "QUERY_QUEUED");
  return running == 0 || queued == 0;
}

static const uint16_t status_network[STATUS_SIZE] = {
  0x0000, 0x3f80, 0x4060, 0x80c0, 0x1f80, 0x2300, 0x0640, 0x0f00, 0x1800, 0x3400, 0x0000
};
static const uint16_t status_auth[STATUS_SIZE] = {
  0x0e00, 0x1100, 0x2080, 0x2080, 0x7fc0, 0x4040, 0x4440, 0x4440, 0x4040, 0x4040, 0x7fc0
};
static const uint16_t status_snapshot[STATUS_SIZE] = {
  0x0000, 0xffe0, 0x8020, 0x8020, 0x8020, 0x8020, 0x8020, 0xffe0, 0x0400, 0x1f00, 0x0000
};

aqm_card_state_t aqm_card_state(const char *caption)
{
  int stale = strncmp(caption, "STALE / ", 8);
  const char *reason = stale == 0 ? caption + 8 : caption;
  int snapshot = strcmp(reason, "DESKTOP_SNAPSHOT");
  int waiting = strcmp(reason, "WAITING_SNAPSHOT");
  if (snapshot == 0 || waiting == 0)
  {
    return snapshot == 0 ? AQM_CARD_SNAPSHOT : AQM_CARD_WAIT_SNAPSHOT;
  }
  int auth = strncmp(reason, "AUTH_", 5);
  int forbidden = strcmp(reason, "ACCOUNT_FORBIDDEN");
  int limited = strcmp(reason, "AUTH_REFRESH_RATE_LIMITED");
  if ((auth == 0 && limited != 0) || forbidden == 0)
  {
    return AQM_CARD_AUTH;
  }
  int network = strncmp(reason, "NETWORK_", 8);
  int clock = strcmp(reason, "TIME_NOT_SYNCED");
  int transport = strncmp(reason, "HTTP_TRANSPORT", 14);
  if (network == 0 || clock == 0 || transport == 0)
  {
    return AQM_CARD_NETWORK;
  }
  int models = strncmp(reason, "MODELS_", 7);
  int summary = strncmp(reason, "SUMMARY_", 8);
  int credits = strncmp(reason, "RESET_CREDITS_", 14);
  int partial = strcmp(reason, "partial");
  int truncated = strcmp(reason, "METRICS_TRUNCATED");
  int incomplete = strcmp(reason, "QUOTA_INCOMPLETE");
  if (models == 0 || summary == 0 || credits == 0 || partial == 0 || truncated == 0 || incomplete == 0)
  {
    return AQM_CARD_PARTIAL;
  }
  return stale == 0 ? AQM_CARD_CACHED : AQM_CARD_CURRENT;
}

static const uint16_t *status_glyph(const card_data_t *data)
{
  const char *caption = data->caption;
  bool spinning = aqm_card_status_spinning(data);
  if (spinning)
  {
    return status_spinner[data->status_phase % AQM_CARD_STATUS_PHASE_COUNT];
  }
  aqm_card_state_t state = aqm_card_state(caption);
  switch (state)
  {
    case AQM_CARD_CACHED:
      return status_cached;
    case AQM_CARD_AUTH:
      return status_auth;
    case AQM_CARD_NETWORK:
      return status_network;
    case AQM_CARD_PARTIAL:
      return status_warning;
    case AQM_CARD_SNAPSHOT:
    case AQM_CARD_WAIT_SNAPSHOT:
      return status_snapshot;
    default:
      break;
  }
  int unavailable = strcmp(caption, "QUERY_UNAVAILABLE");
  if (unavailable == 0)
  {
    return status_warning;
  }
  if (data->valid)
  {
    return status_live;
  }
  int first = strcmp(caption, "WAITING_FIRST_QUERY");
  int offline = strcmp(caption, "NETWORK_UNAVAILABLE");
  int time_pending = strcmp(caption, "TIME_NOT_SYNCED");
  int inactive = strcmp(caption, "CONFIG_NOT_ACTIVE");
  const uint16_t *glyph = !caption[0] || first == 0 || offline == 0 ||
                           time_pending == 0 || inactive == 0
                           ? status_waiting
                           : status_warning;
  return glyph;
}

void aqm_mono_bitmap_set(lv_obj_t *icon, const uint16_t *glyph)
{
  const void *previous = lv_obj_get_user_data(icon);
  if (previous != glyph)
  {
    lv_obj_set_user_data(icon, (void *)glyph);
    lv_obj_invalidate(icon);
  }
}

void aqm_card_status_set_phase(lv_obj_t *icon, uint8_t phase)
{
  const uint16_t *glyph = status_spinner[phase % AQM_CARD_STATUS_PHASE_COUNT];
  aqm_mono_bitmap_set(icon, glyph);
}

static void draw_mono_bitmap(lv_event_t *event)
{
  lv_obj_t *icon = lv_event_get_target_obj(event);
  const uint16_t *rows = lv_obj_get_user_data(icon);
  if (!rows)
  {
    return;
  }
  lv_layer_t *layer = lv_event_get_layer(event);
  lv_area_t bounds;
  lv_obj_get_coords(icon, &bounds);
  lv_draw_rect_dsc_t style;
  lv_draw_rect_dsc_init(&style);
  style.bg_color = lv_color_black();
  style.bg_opa = LV_OPA_COVER;
  int width = bounds.x2 - bounds.x1 + 1;
  int height = bounds.y2 - bounds.y1 + 1;
  int stride = (width + 15) / 16;
  for (int y = 0; y < height; y++)
  {
    const uint16_t *row = rows + y * stride;
    int x = 0;
    while (x < width)
    {
      if (!(row[x / 16] & (0x8000U >> (x % 16))))
      {
        x++;
        continue;
      }
      int first = x++;
      while (x < width && (row[x / 16] & (0x8000U >> (x % 16))))
      {
        x++;
      }
      lv_area_t line = {bounds.x1 + first, bounds.y1 + y, bounds.x1 + x - 1, bounds.y1 + y};
      lv_draw_rect(layer, &style, &line);
    }
  }
}

lv_obj_t *aqm_mono_bitmap_create(lv_obj_t *parent, int width, int height,
                                const uint16_t *rows)
{
  lv_obj_t *icon = lv_obj_create(parent);
  lv_obj_remove_style_all(icon);
  lv_obj_set_size(icon, width, height);
  lv_obj_remove_flag(icon, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_add_event_cb(icon, draw_mono_bitmap, LV_EVENT_DRAW_MAIN, NULL);
  lv_obj_set_user_data(icon, (void *)rows);
  return icon;
}

lv_obj_t *aqm_card_status_create(lv_obj_t *parent)
{
  lv_obj_t *icon = aqm_mono_bitmap_create(parent, STATUS_SIZE, STATUS_SIZE, NULL);
  lv_color_t background = lv_color_white();
  lv_obj_set_style_bg_color(icon, background, 0);
  lv_obj_set_style_bg_opa(icon, LV_OPA_COVER, 0);
  lv_obj_add_flag(icon, LV_OBJ_FLAG_HIDDEN);
  return icon;
}

static int title_widget(const card_layout_t *layout, lv_obj_t **widgets, card_binding_t binding)
{
  int title = -1;
  for (unsigned i = 0; i < layout->count; i++)
  {
    const card_widget_t *w = &layout->widgets[i];
    if (w->binding != binding || (w->type != CARD_TEXT && w->type != CARD_VALUE) || !widgets[i])
    {
      continue;
    }
    bool hidden = lv_obj_has_flag(widgets[i], LV_OBJ_FLAG_HIDDEN);
    if (!hidden && (title < 0 || w->y < layout->widgets[title].y))
    {
      title = (int)i;
    }
  }
  return title;
}

static int status_title(const card_layout_t *layout, lv_obj_t **widgets)
{
  int title = title_widget(layout, widgets, CARD_PROVIDER_NAME);
  if (title < 0)
  {
    title = title_widget(layout, widgets, CARD_NAME);
  }
  return title;
}

static bool status_title_width(const card_layout_t *layout, int title, bool left,
                               int *heading_x, int *icon_x, int *maximum)
{
  const card_widget_t *w = &layout->widgets[title];
  int end = layout->width - STATUS_GAP;
  for (unsigned i = 0; i < layout->count; i++)
  {
    const card_widget_t *plan = &layout->widgets[i];
    if (plan->visible && plan->binding == CARD_PLAN_NAME &&
        plan->x > w->x && plan->x < end &&
        plan->y < w->y + w->height && w->y < plan->y + plan->height)
    {
      end = plan->x - STATUS_GAP;
    }
  }
  *heading_x = w->x;
  *icon_x = 0;
  if (left)
  {
    *icon_x = w->x - STATUS_GAP - STATUS_SIZE;
    if (*icon_x < STATUS_LEFT_INSET)
    {
      *icon_x = STATUS_LEFT_INSET;
    }
    *heading_x = *icon_x + STATUS_SIZE + STATUS_GAP;
    int title_end = w->x + w->width;
    if (title_end < end)
    {
      end = title_end;
    }
  }
  else
  {
    end -= STATUS_GAP + STATUS_SIZE;
  }
  int available = end - *heading_x;
  *maximum = available < w->width ? available : w->width;
  return available > 0;
}

void aqm_card_status_update(lv_obj_t *icon, const card_layout_t *layout,
                            const card_data_t *data, lv_obj_t **widgets)
{
  if (!layout)
  {
    lv_obj_set_pos(icon, STATUS_LEFT_INSET, 15);
    aqm_mono_bitmap_set(icon, status_warning);
    lv_obj_remove_flag(icon, LV_OBJ_FLAG_HIDDEN);
    return;
  }
  if (data->status_icon == CARD_STATUS_ICON_NONE)
  {
    lv_obj_add_flag(icon, LV_OBJ_FLAG_HIDDEN);
    return;
  }

  int title = status_title(layout, widgets);
  bool left = data->status_icon == CARD_STATUS_ICON_LEFT;
  bool placed = false;
  if (title >= 0)
  {
    const card_widget_t *w = &layout->widgets[title];
    int heading_x;
    int icon_x;
    int maximum;
    bool fits = status_title_width(layout, title, left, &heading_x, &icon_x, &maximum);
    if (fits)
    {
      lv_obj_t *heading = widgets[title];
      const lv_font_t *heading_font = font(w->font);
      char label[256];
      const char *source = lv_label_get_text(heading);
      single_line(label, sizeof(label), source, heading_font, maximum);
      int y = w->y + (heading_font->line_height - STATUS_SIZE) / 2;
      int text_changed = strcmp(label, source);
      if (text_changed != 0)
      {
        lv_label_set_text(heading, label);
      }
      lv_obj_set_x(heading, heading_x);
      lv_obj_set_width(heading, maximum);
      if (!left)
      {
        int content_width = text_width(label, heading_font);
        icon_x = heading_x + content_width + STATUS_GAP;
      }
      lv_obj_align(icon, LV_ALIGN_TOP_LEFT, icon_x, y);
      placed = true;
    }
  }
  if (!placed)
  {
    /* Existing custom layouts may omit a title or leave no space beside it. */
    lv_align_t align = left ? LV_ALIGN_TOP_LEFT : LV_ALIGN_TOP_RIGHT;
    int offset = left ? STATUS_LEFT_INSET : -4;
    lv_obj_align(icon, align, offset, 3);
  }
  const uint16_t *glyph = status_glyph(data);
  aqm_mono_bitmap_set(icon, glyph);
  lv_obj_remove_flag(icon, LV_OBJ_FLAG_HIDDEN);
}
void aqm_card_build(lv_obj_t *parent, const card_layout_t *layout,
                    const card_data_t *data, lv_obj_t **widgets)
{
  for (unsigned i = 0; i < layout->count; i++) {
    const card_widget_t *w = &layout->widgets[i];
    bool shape = w->type == CARD_BAR || w->type == CARD_LINE;
    bool badge=w->type==CARD_BADGE;
    lv_obj_t *o = shape||badge ? lv_obj_create(parent) : lv_label_create(parent);
    lv_obj_remove_style_all(o);
    lv_obj_set_pos(o, w->x, w->y);
    lv_obj_set_size(o, w->width, w->height);
    lv_obj_remove_flag(o, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    if (shape) {
      lv_obj_set_style_bg_color(o, lv_color_black(), 0);
      lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
      if(w->type==CARD_BAR) {
        lv_obj_set_style_bg_color(o,lv_color_white(),0);
        lv_obj_set_style_border_color(o,lv_color_black(),0);
        lv_obj_set_style_border_width(o,1,0);
        lv_obj_t *fill=lv_obj_create(o);
        lv_obj_remove_style_all(fill);
        lv_obj_remove_flag(fill,LV_OBJ_FLAG_CLICKABLE|LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_set_pos(fill,0,0);
        lv_obj_set_style_bg_color(fill,lv_color_black(),0);
        lv_obj_set_style_bg_opa(fill,LV_OPA_COVER,0);
      }
    } else {
      lv_obj_t *label=o;
      if(badge){
        lv_obj_set_style_bg_color(o,lv_color_black(),0);lv_obj_set_style_bg_opa(o,LV_OPA_COVER,0);
        lv_obj_set_style_radius(o,2,0);
        label=lv_label_create(o);lv_obj_remove_style_all(label);lv_obj_set_size(label,w->width>4?w->width-4:1,LV_SIZE_CONTENT);
        lv_obj_set_style_text_align(label,LV_TEXT_ALIGN_CENTER,0);lv_obj_center(label);
      }
      lv_label_set_long_mode(label,layout->schema_version>=3?LV_LABEL_LONG_CLIP:(w->binding==CARD_NAME||w->binding==CARD_ACCOUNT_NAME||w->binding==CARD_PROVIDER_NAME||w->binding==CARD_PLAN_NAME||w->binding==CARD_REMARK)?LV_LABEL_LONG_DOT:LV_LABEL_LONG_CLIP);
      lv_obj_set_style_text_font(label, font(w->font), 0);
      lv_obj_set_style_text_color(label, badge?lv_color_white():lv_color_black(), 0);
      lv_obj_set_style_text_line_space(label, layout->schema_version>=3?0:3, 0);
    }
    widgets[i] = o;
  }
  aqm_card_update(layout, data, widgets);
}
typedef struct
{
  const char *amount;
  const char *unit;
  int remaining;
  bool group_digits;
} card_reading_t;

static bool has_amount(const char *value)
{
  if (!value)
  {
    return false;
  }
  bool present = nonblank(value);
  int placeholder = strcmp(value, "--");
  return present && placeholder != 0;
}

static card_reading_t card_reading(const card_data_t *data, const card_metric_t *metric, bool tagged)
{
  card_reading_t reading = {.remaining = -1};
  if (!data->valid || (tagged && (!metric || !metric->available)))
  {
    return reading;
  }
  const char *value = tagged ? metric->value : data->value;
  bool present = has_amount(value);
  reading.amount = present ? value : NULL;
  reading.unit = tagged ? metric->unit : data->unit;
  int organization = strcmp(data->provider, "openai-usage");
  reading.group_digits = tagged && organization == 0;
  int remaining = tagged ? metric->remaining_percent : data->remaining_percent;
  if (remaining >= 0 && remaining <= 100)
  {
    reading.remaining = remaining;
  }
  return reading;
}

static bool ancillary_reading(const char *tag, const char *unit)
{
  int credits = strncmp(tag, "reset_credits.", sizeof("reset_credits.") - 1);
  int timestamp = strcmp(unit, "timestamp");
  return credits == 0 || timestamp == 0;
}

bool aqm_card_has_primary_reading(const card_data_t *data, const card_metric_t *metric)
{
  bool ancillary = ancillary_reading(metric ? metric->tag : "", metric ? metric->unit : data->unit);
  card_reading_t reading = card_reading(data, metric, metric != NULL);
  return !ancillary && (reading.amount || reading.remaining >= 0);
}

static bool widget_uses_metric(const card_layout_t *layout, const card_widget_t *widget)
{
  /* v2 defined untagged widgets as unbound. v3 also carries migrated v1
   * widgets and allows them to read the original root fields. */
  return widget->metric_tag[0] || layout->schema_version == 2;
}

static bool widget_visible(const card_widget_t *widget, const card_data_t *data,
                           const card_metric_t *metric)
{
  if (!widget->visible ||
      (widget->hide_when_unavailable && (!data->valid || !metric || !metric->available)))
  {
    return false;
  }
  if (!widget->visible_when_positive[0])
  {
    return true;
  }
  if (data->valid)
  {
    for (unsigned i = 0; i < data->metric_count; i++)
    {
      const card_metric_t *guard = &data->metrics[i];
      int same_tag = strcmp(widget->visible_when_positive, guard->tag);
      if (same_tag == 0 && guard->available)
      {
        char *end;
        double value = strtod(guard->value, &end);
        return end != guard->value && !*end && isfinite(value) && value > 0;
      }
    }
  }
  return false;
}

static int reading_bar_width(const card_widget_t *widget, int remaining)
{
  if (widget->width <= 2 || widget->height <= 2 || remaining < 0)
  {
    return 0;
  }
  return (widget->width - 2) * remaining / 100;
}

/* Metric values stay unformatted in storage and numeric comparisons. */
static const char *group_decimal(const char *value, char *out, size_t capacity)
{
  size_t sign = value[0] == '-' || value[0] == '+' ? 1 : 0;
  size_t digits = strspn(value + sign, "0123456789");
  size_t length = strlen(value);
  size_t end = sign + digits;
  if (digits < 4 || (value[end] != '.' && value[end] != '\0') ||
      length + (digits - 1) / 3 >= capacity)
  {
    return value;
  }
  size_t written = 0;
  for (size_t index = 0; index < end; index++)
  {
    if (index > sign && (end - index) % 3 == 0)
    {
      out[written++] = ',';
    }
    out[written++] = value[index];
  }
  memcpy(out + written, value + end, length - end + 1);
  return out;
}

static const char *reading_text(card_binding_t binding, card_reading_t reading,
                                char *buffer, size_t capacity)
{
  char grouped[96];
  if (reading.group_digits && reading.amount)
  {
    reading.amount = group_decimal(reading.amount, grouped, sizeof(grouped));
  }
  if (binding == CARD_AMOUNT)
  {
    snprintf(buffer, capacity, "%s", reading.amount ? reading.amount : "--");
    return buffer;
  }
  if (binding == CARD_VALUE_UNIT && reading.amount)
  {
    card_value_unit(reading.amount, reading.unit, true, buffer, capacity);
    return buffer;
  }
  if (reading.remaining < 0)
  {
    return "--";
  }
  const char *format = binding == CARD_PERCENT ? "%d" : "%d%%";
  int written = snprintf(buffer, capacity, format, reading.remaining);
  if (written < 0)
  {
    return "--";
  }
  return buffer;
}

bool aqm_card_layout_shows_primary_reading(const card_layout_t *layout, const card_data_t *data)
{
  bool expects_text = false;
  bool shows_bar = false;
  for (unsigned i = 0; i < layout->count; i++)
  {
    const card_widget_t *widget = &layout->widgets[i];
    card_binding_t binding = widget->binding;
    if (!widget->visible || (binding != CARD_AMOUNT && binding != CARD_VALUE_UNIT && binding != CARD_PERCENT))
    {
      continue;
    }
    const card_metric_t *metric = card_layout_metric(data, widget->metric_tag);
    bool tagged = widget_uses_metric(layout, widget);
    const char *tag = metric ? metric->tag : widget->metric_tag;
    const char *unit = metric ? metric->unit : tagged ? "" : data->unit;
    bool ancillary = ancillary_reading(tag, unit);
    if (ancillary)
    {
      continue;
    }
    bool bar = widget->type == CARD_BAR;
    expects_text |= !bar;
    bool visible = widget_visible(widget, data, metric);
    if (!visible)
    {
      continue;
    }
    card_reading_t reading = card_reading(data, metric, tagged);
    if (bar)
    {
      int width = reading_bar_width(widget, reading.remaining);
      shows_bar |= width > 0;
      continue;
    }
    char formatted[256];
    const char *label = reading_text(binding, reading, formatted, sizeof(formatted));
    bool present = has_amount(label);
    if (!present)
    {
      continue;
    }
    char fitted[256];
    const lv_font_t *label_font = font(widget->font);
    int width = widget->width - (widget->type == CARD_BADGE ? 8 : 0);
    single_line(fitted, sizeof(fitted), label, label_font, width);
    size_t padding = strspn(fitted, " .");
    if (fitted[padding])
    {
      return true;
    }
  }
  /* A bar supports the quota text when the layout declares both. */
  return !expects_text && shows_bar;
}

void aqm_card_update(const card_layout_t *layout, const card_data_t *p,
                     lv_obj_t **widgets)
{
  for (unsigned i = 0; i < layout->count; i++)
  {
    const card_widget_t *w = &layout->widgets[i];
    lv_obj_t *o = widgets[i];
    if (!o)
    {
      continue;
    }
    const card_metric_t *m = card_layout_metric(p, w->metric_tag);
    bool show = widget_visible(w, p, m);
    if (!show)
    {
      lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN);
      continue;
    }
    if (w->type == CARD_LINE)
    {
      lv_obj_remove_flag(o, LV_OBJ_FLAG_HIDDEN);
      continue;
    }
    bool tagged = widget_uses_metric(layout, w);
    card_reading_t reading = card_reading(p, m, tagged);
    if (w->type == CARD_BAR)
    {
      lv_obj_remove_flag(o, LV_OBJ_FLAG_HIDDEN);
      lv_obj_t *fill = lv_obj_get_child(o, 0);
      if (fill)
      {
        int width = reading_bar_width(w, reading.remaining);
        if (width <= 0)
        {
          lv_obj_add_flag(fill, LV_OBJ_FLAG_HIDDEN);
        }
        else
        {
          lv_obj_remove_flag(fill,LV_OBJ_FLAG_HIDDEN);
          lv_obj_set_size(fill,width,w->height-2);
        }
      }
      continue;
    }
    const char *s = w->text;
    char percent[256];
    switch (w->binding) {
    case CARD_NAME:
      s = p->name;
      break;
    case CARD_AMOUNT:
    case CARD_PERCENT:
    case CARD_VALUE_UNIT:
      s = reading_text(w->binding, reading, percent, sizeof(percent));
      break;
    case CARD_UNIT:
      s = reading.unit ? reading.unit : "--";
      break;
    case CARD_STATUS:
      s = tagged ? (m && m->status[0]?m->status:"--") : p->caption[0] ? p->caption : p->valid ? "" : "等待首次数据";
      break;
    case CARD_UPDATED:
      s = p->updated[0] ? p->updated : "尚未同步";
      break;
    case CARD_ACCOUNT_NAME: s=p->account_name; break;
    case CARD_REMARK: s=p->remark; break;
    case CARD_PROVIDER_NAME: s=layout->schema_version>=3?card_brand_name(p->provider):p->provider_name; break;
    case CARD_METRIC_LABEL: s=m&&m->label[0]?m->label:"--"; break;
    case CARD_RESET_AT: s=m&&m->reset_at[0]?m->reset_at:"--"; break;
    case CARD_PLAN_NAME: s=layout->schema_version>=3?card_plan_tag(p->provider,p->plan_name):p->plan_name[0]?p->plan_name:"--"; break;
    case CARD_RESET_IN:
      if(layout->schema_version>=3)card_reset_in_zh(m?m->reset_at:NULL,p->now,percent,sizeof(percent));
      else card_reset_in(m?m->reset_at:NULL,p->now,percent,sizeof(percent));
      s=percent;break;
    case CARD_DISPLAY_NAME: s=nonblank(p->remark)?p->remark:p->account_name;break;
    case CARD_DATE_TIME:
    {
      bool valid_date = false;
      if (reading.amount)
      {
        valid_date = card_date_time(reading.amount, w->utc_offset_minutes, w->text,
                                    percent, sizeof(percent));
      }
      if (!valid_date)
      {
        lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN);
        continue;
      }
      s = percent;
      break;
    }
    default:
      break;
    }
    bool badge=w->type==CARD_BADGE;
    lv_obj_t *label=badge?lv_obj_get_child(o,0):o;
    if(badge&&(!nonblank(s)||!strcmp(s,"--"))){lv_obj_add_flag(o,LV_OBJ_FLAG_HIDDEN);continue;}
    if (p->status_icon != CARD_STATUS_ICON_NONE &&
        (w->type == CARD_TEXT || w->type == CARD_VALUE) &&
        (w->binding == CARD_PROVIDER_NAME || w->binding == CARD_NAME))
    {
      /* Choose the visible status title after all visibility changes have been applied. */
      lv_obj_remove_flag(o, LV_OBJ_FLAG_HIDDEN);
      continue;
    }
    char line[256];
    if(layout->schema_version>=3){single_line(line,sizeof(line),s,font(w->font),w->width-(badge?8:0));s=line;}
    if (strcmp(lv_label_get_text(label), s))lv_label_set_text(label, s);
    if(badge){
      int content=text_width(s,font(w->font));
      int width=content+8;if(width>w->width)width=w->width;
      int height=font(w->font)->line_height+4;if(height>w->height)height=w->height;
      lv_obj_set_size(o,width,height);
      lv_obj_set_pos(o,w->x+w->width-width,w->y+(w->height-height)/2);
      lv_obj_set_size(label,width>8?width-8:1,font(w->font)->line_height);
      lv_obj_center(label);
    }
    lv_obj_remove_flag(o, LV_OBJ_FLAG_HIDDEN);
  }
  if (p->status_icon != CARD_STATUS_ICON_NONE)
  {
    int title = status_title(layout, widgets);
    int heading_x = 0;
    int icon_x = 0;
    int maximum = 0;
    bool title_fits = false;
    if (title >= 0)
    {
      bool left = p->status_icon == CARD_STATUS_ICON_LEFT;
      title_fits = status_title_width(layout, title, left, &heading_x, &icon_x, &maximum);
    }
    for (unsigned i = 0; i < layout->count; i++)
    {
      const card_widget_t *w = &layout->widgets[i];
      lv_obj_t *label = widgets[i];
      if (!label || lv_obj_has_flag(label, LV_OBJ_FLAG_HIDDEN) ||
          (w->type != CARD_TEXT && w->type != CARD_VALUE) ||
          (w->binding != CARD_PROVIDER_NAME && w->binding != CARD_NAME))
      {
        continue;
      }
      const char *source = p->name;
      if (w->binding == CARD_PROVIDER_NAME)
      {
        source = layout->schema_version >= 3 ? card_brand_name(p->provider) : p->provider_name;
      }
      char line[256];
      if (layout->schema_version >= 3)
      {
        single_line(line, sizeof(line), source, font(w->font), w->width);
        source = line;
      }
      char status_line[256];
      if ((int)i == title && title_fits)
      {
        single_line(status_line, sizeof(status_line), source, font(w->font), maximum);
        source = status_line;
      }
      const char *current = lv_label_get_text(label);
      int changed = strcmp(current, source);
      if (changed != 0)
      {
        lv_label_set_text(label, source);
      }
    }
  }
}
