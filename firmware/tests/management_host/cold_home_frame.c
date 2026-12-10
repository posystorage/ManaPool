#include "home_data.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

enum
{
    FRAME_WIDTH = 400,
    FRAME_HEIGHT = 300,
    FRAME_STRIDE = FRAME_WIDTH / 8,
    FRAME_SIZE = FRAME_STRIDE * FRAME_HEIGHT,
    PALETTE_SIZE = 8,
};

static uint8_t draw_buffer[PALETTE_SIZE + FRAME_SIZE];
static uint8_t displayed[FRAME_SIZE];
static uint8_t first_frame[FRAME_SIZE];
static unsigned frames;
static aqm_snapshot_t snapshot;
static management_account_t accounts[AQM_ACCOUNT_MAX];

static void capture_frame(lv_display_t *display, const lv_area_t *area, uint8_t *draw)
{
    (void)area;
    bool last = lv_display_flush_is_last(display);
    if (last)
    {
        memcpy(displayed, draw + PALETTE_SIZE, FRAME_SIZE);
        frames++;
    }
    lv_display_flush_ready(display);
}

static lv_obj_t *find_visible_label(lv_obj_t *object, const char *expected)
{
    bool hidden = lv_obj_has_flag(object, LV_OBJ_FLAG_HIDDEN);
    if (hidden)
    {
        return NULL;
    }
    bool label = lv_obj_check_type(object, &lv_label_class);
    if (label)
    {
        const char *text = lv_label_get_text(object);
        int match = strcmp(text, expected);
        if (match == 0)
        {
            lv_area_t bounds;
            lv_obj_get_coords(object, &bounds);
            if (bounds.x1 >= 0 && bounds.x2 < FRAME_WIDTH && bounds.y1 >= 0 && bounds.y2 < FRAME_HEIGHT)
            {
                return object;
            }
        }
    }
    uint32_t count = lv_obj_get_child_count(object);
    for (uint32_t i = 0; i < count; ++i)
    {
        lv_obj_t *child = lv_obj_get_child(object, i);
        lv_obj_t *found = find_visible_label(child, expected);
        if (found)
        {
            return found;
        }
    }
    return NULL;
}

static void assert_label_was_drawn(lv_display_t *display, lv_obj_t *screen, const char *expected)
{
    lv_obj_t *label = find_visible_label(screen, expected);
    if (!label)
    {
        fprintf(stderr, "First screen is missing the historical label '%s'\n", expected);
    }
    assert(label);
    lv_area_t bounds;
    lv_obj_get_coords(label, &bounds);
    lv_obj_add_flag(label, LV_OBJ_FLAG_HIDDEN);
    lv_refr_now(display);
    bool drew_ink = false;
    for (int y = bounds.y1; y <= bounds.y2 && !drew_ink; ++y)
    {
        for (int x = bounds.x1; x <= bounds.x2 && !drew_ink; ++x)
        {
            unsigned index = (unsigned)(y * FRAME_STRIDE + x / 8);
            unsigned mask = 0x80U >> (x % 8);
            drew_ink = (first_frame[index] & mask) == 0 && (displayed[index] & mask) != 0;
        }
    }
    assert(drew_ink);
    lv_obj_remove_flag(label, LV_OBJ_FLAG_HIDDEN);
    lv_refr_now(display);
}

static void write_first_frame(void)
{
    FILE *file = fopen("cold-boot-home.pbm", "wb");
    assert(file);
    int header = fprintf(file, "P4\n%d %d\n", FRAME_WIDTH, FRAME_HEIGHT);
    assert(header > 0);
    for (unsigned i = 0; i < FRAME_SIZE; ++i)
    {
        int written = fputc((uint8_t)~first_frame[i], file);
        assert(written != EOF);
    }
    int closed = fclose(file);
    assert(closed == 0);
}

void verify_cold_home_frame(int64_t wall_time)
{
    management_home_order_t order = {0};
    unsigned limit = management_account_limit();
    snapshot.home_cards = aqm_home_cards_create(limit);
    assert(snapshot.home_cards);
    snapshot.wifi_status = AQM_WIFI_UNCONFIGURED;
    bool collected = aqm_home_collect(&snapshot, accounts, &order, false, wall_time, 100);
    assert(collected && snapshot.account_count == 2);
    const card_data_header_t *card = aqm_home_cards_header(snapshot.home_cards, order.slots[0], false);
    assert(card && card->now == 0);

    lv_init();
    lv_display_t *display = lv_display_create(FRAME_WIDTH, FRAME_HEIGHT);
    assert(display);
    lv_display_set_color_format(display, LV_COLOR_FORMAT_I1);
    lv_display_set_buffers(display, draw_buffer, NULL, sizeof(draw_buffer), LV_DISPLAY_RENDER_MODE_DIRECT);
    lv_display_set_flush_cb(display, capture_frame);
    aqm_ui_init(&snapshot, NULL, NULL);
    lv_refr_now(display);
    assert(frames == 1);
    memcpy(first_frame, displayed, FRAME_SIZE);
    lv_obj_t *screen = lv_screen_active();
    assert_label_was_drawn(display, screen, "57%");
    assert_label_was_drawn(display, screen, "0%");
    write_first_frame();
    aqm_home_cards_destroy(snapshot.home_cards);
    puts("PASS cold offline first frame: new primary 57% survives a failed refresh, and the fallback draws 0% despite a credit label and empty bar");
}
