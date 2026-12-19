#include "aqm_ui.h"
#include "aqm_card.h"
#include "battery_estimate.h"
#include "card_layout.h"
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef ESP_PLATFORM
#include "sdkconfig.h"
#include "esp_heap_caps.h"
#include "display_st7305.h"
#endif
#ifndef CONFIG_AQM_STANDBY_ICON
#define CONFIG_AQM_STANDBY_ICON 0
#endif

LV_FONT_DECLARE(ui_font_10);
LV_FONT_DECLARE(ui_font_12);
LV_FONT_DECLARE(ui_font_14);
LV_FONT_DECLARE(ui_font_18);
LV_FONT_DECLARE(ui_font_24);
LV_FONT_DECLARE(ui_font_40);

enum
{
    HOME_WIDTH = AQM_CARD_PAGE_WIDTH,
    HOME_CARD_LEFT = AQM_CARD_HOME_LEFT,
    HOME_CARD_TOP = AQM_CARD_HOME_TOP,
    HOME_NARROW_CARD_GAP = AQM_CARD_HOME_SIDE_GAP,
    HOME_WIDE_CARD_GAP = AQM_CARD_HOME_STACK_GAP,
    HOME_CARDS_HEIGHT = AQM_CARD_NARROW_HEIGHT + 2 * AQM_CARD_BORDER,
    HOME_PREVIOUS_PAGE = 0,
    HOME_CURRENT_PAGE = 1,
    HOME_NEXT_PAGE = 2,
    HOME_PAGE_LIMIT = 3,
    HOME_MAX_PAGES = (AQM_ACCOUNT_MAX + 1) / 2,
    HOME_SLIDE_FRAMES = 6,
    STATUS_EDGE_INSET = 8,
    STATUS_ICON_TOP = 12,
    STATUS_ICON_HEIGHT = 12,
    STATUS_GROUP_GAP = 5,
    STATUS_BATTERY_GAP = 4,
    STATUS_WIFI_WARNING_GAP = 3,
    STATUS_OTA_TARGET_WIDTH = 44
};

#ifdef ESP_PLATFORM
_Static_assert(STATUS_ICON_TOP + STATUS_ICON_HEIGHT <= ST7305_STATUS_ROWS &&
               HOME_CARD_TOP >= ST7305_STATUS_ROWS,
               "Home cards and status icons must occupy separate panel windows");
#endif

typedef enum {
    NONE,
    OPEN_WIFI,
    OPEN_PROXY,
    TOGGLE_PROXY,
    OPEN_SETTINGS,
    PREV,
    NEXT,
    CARD_A,
    CARD_B,
    BACK,
    OPEN_DISPLAY,
    OPEN_INFO,
    OPEN_STORAGE,
    OPEN_TOUCH_FW,
    ASK_TOUCH_UPGRADE,
    SD_ACTION,
    OPEN_AUDIO,
    OPEN_DIAG,
    OPEN_POWER,
    TOUCH_30S,
    TOUCH_2MIN,
    TOUCH_10MIN,
    TOUCH_NEVER,
    SET_SIDE,
    SET_STACK,
    SETUP,
    HELP,
    UPGRADE,
    UPGRADE_CONFIRM,
    UPGRADE_CANCEL,
    RETRY,
    RAW,
    RECORD,
    PLAY,
    TONE,
    STOP,
    SHUTDOWN,
    CONFIRM,
    CANCEL,
    STOP_SETUP
} action_t;
typedef struct {
    lv_obj_t *obj;
    action_t action;
    const char *id;
} control_t;
typedef struct {
    aqm_page_t page;
    unsigned focus;
    bool focus_visible;
} history_t;
typedef enum
{
    HOME_LAYOUT_MISSING,
    HOME_LAYOUT_CUSTOM,
    HOME_LAYOUT_HISTORY
} home_layout_kind_t;

typedef struct
{
    lv_obj_t *control;
    lv_obj_t *content;
    lv_obj_t *status;
    lv_obj_t *widgets[CARD_MAX_WIDGETS];
    uint32_t layout_revision;
    home_layout_kind_t kind;
    bool spinning;
} home_card_t;
typedef struct
{
    lv_obj_t *panel;
    unsigned number;
    uint32_t applied_revision;
    home_card_t cards[2];
} home_card_page_t;
typedef struct
{
    aqm_snapshot_t snapshot;
    card_data_t right_card_view;
} ui_storage_t;
static struct {
    aqm_snapshot_t *snapshot;
    card_data_t *right_card_view;
    aqm_command_cb_t callback;
    aqm_home_page_cb_t home_page_listener;
    void *context;
    aqm_page_t page;
    unsigned home_page, provider, focus, count, depth;
    history_t stack[12];
    control_t controls[24];
    bool vertical, focus_visible, moved, cancel_contact;
    lv_point_t press;
    action_t pending;
    aqm_command_t confirm_command;
    char dialog_title[48], dialog_text[256];
    bool confirm;
    bool low_battery_dialog;
    bool idle_scan;
    uint32_t generation;
    lv_obj_t *dynamic, *wifi_setting;
    lv_obj_t *proxy_state, *proxy_address, *proxy_toggle, *proxy_toggle_label;
    lv_obj_t *storage_flash, *storage_cfg, *storage_sd, *storage_sd_capacity, *storage_slot;
    lv_obj_t *storage_button, *storage_button_label, *power_level;
    lv_obj_t *touch_fw_current, *touch_fw_note;
    lv_obj_t *power_time, *power_history, *power_previous, *power_range;
    lv_obj_t *battery_level, *battery_icon, *battery_bolt, *desktop_transport, *power_status;
    lv_obj_t *wifi_icon, *wifi_warning, *standby_icon, *ota_status;
    int battery_fill_width;
    lv_obj_t *home_viewport, *home_track;
    home_card_page_t home_cards[HOME_PAGE_LIMIT];
    unsigned home_fixed_controls;
    int home_offset, home_slide_start, home_swipe_direction;
    unsigned home_slide_frame, home_slide_frames;
    bool home_contact, home_dragged, home_settling;
    uint32_t frame_epoch;
    uint32_t home_bitmap_revision[HOME_MAX_PAGES];
    aqm_home_card_version_t home_versions[AQM_ACCOUNT_MAX];
    uint32_t home_revision_counter;
    aqm_home_bitmap_cb_t home_bitmap_present;
    bool home_bitmap;
    uint8_t home_status_phase;
} v;

static void notify_home_page(void)
{
    if (v.home_page_listener)
    {
        v.home_page_listener(v.home_page);
    }
}

static unsigned page_count(void)
{
    unsigned count = v.snapshot[0].account_count;
    return count ? (count + 1) / 2 : 1;
}
static unsigned card_account(unsigned page, unsigned slot)
{
    unsigned index = page * 2 + slot;
    return index < v.snapshot[0].account_count ? v.snapshot[0].account_slots[index] : AQM_ACCOUNT_MAX;
}
static unsigned page_account(unsigned slot)
{
    unsigned account = card_account(v.home_page, slot);
    return account;
}
static lv_color_t black(void) { return lv_color_black(); }
static lv_color_t white(void) { return lv_color_white(); }
static void build(void);
static void refresh_data(void);
static void refresh_home_cards(void);
static void refresh_home_page(unsigned index);
static void set_home_offset(int offset);
static void finish_home_offset(int offset);
static void settle_home(int direction);
static void turn_home(int direction);
static void prepare_home_neighbor(int direction);
static void set_text(lv_obj_t *obj, const char *value) {
    const char *old = lv_label_get_text(obj);
    int changed = strcmp(old, value);
    if (changed)
    {
        lv_label_set_text(obj, value);
    }
}
static lv_obj_t *box(lv_obj_t *parent, int x, int y, int w, int h, bool fill, int border, int radius) {
    lv_obj_t *obj = lv_obj_create(parent);
    lv_obj_remove_style_all(obj);
    lv_obj_set_pos(obj, x, y);
    lv_obj_set_size(obj, w, h);
    lv_obj_remove_flag(obj, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_bg_color(obj, fill ? black() : white(), 0);
    lv_obj_set_style_bg_opa(obj, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(obj, black(), 0);
    lv_obj_set_style_border_width(obj, border, 0);
    lv_obj_set_style_radius(obj, radius, 0);
    return obj;
}
static lv_obj_t *text(lv_obj_t *parent, const char *s, int x, int y, int w, const lv_font_t *font,
                      bool inverse) {
    lv_obj_t *obj = lv_label_create(parent);
    lv_obj_remove_style_all(obj);
    lv_obj_set_pos(obj, x, y);
    lv_obj_set_width(obj, w);
    lv_label_set_long_mode(obj, LV_LABEL_LONG_CLIP);
    lv_obj_set_style_text_font(obj, font, 0);
    lv_obj_set_style_text_color(obj, inverse ? white() : black(), 0);
    lv_obj_set_style_text_line_space(obj, 3, 0);
    lv_obj_remove_flag(obj, LV_OBJ_FLAG_CLICKABLE);
    set_text(obj, s);
    return obj;
}
static void line(lv_obj_t *p, int x, int y, int w) { box(p, x, y, w, 1, true, 0, 0); }
static void focus_style(void) {
    for (unsigned i = 0; i < v.count; i++) {
        bool active = v.focus_visible && i == v.focus;
        lv_obj_set_style_outline_color(v.controls[i].obj, black(), 0);
        lv_obj_set_style_outline_pad(v.controls[i].obj, 2, 0);
        lv_obj_set_style_outline_width(v.controls[i].obj, active ? 2 : 0, 0);
    }
}
static void queue(action_t a) {
    if (v.pending == NONE && !v.snapshot[0].power_busy && !v.snapshot[0].touch_upgrade_busy)
    {
        v.pending = a;
    }
}
static void event(lv_event_t *e)
{
    lv_event_code_t code = lv_event_get_code(e);
    if (code != LV_EVENT_PRESSED && code != LV_EVENT_PRESSING && code != LV_EVENT_RELEASED &&
        code != LV_EVENT_PRESS_LOST && code != LV_EVENT_SHORT_CLICKED)
    {
        return;
    }
    void *user_data = lv_event_get_user_data(e);
    action_t a = (action_t)(uintptr_t)user_data;
    bool card_area = v.page == AQM_HOME && (a == NONE || a == CARD_A || a == CARD_B);
    lv_indev_t *input = lv_indev_active();
    if (input)
    {
        lv_indev_type_t type = lv_indev_get_type(input);
        if (type == LV_INDEV_TYPE_POINTER)
        {
            lv_point_t point;
            lv_indev_get_point(input, &point);
            if (code == LV_EVENT_PRESSED)
            {
                v.press = point;
                v.moved = false;
                v.cancel_contact = card_area && v.home_settling;
                v.home_contact = card_area;
                v.home_dragged = false;
                v.focus_visible = false;
                focus_style();
            }
            else if (code == LV_EVENT_PRESSING || code == LV_EVENT_RELEASED)
            {
                int dx = point.x - v.press.x;
                int dy = point.y - v.press.y;
                int horizontal = abs(dx);
                int vertical = abs(dy);
                if (horizontal > 12 || vertical > 12)
                {
                    v.moved = true;
                }
                unsigned pages = page_count();
                bool horizontal_swipe = horizontal > 2 * vertical;
                if (v.home_contact && !v.cancel_contact && !v.home_settling &&
                    !v.snapshot[0].power_busy && pages > 1)
                {
                    if (horizontal > 12 && horizontal_swipe)
                    {
                        v.home_dragged = true;
                    }
                    if (v.home_dragged)
                    {
                        if (dx != 0)
                        {
                            int direction = dx < 0 ? 1 : -1;
                            prepare_home_neighbor(direction);
                        }
                        set_home_offset(dx);
                        if (code == LV_EVENT_RELEASED)
                        {
                            int direction = horizontal >= 48 && horizontal_swipe ? (dx < 0 ? 1 : -1) : 0;
                            settle_home(direction);
                        }
                    }
                }
                if (code == LV_EVENT_RELEASED)
                {
                    v.home_contact = false;
                    if (v.home_dragged && !v.home_settling)
                    {
                        settle_home(0);
                    }
                }
            }
            else if (code == LV_EVENT_PRESS_LOST)
            {
                aqm_ui_cancel_touch();
            }
        }
    }
    if (code == LV_EVENT_SHORT_CLICKED && a != NONE && !v.moved && !v.cancel_contact)
    {
        lv_obj_t *target = lv_event_get_current_target_obj(e);
        for (unsigned i = 0; i < v.count; i++)
        {
            if (v.controls[i].obj == target)
            {
                v.focus = i;
                queue(a);
                break;
            }
        }
    }
}
static lv_obj_t *control(lv_obj_t *p, const char *id, action_t a, int x, int y, int w, int h, bool fill,
                         int border, int radius) {
    lv_obj_t *obj = box(p, x, y, w, h, fill, border, radius);
    lv_obj_add_flag(obj, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(obj, event, LV_EVENT_ALL, (void *)(uintptr_t)a);
    if (v.count < 24) {
        v.controls[v.count++] = (control_t){obj, a, id};
    }
    return obj;
}
static lv_obj_t *button(lv_obj_t *p, const char *id, const char *label, action_t a, int x, int y, int w,
                        bool primary) {
    lv_obj_t *obj = control(p, id, a, x, y, w, 44, primary, primary ? 0 : 1, 6);
    lv_obj_t *t = text(obj, label, 4, 10, w - 8, &ui_font_18, primary);
    lv_obj_set_style_text_align(t, LV_TEXT_ALIGN_CENTER, 0);
    return obj;
}
static void row(lv_obj_t *root, const char *id, const char *name, const char *value, action_t a, int y) {
    lv_obj_t *r = control(root, id, a, 16, y, 368, 44, false, 0, 0);
    text(r, name, 0, 8, 180, &ui_font_18, false);
    lv_obj_t *t = text(r, value, 177, 10, 159, &ui_font_14, false);
    lv_obj_set_style_text_align(t, LV_TEXT_ALIGN_RIGHT, 0);
    text(r, ">", 349, 8, 16, &ui_font_18, false);
    line(root, 16, y + 44, 368);
    if (a == OPEN_WIFI)
    {
        v.wifi_setting = t;
    }
}
static const char *wifi_name(void) {
    switch (v.snapshot[0].wifi_status) {
    case AQM_WIFI_CONNECTED:
        return "已连接";
    case AQM_WIFI_SETUP:
        return "热点开启";
    case AQM_WIFI_CONNECTING:
        return "连接中";
    case AQM_WIFI_ERROR:
        return "连接失败";
    case AQM_WIFI_UNAVAILABLE:
        return "未就绪";
    default:
        return "未配置";
    }
}
static void visible(lv_obj_t *obj, bool show)
{
    bool hidden = lv_obj_has_flag(obj, LV_OBJ_FLAG_HIDDEN);
    if (show == hidden)
    {
        if (show)
        {
            lv_obj_remove_flag(obj, LV_OBJ_FLAG_HIDDEN);
        }
        else
        {
            lv_obj_add_flag(obj, LV_OBJ_FLAG_HIDDEN);
        }
    }
}
static lv_obj_t *icon_line(lv_obj_t *parent, const lv_point_precise_t *points, unsigned count)
{
    lv_obj_t *line_obj = lv_line_create(parent);
    lv_color_t ink = black();
    lv_obj_remove_style_all(line_obj);
    lv_obj_remove_flag(line_obj, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_line_color(line_obj, ink, 0);
    lv_obj_set_style_line_width(line_obj, 2, 0);
    lv_obj_set_style_line_rounded(line_obj, true, 0);
    lv_line_set_points(line_obj, points, count);
    return line_obj;
}
static const uint16_t wifi_glyphs[][STATUS_ICON_HEIGHT] = {
    {0, 0, 0, 0, 0, 0, 0x03c0, 0x07e0, 0, 0x0180, 0x0180, 0},
    {0, 0, 0, 0x07e0, 0x0ff0, 0x1818, 0x03c0, 0x07e0, 0, 0x0180, 0x0180, 0},
    {0x1ff8, 0x7ffe, 0x6006, 0x07e0, 0x0ff0, 0x1818, 0x03c0, 0x07e0, 0, 0x0180, 0x0180, 0},
    /* Center disconnected and associating ink on the same bottom row. */
    {0, 0x3c00, 0x7e00, 0x4200, 0x1800, 0x3c24, 0x003c, 0x0c18, 0x0c3c, 0x0024, 0, 0},
    {0, 0x1ff8, 0x7ffe, 0x6006, 0, 0, 0, 0, 0x0db0, 0x0db0, 0, 0},
};

/* Hand-drawn 1-bit numerals with a two-pixel stem for the battery percentage. */
static const uint8_t battery_digits_bitmap[] = {
    0xc5, 0x90, 0x60, 0x83, 0x04, 0x19, 0xa3, 0xc6, 0x00, 0x00, 0x07, 0x00,
    0x00, 0x00, 0x76, 0xf7, 0xbd, 0xef, 0x7b, 0x70, 0x33, 0xac, 0x63, 0x18,
    0xc6, 0x78, 0x76, 0xc6, 0x33, 0x33, 0x18, 0xf8, 0xf0, 0xc6, 0x37, 0x0c,
    0x63, 0xf0, 0x19, 0xce, 0xf5, 0xcf, 0xe3, 0x18, 0xfe, 0x31, 0xe1, 0x8c,
    0x7b, 0x70, 0x3b, 0x31, 0xed, 0xef, 0x7b, 0x70, 0xf8, 0xc6, 0x63, 0x31,
    0x98, 0xc0, 0x76, 0xf7, 0xb7, 0x6f, 0x7b, 0x70, 0x76, 0xf7, 0xb7, 0x8c,
    0x66, 0xe0,
};
static const lv_font_fmt_txt_glyph_dsc_t battery_digits_glyphs[] = {
    {0},
    {.bitmap_index = 0, .adv_w = 128, .box_w = 7, .box_h = 9},
    {.bitmap_index = 8, .adv_w = 96, .box_w = 5, .box_h = 9},
    {.bitmap_index = 14, .adv_w = 96, .box_w = 5, .box_h = 9},
    {.bitmap_index = 20, .adv_w = 96, .box_w = 5, .box_h = 9},
    {.bitmap_index = 26, .adv_w = 96, .box_w = 5, .box_h = 9},
    {.bitmap_index = 32, .adv_w = 96, .box_w = 5, .box_h = 9},
    {.bitmap_index = 38, .adv_w = 96, .box_w = 5, .box_h = 9},
    {.bitmap_index = 44, .adv_w = 96, .box_w = 5, .box_h = 9},
    {.bitmap_index = 50, .adv_w = 96, .box_w = 5, .box_h = 9},
    {.bitmap_index = 56, .adv_w = 96, .box_w = 5, .box_h = 9},
    {.bitmap_index = 62, .adv_w = 96, .box_w = 5, .box_h = 9},
    {.bitmap_index = 68, .adv_w = 96, .box_w = 5, .box_h = 9},
};
static const uint16_t battery_digits_codes[] = {0, 8, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20};
static const lv_font_fmt_txt_cmap_t battery_digits_map = {
    .range_start = 37, .range_length = 21, .glyph_id_start = 1,
    .unicode_list = battery_digits_codes, .list_length = 12, .type = LV_FONT_FMT_TXT_CMAP_SPARSE_TINY
};
static const lv_font_fmt_txt_dsc_t battery_digits_data = {
    .glyph_bitmap = battery_digits_bitmap, .glyph_dsc = battery_digits_glyphs,
    .cmaps = &battery_digits_map, .cmap_num = 1, .bpp = 1, .bitmap_format = 0
};
static const lv_font_t battery_digits = {
    .get_glyph_dsc = lv_font_get_glyph_dsc_fmt_txt, .get_glyph_bitmap = lv_font_get_bitmap_fmt_txt,
    .line_height = 12, .base_line = 2, .dsc = &battery_digits_data
};

enum
{
    BATTERY_WIDTH = 20,
    BATTERY_FILL = 11,
    DESKTOP_ICON_WIDTH = 26,
    WIFI_ICON_WIDTH = 16,
    WIFI_WARNING_WIDTH = 2,
    BATTERY_BOLT_WIDTH = 9
};
static uint16_t battery_rows[STATUS_ICON_HEIGHT * 2];
static const uint16_t wifi_warning_glyph[] =
    {0, 0, 0xc000, 0xc000, 0xc000, 0xc000, 0xc000, 0, 0, 0xc000, 0xc000, 0};
static const uint16_t battery_bolt_glyph[] = {
    0x1c00, 0x3c00, 0x3800, 0x7000, 0x7f00, 0x3f00, 0x0e00, 0x1c00, 0x3800, 0x3000, 0x6000, 0x4000
};
#if CONFIG_AQM_STANDBY_ICON
enum { STANDBY_ICON_WIDTH = 12 };
static const uint16_t standby_glyph[] = {
    0x0f80, 0x3c00, 0x7800, 0x7000, 0xe000, 0xe000, 0xe000, 0x7010, 0x7830, 0x3fe0, 0x1fc0, 0x0700
};
#endif
static const uint16_t desktop_glyphs[][STATUS_ICON_HEIGHT * 2] = {
    /* Disconnected, USB, LAN, USB + LAN. */
    {0x01ff, 0xe000, 0x01ff, 0xe000, 0x0180, 0x6000, 0x0192, 0x6000,
     0x018c, 0x6000, 0x018c, 0x6000, 0x0192, 0x6000, 0x01ff, 0xe000,
     0x01ff, 0xe000, 0x000c, 0, 0x003f, 0, 0x003f, 0},
    {0x0031, 0x8000, 0x0031, 0x8000, 0x0031, 0x8000, 0x007f, 0xc000,
     0x007f, 0xc000, 0x0060, 0xc000, 0x0060, 0xc000, 0x003f, 0x8000,
     0x001f, 0, 0x000e, 0, 0x000e, 0, 0x000e, 0},
    {0x00ff, 0xe000, 0x00ff, 0xe000, 0x00c0, 0x6000, 0x00c0, 0x6000,
     0x00d5, 0x6000, 0x00d5, 0x6000, 0x00c0, 0x6000, 0x00f1, 0xe000,
     0x0031, 0x8000, 0x003f, 0x8000, 0x003f, 0x8000, 0, 0},
    {0x3183, 0xff80, 0x3183, 0xff80, 0x3183, 0x0180, 0x7fc3, 0x0180,
     0x7fc3, 0x5580, 0x60c3, 0x5580, 0x60c3, 0x0180, 0x3f83, 0xc780,
     0x1f00, 0xc600, 0x0e00, 0xfe00, 0x0e00, 0xfe00, 0x0e00, 0},
};

static void battery_glyph(int fill)
{
    uint32_t level = ((1UL << fill) - 1U) << (29 - fill);
    for (unsigned row = 0; row < STATUS_ICON_HEIGHT; row++)
    {
        uint32_t pixels = row < 2 || row >= 10 ? 0xffff8000U : 0xc0018000U;
        if (row >= 4 && row <= 7)
        {
            pixels |= 0x00007000U;
        }
        if (row >= 3 && row <= 8)
        {
            pixels |= level;
        }
        battery_rows[row * 2] = (uint16_t)(pixels >> 16);
        battery_rows[row * 2 + 1] = (uint16_t)pixels;
    }
}

static lv_obj_t *status_bitmap(lv_obj_t *root, int width, const uint16_t *rows)
{
    lv_obj_t *icon = aqm_mono_bitmap_create(root, width, STATUS_ICON_HEIGHT, rows);
    lv_obj_set_y(icon, STATUS_ICON_TOP);
    return icon;
}

/* Returns the leftmost drawn column after placing the glyph against the exclusive right edge. */
static int place_status_bitmap(lv_obj_t *icon, const uint16_t *rows, int width, int right)
{
    int stride = (width + 15) / 16;
    uint16_t columns[2] = {0};
    for (int y = 0; y < STATUS_ICON_HEIGHT; y++)
    {
        for (int word = 0; word < stride; word++)
        {
            columns[word] |= rows[y * stride + word];
        }
    }
    int first = width;
    int last = -1;
    for (int x = 0; x < width; x++)
    {
        if (columns[x / 16] & (0x8000U >> (x % 16)))
        {
            if (first == width)
            {
                first = x;
            }
            last = x;
        }
    }
    if (last < 0)
    {
        return right;
    }
    int x = right - last - 1;
    lv_obj_set_x(icon, x);
    int left = x + first;
    return left;
}

static void upgrade_status(lv_obj_t *root)
{
    enum { UPGRADE_ICON_WIDTH = 14, UPGRADE_ICON_RIGHT_BEARING = 2 };
    static const uint16_t glyph[] = {
        0x0300, 0x0780, 0x0fc0, 0x1ce0, 0x3870, 0x37b0,
        0x0780, 0x0780, 0x0780, 0x0780, 0x3ff0, 0x3ff0
    };
    v.ota_status = control(root, "ota_status", UPGRADE, 0, 0, STATUS_OTA_TARGET_WIDTH, HOME_CARD_TOP,
                           false, 0, 0);
    lv_obj_set_style_bg_opa(v.ota_status, LV_OPA_TRANSP, 0);
    lv_obj_t *icon = status_bitmap(v.ota_status, UPGRADE_ICON_WIDTH, glyph);
    /* Keep the full touch target to the left of the neighboring status glyph. */
    lv_obj_set_x(icon, STATUS_OTA_TARGET_WIDTH - UPGRADE_ICON_WIDTH + UPGRADE_ICON_RIGHT_BEARING);
}

static unsigned wifi_strength(void)
{
    if (!v.snapshot[0].wifi_rssi_valid)
    {
        return 0;
    }
    int rssi = v.snapshot[0].wifi_rssi;
    return rssi >= -60 ? 3 : rssi >= -72 ? 2 : 1;
}
static int estimate_battery(const aqm_snapshot_t *data)
{
    if (data->battery_estimated)
    {
        return data->battery_percent;
    }
    /* Static previews carry a raw voltage without sample timing. */
    int percent = battery_percent_from_mv(data->battery_mv, -1);
    return percent;
}
static void refresh_status_icons(void)
{
    const aqm_snapshot_t *data = v.snapshot;
    unsigned strength = wifi_strength();
    bool connected = data->wifi_status == AQM_WIFI_CONNECTED;
    bool in_progress = data->wifi_status == AQM_WIFI_CONNECTING || data->wifi_status == AQM_WIFI_SETUP;
    bool issue = data->wifi_status == AQM_WIFI_ERROR || (connected && data->wifi_link_issue);
    unsigned glyph = connected ? (strength > 0 ? strength - 1 : 0) : in_progress ? 4 : 3;
    aqm_mono_bitmap_set(v.wifi_icon, wifi_glyphs[glyph]);
    visible(v.wifi_warning, issue);
    unsigned transport = (data->desktop_usb ? 1U : 0U) + (data->desktop_lan ? 2U : 0U);
    aqm_mono_bitmap_set(v.desktop_transport, desktop_glyphs[transport]);
    bool power_busy = data->power_busy && !data->ota_busy;
    visible(v.power_status, power_busy);

    int percent = estimate_battery(data);
    char label[16];
    if (percent < 0)
    {
        snprintf(label, sizeof(label), "--%%");
    }
    else
    {
        snprintf(label, sizeof(label), "%d%%", percent);
    }
    set_text(v.battery_level, label);
    visible(v.battery_bolt, data->charging);
    int fill = percent > 0 ? (percent * BATTERY_FILL + 99) / 100 : 0;
    if (fill != v.battery_fill_width)
    {
        v.battery_fill_width = fill;
        battery_glyph(fill);
        lv_obj_invalidate(v.battery_icon);
    }

    int right = HOME_WIDTH - STATUS_EDGE_INSET;
    if (data->charging)
    {
        int left = place_status_bitmap(v.battery_bolt, battery_bolt_glyph, BATTERY_BOLT_WIDTH, right);
        right = left - STATUS_GROUP_GAP;
    }
    lv_point_t label_size;
    lv_text_get_size(&label_size, label, &battery_digits, 0, 0, HOME_WIDTH, LV_TEXT_FLAG_NONE);
    /* '%' has one trailing pixel and '-' has one leading pixel in this font. */
    int label_x = right - (label_size.x - 1);
    lv_obj_set_width(v.battery_level, label_size.x);
    lv_obj_set_x(v.battery_level, label_x);

    int label_left = label_x + (percent < 0 ? 1 : 0);
    int battery_x = label_left - STATUS_BATTERY_GAP - BATTERY_WIDTH;
    lv_obj_set_x(v.battery_icon, battery_x);
    right = battery_x - STATUS_GROUP_GAP;
    if (issue)
    {
        int warning_left = place_status_bitmap(v.wifi_warning, wifi_warning_glyph, WIFI_WARNING_WIDTH, right);
        right = warning_left - STATUS_WIFI_WARNING_GAP;
    }
    int wifi_left = place_status_bitmap(v.wifi_icon, wifi_glyphs[glyph], WIFI_ICON_WIDTH, right);
    right = wifi_left - STATUS_GROUP_GAP;
    int desktop_left = place_status_bitmap(v.desktop_transport, desktop_glyphs[transport], DESKTOP_ICON_WIDTH, right);
    right = desktop_left - STATUS_GROUP_GAP;

#if CONFIG_AQM_STANDBY_ICON
    if (v.standby_icon)
    {
        visible(v.standby_icon, v.idle_scan);
        if (v.idle_scan)
        {
            int standby_left = place_status_bitmap(v.standby_icon, standby_glyph, STANDBY_ICON_WIDTH, right);
            right = standby_left - STATUS_GROUP_GAP;
        }
    }
#endif
    if (v.ota_status)
    {
        lv_obj_set_x(v.ota_status, right - STATUS_OTA_TARGET_WIDTH);
    }
    if (power_busy)
    {
        lv_point_t size;
        lv_text_get_size(&size, "关机中", &ui_font_14, 0, 0, HOME_WIDTH, LV_TEXT_FLAG_NONE);
        lv_obj_set_x(v.power_status, right - size.x);
    }
}

void aqm_ui_set_idle_scan(bool enabled)
{
    if (v.idle_scan == enabled)
    {
        return;
    }
    v.idle_scan = enabled;
    if (v.standby_icon)
    {
        refresh_status_icons();
    }
}

static void page_header(lv_obj_t *root)
{
    static const char *const titles[] = {
        [AQM_WIFI] = "网络配置",
        [AQM_WIFI_GUIDE] = "手机配网",
        [AQM_SETTINGS] = "设置",
        [AQM_DISPLAY] = "显示与阅读",
        [AQM_STORAGE] = "存储状态",
        [AQM_TOUCH_FW] = "触摸固件",
        [AQM_POWER] = "电源管理",
        [AQM_INFO] = "设备信息",
        [AQM_AUDIO] = "声音与录音",
        [AQM_DIAGNOSTICS] = "工程诊断",
        [AQM_OTA_PAGE] = "固件升级",
        [AQM_DIALOG] = "",
        [AQM_PROXY] = "网络代理"
    };
    if (v.page != AQM_HOME && v.page != AQM_DIALOG)
    {
        if (!v.snapshot[0].touch_upgrade_busy)
        {
            lv_obj_t *back_button = button(root, "back", "<", BACK, STATUS_EDGE_INSET, 2, 44, false);
            (void)back_button;
        }
        text(root, titles[v.page], 62, 5, 126, &ui_font_24, false);
        line(root, 16, 49, 368);
    }
    else if (v.page == AQM_HOME)
    {
        /* '灵' starts one pixel inside its label box in ui_font_24. */
        text(root, "灵池", STATUS_EDGE_INSET - 1, 5, 52, &ui_font_24, false);
        text(root, "ManaPool", 63, 12, 98, &ui_font_14, false);
#if CONFIG_AQM_STANDBY_ICON
        v.standby_icon = status_bitmap(root, STANDBY_ICON_WIDTH, standby_glyph);
#endif
    }
    v.desktop_transport = status_bitmap(root, DESKTOP_ICON_WIDTH, desktop_glyphs[0]);
    v.wifi_icon = status_bitmap(root, WIFI_ICON_WIDTH, wifi_glyphs[3]);
    v.wifi_warning = status_bitmap(root, WIFI_WARNING_WIDTH, wifi_warning_glyph);
    v.battery_fill_width = -1;
    v.battery_icon = status_bitmap(root, BATTERY_WIDTH, battery_rows);
    v.battery_bolt = status_bitmap(root, BATTERY_BOLT_WIDTH, battery_bolt_glyph);
    v.battery_level = text(root, "", 0, STATUS_ICON_TOP, 1, &battery_digits, false);
    v.power_status = text(root, "关机中", 0, STATUS_ICON_TOP, 44, &ui_font_14, false);
    bool ota = v.snapshot[0].ota_busy && v.page != AQM_OTA_PAGE && v.page != AQM_DIALOG;
    if (ota)
    {
        upgrade_status(root);
    }
}
static void phone(lv_obj_t *p, int x, int y) {
    lv_obj_t *body = box(p, x, y, 34, 60, false, 2, 5);
    line(body, 9, 5, 12);
    box(body, 14, 50, 4, 4, true, 0, 2);
    box(body, 7, 16, 18, 23, true, 0, 1);
}
enum { HOME_HISTORY_METRICS = 4 };

static unsigned history_metrics(const card_data_t *data, const card_metric_t **metrics)
{
    unsigned count = 0;
    for (unsigned i = 0; i < data->metric_count && i < CARD_MAX_METRICS && count < HOME_HISTORY_METRICS; i++)
    {
        const card_metric_t *metric = &data->metrics[i];
        bool present = aqm_card_has_primary_reading(data, metric);
        if (present)
        {
            metrics[count++] = metric;
        }
    }
    if (count == 0)
    {
        bool present = aqm_card_has_primary_reading(data, NULL);
        if (present)
        {
            metrics[count++] = NULL;
        }
    }
    return count;
}

static bool home_preview(const aqm_snapshot_t *snapshot, unsigned id)
{
    bool preview = snapshot->card_preview_active && snapshot->card_preview_slot == id;
    return preview;
}

static home_layout_kind_t home_layout_kind(const card_layout_t *layout, const card_data_t *data, bool preview)
{
    unsigned width = v.vertical ? AQM_CARD_WIDE_WIDTH : AQM_CARD_NARROW_WIDTH;
    unsigned height = v.vertical ? AQM_CARD_WIDE_HEIGHT : AQM_CARD_NARROW_HEIGHT;
    bool usable = layout && layout->valid && layout->count <= CARD_MAX_WIDGETS &&
                  layout->schema_version == AQM_CARD_DEVICE_SCHEMA_VERSION &&
                  layout->width == width && layout->height == height;
    if (layout && !preview && data->valid)
    {
        bool shows_reading = false;
        if (usable)
        {
            shows_reading = aqm_card_layout_shows_primary_reading(layout, data);
        }
        if (!shows_reading)
        {
            const card_metric_t *metrics[HOME_HISTORY_METRICS];
            unsigned count = history_metrics(data, metrics);
            if (count)
            {
                return HOME_LAYOUT_HISTORY;
            }
        }
    }
    home_layout_kind_t kind = usable ? HOME_LAYOUT_CUSTOM : HOME_LAYOUT_MISSING;
    return kind;
}

static void history_widget(card_widget_t *widget, card_widget_type_t type,
                           card_binding_t binding, unsigned x, unsigned y,
                           unsigned width, unsigned height, unsigned font)
{
    *widget = (card_widget_t){.type = type, .binding = binding, .visible = true,
                              .x = x, .y = y, .width = width, .height = height, .font = font};
}

static card_layout_t *read_home_card(const aqm_snapshot_t *snapshot, unsigned id, card_data_t *data)
{
    card_layout_t *layout = NULL;
    if (snapshot->home_cards)
    {
        layout = aqm_home_cards_layout_scratch(snapshot->home_cards);
    }
    bool preview = home_preview(snapshot, id);
    aqm_home_cards_read(snapshot->home_cards, id, preview, data, layout);
    return layout;
}

static card_data_t *home_render_buffer(const aqm_snapshot_t *snapshot)
{
    card_data_t *data = v.right_card_view;
    if (snapshot->home_cards)
    {
        data = aqm_home_cards_data_scratch(snapshot->home_cards);
    }
    return data;
}

static const card_layout_t *display_layout(unsigned id, card_data_t *data, home_layout_kind_t *kind)
{
    card_layout_t *layout = read_home_card(v.snapshot, id, data);
    bool preview = home_preview(v.snapshot, id);
    *kind = home_layout_kind(layout, data, preview);
    if (*kind == HOME_LAYOUT_MISSING)
    {
        return NULL;
    }
    if (*kind == HOME_LAYOUT_CUSTOM)
    {
        return layout;
    }

    /* All history cards share their widget structure. Only the visible rows and
     * tags vary, so refresh can reuse the same objects as the readings change. */
    layout->valid = true;
    layout->revision = 0;
    layout->count = 3 + 2 * HOME_HISTORY_METRICS;
    layout->schema_version = AQM_CARD_DEVICE_SCHEMA_VERSION;
    layout->width = v.vertical ? AQM_CARD_WIDE_WIDTH : AQM_CARD_NARROW_WIDTH;
    layout->height = v.vertical ? AQM_CARD_WIDE_HEIGHT : AQM_CARD_NARROW_HEIGHT;
    history_widget(&layout->widgets[0], CARD_TEXT, CARD_PROVIDER_NAME, 18, v.vertical ? 15 : 9,
                   v.vertical ? 119 : 155, 24, 18);
    history_widget(&layout->widgets[1], CARD_TEXT, CARD_DISPLAY_NAME, 10, v.vertical ? 44 : 35,
                   v.vertical ? 127 : 166, 18, 12);
    if (v.vertical)
    {
        history_widget(&layout->widgets[2], CARD_LINE, CARD_STATIC, 141, 12, 1, 77, 10);
    }
    else
    {
        history_widget(&layout->widgets[2], CARD_LINE, CARD_STATIC, 10, 57, 166, 1, 10);
    }
    const card_metric_t *metrics[HOME_HISTORY_METRICS];
    unsigned count = history_metrics(data, metrics);
    for (unsigned i = 0; i < HOME_HISTORY_METRICS; i++)
    {
        unsigned x = v.vertical ? 153 + (i / 2) * 112 : 10;
        unsigned y = v.vertical ? 7 + (i % 2) * 47 : 60 + i * 37;
        unsigned width = v.vertical ? 106 : 166;
        card_widget_t *label = &layout->widgets[3 + 2 * i];
        card_widget_t *value = &layout->widgets[4 + 2 * i];
        history_widget(label, CARD_TEXT, CARD_STATIC, x, y, width, 18, 12);
        history_widget(value, CARD_VALUE, CARD_VALUE_UNIT, x, y + 18, width, 20, 14);
        label->visible = i < count;
        value->visible = label->visible;
        if (i >= count)
        {
            continue;
        }
        const card_metric_t *metric = metrics[i];
        if (metric)
        {
            const char *name = metric->label[0] ? metric->label : metric->tag;
            snprintf(label->text, sizeof(label->text), "%s", name);
            memcpy(value->metric_tag, metric->tag, sizeof(value->metric_tag));
        }
        else
        {
            snprintf(label->text, sizeof(label->text), "%s", "额度");
        }
    }
    return layout;
}
static lv_area_t home_card_area(unsigned slot)
{
    int width = (v.vertical ? AQM_CARD_WIDE_WIDTH : AQM_CARD_NARROW_WIDTH) + 2 * AQM_CARD_BORDER;
    int height = (v.vertical ? AQM_CARD_WIDE_HEIGHT : AQM_CARD_NARROW_HEIGHT) + 2 * AQM_CARD_BORDER;
    int x = HOME_CARD_LEFT + (v.vertical ? 0 : (int)slot * (width + HOME_NARROW_CARD_GAP));
    int y = v.vertical ? (int)slot * (height + HOME_WIDE_CARD_GAP) : 0;
    lv_area_t area = {x, y, x + width - 1, y + height - 1};
    return area;
}
static void home_card_content(lv_obj_t *card, home_card_t *view, unsigned id)
{
    card_data_t *data = home_render_buffer(v.snapshot);
    const card_layout_t *layout = display_layout(id, data, &view->kind);
    bool preview = home_preview(v.snapshot, id);
    aqm_home_card_version_t version = aqm_home_cards_version(v.snapshot->home_cards, id, preview);
    if (!layout)
    {
        int width = v.vertical ? AQM_CARD_WIDE_WIDTH : AQM_CARD_NARROW_WIDTH;
        int height = v.vertical ? AQM_CARD_WIDE_HEIGHT : AQM_CARD_NARROW_HEIGHT;
        const char *caption = version.data_unavailable ? "内存不足，额度未加载" : "请从上位机下发卡片";
        lv_obj_t *message = text(card, caption, 8, (height - 18) / 2,
                                 width - 16, &ui_font_14, false);
        lv_obj_set_style_text_align(message, LV_TEXT_ALIGN_CENTER, 0);
        return;
    }
    lv_obj_t *container = box(card, 0, 0, layout->width, layout->height, false, 0, 0);
    lv_obj_set_style_bg_opa(container, LV_OPA_TRANSP, 0);
    view->content = container;
    view->layout_revision = layout->revision;
    aqm_card_build(container, layout, data, view->widgets);
    view->status = aqm_card_status_create(container);
    if (version.data_unavailable)
    {
        const char *caption = data->valid ? "额度已过期" : "内存不足，额度未加载";
        lv_obj_t *notice = text(container, caption, 0, 0, LV_SIZE_CONTENT, &ui_font_12, true);
        lv_obj_set_style_bg_color(notice, black(), 0);
        lv_obj_set_style_bg_opa(notice, LV_OPA_COVER, 0);
        lv_obj_set_style_pad_hor(notice, 3, 0);
        lv_obj_align(notice, LV_ALIGN_BOTTOM_RIGHT, -3, -3);
    }
}
static void load_home_card_page(unsigned index, unsigned page)
{
    home_card_page_t *view = &v.home_cards[index];
    if (view->panel)
    {
        lv_obj_clean(view->panel);
        memset(view->cards, 0, sizeof(view->cards));
    }
    else
    {
        view->panel = box(v.home_track, 0, 0, HOME_WIDTH, HOME_CARDS_HEIGHT, false, 0, 0);
    }
    lv_obj_set_x(view->panel, (int)index * HOME_WIDTH);
    view->number = page;
    view->applied_revision = 0;
    for (unsigned slot = 0; slot < 2; slot++)
    {
        unsigned id = card_account(page, slot);
        if (id >= AQM_ACCOUNT_MAX)
        {
            if (!slot)
            {
                lv_obj_t *empty = text(view->panel, "请从电脑添加并启用账户", 24, 91, 352, &ui_font_18, false);
                lv_obj_set_style_text_align(empty, LV_TEXT_ALIGN_CENTER, 0);
            }
            continue;
        }
        lv_area_t area = home_card_area(slot);
        int width = lv_area_get_width(&area);
        int height = lv_area_get_height(&area);
        lv_obj_t *card = box(view->panel, area.x1, area.y1, width, height, false, 1, 8);
        lv_obj_add_flag(card, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_PRESS_LOCK);
        action_t action = slot ? CARD_B : CARD_A;
        lv_obj_add_event_cb(card, event, LV_EVENT_ALL, (void *)(uintptr_t)action);
        view->cards[slot].control = card;
        home_card_content(card, &view->cards[slot], id);
    }
}
static void prepare_home_neighbor(int direction)
{
    unsigned index = direction == 1 ? HOME_NEXT_PAGE : HOME_PREVIOUS_PAGE;
    if (v.home_cards[index].panel)
    {
        refresh_home_page(index);
        return;
    }
    unsigned other = direction == 1 ? HOME_PREVIOUS_PAGE : HOME_NEXT_PAGE;
    if (v.home_cards[other].panel)
    {
        v.home_cards[index] = v.home_cards[other];
        memset(&v.home_cards[other], 0, sizeof(v.home_cards[other]));
    }
    unsigned count = page_count();
    unsigned neighbor = direction == 1 ? (v.home_page + 1) % count : (v.home_page + count - 1) % count;
    home_card_page_t *view = &v.home_cards[index];
    if (view->panel && view->number == neighbor)
    {
        lv_obj_set_x(view->panel, (int)index * HOME_WIDTH);
    }
    else
    {
        load_home_card_page(index, neighbor);
    }
    refresh_home_page(index);
}
static bool home_page_visible(unsigned index)
{
    return index == HOME_CURRENT_PAGE ||
           (index == HOME_PREVIOUS_PAGE && v.home_offset > 0) ||
           (index == HOME_NEXT_PAGE && v.home_offset < 0);
}

static void refresh_home_page(unsigned index)
{
    home_card_page_t *page = &v.home_cards[index];
    if (!page->panel)
    {
        return;
    }
    uint32_t revision = v.home_bitmap_revision[page->number];
    if (page->applied_revision == revision)
    {
        return;
    }
    for (unsigned slot = 0; slot < 2; slot++)
    {
        home_card_t *view = &page->cards[slot];
        unsigned id = card_account(page->number, slot);
        if (id >= AQM_ACCOUNT_MAX || !view->content)
        {
            continue;
        }
        card_data_t *data = home_render_buffer(v.snapshot);
        const card_layout_t *layout = display_layout(id, data, &view->kind);
        view->spinning = false;
        if (layout)
        {
            aqm_card_update(layout, data, view->widgets);
            view->spinning = aqm_card_status_spinning(data);
            if (view->spinning)
            {
                data->status_phase = v.home_status_phase;
            }
        }
        aqm_card_status_update(view->status, layout, data, view->widgets);
    }
    page->applied_revision = revision;
}

static void refresh_home_cards(void)
{
    for (unsigned index = 0; index < HOME_PAGE_LIMIT; index++)
    {
        bool visible = home_page_visible(index);
        if (visible)
        {
            refresh_home_page(index);
        }
    }
}
static bool home_spinner_active(void)
{
    for (unsigned index = 0; index < HOME_PAGE_LIMIT; index++)
    {
        bool in_view = home_page_visible(index);
        if (in_view && (v.home_cards[index].cards[0].spinning || v.home_cards[index].cards[1].spinning))
        {
            return true;
        }
    }
    return false;
}
static void advance_home_status(void)
{
    bool spinning = home_spinner_active();
    if (!spinning)
    {
        return;
    }
    v.home_status_phase = (v.home_status_phase + 1) % AQM_CARD_STATUS_PHASE_COUNT;
    for (unsigned i = 0; i < HOME_PAGE_LIMIT; i++)
    {
        bool visible = home_page_visible(i);
        if (!visible)
        {
            continue;
        }
        const home_card_page_t *page = &v.home_cards[i];
        for (unsigned slot = 0; slot < 2; slot++)
        {
            const home_card_t *view = &page->cards[slot];
            if (view->spinning)
            {
                aqm_card_status_set_phase(view->status, v.home_status_phase);
            }
        }
    }
}
static void register_home_cards(void)
{
    v.count = v.home_fixed_controls;
    for (unsigned slot = 0; slot < 2; slot++)
    {
        lv_obj_t *card = v.home_cards[HOME_CURRENT_PAGE].cards[slot].control;
        if (card)
        {
            action_t action = slot ? CARD_B : CARD_A;
            const char *id = slot ? "card_b" : "card_a";
            v.controls[v.count++] = (control_t){card, action, id};
        }
    }
    if (v.focus >= v.count)
    {
        v.focus = 0;
    }
}
static void set_home_offset(int offset)
{
    if (offset != v.home_offset)
    {
        if (v.home_bitmap_present)
        {
            unsigned index = offset < 0 ? HOME_NEXT_PAGE : HOME_PREVIOUS_PAGE;
            home_card_page_t *neighbor = &v.home_cards[index];
            bool presented = v.home_bitmap_present(v.home_cards[HOME_CURRENT_PAGE].panel,
                neighbor->panel, neighbor->number, v.home_bitmap_revision[neighbor->number], offset, false);
            if (!presented)
            {
                return;
            }
            v.home_bitmap = true;
        }
        else
        {
            lv_obj_set_x(v.home_track, offset - HOME_WIDTH);
        }
        v.home_offset = offset;
    }
}

static void finish_home_offset(int offset)
{
    if (v.home_bitmap)
    {
        unsigned index = offset < 0 ? HOME_NEXT_PAGE : HOME_PREVIOUS_PAGE;
        const home_card_page_t *neighbor = &v.home_cards[index];
        v.home_bitmap = v.home_bitmap_present(v.home_cards[HOME_CURRENT_PAGE].panel,
            neighbor->panel, neighbor->number, v.home_bitmap_revision[neighbor->number], offset, true);
    }
    else
    {
        set_home_offset(0);
    }
}

static void step_home(void)
{
    v.home_slide_frame++;
    if (v.home_slide_frame == v.home_slide_frames)
    {
        if (v.home_swipe_direction)
        {
            finish_home_offset(-v.home_swipe_direction * HOME_WIDTH);
            turn_home(v.home_swipe_direction);
        }
        else
        {
            finish_home_offset(0);
            v.home_offset = 0;
        }
        return;
    }
    int target = -v.home_swipe_direction * HOME_WIDTH;
    int distance = target - v.home_slide_start;
    int offset = v.home_slide_start + (distance * (int)v.home_slide_frame) / (int)v.home_slide_frames;
    set_home_offset(offset);
    if (v.home_bitmap_present && !v.home_bitmap)
    {
        /* A snapshot failure still allows navigation without repeatedly drawing cards. */
        v.home_slide_frame = v.home_slide_frames;
        if (v.home_swipe_direction)
        {
            turn_home(v.home_swipe_direction);
        }
        else
        {
            v.home_settling = false;
        }
    }
}
static void settle_home(int direction)
{
    if (direction)
    {
        prepare_home_neighbor(direction);
    }
    int target = -direction * HOME_WIDTH;
    v.home_dragged = false;
    if (target == v.home_offset)
    {
        if (direction)
        {
            finish_home_offset(target);
            turn_home(direction);
        }
        else if (v.home_bitmap)
        {
            finish_home_offset(0);
        }
        return;
    }
    unsigned distance = (unsigned)abs(target - v.home_offset);
    v.home_settling = true;
    v.home_swipe_direction = direction;
    v.home_slide_start = v.home_offset;
    v.home_slide_frame = 0;
    v.home_slide_frames = (distance * HOME_SLIDE_FRAMES + HOME_WIDTH - 1) / HOME_WIDTH;
    v.frame_epoch++;
    /* Prime the first frame before the next TE. Further steps wait for completion. */
    step_home();
}
static const card_data_header_t *visible_header(unsigned slot)
{
    unsigned id = page_account(slot);
    if (id >= AQM_ACCOUNT_MAX)
    {
        return NULL;
    }
    bool preview = home_preview(v.snapshot, id);
    const card_data_header_t *header = aqm_home_cards_header(v.snapshot->home_cards, id, preview);
    return header;
}

static const char *card_position(unsigned slot)
{
    if (v.vertical)
    {
        return slot ? "下" : "上";
    }
    return slot ? "右" : "左";
}

static void card_state_text(unsigned slot, char *out, size_t size)
{
    static const char *const names[] = {"", "缓存", "待联网", "需授权", "不完整", "快照", "待同步"};
    static const char *const actions[] = {
        "", "点击卡片重试", "检查网络和代理", "在电脑重新授权",
        "在电脑核对完整额度", "在电脑同步最新快照", "在电脑首次同步快照"
    };
    out[0] = 0;
    const card_data_header_t *header = visible_header(slot);
    if (!header)
    {
        return;
    }
    aqm_card_state_t state = aqm_card_state(header->caption);
    if (state == AQM_CARD_CURRENT)
    {
        return;
    }
    const char *position = card_position(slot);
    char date[32];
    bool known = card_date_time(header->updated, 0, "", date, sizeof(date));
    const char *stamp = known ? date : "时间未知";
    const char *zone = known ? " UTC" : "";
    int length = snprintf(out, size, "%s · %s  %s%s\n%s", position, names[state], stamp, zone, actions[state]);
    (void)length;
}

static void show_card_state(void)
{
    char first[112];
    char second[112];
    char message[240];
    card_state_text(0, first, sizeof(first));
    card_state_text(1, second, sizeof(second));
    if (first[0] || second[0])
    {
        const char *separator = first[0] && second[0] ? "\n" : "";
        int length = snprintf(message, sizeof(message), "%s%s%s", first, separator, second);
        (void)length;
        aqm_ui_message("额度状态", message);
    }
}

static void turn_home(int direction)
{
    prepare_home_neighbor(direction);
    lv_display_t *display = lv_obj_get_display(v.home_track);
    if (v.home_bitmap)
    {
        lv_display_enable_invalidation(display, false);
    }
    unsigned target = direction == 1 ? HOME_NEXT_PAGE : HOME_PREVIOUS_PAGE;
    unsigned old = direction == 1 ? HOME_PREVIOUS_PAGE : HOME_NEXT_PAGE;
    v.home_cards[old] = v.home_cards[HOME_CURRENT_PAGE];
    v.home_cards[HOME_CURRENT_PAGE] = v.home_cards[target];
    memset(&v.home_cards[target], 0, sizeof(v.home_cards[target]));
    v.home_page = v.home_cards[HOME_CURRENT_PAGE].number;
    notify_home_page();
    lv_obj_set_x(v.home_cards[old].panel, (int)old * HOME_WIDTH);
    lv_obj_set_x(v.home_cards[HOME_CURRENT_PAGE].panel, HOME_WIDTH);
    v.home_offset = 0;
    lv_obj_set_x(v.home_track, -HOME_WIDTH);
    register_home_cards();
    v.generation++;
    v.cancel_contact = true;
    v.home_contact = false;
    v.home_dragged = false;
    focus_style();
    if (v.home_bitmap)
    {
        lv_obj_update_layout(v.home_track);
        lv_display_enable_invalidation(display, true);
        char counter[24];
        unsigned pages = page_count();
        snprintf(counter, sizeof(counter), "%u / %u", v.home_page + 1, pages);
        set_text(v.dynamic, counter);
    }
    else
    {
        refresh_data();
    }
}
static void home(lv_obj_t *root)
{
    v.home_viewport = box(root, 0, HOME_CARD_TOP, HOME_WIDTH, HOME_CARDS_HEIGHT, false, 0, 0);
    lv_obj_add_flag(v.home_viewport, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_PRESS_LOCK);
    lv_obj_add_event_cb(v.home_viewport, event, LV_EVENT_ALL, NULL);
    v.home_track = box(v.home_viewport, -HOME_WIDTH, 0, HOME_WIDTH * HOME_PAGE_LIMIT,
                       HOME_CARDS_HEIGHT, false, 0, 0);
    load_home_card_page(HOME_CURRENT_PAGE, v.home_page);
    unsigned pages = page_count();
    if (pages > 1)
    {
        unsigned next = (v.home_page + 1) % pages;
        load_home_card_page(HOME_NEXT_PAGE, next);
    }

    line(root, 8, 259, 384);
    static const lv_point_precise_t previous[] = {{7, 2}, {2, 8}, {7, 14}};
    static const lv_point_precise_t next[] = {{2, 2}, {7, 8}, {2, 14}};
    lv_obj_t *left = control(root, "previous", PREV, 98, 256, 44, 44, false, 0, 0);
    lv_obj_set_style_bg_opa(left, LV_OPA_TRANSP, 0);
    lv_obj_t *left_icon = icon_line(left, previous, 3);
    lv_obj_set_pos(left_icon, 17, 15);
    lv_obj_t *right = control(root, "next", NEXT, 250, 256, 44, 44, false, 0, 0);
    lv_obj_set_style_bg_opa(right, LV_OPA_TRANSP, 0);
    lv_obj_t *right_icon = icon_line(right, next, 3);
    lv_obj_set_pos(right_icon, 17, 15);
    v.dynamic = text(root, "", 146, 267, 106, &ui_font_18, false);
    lv_obj_set_style_text_align(v.dynamic, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_t *setting = control(root, "tab_settings", OPEN_SETTINGS, 314, 256, 78, 44, false, 0, 0);
    lv_obj_set_style_bg_opa(setting, LV_OPA_TRANSP, 0);
    lv_obj_t *setting_body = box(setting, 0, 10, 78, 27, false, 1, 6);
    static const uint16_t gear_rows[] = {0x0f00, 0x0900, 0x79e0, 0x4020, 0xcf30, 0x9990, 0x9990, 0xcf30, 0x4020, 0x79e0, 0x0900, 0x0f00};
    lv_obj_t *gear = aqm_mono_bitmap_create(setting_body, 12, 12, gear_rows);
    lv_obj_set_pos(gear, 10, 7);
    text(setting_body, "设置", 29, 4, 42, &ui_font_14, false);
    v.home_fixed_controls = v.count;
    register_home_cards();
}
static void wifi(lv_obj_t *root) {
    lv_obj_t *panel = box(root, 16, 64, 368, 121, false, 1, 8);
    phone(panel, 19, 31);
    const bool connected = v.snapshot[0].wifi_status == AQM_WIFI_CONNECTED;
    text(panel, connected ? "已连接到 Wi-Fi" : "用手机完成配网", 76, 13, 278, &ui_font_18, false);
    v.dynamic = text(panel, "", 76, 47, 278, &ui_font_14, false);
    lv_obj_t *setup = button(root, "setup",
                             v.snapshot[0].portal_active                        ? "查看配网热点"
                             : v.snapshot[0].wifi_status == AQM_WIFI_CONNECTING ? "连接中..."
                             : connected                                 ? "更换网络"
                                                                         : "开始配网",
                             SETUP, 16, 196, 220, true);
    if (v.snapshot[0].wifi_status == AQM_WIFI_CONNECTING && !v.snapshot[0].portal_active)
        lv_obj_add_state(setup, LV_STATE_DISABLED);
    button(root, "wifi_help", "操作说明", HELP, 248, 196, 136, false);
    button(root, "wifi_proxy", "网络代理", OPEN_PROXY, 16, 249, 368, false);
}

static void proxy_page(lv_obj_t *root)
{
    v.proxy_state = text(root, "", 16, 68, 368, &ui_font_18, false);
    v.proxy_address = text(root, "", 16, 106, 368, &ui_font_14, false);
    lv_label_set_long_mode(v.proxy_address, LV_LABEL_LONG_WRAP);
    lv_obj_set_height(v.proxy_address, 105);
    lv_obj_t *hint = text(root, "在电脑的设备管理中修改代理配置", 16, 217, 368, &ui_font_14, false);
    (void)hint;
    v.proxy_toggle = button(root, "proxy_toggle", "", TOGGLE_PROXY, 16, 249, 368, true);
    v.proxy_toggle_label = lv_obj_get_child(v.proxy_toggle, 0);
}

static void refresh_proxy(void)
{
    const aqm_snapshot_t *snapshot = &v.snapshot[0];
    bool configured = snapshot->proxy_revision != 0;
    const char *state = snapshot->proxy_enabled ? "已开启" : "已关闭";
    const char *address = snapshot->proxy_address;
    if (!snapshot->proxy_available)
    {
        state = "代理设置不可用";
        address = "";
    }
    else if (!configured)
    {
        address = "请在电脑上配置代理地址";
    }
    char summary[64];
    if (snapshot->proxy_available && configured)
    {
        const char *scheme = snapshot->proxy_socks5 ? "SOCKS5" : "HTTP";
        int length = snprintf(summary, sizeof(summary), "%s · %s", scheme, state);
        (void)length;
        state = summary;
    }
    set_text(v.proxy_state, state);
    size_t length = strlen(address);
    const lv_font_t *font = length > 128 ? &ui_font_10 : &ui_font_14;
    const lv_font_t *current_font = lv_obj_get_style_text_font(v.proxy_address, 0);
    if (font != current_font)
    {
        lv_obj_set_style_text_font(v.proxy_address, font, 0);
    }
    set_text(v.proxy_address, address);
    const char *action = snapshot->proxy_enabled ? "关闭代理" : "开启代理";
    if (snapshot->proxy_pending)
    {
        action = "正在保存...";
    }
    set_text(v.proxy_toggle_label, action);
    bool disabled = lv_obj_has_state(v.proxy_toggle, LV_STATE_DISABLED);
    bool disable = !snapshot->proxy_available || !configured || snapshot->proxy_pending;
    if (disable && !disabled)
    {
        lv_obj_add_state(v.proxy_toggle, LV_STATE_DISABLED);
    }
    else if (!disable && disabled)
    {
        lv_obj_remove_state(v.proxy_toggle, LV_STATE_DISABLED);
    }
}
static void wifi_guide(lv_obj_t *root) {
    text(root, "01", 20, 72, 40, &ui_font_24, false);
    text(root, "连接设备热点", 66, 65, 310, &ui_font_18, false);
    text(root, v.snapshot[0].ap_ssid[0] ? v.snapshot[0].ap_ssid : "等待热点启动", 66, 91, 310, &ui_font_14, false);
    char key[80];
    snprintf(key, sizeof(key), "密码：%s", v.snapshot[0].ap_password[0] ? v.snapshot[0].ap_password : "等待生成");
    text(root, key, 66, 113, 310, &ui_font_14, false);
    line(root, 16, 140, 368);
    text(root, "02", 20, 157, 40, &ui_font_24, false);
    text(root, "打开弹出的配网页面", 66, 151, 310, &ui_font_18, false);
    text(root, v.snapshot[0].setup_url[0] ? v.snapshot[0].setup_url : "热点开启后显示地址", 66, 178, 310, &ui_font_14,
         false);
    v.dynamic = text(root, "", 16, 211, 368, &ui_font_14, false);
    button(root, "stop_setup", "退出配网", STOP_SETUP, 16, 244, 368, false);
}
static void settings(lv_obj_t *root)
{
    row(root, "network", "网络配置", "", OPEN_WIFI, 52);
    row(root, "display", "显示与阅读", v.vertical ? "上下分屏" : "左右分屏", OPEN_DISPLAY, 99);
    row(root, "audio", "声音与录音", "手动测试", OPEN_AUDIO, 146);
    row(root, "power", "电源管理", "触摸深睡与关机", OPEN_POWER, 193);
    row(root, "device", "设备与存储", v.snapshot[0].version, OPEN_INFO, 240);
}
static void display_page(lv_obj_t *root) {
    text(root, "首页卡片布局", 16, 67, 368, &ui_font_18, false);
    lv_obj_t *l = control(root, "side", SET_SIDE, 16, 104, 180, 102, !v.vertical, 1, 8);
    lv_obj_t *r = control(root, "stack", SET_STACK, 204, 104, 180, 102, v.vertical, 1, 8);
    for (int i = 0; i < 2; i++) {
        box(l, 46 + i * 46, 15, 39, 36, v.vertical, 1, 2);
        box(r, 46, 12 + i * 23, 85, 18, !v.vertical, 1, 2);
    }
    lv_obj_t *a = text(l, "左右分屏", 0, 65, 180, &ui_font_18, !v.vertical);
    lv_obj_set_style_text_align(a, LV_TEXT_ALIGN_CENTER, 0);
    a = text(r, "上下分屏", 0, 65, 180, &ui_font_18, v.vertical);
    lv_obj_set_style_text_align(a, LV_TEXT_ALIGN_CENTER, 0);
    text(root, "布局立即生效，重启后保留。", 16, 222, 368, &ui_font_14, false);
    lv_obj_t *hint = text(root, "在电脑的主页布局中调整卡片顺序。", 16, 249, 368, &ui_font_14, false);
    (void)hint;
}
static lv_obj_t *detail_row(lv_obj_t *root, const char *label, int y)
{
    lv_obj_t *name = text(root, label, 16, y, 164, &ui_font_18, false);
    (void)name;
    lv_obj_t *value = text(root, "", 180, y, 204, &ui_font_18, false);
    lv_obj_set_style_text_align(value, LV_TEXT_ALIGN_RIGHT, 0);
    return value;
}

static void storage_page(lv_obj_t *root)
{
    v.storage_flash = detail_row(root, "Flash 模式", 66);
    line(root, 16, 96, 368);
    v.storage_cfg = detail_row(root, "/cfg 可用 / 总量", 104);
    line(root, 16, 134, 368);
    v.storage_sd = detail_row(root, "SD 卡", 142);
    v.storage_sd_capacity = text(root, "", 103, 168, 281, &ui_font_14, false);
    lv_obj_set_style_text_align(v.storage_sd_capacity, LV_TEXT_ALIGN_RIGHT, 0);
    line(root, 16, 194, 368);
    v.storage_slot = detail_row(root, "运行 OTA 槽位", 202);
    v.storage_button = control(root, "sd_action", SD_ACTION, 16, 242, 368, 44, true, 0, 6);
    v.storage_button_label = text(v.storage_button, "", 4, 10, 360, &ui_font_18, true);
    lv_obj_set_style_text_align(v.storage_button_label, LV_TEXT_ALIGN_CENTER, 0);
}

static bool touch_upgrade_available(const aqm_snapshot_t *s)
{
    return s->touch_id_valid && s->touch_fw_version == 0x0015 && s->touch_fw_checksum == 0xF0B5 &&
           s->touch_online && !s->touch_initializing && s->touch_upgrade_allowed &&
           !s->touch_upgrade_busy && !s->ota_busy && !s->power_busy;
}

static void touch_firmware_page(lv_obj_t *root)
{
    lv_obj_t *model = detail_row(root, "触摸芯片", 66);
    set_text(model, "CST836U");
    line(root, 16, 96, 368);
    v.touch_fw_current = detail_row(root, "当前版本 / 校验", 104);
    line(root, 16, 134, 368);
    lv_obj_t *target = detail_row(root, "目标版本 / 校验", 142);
    set_text(target, "0016 / F4B1");
    line(root, 16, 172, 368);
    v.touch_fw_note = text(root, "", 16, 182, 368, &ui_font_18, false);
    lv_obj_set_style_text_align(v.touch_fw_note, LV_TEXT_ALIGN_CENTER, 0);
    bool available = touch_upgrade_available(v.snapshot);
    if (available)
    {
        lv_obj_t *upgrade = button(root, "touch_upgrade", "升级触摸固件", ASK_TOUCH_UPGRADE, 16, 242, 368, true);
        (void)upgrade;
    }
}

static void refresh_touch_firmware(void)
{
    const aqm_snapshot_t *s = v.snapshot;
    char identity[20];
    const char *current = "-- / --";
    if (s->touch_id_valid)
    {
        int written = snprintf(identity, sizeof(identity), "%04X / %04X",
                               (unsigned)s->touch_fw_version, (unsigned)s->touch_fw_checksum);
        if (written > 0 && (size_t)written < sizeof(identity))
        {
            current = identity;
        }
    }
    set_text(v.touch_fw_current, current);
    const char *note = s->touch_upgrade_status;
    if (!note[0])
    {
        bool available = touch_upgrade_available(s);
        if (s->touch_upgrade_busy)
        {
            note = "正在升级触摸固件\n屏幕会暂时熄灭，请勿断电";
        }
        else if (!s->touch_id_valid || !s->touch_online || s->touch_initializing)
        {
            note = "暂时无法读取触摸固件";
        }
        else if (s->touch_fw_version == 0x0016 && s->touch_fw_checksum == 0xF4B1)
        {
            note = "已是目标版本，无需升级";
        }
        else if (s->touch_fw_version != 0x0015 || s->touch_fw_checksum != 0xF0B5)
        {
            note = "仅支持原版 0015 / F0B5 升级";
        }
        else if (available)
        {
            note = "升级前将校验原版程序和 Boot";
        }
        else
        {
            note = "暂时无法升级";
        }
    }
    set_text(v.touch_fw_note, note);
}

static bool storage_sd_mounted(aqm_sd_status_t status)
{
    return status == AQM_SD_MOUNTED || status == AQM_SD_EJECT_FAILED;
}

static aqm_command_t storage_sd_command(aqm_sd_status_t status)
{
    if (status == AQM_SD_DETECTING || status == AQM_SD_EJECTING)
    {
        return AQM_NO_COMMAND;
    }
    bool mounted = storage_sd_mounted(status);
    return mounted ? AQM_SD_EJECT : AQM_SD_DETECT;
}

static const char *storage_sd_status(aqm_sd_status_t status)
{
    switch (status)
    {
    case AQM_SD_DETECTING:
        return "检测中";
    case AQM_SD_MOUNTED:
        return "已挂载";
    case AQM_SD_EJECTING:
        return "弹出中";
    case AQM_SD_NOT_DETECTED:
        return "未检测到";
    case AQM_SD_MOUNT_FAILED:
        return "挂载失败";
    case AQM_SD_EJECT_FAILED:
        return "弹出失败";
    case AQM_SD_ERROR:
        return "检测失败";
    case AQM_SD_EJECTED:
        return "已弹出";
    default:
        return "未挂载";
    }
}

static void format_storage_size(char *out, size_t out_size, uint64_t bytes)
{
    const uint64_t kib = 1024;
    const uint64_t mib = 1024 * kib;
    const uint64_t gib = 1024 * mib;
    const uint64_t tib = 1024 * gib;
    uint64_t scale = mib;
    const char *unit = "MiB";
    int written;
    if (bytes >= tib)
    {
        scale = tib;
        unit = "TiB";
    }
    else if (bytes >= gib)
    {
        scale = gib;
        unit = "GiB";
    }
    if (bytes >= mib)
    {
        uint64_t whole = bytes / scale;
        uint64_t decimal = (bytes % scale) * 10 / scale;
        written = snprintf(out, out_size, "%llu.%llu %s",
                           (unsigned long long)whole, (unsigned long long)decimal, unit);
    }
    else if (bytes > 0 && bytes < kib)
    {
        written = snprintf(out, out_size, "<1 KiB");
    }
    else
    {
        written = snprintf(out, out_size, "%llu KiB", (unsigned long long)(bytes / kib));
    }
    if (written < 0 || (size_t)written >= out_size)
    {
        out[0] = '\0';
    }
}

static void refresh_storage(void)
{
    const aqm_snapshot_t *snapshot = &v.snapshot[0];
    const char *flash = "--";
    if (snapshot->flash_size_bytes == 16U * 1024U * 1024U)
    {
        flash = "16 MiB";
    }
    else if (snapshot->flash_size_bytes == 32U * 1024U * 1024U)
    {
        flash = "32 MiB";
    }
    set_text(v.storage_flash, flash);

    char free_space[24], total_space[24], capacity[80];
    const char *cfg = "-- / --";
    if (snapshot->cfg_restart_required)
    {
        cfg = "请重启设备";
    }
    else if (snapshot->cfg_free_valid)
    {
        format_storage_size(free_space, sizeof(free_space), snapshot->cfg_free_bytes);
        format_storage_size(total_space, sizeof(total_space), snapshot->cfg_total_bytes);
        int written = snprintf(capacity, sizeof(capacity), "%s / %s", free_space, total_space);
        if (written >= 0 && (size_t)written < sizeof(capacity))
        {
            cfg = capacity;
        }
    }
    set_text(v.storage_cfg, cfg);

    aqm_sd_status_t status = snapshot->sd_status;
    const char *sd_status = storage_sd_status(status);
    set_text(v.storage_sd, sd_status);
    const char *sd_capacity = "";
    bool mounted = storage_sd_mounted(status);
    if (mounted)
    {
        sd_capacity = "可用 -- / 总量 --";
        if (snapshot->sd_capacity_valid)
        {
            format_storage_size(free_space, sizeof(free_space), snapshot->sd_free_bytes);
            format_storage_size(total_space, sizeof(total_space), snapshot->sd_total_bytes);
            int written = snprintf(capacity, sizeof(capacity), "可用 %s / 总量 %s", free_space, total_space);
            if (written >= 0 && (size_t)written < sizeof(capacity))
            {
                sd_capacity = capacity;
            }
        }
    }
    set_text(v.storage_sd_capacity, sd_capacity);

    const char *slot = "--";
    if (snapshot->ota_running_slot == 1)
    {
        slot = "1";
    }
    else if (snapshot->ota_running_slot == 2)
    {
        slot = "2";
    }
    set_text(v.storage_slot, slot);

    aqm_command_t sd_command = storage_sd_command(status);
    bool busy = sd_command == AQM_NO_COMMAND;
    const char *action_label = mounted ? "弹出 SD 卡" : "检测 SD 卡";
    if (busy)
    {
        action_label = status == AQM_SD_DETECTING ? "检测中..." : "弹出中...";
    }
    set_text(v.storage_button_label, action_label);
    bool disabled = lv_obj_has_state(v.storage_button, LV_STATE_DISABLED);
    if (busy && !disabled)
    {
        lv_obj_add_state(v.storage_button, LV_STATE_DISABLED);
    }
    else if (!busy && disabled)
    {
        lv_obj_remove_state(v.storage_button, LV_STATE_DISABLED);
    }
}

static void diagnostic_page(lv_obj_t *root)
{
    if (v.page == AQM_INFO)
    {
        lv_obj_t *brand = text(root, "灵池ManaPool", 16, 54, 368, &ui_font_40, false);
        lv_obj_set_style_text_align(brand, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_t *url = text(root, "github.com/posystorage/ManaPool", 16, 108, 368, &ui_font_18, false);
        lv_obj_set_style_text_align(url, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_t *author = text(root, "作者  posystorage", 16, 138, 368, &ui_font_24, false);
        lv_obj_set_style_text_align(author, LV_TEXT_ALIGN_CENTER, 0);
        v.dynamic = text(root, "", 16, 177, 368, &ui_font_18, false);
        lv_obj_set_style_text_align(v.dynamic, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_t *storage = button(root, "storage", "存储状态", OPEN_STORAGE, 16, 242, 180, false);
        lv_obj_t *diagnostics = button(root, "diagnostics", "工程诊断", OPEN_DIAG, 204, 242, 180, false);
        (void)storage;
        (void)diagnostics;
    } else if (v.page == AQM_AUDIO) {
        v.dynamic = text(root, "", 16, 68, 368, &ui_font_18, false);
        button(root, "record", "录音两秒", RECORD, 16, 192, 180, true);
        button(root, "play", "回放录音", PLAY, 204, 192, 180, false);
        button(root, "tone", "测试音", TONE, 16, 242, 180, false);
        button(root, "stop", "停止", STOP, 204, 242, 180, false);
    } else {
        v.dynamic = text(root, "", 16, 68, 368, &ui_font_14, false);
        lv_obj_t *retry = button(root, "retry_touch", "恢复触摸", RETRY, 16, 242, 118, false);
        lv_obj_t *touch = button(root, "touch_firmware", "触摸固件", OPEN_TOUCH_FW, 141, 242, 118, false);
        lv_obj_t *raw = button(root, "raw_test", "裸屏测试", RAW, 266, 242, 118, false);
        (void)retry;
        (void)touch;
        (void)raw;
    }
}
static const struct
{
    action_t action;
    uint16_t seconds;
    const char *id;
    const char *label;
    int width;
} touch_options[] = {
    {TOUCH_30S, 30, "touch_30s", "30 秒", 61},
    {TOUCH_2MIN, 120, "touch_2min", "2 分钟", 75},
    {TOUCH_10MIN, 600, "touch_10min", "10 分钟", 84},
    {TOUCH_NEVER, 0, "touch_never", "永不（费电）", 124},
};

static void power_page(lv_obj_t *root)
{
    v.dynamic = text(root, "", 16, 53, 184, &ui_font_18, false);
    v.power_level = text(root, "", 218, 53, 166, &ui_font_18, false);
    v.power_time = text(root, "", 16, 102, 196, &ui_font_14, false);
    v.power_history = text(root, "", 218, 102, 166, &ui_font_14, false);
    v.power_previous = text(root, "", 16, 122, 198, &ui_font_14, false);
    v.power_range = text(root, "", 218, 122, 166, &ui_font_14, false);
    line(root, 16, 163, 368);
    lv_obj_t *title = text(root, "触摸深睡延时", 16, 164, 368, &ui_font_18, false);
    (void)title;
    int x = 16;
    for (unsigned i = 0; i < sizeof(touch_options) / sizeof(touch_options[0]); i++)
    {
        bool selected = v.snapshot[0].touch_sleep_seconds == touch_options[i].seconds;
        lv_obj_t *option = button(root, touch_options[i].id, touch_options[i].label,
                                  touch_options[i].action, x, 188, touch_options[i].width, selected);
        (void)option;
        x += touch_options[i].width + 8;
    }
    lv_obj_t *hint = text(root, "深睡后需按实体键唤醒，屏幕会短暂闪烁。", 16, 231, 368, &ui_font_14, false);
    (void)hint;
    button(root, "shutdown", "关机", SHUTDOWN, 16, 253, 368, false);
}
static void dialog(lv_obj_t *root)
{
    if (v.low_battery_dialog)
    {
        lv_obj_t *title = text(root, "电量低", 16, 90, 368, &ui_font_40, false);
        lv_obj_set_style_text_align(title, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_t *info = text(root, "即将自动关机，请接入 USB 充电", 16, 168, 368, &ui_font_18, false);
        lv_obj_set_style_text_align(info, LV_TEXT_ALIGN_CENTER, 0);
        return;
    }
    text(root, v.dialog_title, 24, 67, 352, &ui_font_24, false);
    line(root, 24, 107, 352);
    text(root, v.dialog_text, 24, 128, 352, &ui_font_18, false);
    bool shutdown = v.confirm && v.confirm_command == AQM_SHUTDOWN;
    bool upgrade = v.confirm && v.confirm_command == AQM_TOUCH_UPGRADE;
    bool prefer_cancel = shutdown || upgrade;
    lv_obj_t *cancel = button(root, "cancel", v.confirm ? "取消" : "知道了", CANCEL,
                              24, 238, v.confirm ? 168 : 352, prefer_cancel);
    (void)cancel;
    if (v.confirm)
    {
        const char *label = shutdown ? "确认关机" : upgrade ? "确认升级" : "确认";
        lv_obj_t *proceed = button(root, "confirm", label, CONFIRM, 208, 238, 168, !prefer_cancel);
        (void)proceed;
    }
}
static void refresh_data(void) {
    char s[256];
    if (v.battery_level)
    {
        refresh_status_icons();
    }
    if (v.page == AQM_SETTINGS)
    {
        const char *name = wifi_name();
        if (v.snapshot[0].wifi_status == AQM_WIFI_CONNECTED)
        {
            unsigned strength = wifi_strength();
            const char *names[] = {"信号未知", "信号弱", "信号中", "信号强"};
            const char *detail = v.snapshot[0].wifi_link_issue ? "网络异常" : names[strength];
            snprintf(s, sizeof(s), "%s · %s", name, detail);
            set_text(v.wifi_setting, s);
        }
        else
        {
            set_text(v.wifi_setting, name);
        }
    }
    else if (v.page == AQM_PROXY)
    {
        refresh_proxy();
    }
    else if (v.page == AQM_TOUCH_FW)
    {
        refresh_touch_firmware();
    }
    else if (v.page == AQM_HOME)
    {
        refresh_home_cards();
        unsigned pages = page_count();
        snprintf(s, sizeof(s), "%u / %u", v.home_page + 1, pages);
    } else if (v.page == AQM_WIFI) {
        if (v.snapshot[0].wifi_status == AQM_WIFI_CONNECTED)
            snprintf(s, sizeof(s), "%s\n%s\n%s", v.snapshot[0].ssid, v.snapshot[0].ip,
                     v.snapshot[0].wifi_saved ? "网络设置已保存" : "已连接，配置尚未保存");
        else if (v.snapshot[0].wifi_status == AQM_WIFI_ERROR)
            snprintf(s, sizeof(s), "%s\n检查后可重新开始配网", v.snapshot[0].wifi_error);
        else if (v.snapshot[0].wifi_status == AQM_WIFI_CONNECTING)
            snprintf(s, sizeof(s), "正在连接 %s\n请稍候，无需重复操作", v.snapshot[0].ssid);
        else
            snprintf(s, sizeof(s), "01  连接设备热点\n02  在浏览器中填写网络\n无需在小屏输入密码");
    } else if (v.page == AQM_WIFI_GUIDE) {
        snprintf(s, sizeof(s), "%s",
                 v.snapshot[0].wifi_status == AQM_WIFI_CONNECTING ? "正在连接，请等待设备确认。"
                                                           : "未弹出时，在浏览器输入上方地址。");
    } else if (v.page == AQM_OTA_PAGE) {
        snprintf(s,sizeof(s),"%s  %lu / %lu B\n%s  %s\nSHA %.16s\n%s",
            v.snapshot[0].ota_state,(unsigned long)v.snapshot[0].ota_committed,(unsigned long)v.snapshot[0].ota_total,
            v.snapshot[0].ota_source,v.snapshot[0].ota_version,v.snapshot[0].ota_sha,
            v.snapshot[0].ota_error[0]?v.snapshot[0].ota_error:
            !strcmp(v.snapshot[0].ota_state,"awaiting_confirmation")?"确认后才开始擦写固件":
            v.snapshot[0].ota_window?"接收窗口 120 秒，请在电脑选择固件":
            v.snapshot[0].ota_busy?"请保持供电，校验时暂不可取消":"请开启接收窗口后在电脑操作");
    }
    else if (v.page == AQM_INFO)
    {
        snprintf(s, sizeof(s), "固件 %s\nID %s", v.snapshot[0].version, v.snapshot[0].device_id);
    }
    else if (v.page == AQM_POWER)
    {
        int percent = estimate_battery(v.snapshot);
        char battery[32], vbus[32], level[16];
        if (v.snapshot[0].battery_mv >= 0)
        {
            snprintf(battery, sizeof(battery), "%d mV", v.snapshot[0].battery_mv);
        }
        else
        {
            snprintf(battery, sizeof(battery), "--");
        }
        if (v.snapshot[0].vbus_mv >= 0)
        {
            snprintf(vbus, sizeof(vbus), "%d mV", v.snapshot[0].vbus_mv);
        }
        else
        {
            snprintf(vbus, sizeof(vbus), "--");
        }
        if (percent >= 0)
        {
            snprintf(level, sizeof(level), "~%d%%", percent);
        }
        else
        {
            snprintf(level, sizeof(level), "--");
        }
        char status[64];
        snprintf(status, sizeof(status), "电量   %s\n充电   %s", level, v.snapshot[0].charging ? "是" : "否");
        set_text(v.power_level, status);
        unsigned minutes = v.snapshot[0].uptime_minutes;
        int length = snprintf(status, sizeof(status), "已开机  %u小时%02u分", minutes / 60, minutes % 60);
        set_text(v.power_time, status);
        status[0] = '\0';
        if (v.snapshot[0].battery_since_us > 0 && !v.snapshot[0].charging)
        {
            minutes = v.snapshot[0].unplugged_minutes;
            length = snprintf(status, sizeof(status), "离电时间  %u小时%02u分", minutes / 60, minutes % 60);
        }
        else if (v.snapshot[0].boot_battery_mv > 0)
        {
            int boot_mv = v.snapshot[0].boot_battery_mv;
            int boot_percent = battery_percent_from_mv(boot_mv, -1);
            if (boot_percent >= 0)
            {
                length = snprintf(status, sizeof(status), "开机电压 %dmV (%d%%)", boot_mv, boot_percent);
            }
            else
            {
                length = snprintf(status, sizeof(status), "开机电压 %dmV (--)", boot_mv);
            }
        }
        set_text(v.power_history, status);
        unsigned seconds = v.snapshot[0].previous_seconds;
        if (seconds > 0)
        {
            char range[36] = "--";
            unsigned start_mv = v.snapshot[0].previous_start_mv;
            unsigned end_mv = v.snapshot[0].previous_end_mv;
            if (start_mv && end_mv)
            {
                length = snprintf(range, sizeof(range), "%u -> %u mV", start_mv, end_mv);
            }
            char tail[64] = "3.67 V 后  --";
            char ratio[40] = "--";
            unsigned remaining = v.snapshot[0].previous_tail_seconds;
            if (remaining && remaining <= seconds)
            {
                unsigned share = (unsigned)(((uint64_t)remaining * 100 + seconds / 2) / seconds);
                length = snprintf(tail, sizeof(tail), "3.67 V 后  %u小时%02u分%02u秒",
                                  remaining / 3600, remaining / 60 % 60, remaining % 60);
                length = snprintf(ratio, sizeof(ratio), "占上次离电 %u%%", share);
            }
            char history[192];
            length = snprintf(history, sizeof(history), "上次离电  %u小时%02u分%02u秒\n%s",
                              seconds / 3600, seconds / 60 % 60, seconds % 60, tail);
            set_text(v.power_previous, history);
            length = snprintf(history, sizeof(history), "%s\n%s", range, ratio);
            set_text(v.power_range, history);
        }
        else
        {
            set_text(v.power_previous, "");
            set_text(v.power_range, "");
        }
        (void)length;
        snprintf(s, sizeof(s), "电池   %s\nVBUS   %s", battery, vbus);
    }
    else if (v.page == AQM_STORAGE)
    {
        refresh_storage();
    }
    else if (v.page == AQM_DIAGNOSTICS)
    {
        const char *boot = !v.snapshot[0].boot_from_deep_sleep ? "普通启动" :
                           v.snapshot[0].boot_from_power_key ? "深睡电源键唤醒" : "其他深睡唤醒";
        const char *sleep_state = v.snapshot[0].light_sleep_usb_blocked ? "USB保时钟" :
                                  v.snapshot[0].light_sleep_enabled ? "允许" :
                                  !v.snapshot[0].online_standby ? "交互" : "未就绪";
        char sleep_info[80];
        snprintf(sleep_info, sizeof(sleep_info), "%lu次 / %lu秒  %s",
                 (unsigned long)v.snapshot[0].light_sleep_count,
                 (unsigned long)v.snapshot[0].light_sleep_seconds, sleep_state);
        snprintf(s, sizeof(s),
                 "本次启动 %s\n在线浅睡 %s\n触摸 %s / 错误 %lu\n显示 %lu / 提交 %lu / 重复 %lu\n转换 %lu us / 发送 %lu us\nTE周期 %lu us / 等待 %lu us\n同步逾期 %lu",
                 boot, sleep_info,
                 v.snapshot[0].touch_initializing ? "初始化" : v.snapshot[0].touch_online ? "正常" : "未就绪",
                 (unsigned long)v.snapshot[0].touch_errors, (unsigned long)v.snapshot[0].display_frames,
                 (unsigned long)v.snapshot[0].display_requested, (unsigned long)v.snapshot[0].display_skipped,
                 (unsigned long)v.snapshot[0].display_pack_us, (unsigned long)v.snapshot[0].display_send_us,
                 (unsigned long)v.snapshot[0].display_te_period_us, (unsigned long)v.snapshot[0].display_wait_us,
                 (unsigned long)v.snapshot[0].display_late_te);
    }
    else if (v.page == AQM_AUDIO)
        snprintf(s, sizeof(s), "%s / %s\n样本 %lu    峰值 %lu\n错误 %lu · 仅保存在内存",
                 v.snapshot[0].audio_ready ? "输出就绪" : "未就绪",
                 v.snapshot[0].audio_mode == 1   ? "录音中"
                 : v.snapshot[0].audio_mode == 2 ? "播放中"
                 : v.snapshot[0].audio_mode == 3 ? "测试音"
                                          : "空闲",
                 (unsigned long)v.snapshot[0].audio_samples, (unsigned long)v.snapshot[0].audio_peak,
                 (unsigned long)v.snapshot[0].audio_errors);
    else
        s[0] = 0;
    if (v.dynamic)
        set_text(v.dynamic, s);
}
static void build(void) {
    lv_obj_t *root = lv_screen_active();
    lv_obj_clean(root);
    lv_obj_remove_style_all(root);
    lv_obj_set_style_bg_color(root, white(), 0);
    lv_obj_set_style_bg_opa(root, LV_OPA_COVER, 0);
    lv_obj_remove_flag(root, LV_OBJ_FLAG_SCROLLABLE);
    v.count = 0;
    v.dynamic = NULL;
    v.power_level = NULL;
    v.power_time = NULL;
    v.power_history = NULL;
    v.power_previous = NULL;
    v.power_range = NULL;
    v.wifi_setting = v.battery_level = NULL;
    v.standby_icon = NULL;
    v.ota_status = NULL;
    v.home_contact = v.home_dragged = v.home_settling = false;
    v.home_bitmap = false;
    uint32_t revision = ++v.home_revision_counter;
    for (unsigned page = 0; page < HOME_MAX_PAGES; page++)
    {
        v.home_bitmap_revision[page] = revision;
    }
    v.home_offset = 0;
    v.frame_epoch++;
    memset(v.home_cards, 0, sizeof(v.home_cards));
    page_header(root);
    switch (v.page) {
    case AQM_HOME:
        home(root);
        break;
    case AQM_WIFI:
        wifi(root);
        break;
    case AQM_WIFI_GUIDE:
        wifi_guide(root);
        break;
    case AQM_PROXY:
        proxy_page(root);
        break;
    case AQM_SETTINGS:
        settings(root);
        break;
    case AQM_DISPLAY:
        display_page(root);
        break;
    case AQM_STORAGE:
        storage_page(root);
        break;
    case AQM_TOUCH_FW:
        touch_firmware_page(root);
        break;
    case AQM_POWER:
        power_page(root);
        break;
    case AQM_DIALOG:
        dialog(root);
        break;
    case AQM_OTA_PAGE: {
        char current[64];snprintf(current,sizeof(current),"当前版本 %s",v.snapshot[0].version);
        text(root,current,16,64,368,&ui_font_14,false);
        v.dynamic=text(root,"",16,92,368,&ui_font_14,false);
        bool waiting=!strcmp(v.snapshot[0].ota_state,"awaiting_confirmation");
        lv_obj_t *start=button(root,"ota_confirm",waiting?"确认此固件":"开启接收窗口",waiting?UPGRADE_CONFIRM:UPGRADE,16,204,220,true);
        if(v.snapshot[0].ota_busy&&!waiting)lv_obj_add_state(start,LV_STATE_DISABLED);
        lv_obj_t *cancel=button(root,"ota_cancel","取消升级",UPGRADE_CANCEL,248,204,136,false);
        if(!v.snapshot[0].ota_can_cancel)lv_obj_add_state(cancel,LV_STATE_DISABLED);
        text(root,"开发包需现场授权；完成传输不等于升级成功",16,264,368,&ui_font_14,false);
        break;
    }
    default:
        diagnostic_page(root);
        break;
    }
    if (v.focus >= v.count) {
        v.focus = 0;
    }
    refresh_data();
    focus_style();
    v.generation++;
    v.cancel_contact = true;
}
static void push(aqm_page_t page) {
    if (v.depth == 12) {
        return;
    }
    v.stack[v.depth++] = (history_t){v.page, v.focus, v.focus_visible};
    v.page = page;
    v.focus = 0;
    v.focus_visible = false;
    build();
}
static void back(void) {
    if (v.page == AQM_DIALOG)
    {
        v.confirm = false;
        v.confirm_command = AQM_NO_COMMAND;
    }
    if (v.depth) {
        history_t h = v.stack[--v.depth];
        v.page = h.page;
        v.focus = h.focus;
        v.focus_visible = h.focus_visible;
    } else {
        v.page = AQM_HOME;
        v.focus = 0;
    }
    build();
}
static void root_page(aqm_page_t page) {
    v.low_battery_dialog = page == AQM_DIALOG && v.snapshot[0].power_busy;
    if (v.page == AQM_DIALOG)
    {
        v.confirm = false;
        v.confirm_command = AQM_NO_COMMAND;
    }
    v.depth = 0;
    v.page = page;
    v.focus = 0;
    v.focus_visible = false;
    build();
}
static void command(aqm_command_t cmd) {
    if (v.callback)
        v.callback(cmd, v.provider, v.context);
}
static void confirm(const char *title, const char *message, aqm_command_t cmd) {
    snprintf(v.dialog_title, sizeof(v.dialog_title), "%s", title);
    snprintf(v.dialog_text, sizeof(v.dialog_text), "%s", message);
    v.confirm = true;
    v.confirm_command = cmd;
    push(AQM_DIALOG);
}
void aqm_ui_message(const char *title, const char *message) {
    if (v.page == AQM_DIALOG)
        back();
    snprintf(v.dialog_title, sizeof(v.dialog_title), "%s", title);
    snprintf(v.dialog_text, sizeof(v.dialog_text), "%s", message);
    v.confirm = false;
    push(AQM_DIALOG);
}
void aqm_ui_low_battery(void)
{
    v.pending = NONE;
    v.confirm = false;
    v.confirm_command = AQM_NO_COMMAND;
    v.snapshot[0].power_busy = true;
    root_page(AQM_DIALOG);
}
void aqm_ui_process(void) {
    action_t a = v.pending;
    v.pending = NONE;
    if (v.snapshot[0].power_busy || v.snapshot[0].touch_upgrade_busy)
    {
        return;
    }
    switch (a) {
    case OPEN_WIFI:
        push(AQM_WIFI);
        break;
    case OPEN_PROXY:
        push(AQM_PROXY);
        break;
    case TOGGLE_PROXY:
        if (v.snapshot[0].proxy_available && v.snapshot[0].proxy_revision && !v.snapshot[0].proxy_pending)
        {
            command(AQM_PROXY_TOGGLE);
        }
        break;
    case OPEN_SETTINGS:
        push(AQM_SETTINGS);
        break;
    case PREV:
    case NEXT:
    {
        unsigned pages = page_count();
        if (pages > 1 && !v.home_settling && !v.home_dragged)
        {
            int direction = a == NEXT ? 1 : -1;
            settle_home(direction);
        }
        break;
    }
    case CARD_A:
    case CARD_B:
        if (v.home_settling || v.home_dragged)
        {
            break;
        }
        v.provider = page_account(a == CARD_B);
        if (v.provider < AQM_ACCOUNT_MAX)
        {
            const card_data_header_t *header = visible_header(a == CARD_B);
            const char *caption = header ? header->caption : "";
            aqm_card_state_t state = aqm_card_state(caption);
            if (state == AQM_CARD_SNAPSHOT || state == AQM_CARD_WAIT_SNAPSHOT)
            {
                show_card_state();
            }
            else
            {
                command(AQM_REFRESH);
            }
        }
        break;
    case BACK:
    case CANCEL:
        back();
        break;
    case OPEN_DISPLAY:
        push(AQM_DISPLAY);
        break;
    case OPEN_INFO:
        push(AQM_INFO);
        break;
    case OPEN_STORAGE:
        push(AQM_STORAGE);
        break;
    case OPEN_TOUCH_FW:
        push(AQM_TOUCH_FW);
        break;
    case ASK_TOUCH_UPGRADE:
    {
        bool available = touch_upgrade_available(v.snapshot);
        if (v.page == AQM_TOUCH_FW && available)
        {
            confirm("确认升级触摸固件？",
                    "校验通过后写入 0016 / F4B1。\n"
                    "升级约需 20 秒。\n"
                    "屏幕会暂时熄灭，请勿断电。", AQM_TOUCH_UPGRADE);
        }
        break;
    }
    case SD_ACTION:
    {
        if (v.page == AQM_STORAGE)
        {
            aqm_command_t sd_command = storage_sd_command(v.snapshot[0].sd_status);
            if (sd_command != AQM_NO_COMMAND)
            {
                command(sd_command);
            }
        }
        break;
    }
    case OPEN_AUDIO:
        push(AQM_AUDIO);
        break;
    case OPEN_DIAG:
        push(AQM_DIAGNOSTICS);
        break;
    case OPEN_POWER:
        push(AQM_POWER);
        break;
    case TOUCH_30S:
    case TOUCH_2MIN:
    case TOUCH_10MIN:
    case TOUCH_NEVER:
        for (unsigned i = 0; i < sizeof(touch_options) / sizeof(touch_options[0]); i++)
        {
            if (touch_options[i].action == a && v.callback)
            {
                v.callback(AQM_SAVE_TOUCH_SLEEP, touch_options[i].seconds, v.context);
                break;
            }
        }
        break;
    case SET_SIDE:
        if(v.callback)command(AQM_SAVE_SIDE);
        else aqm_ui_set_vertical(false);
        break;
    case SET_STACK:
        if(v.callback)command(AQM_SAVE_STACK);
        else aqm_ui_set_vertical(true);
        break;
    case HELP:
        aqm_ui_message("手机配网流程", "连接设备热点后打开弹出的配网页面。\n未弹出时，在浏览器输入屏幕上的地址。");
        break;
    case SETUP:
        if (v.snapshot[0].portal_active || v.snapshot[0].wifi_status == AQM_WIFI_SETUP) {
            command(AQM_START_SETUP);
            push(AQM_WIFI_GUIDE);
        } else if (v.snapshot[0].wifi_status == AQM_WIFI_CONNECTING)
            break;
        else
            command(AQM_START_SETUP);
        break;
    case STOP_SETUP:
        confirm("退出配网？", "热点将关闭。\n未保存的网络修改会被丢弃。", AQM_STOP_SETUP);
        break;
    case UPGRADE:
        command(AQM_OTA);
        break;
    case UPGRADE_CONFIRM:
        command(AQM_OTA_CONFIRM);
        break;
    case UPGRADE_CANCEL:
        command(AQM_OTA_CANCEL);
        break;
    case RETRY:
        command(AQM_TOUCH_RETRY);
        break;
    case RECORD:
        command(AQM_RECORD);
        break;
    case PLAY:
        command(AQM_PLAY);
        break;
    case TONE:
        command(AQM_TONE);
        break;
    case STOP:
        command(AQM_AUDIO_STOP);
        break;
    case RAW:
        confirm("进入裸屏测试？", "将重启并退出当前页面。\n测试结束后请复位返回。", AQM_RAW_TEST);
        break;
    case SHUTDOWN:
        confirm("关机？", "", AQM_SHUTDOWN);
        break;
    case CONFIRM: {
        if (v.page == AQM_DIALOG && v.confirm)
        {
            aqm_command_t cmd = v.confirm_command;
            back();
            if (cmd == AQM_TOUCH_UPGRADE)
            {
                bool available = touch_upgrade_available(v.snapshot);
                if (v.page != AQM_TOUCH_FW || !available)
                {
                    break;
                }
            }
            command(cmd);
        }
        break;
    }
    default:
        break;
    }
}
void aqm_ui_key(aqm_key_t key)
{
    if (v.snapshot[0].power_busy || v.snapshot[0].touch_upgrade_busy)
    {
        return;
    }
    if (v.page == AQM_HOME)
    {
        if (key == AQM_LEFT)
        {
            queue(PREV);
        }
        else if (key == AQM_RIGHT)
        {
            queue(NEXT);
        }
        else if (key == AQM_SELECT)
        {
            queue(OPEN_SETTINGS);
        }
        else if (key == AQM_LEFT_LONG)
        {
            queue(CARD_A);
        }
        else if (key == AQM_RIGHT_LONG)
        {
            queue(CARD_B);
        }
        else if (key == AQM_POWER_LONG)
        {
            queue(SHUTDOWN);
        }
    }
    else if (key == AQM_POWER_LONG)
    {
        queue(BACK);
    }
    else if ((key == AQM_LEFT || key == AQM_RIGHT) && v.count)
    {
        v.focus = (v.focus + v.count + (key == AQM_RIGHT ? 1 : -1)) % v.count;
        v.focus_visible = true;
        focus_style();
    }
    else if (key == AQM_SELECT && v.count)
    {
        bool disabled = lv_obj_has_state(v.controls[v.focus].obj, LV_STATE_DISABLED);
        if (!disabled)
        {
            queue(v.controls[v.focus].action);
        }
    }
}

static bool home_kind_changed(const aqm_snapshot_t *snapshot, unsigned index, unsigned account, bool preview)
{
    unsigned slot = index % 2;
    for (unsigned i = 0; i < HOME_PAGE_LIMIT; i++)
    {
        const home_card_page_t *page = &v.home_cards[i];
        if (page->panel && page->number == index / 2)
        {
            card_data_t *data = home_render_buffer(snapshot);
            card_layout_t *layout = read_home_card(snapshot, account, data);
            home_layout_kind_t kind = home_layout_kind(layout, data, preview);
            return kind != page->cards[slot].kind;
        }
    }
    return false;
}

static bool update_home_versions(const aqm_snapshot_t *snapshot, bool *layout_change)
{
    bool data_change = false;
    for (unsigned i = 0; i < snapshot->account_count; i++)
    {
        unsigned account = snapshot->account_slots[i];
        if (account >= AQM_ACCOUNT_MAX)
        {
            continue;
        }
        bool preview = home_preview(snapshot, account);
        aqm_home_card_version_t incoming = aqm_home_cards_version(snapshot->home_cards, account, preview);
        aqm_home_card_version_t previous = v.home_versions[account];
        v.home_versions[account] = incoming;
        if (incoming.structure != previous.structure || incoming.data_unavailable != previous.data_unavailable)
        {
            *layout_change = true;
        }
        if (incoming.data != previous.data)
        {
            data_change = true;
            if (v.page == AQM_HOME && !*layout_change)
            {
                bool new_kind = home_kind_changed(snapshot, i, account, preview);
                if (new_kind)
                {
                    *layout_change = true;
                }
                else
                {
                    v.home_bitmap_revision[i / 2] = ++v.home_revision_counter;
                }
            }
        }
    }
    return data_change;
}

void aqm_ui_init(const aqm_snapshot_t *s, aqm_command_cb_t cb, void *ctx)
{
    memset(&v, 0, sizeof(v));
#ifdef ESP_PLATFORM
    ui_storage_t *storage = heap_caps_calloc(1, sizeof(*storage), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
#else
    ui_storage_t *storage = calloc(1, sizeof(*storage));
#endif
    if (!storage)
    {
        return;
    }
    v.snapshot = &storage->snapshot;
    v.right_card_view = &storage->right_card_view;
    v.snapshot[0] = *s;
    v.callback = cb;
    v.context = ctx;
    v.page = AQM_HOME;
    bool layout_change = true;
    bool data_change = update_home_versions(s, &layout_change);
    (void)data_change;
    build();
}

void aqm_ui_update(const aqm_snapshot_t *s)
{
    int order_change = memcmp(v.snapshot[0].account_slots, s->account_slots, sizeof(s->account_slots));
    bool layout_change = v.snapshot[0].home_cards != s->home_cards ||
                         v.snapshot[0].account_count != s->account_count || order_change != 0 ||
                         v.snapshot[0].card_preview_active != s->card_preview_active ||
                         v.snapshot[0].card_preview_slot != s->card_preview_slot;
    bool data_change = update_home_versions(s, &layout_change);
    int snapshot_change = memcmp(v.snapshot, s, sizeof(*s));
    if (!snapshot_change && !layout_change && !data_change)
    {
        notify_home_page();
        return;
    }
    bool wifi_change = v.snapshot[0].wifi_status != s->wifi_status;
    bool ota_visibility = v.snapshot[0].ota_busy != s->ota_busy;
    bool touch_change = v.snapshot[0].touch_sleep_seconds != s->touch_sleep_seconds;
    bool was_available = touch_upgrade_available(v.snapshot);
    bool available = touch_upgrade_available(s);
    bool firmware_change = v.snapshot[0].touch_upgrade_busy != s->touch_upgrade_busy ||
                           (v.page == AQM_TOUCH_FW && was_available != available);
    int ota_state_change = strcmp(v.snapshot[0].ota_state, s->ota_state);
    bool ota_change = ota_state_change != 0 || ota_visibility ||
                      v.snapshot[0].ota_can_cancel != s->ota_can_cancel;
    int ap_change = strcmp(v.snapshot[0].ap_ssid, s->ap_ssid);
    int password_change = strcmp(v.snapshot[0].ap_password, s->ap_password);
    bool portal_change = v.snapshot[0].portal_active != s->portal_active || ap_change != 0 ||
                         password_change != 0;
    v.snapshot[0] = *s;
    unsigned pages = page_count();
    if (v.home_page >= pages)
    {
        v.home_page = pages - 1;
    }
    notify_home_page();
    if (v.page == AQM_DIALOG && v.confirm_command == AQM_TOUCH_UPGRADE && !available)
    {
        v.pending = NONE;
        back();
    }
    else if (firmware_change || ota_visibility || (ota_change && v.page == AQM_OTA_PAGE) ||
             (touch_change && v.page == AQM_POWER))
    {
        build();
    }
    else if (v.page == AQM_WIFI_GUIDE &&
        ((!s->portal_active && portal_change) ||
         (wifi_change && (s->wifi_status == AQM_WIFI_CONNECTED || s->wifi_status == AQM_WIFI_ERROR))))
        aqm_ui_open(AQM_WIFI);
    else if ((wifi_change || portal_change) && (v.page == AQM_WIFI || v.page == AQM_WIFI_GUIDE))
    {
        build();
    }
    else if (layout_change && v.page == AQM_HOME)
    {
        build();
    }
    else
    {
        refresh_data();
    }
}
void aqm_ui_set_home_page_listener(aqm_home_page_cb_t callback)
{
    v.home_page_listener = callback;
    if (v.snapshot)
    {
        notify_home_page();
    }
}
void aqm_ui_open(aqm_page_t page)
{
    if (v.page == AQM_WIFI && page == AQM_WIFI_GUIDE)
    {
        push(page);
    }
    else if (v.page == AQM_WIFI_GUIDE && page == AQM_WIFI &&
             v.depth && v.stack[v.depth - 1].page == AQM_WIFI)
    {
        back();
    }
    else
    {
        root_page(page);
    }
}
void aqm_ui_cancel_touch(void)
{
    v.cancel_contact = true;
    v.moved = true;
    v.home_contact = false;
    if (v.home_dragged)
    {
        settle_home(0);
    }
}
aqm_page_t aqm_ui_page(void) { return v.page; }
#ifdef MANAPOOL_TOUCH_MENU_TEST
const char *aqm_ui_focus_id(void)
{
    if (v.focus < v.count && v.controls[v.focus].id)
    {
        return v.controls[v.focus].id;
    }
    return "";
}
#endif
uint32_t aqm_ui_generation(void) { return v.generation; }
bool aqm_ui_vertical(void) { return v.vertical; }
bool aqm_ui_home_moving(void)
{
    bool moving = v.page == AQM_HOME && (v.home_dragged || v.home_settling);
    return moving;
}
bool aqm_ui_home_animating(void)
{
    if (v.page != AQM_HOME || !v.snapshot || v.snapshot[0].power_busy)
    {
        return false;
    }
    bool spinning = home_spinner_active();
    bool animating = v.home_settling || spinning;
    return animating;
}
uint32_t aqm_ui_frame_epoch(void)
{
    return v.frame_epoch;
}
void aqm_ui_frame_advance(void)
{
    if (v.page != AQM_HOME || !v.snapshot)
    {
        return;
    }
    if (v.snapshot[0].power_busy)
    {
        if (v.home_settling)
        {
            v.home_settling = false;
            v.frame_epoch++;
            finish_home_offset(0);
            v.home_offset = 0;
        }
        return;
    }
    if (v.home_settling)
    {
        if (v.home_slide_frame == v.home_slide_frames)
        {
            v.home_settling = false;
            v.home_bitmap = false;
        }
        else
        {
            step_home();
            return;
        }
    }
    advance_home_status();
}

void aqm_ui_set_home_bitmap_presenter(aqm_home_bitmap_cb_t present)
{
    v.home_bitmap_present = present;
}

lv_obj_t *aqm_ui_home_bitmap_neighbor(int direction, bool prepare, unsigned *page, uint32_t *revision)
{
    if (v.page != AQM_HOME || v.home_contact || v.home_dragged || v.home_settling || v.snapshot[0].power_busy)
    {
        return NULL;
    }
    unsigned pages = page_count();
    if (pages < 2)
    {
        return NULL;
    }
    *page = (v.home_page + (direction > 0 ? 1U : pages - 1U)) % pages;
    *revision = v.home_bitmap_revision[*page];
    if (prepare)
    {
        prepare_home_neighbor(direction);
    }
    unsigned index = direction > 0 ? HOME_NEXT_PAGE : HOME_PREVIOUS_PAGE;
    if (!prepare && v.home_cards[index].applied_revision != *revision)
    {
        return NULL;
    }
    return v.home_cards[index].panel;
}

lv_obj_t *aqm_ui_home_bitmap_track(void)
{
    return v.home_track;
}
void aqm_ui_set_vertical(bool vertical) { if(v.vertical!=vertical){v.vertical=vertical;build();} }
void aqm_ui_show_account(unsigned account, bool vertical)
{
    for (unsigned i = 0; i < v.snapshot[0].account_count; i++)
    {
        if (v.snapshot[0].account_slots[i] == account)
        {
            v.home_page = i / 2;
            v.vertical = vertical;
            aqm_ui_open(AQM_HOME);
            notify_home_page();
            return;
        }
    }
}
bool aqm_ui_card_view(unsigned slot, aqm_card_view_t *view)
{
    bool between_pages = v.home_settling && (v.home_slide_frame < v.home_slide_frames);
    if (v.page != AQM_HOME || slot > 1 || v.home_dragged || between_pages)
    {
        return false;
    }
    unsigned account = page_account(slot);
    if (account >= AQM_ACCOUNT_MAX)
    {
        return false;
    }
    const home_card_t *card = &v.home_cards[HOME_CURRENT_PAGE].cards[slot];
    if (!card->content)
    {
        return false;
    }
    lv_area_t coords;
    lv_obj_get_coords(card->content, &coords);
    card_data_t *data = v.right_card_view;
    if (slot == 0)
    {
        data = home_render_buffer(v.snapshot);
    }
    bool preview = home_preview(v.snapshot, account);
    aqm_home_cards_read(v.snapshot->home_cards, account, preview, data, NULL);
    if (card->spinning)
    {
        data->status_phase = v.home_status_phase;
    }
    *view = (aqm_card_view_t){
        .account = account,
        .data = data,
        .revision = card->layout_revision,
        .x = coords.x1,
        .y = coords.y1,
        .width = v.vertical ? AQM_CARD_WIDE_WIDTH : AQM_CARD_NARROW_WIDTH,
        .height = v.vertical ? AQM_CARD_WIDE_HEIGHT : AQM_CARD_NARROW_HEIGHT,
    };
    return true;
}
bool aqm_ui_visible_card(unsigned slot, unsigned *account, const card_data_t **out, uint32_t *revision)
{
    aqm_card_view_t view;
    bool visible_card = aqm_ui_card_view(slot, &view);
    if (!visible_card)
    {
        return false;
    }
    *account = view.account;
    *out = view.data;
    *revision = view.revision;
    return true;
}
lv_obj_t *aqm_ui_find_control(const char *id) {
    for (unsigned i = 0; i < v.count; i++)
        if (!strcmp(id, v.controls[i].id))
            return v.controls[i].obj;
    return NULL;
}
bool aqm_ui_validate_layout(void) {
    lv_obj_update_layout(lv_screen_active());
    for (unsigned i = 0; i < v.count; i++) {
        lv_area_t a;
        lv_obj_get_coords(v.controls[i].obj, &a);
        /* The compact header ends at row 42, before the home card viewport. */
        bool compact_ota = v.controls[i].obj == v.ota_status;
        int min_height = compact_ota ? HOME_CARD_TOP : 44;
        if (a.x1 < 0 || a.y1 < 0 || a.x2 >= 400 || a.y2 >= 300 || lv_area_get_width(&a) < 44 ||
            lv_area_get_height(&a) < min_height)
            return false;
        for (unsigned j = 0; j < i; j++) {
            lv_area_t b;
            lv_obj_get_coords(v.controls[j].obj, &b);
            if (a.x1 <= b.x2 && a.x2 >= b.x1 && a.y1 <= b.y2 && a.y2 >= b.y1)
                return false;
        }
    }
    return true;
}
