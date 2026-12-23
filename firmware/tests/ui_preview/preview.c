#include "aqm_ui.h"
#include "aqm_card.h"
#include "card_layout.h"
#include "device-card-geometry.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#if defined(_MSC_VER) && defined(_DEBUG)
#include "home_data.h"
#include "query_service.h"
#include <crtdbg.h>
#endif
static uint8_t draw[15008],pixels[15000];
extern int aqm_card_pixels(const char*,const char*,unsigned char*,size_t,int*,int*);

static void count_invalidations(lv_event_t *event)
{
    unsigned *count = lv_event_get_user_data(event);
    (*count)++;
}

static void exercise_status_title_updates(lv_display_t *display)
{
    card_layout_t layout = {.valid = true, .schema_version = 3, .width = 186, .height = 211, .count = 2};
    layout.widgets[0] = (card_widget_t){.visible = true, .x = 8, .y = 8, .width = 160,
        .height = 28, .font = 24, .type = CARD_TEXT, .binding = CARD_NAME};
    layout.widgets[1] = (card_widget_t){.visible = true, .x = 120, .y = 8, .width = 50,
        .height = 28, .font = 12, .type = CARD_TEXT, .binding = CARD_PLAN_NAME};
    card_data_t card = {0};
    snprintf(card.name, sizeof(card.name), "长标题LongTitle123456");
    lv_obj_t *parent = lv_obj_create(lv_screen_active());
    lv_obj_set_size(parent, 186, 211);
    lv_obj_t *widgets[2] = {NULL};
    aqm_card_build(parent, &layout, &card, widgets);
    lv_obj_t *icon = aqm_card_status_create(parent);
    unsigned invalidations = 0;
    lv_display_add_event_cb(display, count_invalidations, LV_EVENT_INVALIDATE_AREA, &invalidations);
    const int positions[] = {CARD_STATUS_ICON_LEFT, CARD_STATUS_ICON_RIGHT};
    for (unsigned i = 0; i < sizeof(positions) / sizeof(positions[0]); i++)
    {
        card.status_icon = positions[i];
        aqm_card_update(&layout, &card, widgets);
        aqm_card_status_update(icon, &layout, &card, widgets);
        lv_refr_now(display);
        const char *shown = lv_label_get_text(widgets[0]);
        int clipped = strcmp(shown, card.name);
        assert(clipped != 0);
        invalidations = 0;
        aqm_card_update(&layout, &card, widgets);
        assert(invalidations == 0);
    }
    card.status_icon = CARD_STATUS_ICON_NONE;
    snprintf(card.name, sizeof(card.name), "短标题");
    aqm_card_update(&layout, &card, widgets);
    aqm_card_status_update(icon, &layout, &card, widgets);
    const char *restored_text = lv_label_get_text(widgets[0]);
    int restored = strcmp(restored_text, card.name);
    assert(restored == 0);
    lv_display_remove_event_cb_with_user_data(display, count_invalidations, &invalidations);
    lv_obj_delete(parent);
    puts("PASS: unchanged truncated status titles do not invalidate; left, right and hidden status transitions");
}

static bool contains_ink(const uint8_t *image, int width, int top, int bottom)
{
    for (int y = top; y < bottom; y++)
    {
        for (int x = 0; x < width; x++)
        {
            if (image[y * width + x] == 0)
            {
                return true;
            }
        }
    }
    return false;
}

static void exercise_codex_card_conditions(void)
{
    const char *layout = "{\"schema\":\"aqm.card/v3\",\"width\":186,\"height\":211,\"widgets\":["
        "{\"id\":\"short\",\"type\":\"bar\",\"x\":10,\"y\":20,\"width\":100,\"height\":6,\"font\":10,\"text\":\"\","
        "\"binding\":\"remaining_percent\",\"metric_tag\":\"aqm:codex:5h\",\"hide_when_unavailable\":true},"
        "{\"id\":\"weekly\",\"type\":\"bar\",\"x\":10,\"y\":50,\"width\":100,\"height\":6,\"font\":10,\"text\":\"\","
        "\"binding\":\"remaining_percent\",\"metric_tag\":\"aqm:codex:week\",\"hide_when_unavailable\":true},"
        "{\"id\":\"expiry\",\"type\":\"text\",\"x\":10,\"y\":80,\"width\":108,\"height\":18,\"font\":12,\"text\":\"\","
        "\"binding\":\"date_time\",\"metric_tag\":\"reset_credits.next_expires_at\",\"visible_when_positive\":\"reset_credits.available_count\"}]}";
    const char *weekly = "{\"metrics\":["
        "{\"tag\":\"general.primary_window\",\"period_seconds\":604800,\"window\":\"week\",\"value\":0,\"unit\":\"%\",\"remaining_percent\":0},"
        "{\"tag\":\"reset_credits.available_count\",\"value\":2},"
        "{\"tag\":\"reset_credits.next_expires_at\",\"value\":1893456000}]}";
    const char *both = "{\"metrics\":["
        "{\"tag\":\"general.primary_window\",\"window\":\"week\",\"value\":24,\"unit\":\"%\",\"remaining_percent\":24},"
        "{\"tag\":\"general.secondary_window\",\"window\":\"5H\",\"value\":50,\"unit\":\"%\",\"remaining_percent\":50},"
        "{\"tag\":\"reset_credits.available_count\",\"value\":0},"
        "{\"tag\":\"reset_credits.next_expires_at\",\"value\":1893456000}]}";
    static uint8_t frame[186 * 211];
    int width = 0, height = 0;
    int result = aqm_card_pixels(layout, weekly, frame, sizeof(frame), &width, &height);
    assert(result == 0 && width == 186 && height == 211);
    bool short_ink = contains_ink(frame, width, 20, 26);
    bool weekly_ink = contains_ink(frame, width, 50, 56);
    bool expiry_ink = contains_ink(frame, width, 80, 98);
    assert(!short_ink && weekly_ink && expiry_ink);
    result = aqm_card_pixels(layout, both, frame, sizeof(frame), &width, &height);
    assert(result == 0);
    short_ink = contains_ink(frame, width, 20, 26);
    weekly_ink = contains_ink(frame, width, 50, 56);
    expiry_ink = contains_ink(frame, width, 80, 98);
    assert(short_ink && weekly_ink && !expiry_ink);
    puts("PASS Codex: reversed quota source order, zero-percent weekly bar, conditional five-hour bar and independent reset credits expiry");
}

static unsigned compare_card_pixels(bool spinning)
{
 const char *layout="{\"schema\":\"aqm.card/v3\",\"width\":186,\"height\":211,\"widgets\":[{\"id\":\"n\",\"type\":\"text\",\"x\":8,\"y\":8,\"width\":160,\"height\":28,\"font\":24,\"text\":\"\",\"binding\":\"name\"},{\"id\":\"v\",\"type\":\"value\",\"x\":8,\"y\":46,\"width\":160,\"height\":48,\"font\":40,\"text\":\"\",\"binding\":\"value\",\"metric_tag\":\"quota\"}]}";
 lv_refr_now(NULL);
 aqm_card_view_t view;
 bool visible = aqm_ui_card_view(0, &view);
 assert(visible && view.x == 9 && view.y == 43 && view.width == 186 && view.height == 211);
 unsigned phase = view.data->status_phase;
 char card_data[256];
 if (spinning)
 {
  snprintf(card_data, sizeof(card_data),
           "{\"name\":\"DeepSeek\",\"value\":\"28.60\",\"status\":\"QUERY_RUNNING\",\"metrics\":[{\"tag\":\"quota\",\"value\":\"28.60\"}],"
           "\"card_status_icon\":true,\"card_status_icon_left\":true,\"card_status_phase\":%u}",
           phase);
 }
 else
 {
  snprintf(card_data, sizeof(card_data), "{\"name\":\"DeepSeek\",\"value\":\"28.60\",\"metrics\":[{\"tag\":\"quota\",\"value\":\"28.60\"}]}");
 }
 uint8_t expected[186 * 211];
 int width = 0, height = 0;
 int result = aqm_card_pixels(layout, card_data, expected, sizeof(expected), &width, &height);
 assert(result == 0 && width == view.width && height == view.height);
 unsigned difference = 0;
 for (int y = 4; y < height - 4; y++)
 {
  for (int x = 4; x < width - 4; x++)
  {
   int screen_x = view.x + x;
   bool actual = (pixels[(view.y + y) * 50 + screen_x / 8] & (0x80 >> (screen_x % 8))) != 0;
   bool preview = expected[y * width + x] < 128;
   if (actual != preview)
   {
    difference++;
   }
  }
 }
 printf("Shared renderer internal pixel difference: %u\n", difference);
 assert(difference == 0);
 return phase;
}
static aqm_snapshot_t data;
static card_data_t fixture_providers[AQM_ACCOUNT_MAX];
static card_layout_t fixture_layouts[AQM_ACCOUNT_MAX];
static unsigned home_page_notifications;
static unsigned notified_home_page;

static void record_home_page(unsigned page)
{
    home_page_notifications++;
    notified_home_page = page;
}

static void publish_fixture(void)
{
    for (unsigned i = 0; i < data.account_count; i++)
    {
        unsigned slot = data.account_slots[i];
        bool preview = data.card_preview_active && data.card_preview_slot == slot;
        bool saved_data = aqm_home_cards_set_data(data.home_cards, slot, preview, &fixture_providers[slot]);
        bool saved_layout = aqm_home_cards_set_layout(data.home_cards, slot, preview, &fixture_layouts[slot]);
        assert(saved_data && saved_layout);
    }
}

static void update_fixture(void)
{
    publish_fixture();
    aqm_ui_update(&data);
}

static unsigned flush_count;
static unsigned partial_count;
static unsigned requests, last_provider;static aqm_command_t last_command;
static bool settings_fail, saved_vertical;
static lv_point_t point;static bool down;static uint32_t active_generation;
static bool auto_present = true, present_pending, present_paced;
static uint32_t present_epoch;
static uint64_t test_time_us, next_te_us = 62500;
static void flush(lv_display_t *d,const lv_area_t *a,uint8_t *map)
{
 assert(a->x1>=0&&a->y1>=0&&a->x2<400&&a->y2<300);
 if(a->x1||a->y1||a->x2!=399||a->y2!=299)partial_count++;
 if(lv_display_flush_is_last(d)){
  flush_count++;
  for(unsigned i=0;i<15000;i++)pixels[i]=(uint8_t)~map[i+8];
  present_pending = true;
  present_paced = aqm_ui_home_animating();
  present_epoch = aqm_ui_frame_epoch();
 }
 lv_display_flush_ready(d);
}
static void read_pointer(lv_indev_t *input,lv_indev_data_t *out)
{
 if(active_generation!=aqm_ui_generation()){active_generation=aqm_ui_generation();if(down)lv_indev_wait_release(input);}
 out->point=point;out->state=down?LV_INDEV_STATE_PRESSED:LV_INDEV_STATE_RELEASED;
}
static void present_frame(void)
{
    uint32_t epoch = aqm_ui_frame_epoch();
    if (present_pending && present_paced && present_epoch == epoch)
    {
        aqm_ui_frame_advance();
    }
    present_pending = false;
}
static void service(unsigned ticks)
{
    for (unsigned i = 0; i < ticks; i++)
    {
        lv_tick_inc(10);
        test_time_us += 10000;
        while (test_time_us >= next_te_us)
        {
            if (auto_present)
            {
                present_frame();
            }
            next_te_us += 62500;
        }
        lv_timer_handler();
        aqm_ui_process();
    }
}
static void request(aqm_command_t cmd,unsigned provider,void *context)
{
 (void)context;requests++;last_command=cmd;last_provider=provider;
 if(cmd==AQM_SAVE_SIDE||cmd==AQM_SAVE_STACK){
  if(settings_fail)aqm_ui_message("设置保存失败","保留原分屏设置。");
  else {saved_vertical=cmd==AQM_SAVE_STACK;aqm_ui_set_vertical(saved_vertical);}
 }
 if(cmd==AQM_START_SETUP&&data.wifi_status==AQM_WIFI_UNAVAILABLE)
  aqm_ui_message("配网暂不可用","无线服务初始化失败。\n请重启设备后再试。");
}
static void click(const char *id)
{
 lv_obj_t *obj=aqm_ui_find_control(id);assert(obj);
 lv_obj_update_layout(lv_screen_active());lv_area_t a;lv_obj_get_coords(obj,&a);
 point.x=(a.x1+a.x2)/2;point.y=(a.y1+a.y2)/2;down=false;service(5);
 down=true;service(7);down=false;service(7);
}

static void exercise_power_confirmation(void)
{
    aqm_ui_open(AQM_HOME);
    unsigned previous = requests;

    /* Releasing an existing touch after the dialog opens cannot confirm it. */
    point = (lv_point_t){290, 260};
    down = true;
    service(5);
    aqm_ui_key(AQM_POWER_LONG);
    aqm_ui_process();
    assert(aqm_ui_page() == AQM_DIALOG);
    down = false;
    service(7);
    assert(aqm_ui_page() == AQM_DIALOG && requests == previous);
    click("cancel");
    assert(aqm_ui_page() == AQM_HOME && requests == previous);

    aqm_ui_key(AQM_POWER_LONG);
    aqm_ui_process();
    assert(aqm_ui_page() == AQM_DIALOG);
    click("confirm");
    assert(aqm_ui_page() == AQM_HOME && requests == previous + 1 && last_command == AQM_SHUTDOWN);

    aqm_ui_key(AQM_POWER_LONG);
    aqm_ui_process();
    aqm_ui_key(AQM_RIGHT);
    aqm_ui_key(AQM_SELECT);
    aqm_ui_process();
    assert(aqm_ui_page() == AQM_HOME && requests == previous + 2 && last_command == AQM_SHUTDOWN);
    puts("PASS: power long-press uses shutdown dialog, cancels safely, and confirms once by touch or keys");
}
static void swipe_card(int dx, int dy, bool cancel)
{
 unsigned before_drag = home_page_notifications;
 lv_obj_t *obj = aqm_ui_find_control("card_a");
 assert(obj);
 lv_obj_t *screen = lv_screen_active();
 lv_obj_update_layout(screen);
 lv_area_t start, moved;
 lv_obj_get_coords(obj, &start);
 point.x = start.x1 + 140;
 point.y = start.y1 + 70;
 down = false;
 service(5);
 down = true;
 service(5);
 point.x += dx;
 point.y += dy;
 service(5);
 assert(home_page_notifications == before_drag);
 lv_obj_update_layout(screen);
 lv_obj_get_coords(obj, &moved);
 int distance_x = abs(dx);
 int distance_y = abs(dy);
 bool follows = distance_x > 12 && distance_x > 2 * distance_y;
 assert(moved.x1 == start.x1 + (follows ? dx : 0));
 if (cancel)
 {
  aqm_ui_cancel_touch();
 }
 down = false;
 service(57);
}
static void cancel_contact(void)
{
 lv_obj_t *obj=aqm_ui_find_control("card_a");lv_obj_update_layout(lv_screen_active());lv_area_t a;lv_obj_get_coords(obj,&a);
 point.x=a.x1+60;point.y=a.y1+60;down=false;service(5);down=true;service(5);aqm_ui_cancel_touch();down=false;service(5);
}
static void save(const char *name)
{
 printf("Checking %s",name);fflush(stdout);assert(aqm_ui_validate_layout());service(8);lv_obj_invalidate(lv_screen_active());lv_refr_now(NULL);
 char path[128];snprintf(path,sizeof(path),"%s.pbm",name);
 FILE *f=fopen(path,"wb");assert(f);fputs("P4\n400 300\n",f);assert(fwrite(pixels,1,sizeof(pixels),f)==sizeof(pixels));fclose(f);
 printf("rendered %s: 400x300 I1\n",name);
}

static bool pixel_at(unsigned x, unsigned y)
{
 unsigned index = y * 50 + x / 8;
 return (pixels[index] & (0x80U >> (x % 8))) != 0;
}

static bool label_contains(lv_obj_t *parent, const char *needle)
{
    bool is_label = lv_obj_check_type(parent, &lv_label_class);
    if (is_label)
    {
        const char *label = lv_label_get_text(parent);
        const char *match = strstr(label, needle);
        if (match)
        {
            return true;
        }
    }
    uint32_t count = lv_obj_get_child_count(parent);
    for (uint32_t index = 0; index < count; index++)
    {
        lv_obj_t *child = lv_obj_get_child(parent, (int32_t)index);
        bool found = label_contains(child, needle);
        if (found)
        {
            return true;
        }
    }
    return false;
}

static void check_power_summary(lv_obj_t *screen)
{
    uint32_t children = lv_obj_get_child_count(screen);
    unsigned labels = 0;
    for (uint32_t i = 0; i < children; ++i)
    {
        lv_obj_t *item = lv_obj_get_child(screen, (int32_t)i);
        bool is_label = lv_obj_check_type(item, &lv_label_class);
        int y = lv_obj_get_y(item);
        if (!is_label || y < 50 || y >= 155)
        {
            continue;
        }
        const char *value = lv_label_get_text(item);
        if (!value[0])
        {
            continue;
        }
        assert(y == 57 || y == 90 || y == 123);
        const lv_font_t *font = lv_obj_get_style_text_font(item, LV_PART_MAIN);
        lv_point_t size;
        lv_text_get_size(&size, value, font, 0, 0, 400, LV_TEXT_FLAG_NONE);
        int width = lv_obj_get_width(item);
        int x = lv_obj_get_x(item);
        assert(size.x <= width && x + width <= 400 && y + size.y < 155);
        ++labels;
    }
    unsigned expected = data.battery_tracking && !data.charging && !data.usb_present ? 5 : 4;
    assert(labels == expected);
}

static void exercise_power_history(void)
{
    aqm_snapshot_t saved = data;
    lv_obj_t *screen = lv_screen_active();
    data.battery_mv = 3668;
    data.battery_estimated = false;
    data.vbus_mv = 0;
    data.charging = false;
    data.usb_present = false;
    data.battery_tracking = true;
    data.previous_seconds = 41 * 3600 + 23 * 60 + 16;
    data.previous_start_mv = 4182;
    data.previous_end_mv = 3098;
    data.battery_since_us = 1000000;
    data.uptime_minutes = 26 * 60 + 21;
    data.unplugged_minutes = 23 * 60 + 43;
    update_fixture();
    bool uptime = label_contains(screen, "开机时间: 26小时21分");
    bool unplugged = label_contains(screen, "离电时间: 23小时43分");
    bool previous_run = label_contains(screen, "上次离电: 41小时23分16秒");
    bool range = label_contains(screen, "4.182V -> 3.098V");
    bool battery = label_contains(screen, "电池电量: 47% (3.67V)");
    assert(uptime && unplugged && previous_run && range && battery);
    save("power-unplugged");
    check_power_summary(screen);
    data.charging = true;
    data.usb_present = true;
    data.vbus_mv = 5032;
    data.battery_tracking = false;
    data.battery_since_us = -1;
    data.uptime_minutes = 16;
    data.battery_mv = 3836;
    update_fixture();
    unplugged = label_contains(screen, "离电时间");
    bool charging = label_contains(screen, "充电: 是 (5.03V)");
    assert(!unplugged && charging);
    save("power-recharging");
    check_power_summary(screen);
    data.charging = false;
    data.battery_mv = 4112;
    data.battery_estimated = true;
    data.battery_percent = 100;
    update_fixture();
    unplugged = label_contains(screen, "离电时间");
    bool full = label_contains(screen, "电池电量: 100% (4.11V)");
    assert(!unplugged && full);
    save("power-external");
    check_power_summary(screen);
    data.battery_tracking = true;
    data.usb_present = false;
    data.vbus_mv = 0;
    data.uptime_minutes = 7626;
    data.unplugged_minutes = 7503;
    data.previous_seconds = 7503 * 60 + 12;
    update_fixture();
    save("power-long");
    check_power_summary(screen);
    data.previous_seconds = 0;
    data.battery_estimated = false;
    data.uptime_minutes = 8;
    data.unplugged_minutes = 8;
    update_fixture();
    bool waiting = label_contains(screen, "上次离电: --");
    bool near_full = label_contains(screen, "电池电量: 99% (4.11V)");
    assert(waiting && near_full);
    save("power-boot");
    check_power_summary(screen);
    data = saved;
    update_fixture();
    int printed = puts("PASS: three-row battery summary, VBUS, full charge, previous run and long durations");
    assert(printed >= 0);
}

static void exercise_low_battery(void)
{
    unsigned previous = requests;
    int saved_mv = data.battery_mv;
    int saved_percent = data.battery_percent;
    bool saved_estimate = data.battery_estimated;
    data.battery_mv = 3190;
    data.battery_percent = 0;
    data.battery_estimated = true;
    update_fixture();
    aqm_ui_low_battery();
    save("power-low-battery");
    aqm_page_t page = aqm_ui_page();
    lv_obj_t *screen = lv_screen_active();
    bool title = label_contains(screen, "电量低");
    bool guide = label_contains(screen, "即将自动关机，请接入 USB 充电");
    bool empty = label_contains(screen, "0%");
    lv_obj_t *confirm = aqm_ui_find_control("confirm");
    lv_obj_t *cancel = aqm_ui_find_control("cancel");
    assert(page == AQM_DIALOG && title && guide && empty && !confirm && !cancel);
    aqm_ui_key(AQM_SELECT);
    aqm_ui_process();
    page = aqm_ui_page();
    assert(page == AQM_DIALOG && requests == previous);
    data.battery_mv = saved_mv;
    data.battery_percent = saved_percent;
    data.battery_estimated = saved_estimate;
    update_fixture();
    puts("PASS: low battery warning has charging guidance and no interactive controls");
}

static void exercise_storage_snapshot(void)
{
    data.flash_size_bytes = 16U * 1024U * 1024U;
    data.cfg_free_bytes = 0;
    data.cfg_free_valid = false;
    data.ota_running_slot = 1;
    update_fixture();
    service(8);
    bool shown = label_contains(lv_screen_active(), "16 MiB");
    assert(shown);
    shown = label_contains(lv_screen_active(), "-- / --");
    assert(shown);
    data.cfg_restart_required = true;
    update_fixture();
    service(8);
    shown = label_contains(lv_screen_active(), "请重启设备");
    assert(shown);
    data.cfg_restart_required = false;
    shown = label_contains(lv_screen_active(), "1");
    assert(shown);
    save("device-storage-16-unknown-slot1");

    data.flash_size_bytes = 32U * 1024U * 1024U;
    data.cfg_free_valid = true;
    data.cfg_total_bytes = 16U * 1024U * 1024U;
    data.ota_running_slot = 2;
    update_fixture();
    service(8);
    shown = label_contains(lv_screen_active(), "32 MiB");
    assert(shown);
    shown = label_contains(lv_screen_active(), "0 KiB / 16.0 MiB");
    assert(shown);
    shown = label_contains(lv_screen_active(), "2");
    assert(shown);
    save("device-storage-32-zero-slot2");

    data.cfg_free_bytes = 512U * 1024U;
    update_fixture();
    service(8);
    shown = label_contains(lv_screen_active(), "512 KiB / 16.0 MiB");
    assert(shown);
    save("device-storage-32-free-slot2");
    data.cfg_free_bytes = 1U;
    update_fixture();
    service(8);
    shown = label_contains(lv_screen_active(), "<1 KiB / 16.0 MiB");
    assert(shown);
    data.cfg_free_bytes = 1024U * 1024U;
    update_fixture();
    service(8);
    shown = label_contains(lv_screen_active(), "1.0 MiB / 16.0 MiB");
    assert(shown);
    data.cfg_free_bytes = 1536U * 1024U;
    update_fixture();
    service(8);
    shown = label_contains(lv_screen_active(), "1.5 MiB / 16.0 MiB");
    assert(shown);
    save("device-storage-32-fraction-slot2");
    puts("PASS: storage snapshot refresh, 16/32 MiB, unknown/zero/free and OTA slots 1/2");
}

static void exercise_sd_controls(void)
{
    data.sd_status = AQM_SD_UNMOUNTED;
    update_fixture();
    service(8);
    bool shown = label_contains(lv_screen_active(), "未挂载");
    assert(shown);
    save("device-sd-unmounted");
    unsigned before = requests;
    click("sd_action");
    assert(requests == before + 1 && last_command == AQM_SD_DETECT);

    data.sd_status = AQM_SD_DETECTING;
    update_fixture();
    save("device-sd-detecting");
    before = requests;
    click("sd_action");
    assert(requests == before);

    data.sd_status = AQM_SD_MOUNTED;
    data.sd_capacity_valid = true;
    data.sd_total_bytes = 32ULL * 1024ULL * 1024ULL * 1024ULL;
    data.sd_free_bytes = 12ULL * 1024ULL * 1024ULL * 1024ULL + 512ULL * 1024ULL * 1024ULL;
    update_fixture();
    save("device-sd-mounted");
    shown = label_contains(lv_screen_active(), "12.5 GiB");
    assert(shown);
    shown = label_contains(lv_screen_active(), "32.0 GiB");
    assert(shown);
    before = requests;
    click("sd_action");
    assert(requests == before + 1 && last_command == AQM_SD_EJECT);

    data.sd_status = AQM_SD_EJECTING;
    update_fixture();
    save("device-sd-ejecting");
    before = requests;
    click("sd_action");
    assert(requests == before);

    data.sd_status = AQM_SD_EJECTED;
    data.sd_capacity_valid = false;
    update_fixture();
    save("device-sd-ejected");
    data.sd_status = AQM_SD_NOT_DETECTED;
    update_fixture();
    save("device-sd-not-detected");
    data.sd_status = AQM_SD_MOUNT_FAILED;
    update_fixture();
    save("device-sd-mount-failed");
    data.sd_status = AQM_SD_EJECT_FAILED;
    update_fixture();
    save("device-sd-eject-failed");
    data.sd_status = AQM_SD_ERROR;
    update_fixture();
    save("device-sd-error");
    puts("PASS: SD detection, mount, eject, busy gating and failure states");
}

static void check_touch_upgrade(bool expected)
{
    lv_obj_t *control = aqm_ui_find_control("touch_upgrade");
    bool shown = control != NULL;
    assert(shown == expected);
    bool valid = aqm_ui_validate_layout();
    assert(valid);
}

static void touch_key_step(aqm_key_t key, aqm_page_t expected_page, const char *expected_focus)
{
    aqm_ui_key(key);
    aqm_ui_process();
    service(3);
    aqm_page_t page = aqm_ui_page();
    assert(page == expected_page);
    bool valid = aqm_ui_validate_layout();
    assert(valid);
    lv_obj_t *target = aqm_ui_find_control(expected_focus);
    assert(target);
    if (key == AQM_LEFT || key == AQM_RIGHT)
    {
        int32_t outline = lv_obj_get_style_outline_width(target, LV_PART_MAIN);
        assert(outline > 0);
    }
#ifdef MANAPOOL_TOUCH_MENU_TEST
    const char *focus = aqm_ui_focus_id();
    int same = strcmp(focus, expected_focus);
    assert(same == 0);
#endif
}

static void open_touch_by_keys(void)
{
    aqm_ui_open(AQM_HOME);
    touch_key_step(AQM_SELECT, AQM_SETTINGS, "back");
    touch_key_step(AQM_LEFT, AQM_SETTINGS, "device");
    touch_key_step(AQM_SELECT, AQM_INFO, "back");
    touch_key_step(AQM_LEFT, AQM_INFO, "diagnostics");
    touch_key_step(AQM_SELECT, AQM_DIAGNOSTICS, "back");
    touch_key_step(AQM_RIGHT, AQM_DIAGNOSTICS, "retry_touch");
    touch_key_step(AQM_RIGHT, AQM_DIAGNOSTICS, "touch_firmware");
    touch_key_step(AQM_SELECT, AQM_TOUCH_FW, "back");
}

static void exercise_touch_keys(void)
{
    unsigned before = requests;
    open_touch_by_keys();
    check_touch_upgrade(true);
    touch_key_step(AQM_RIGHT, AQM_TOUCH_FW, "touch_upgrade");
    save("touch-firmware-key-action");
    touch_key_step(AQM_SELECT, AQM_DIALOG, "cancel");
    touch_key_step(AQM_RIGHT, AQM_DIALOG, "confirm");
    save("touch-firmware-key-confirm");
    assert(requests == before);
    touch_key_step(AQM_SELECT, AQM_TOUCH_FW, "touch_upgrade");
    assert(requests == before + 1 && last_command == AQM_TOUCH_UPGRADE);
    data.touch_upgrade_busy = true;
    update_fixture();
#ifdef MANAPOOL_TOUCH_MENU_TEST
    const char *focus = aqm_ui_focus_id();
    assert(focus[0] == '\0');
#endif
    data.touch_upgrade_busy = false;
    data.touch_fw_version = 0x0016;
    data.touch_fw_checksum = 0xF4B1;
    data.touch_upgrade_allowed = false;
    update_fixture();
    aqm_ui_message("触摸固件升级成功", "已验证 0016 / F4B1 和 Boot。\n触摸正在重新初始化。");
    touch_key_step(AQM_SELECT, AQM_TOUCH_FW, "back");
    check_touch_upgrade(false);
    touch_key_step(AQM_POWER_LONG, AQM_DIAGNOSTICS, "touch_firmware");
    touch_key_step(AQM_POWER_LONG, AQM_INFO, "diagnostics");
    touch_key_step(AQM_POWER_LONG, AQM_SETTINGS, "device");
    open_touch_by_keys();
    check_touch_upgrade(false);
    touch_key_step(AQM_RIGHT, AQM_TOUCH_FW, "back");
    touch_key_step(AQM_SELECT, AQM_DIAGNOSTICS, "touch_firmware");
    touch_key_step(AQM_POWER_LONG, AQM_INFO, "diagnostics");
    touch_key_step(AQM_POWER_LONG, AQM_SETTINGS, "device");
    assert(requests == before + 1);
    int result = puts("PASS: touch APP from home by 12 keys, explicit confirm, focus restoration, upgraded device has no action");
    assert(result >= 0);
}

static void exercise_touch_firmware(void)
{
    aqm_snapshot_t previous = data;
    unsigned before = requests;
    data.touch_online = true;
    data.touch_initializing = false;
    data.touch_id_valid = true;
    data.touch_fw_version = 0x0015;
    data.touch_fw_checksum = 0xF0B5;
    data.touch_upgrade_allowed = true;
    update_fixture();
    click("device");
    lv_obj_t *entry = aqm_ui_find_control("touch_firmware");
    assert(!entry);
    click("diagnostics");
    lv_obj_t *retry = aqm_ui_find_control("retry_touch");
    entry = aqm_ui_find_control("touch_firmware");
    lv_obj_t *raw = aqm_ui_find_control("raw_test");
    assert(retry && entry && raw);
    save("touch-firmware-entry");
    click("touch_firmware");
    aqm_page_t page = aqm_ui_page();
    assert(page == AQM_TOUCH_FW);
    check_touch_upgrade(true);
    lv_obj_t *screen = lv_screen_active();
    bool shown = label_contains(screen, "0015 / F0B5");
    assert(shown);
    shown = label_contains(screen, "0016 / F4B1");
    assert(shown);
    save("touch-firmware-stock");

    click("touch_upgrade");
    page = aqm_ui_page();
    assert(page == AQM_DIALOG && requests == before);
    save("touch-firmware-confirm");
    aqm_ui_key(AQM_SELECT);
    aqm_ui_process();
    page = aqm_ui_page();
    assert(page == AQM_TOUCH_FW && requests == before);
    click("touch_upgrade");
    click("cancel");
    assert(requests == before);

    /* Identity and policy must still match at confirmation time. */
    click("touch_upgrade");
    data.touch_fw_checksum ^= 1;
    update_fixture();
    page = aqm_ui_page();
    assert(page == AQM_TOUCH_FW && requests == before);
    check_touch_upgrade(false);
    save("touch-firmware-mismatch");
    data.touch_fw_checksum = 0xF0B5;
    data.touch_id_valid = false;
    update_fixture();
    check_touch_upgrade(false);
    data.touch_id_valid = true;
    data.touch_online = false;
    update_fixture();
    check_touch_upgrade(false);
    data.touch_online = true;
    data.ota_busy = true;
    update_fixture();
    check_touch_upgrade(false);
    data.ota_busy = false;
    data.touch_upgrade_allowed = false;
    int length = snprintf(data.touch_upgrade_status, sizeof(data.touch_upgrade_status), "请先接入 USB 供电");
    assert(length > 0);
    update_fixture();
    check_touch_upgrade(false);
    shown = label_contains(screen, data.touch_upgrade_status);
    assert(shown);

    data.touch_upgrade_status[0] = '\0';
    data.touch_upgrade_allowed = true;
    update_fixture();
    click("touch_upgrade");
    click("confirm");
    page = aqm_ui_page();
    assert(page == AQM_TOUCH_FW && requests == before + 1 && last_command == AQM_TOUCH_UPGRADE);
    data.touch_upgrade_busy = true;
    update_fixture();
    check_touch_upgrade(false);
    lv_obj_t *back = aqm_ui_find_control("back");
    assert(!back);
    save("touch-firmware-busy");
    aqm_ui_key(AQM_POWER_LONG);
    aqm_ui_process();
    aqm_ui_key(AQM_SELECT);
    aqm_ui_process();
    page = aqm_ui_page();
    assert(page == AQM_TOUCH_FW && requests == before + 1);

    data.touch_upgrade_busy = false;
    data.touch_fw_version = 0x0016;
    data.touch_fw_checksum = 0xF4B1;
    update_fixture();
    check_touch_upgrade(false);
    save("touch-firmware-current");
    click("back");
    page = aqm_ui_page();
    assert(page == AQM_DIAGNOSTICS);
    click("back");
    page = aqm_ui_page();
    assert(page == AQM_INFO);
    click("back");
    page = aqm_ui_page();
    assert(page == AQM_SETTINGS);
    data.touch_fw_version = 0x0015;
    data.touch_fw_checksum = 0xF0B5;
    update_fixture();
    exercise_touch_keys();
    data = previous;
    update_fixture();
    int result = puts("PASS: touch APP identity and eligibility, cancel default, changed checksum, explicit confirmation and busy keys");
    assert(result >= 0);
}

static void exercise_proxy_controls(void)
{
    data.proxy_available = true;
    update_fixture();
    click("wifi_proxy");
    aqm_page_t page = aqm_ui_page();
    bool layout = aqm_ui_validate_layout();
    assert(page == AQM_PROXY && layout);
    unsigned before = requests;
    click("proxy_toggle");
    assert(requests == before);

    data.proxy_revision = 1;
    int written = snprintf(data.proxy_address, sizeof(data.proxy_address), "[2001:db8::5]:1080");
    assert(written > 0);
    update_fixture();
    lv_obj_t *screen = lv_screen_active();
    bool shown = label_contains(screen, data.proxy_address);
    bool hint = label_contains(screen, "电脑的设备管理");
    bool scheme = label_contains(screen, "HTTP");
    assert(hint && scheme);
    assert(shown);
    click("proxy_toggle");
    assert(requests == before + 1 && last_command == AQM_PROXY_TOGGLE);
    data.proxy_pending = true;
    update_fixture();
    click("proxy_toggle");
    assert(requests == before + 1);

    data.proxy_pending = false;
    data.proxy_enabled = true;
    update_fixture();
    shown = label_contains(lv_screen_active(), "关闭代理");
    assert(shown);
    save("wifi-proxy-configured");
    click("back");
    page = aqm_ui_page();
    assert(page == AQM_WIFI);
    data.proxy_available = false;
    data.proxy_revision = 0;
    data.proxy_enabled = false;
    data.proxy_address[0] = '\0';
    update_fixture();
    puts("PASS: device proxy page, address preview, disabled and pending toggles");
}

static void check_home_footer(void)
{
    lv_obj_t *summary = aqm_ui_find_control("card_state");
    assert(summary == NULL);
    /* Check the former two text rows below the page divider. */
    for (unsigned y = 262; y < 300; y++)
    {
        for (unsigned x = 5; x < 97; x++)
        {
            bool ink = pixel_at(x, y);
            assert(!ink);
        }
    }
}

static void exercise_retained_oauth_cards(void)
{
    static aqm_snapshot_t saved;
    static card_data_t saved_providers[2];
    static card_layout_t saved_layouts[2];
    saved = data;
    memcpy(saved_providers, fixture_providers, sizeof(saved_providers));
    memcpy(saved_layouts, fixture_layouts, sizeof(saved_layouts));
    data.account_count = 2;
    data.account_slots[0] = 0;
    data.account_slots[1] = 1;
    const char *tags[] = {"general.primary_window", "quota.gemini-weekly"};
    for (unsigned index = 0; index < 2; index++)
    {
        fixture_layouts[index] = (card_layout_t){.valid = true, .revision = 71,
            .schema_version = 3, .width = AQM_CARD_NARROW_WIDTH,
            .height = AQM_CARD_NARROW_HEIGHT, .count = 1};
        fixture_layouts[index].widgets[0] = (card_widget_t){.visible = true,
            .x = 8, .y = 38, .width = 150, .height = 30, .font = 24,
            .type = CARD_VALUE, .binding = CARD_VALUE_UNIT};
        snprintf(fixture_layouts[index].widgets[0].metric_tag,
                 sizeof(fixture_layouts[index].widgets[0].metric_tag), "%s", tags[index]);
        memset(&fixture_providers[index], 0, sizeof(fixture_providers[index]));
        fixture_providers[index].status_icon = CARD_STATUS_ICON_LEFT;
    }
    /* Codex side layout is copied from the shipped built-in template. */
    const char *builtin_json = "{\"schema\":\"aqm.card/v3\",\"width\":186,\"height\":211,\"widgets\":[{\"id\":\"provider\",\"type\":\"text\",\"x\":18,\"y\":9,\"width\":155,\"height\":24,\"font\":18,\"text\":\"\",\"binding\":\"provider_name\"},{\"id\":\"identity\",\"type\":\"text\",\"x\":10,\"y\":35,\"width\":104,\"height\":18,\"font\":12,\"text\":\"\",\"binding\":\"display_name\"},{\"id\":\"plan\",\"type\":\"badge\",\"x\":117,\"y\":36,\"width\":59,\"height\":16,\"font\":10,\"text\":\"\",\"binding\":\"plan_name\"},{\"id\":\"divider\",\"type\":\"line\",\"x\":10,\"y\":57,\"width\":166,\"height\":1,\"font\":10,\"text\":\"\",\"binding\":\"\"},{\"id\":\"q0_label\",\"type\":\"text\",\"x\":10,\"y\":64,\"width\":166,\"height\":20,\"font\":14,\"text\":\"主要窗口\",\"binding\":\"\"},{\"id\":\"q0_value\",\"type\":\"value\",\"x\":10,\"y\":84,\"width\":166,\"height\":24,\"font\":18,\"text\":\"\",\"binding\":\"value_unit\",\"metric_tag\":\"general.primary_window\"},{\"id\":\"q0_bar\",\"type\":\"bar\",\"x\":10,\"y\":109,\"width\":166,\"height\":6,\"font\":10,\"text\":\"\",\"binding\":\"remaining_percent\",\"metric_tag\":\"general.primary_window\"},{\"id\":\"q0_reset\",\"type\":\"text\",\"x\":10,\"y\":116,\"width\":166,\"height\":18,\"font\":12,\"text\":\"\",\"binding\":\"reset_in\",\"metric_tag\":\"general.primary_window\"},{\"id\":\"q1_label\",\"type\":\"text\",\"x\":10,\"y\":136,\"width\":166,\"height\":20,\"font\":14,\"text\":\"次要窗口\",\"binding\":\"\"},{\"id\":\"q1_value\",\"type\":\"value\",\"x\":10,\"y\":156,\"width\":166,\"height\":24,\"font\":18,\"text\":\"\",\"binding\":\"value_unit\",\"metric_tag\":\"general.secondary_window\"},{\"id\":\"q1_bar\",\"type\":\"bar\",\"x\":10,\"y\":181,\"width\":166,\"height\":6,\"font\":10,\"text\":\"\",\"binding\":\"remaining_percent\",\"metric_tag\":\"general.secondary_window\"},{\"id\":\"q1_reset\",\"type\":\"text\",\"x\":10,\"y\":188,\"width\":166,\"height\":18,\"font\":12,\"text\":\"\",\"binding\":\"reset_in\",\"metric_tag\":\"general.secondary_window\"}]}";
    cJSON *builtin = cJSON_Parse(builtin_json);
    assert(builtin);
    bool builtin_valid = card_layout_parse_device(builtin, false, &fixture_layouts[0]);
    cJSON_Delete(builtin);
    assert(builtin_valid);
    fixture_layouts[0].revision = 71;
    update_fixture();
    aqm_ui_open(AQM_HOME);
    lv_obj_t *first = aqm_ui_find_control("card_a");
    lv_obj_t *second = aqm_ui_find_control("card_b");
    assert(first && second);
    bool first_waiting = label_contains(first, "--");
    bool second_waiting = label_contains(second, "--");
    assert(first_waiting && second_waiting);
    const char *json[] = {
        "{\"metrics\":[{\"tag\":\"general.primary_window\",\"label\":\"5H\",\"value\":71,\"unit\":\"%\",\"remaining_percent\":71,\"window\":\"5h\"}]}",
        "{\"metrics\":[{\"tag\":\"quota.gemini-weekly\",\"label\":\"Gemini\",\"value\":42,\"unit\":\"%\",\"remaining_percent\":42,\"window\":\"week\"}]}"
    };
    for (unsigned index = 0; index < 2; index++)
    {
        cJSON *parsed = cJSON_Parse(json[index]);
        assert(parsed);
        card_data_parse(parsed, &fixture_providers[index]);
        cJSON_Delete(parsed);
        fixture_providers[index].status_icon = CARD_STATUS_ICON_LEFT;
        int caption = snprintf(fixture_providers[index].caption, sizeof(fixture_providers[index].caption),
                               "STALE / OFFLINE CACHE");
        assert(caption > 0);
        if (index == 0)
        {
            int stamp = snprintf(fixture_providers[index].updated, sizeof(fixture_providers[index].updated),
                                 "1800000000");
            assert(stamp == 10);
        }
    }
    update_fixture();
    first = aqm_ui_find_control("card_a");
    second = aqm_ui_find_control("card_b");
    bool first_value = label_contains(first, "71%");
    bool second_value = label_contains(second, "42%");
    assert(first_value && second_value);
    save("home-oauth-restored");
    check_home_footer();
    static unsigned char restored_pixels[sizeof(pixels)];
    void *restored = memcpy(restored_pixels, pixels, sizeof(pixels));
    assert(restored == restored_pixels);
    const char *states[] = {"QUERY_RUNNING", "STALE / AUTH_REQUIRED", "STALE / QUOTA_INCOMPLETE",
                            "STALE / DESKTOP_SNAPSHOT", "STALE / NETWORK_UNAVAILABLE", "WAITING_SNAPSHOT"};
    const char *images[] = {"home-querying", "home-oauth-auth", "home-oauth-partial",
                            "home-oauth-snapshot", "home-oauth-stale", "home-oauth-waiting-snapshot"};
    static unsigned char auth_pixels[sizeof(pixels)];
    for (unsigned state = 0; state < sizeof(states) / sizeof(states[0]); state++)
    {
        for (unsigned index = 0; index < 2; index++)
        {
            int length = snprintf(fixture_providers[index].caption, sizeof(fixture_providers[index].caption), "%s", states[state]);
            assert(length > 0);
        }
        update_fixture();
        first = aqm_ui_find_control("card_a");
        second = aqm_ui_find_control("card_b");
        first_value = label_contains(first, "71%");
        second_value = label_contains(second, "42%");
        assert(first_value && second_value);
        save(images[state]);
        check_home_footer();
        int changed = memcmp(pixels, restored_pixels, sizeof(pixels));
        assert(changed != 0);
        if (state == 1)
        {
            void *copied = memcpy(auth_pixels, pixels, sizeof(pixels));
            assert(copied == auth_pixels);
        }
        else if (state > 1)
        {
            changed = memcmp(pixels, auth_pixels, sizeof(pixels));
            assert(changed != 0);
        }
        if (state == 3 || state == 5)
        {
            unsigned before = requests;
            click("card_a");
            lv_obj_t *screen = lv_screen_active();
            const char *guidance = state == 3 ? "在电脑同步最新快照" : "在电脑首次同步快照";
            bool action = label_contains(screen, guidance);
            bool known = label_contains(screen, "01/15 08:00 UTC");
            bool unknown = label_contains(screen, "时间未知");
            assert(action && known && unknown && requests == before);
            click("cancel");
        }
        else if (state == 1 || state == 4)
        {
            unsigned before = requests;
            click("card_a");
            aqm_page_t page = aqm_ui_page();
            assert(page == AQM_HOME && requests == before + 1 && last_command == AQM_REFRESH);
        }
    }
    int logged = puts("PASS distinct card icons, blank lower left, retained values, retry and snapshot guidance");
    (void)logged;
    data = saved;
    memcpy(fixture_providers, saved_providers, sizeof(saved_providers));
    memcpy(fixture_layouts, saved_layouts, sizeof(saved_layouts));
    update_fixture();
    aqm_ui_open(AQM_HOME);
    puts("PASS: OAuth cards refresh from restored empty state and retain values while querying or failed");
}

static void exercise_online_standby(lv_display_t *display)
{
    data.online_standby = false;
    update_fixture();
    save("home-standby-off");
    uint8_t before[12 * 50];
    memcpy(before, pixels + 12 * 50, sizeof(before));
    data.online_standby = true;
    update_fixture();
    save("home-standby-unavailable");
    int unchanged = memcmp(before, pixels + 12 * 50, sizeof(before));
    assert(unchanged == 0);
    aqm_ui_set_idle_scan(true);
    save("home-standby-on");
    int changed = memcmp(before, pixels + 12 * 50, sizeof(before));
#if CONFIG_AQM_STANDBY_ICON
    assert(changed);
#else
    assert(!changed);
#endif
    unsigned invalidations = 0;
    lv_display_add_event_cb(display, count_invalidations, LV_EVENT_INVALIDATE_AREA, &invalidations);
    aqm_ui_set_idle_scan(true);
    data.raw_x++;
    update_fixture();
    assert(invalidations == 0);
    lv_display_remove_event_cb_with_user_data(display, count_invalidations, &invalidations);
    aqm_ui_set_idle_scan(false);
    data.online_standby = false;
    update_fixture();
    save("home-standby-exit");
    int restored = memcmp(before, pixels + 12 * 50, sizeof(before));
    assert(restored == 0);
    puts("PASS: standby indicator enters and exits without idle redraw");
}

static lv_area_t ink_bounds(int x1, int y1, int x2, int y2)
{
    lv_area_t bounds = {.x1 = x2 + 1, .y1 = y2 + 1, .x2 = x1 - 1, .y2 = y1 - 1};
    for (int y = y1; y <= y2; y++)
    {
        for (int x = x1; x <= x2; x++)
        {
            bool ink = pixel_at(x, y);
            if (ink)
            {
                bounds.x1 = x < bounds.x1 ? x : bounds.x1;
                bounds.x2 = x > bounds.x2 ? x : bounds.x2;
                bounds.y1 = y < bounds.y1 ? y : bounds.y1;
                bounds.y2 = y > bounds.y2 ? y : bounds.y2;
            }
        }
    }
    return bounds;
}

static lv_area_t status_run(int *right)
{
    /* Glyphs can contain blank columns. Four blank columns separate the runs under test. */
    int first = 0;
    int last = 0;
    for (int x = *right; x >= 190; x--)
    {
        lv_area_t column = ink_bounds(x, 12, x, 23);
        if (column.y1 <= column.y2)
        {
            first = x;
            if (!last)
            {
                last = x;
            }
        }
        else if (last && first - x >= 4)
        {
            break;
        }
    }
    assert(last > 0);
    *right = first - 1;
    lv_area_t bounds = ink_bounds(first, 12, last, 23);
    return bounds;
}

static lv_area_t check_battery_group(unsigned label_width, bool charging)
{
    int right = 399;
    if (charging)
    {
        lv_area_t bolt = status_run(&right);
        int width = lv_area_get_width(&bolt);
        assert(bolt.x2 == 391 && width == 7 && bolt.y1 == 12 && bolt.y2 == 23);
    }
    lv_area_t label = status_run(&right);
    int measured = lv_area_get_width(&label);
    assert(label.x2 == (charging ? 379 : 391) && measured == label_width);
    lv_area_t battery = status_run(&right);
    int width = lv_area_get_width(&battery);
    assert(label.x1 - battery.x2 - 1 == 4 && width == 20);
    assert(battery.y1 == 12 && battery.y2 == 23);
    return battery;
}

static void exercise_header_status(void)
{
    data.battery_mv = 3200;
    data.usb_present = false;
    data.charging = false;
    data.desktop_usb = false;
    data.desktop_lan = false;
    update_fixture();
    save("home-battery-one");
    lv_area_t title = ink_bounds(0, 0, 59, 35);
    assert(title.x1 == 8);
    lv_area_t one = check_battery_group(13, false);
    bool first_fill = pixel_at(one.x1 + 3, 18);
    bool second_fill = pixel_at(one.x1 + 4, 18);
    assert(first_fill && !second_fill);
    bool has_stem = false;
    for (int x = one.x2 + 5; x < one.x2 + 9; x++)
    {
        lv_area_t stem = ink_bounds(x, 13, x + 1, 22);
        for (int y = stem.y1; y + 5 <= stem.y2; y++)
        {
            unsigned stroke = 0;
            for (int row = y; row < y + 6; row++)
            {
                bool left = pixel_at(x, row);
                bool right = pixel_at(x + 1, row);
                stroke += left && right;
            }
            has_stem |= stroke == 6;
        }
    }
    assert(has_stem);

    data.battery_mv = 3890;
    update_fixture();
    save("home-battery-medium");
    lv_area_t medium = check_battery_group(19, false);
    assert(medium.x1 == one.x1 - 6);
    uint8_t status_before[12 * 50];
    memcpy(status_before, pixels + 12 * 50, sizeof(status_before));
    data.usb_present = true;
    update_fixture();
    save("home-external-power");
    int changed = memcmp(status_before, pixels + 12 * 50, sizeof(status_before));
    assert(changed == 0);

    data.charging = true;
    data.desktop_usb = true;
    update_fixture();
    save("home-charging-usb-link");
    lv_area_t charging = check_battery_group(19, true);
    assert(charging.x1 == medium.x1 - 12);
    lv_area_t usb = ink_bounds(190, 12, charging.x1 - 25, 23);
    int usb_width = lv_area_get_width(&usb);
    assert(usb_width == 9);

    data.battery_mv = 4200;
    data.desktop_usb = false;
    data.desktop_lan = true;
    update_fixture();
    save("home-full-charging-lan-link");
    lv_area_t full = check_battery_group(25, true);
    assert(full.x1 == charging.x1 - 6);
    for (int y = 15; y <= 20; y++)
    {
        for (int x = full.x1 + 3; x <= full.x1 + 13; x++)
        {
            bool filled = pixel_at(x, y);
            assert(filled);
        }
    }

    data.charging = false;
    update_fixture();
    save("home-full-lan-link");
    lv_area_t full_lan = check_battery_group(25, false);
    int right = full_lan.x1 - 1;
    lv_area_t wifi = status_run(&right);
    lv_area_t lan = ink_bounds(190, 12, wifi.x1 - 1, 23);
    int lan_width = lv_area_get_width(&lan);
    assert(lan_width == 11 && wifi.x1 - lan.x2 - 1 == 5);

    data.desktop_usb = true;
    update_fixture();
    save("home-both-links");
    lv_area_t combined = ink_bounds(190, 12, wifi.x1 - 1, 23);
    int combined_width = lv_area_get_width(&combined);
    assert(combined_width == 24 && combined.x2 == lan.x2);

    data.desktop_usb = false;
    data.desktop_lan = false;
    data.battery_mv = -1;
    data.wifi_status = AQM_WIFI_CONNECTING;
    update_fixture();
    save("home-wifi-connecting");
    lv_area_t unknown = check_battery_group(18, false);
    right = unknown.x1 - 1;
    lv_area_t connecting = status_run(&right);
    int connecting_width = lv_area_get_width(&connecting);
    assert(connecting_width == 14);

    data.wifi_status = AQM_WIFI_UNCONFIGURED;
    update_fixture();
    save("home-battery-unknown");
    save("home-wifi-disconnected");
    right = unknown.x1 - 1;
    lv_area_t disconnected = status_run(&right);
    int disconnected_width = lv_area_get_width(&disconnected);
    assert(disconnected_width == 13 && connecting.x2 == disconnected.x2);
    assert(connecting.y1 == 13 && disconnected.y1 == 13);
    assert(connecting.y2 == 21 && disconnected.y2 == 21);

    data.wifi_status = AQM_WIFI_CONNECTED;
    data.wifi_rssi_valid = true;
    data.wifi_rssi = -80;
    update_fixture();
    save("home-wifi-weak-connected");
    right = unknown.x1 - 1;
    lv_area_t weak = status_run(&right);
    int weak_width = lv_area_get_width(&weak);
    assert(weak_width == 6 && weak.x2 == connecting.x2);

    data.wifi_link_issue = true;
    update_fixture();
    save("home-wifi-issue");
    right = unknown.x1 - 1;
    lv_area_t warning = status_run(&right);
    int warning_width = lv_area_get_width(&warning);
    assert(warning_width == 11 && warning.x2 == weak.x2);
    data.wifi_link_issue = false;
    update_fixture();
    puts("PASS: status ink edges, battery gaps and fill, transport widths and centered Wi-Fi states");
}

static void check_ota_header(const char *before, const char *active)
{
    save(before);
    lv_area_t status = ink_bounds(190, 12, 399, 23);
    uint8_t without_ota[12 * 50];
    memcpy(without_ota, pixels + 12 * 50, sizeof(without_ota));

    data.ota_busy = true;
    update_fixture();
    save(active);
    for (int y = 12; y <= 23; y++)
    {
        for (int x = status.x1; x < 400; x++)
        {
            bool previous = (without_ota[(y - 12) * 50 + x / 8] & (0x80U >> (x % 8))) != 0;
            bool current = pixel_at(x, y);
            assert(previous == current);
        }
    }
    lv_obj_t *ota = aqm_ui_find_control("ota_status");
    assert(ota);
    lv_area_t target;
    lv_obj_get_coords(ota, &target);
    int width = lv_area_get_width(&target);
    assert(width >= 44 && target.y2 < AQM_CARD_HOME_TOP && status.x1 - target.x2 - 1 == 5);
    lv_area_t arrow = ink_bounds(target.x1, 12, target.x2, 23);
    int arrow_width = lv_area_get_width(&arrow);
    assert(arrow_width == 10 && arrow.x2 == target.x2);
    unsigned previous = requests;
    click("ota_status");
    assert(requests == previous + 1 && last_command == AQM_OTA);
}

static void exercise_header_pages(void)
{
    save("home-status-shared");
    lv_area_t permanent_status = ink_bounds(190, 12, 399, 23);
    uint8_t baseline[12 * 25];
    for (int y = 12; y <= 23; y++)
    {
        memcpy(baseline + (y - 12) * 25, pixels + y * 50 + 25, 25);
    }
    data.power_busy = true;
    update_fixture();
    save("home-shutdown-in-progress");
    lv_area_t shutdown = ink_bounds(190, 12, permanent_status.x1 - 1, 29);
    assert(shutdown.x1 <= shutdown.x2);
    data.power_busy = false;
    update_fixture();

    aqm_page_t pages[] = {AQM_SETTINGS, AQM_WIFI, AQM_WIFI_GUIDE, AQM_DISPLAY, AQM_AUDIO,
                          AQM_POWER, AQM_INFO, AQM_STORAGE, AQM_DIAGNOSTICS, AQM_OTA_PAGE, AQM_DIALOG};
    for (unsigned index = 0; index < sizeof(pages) / sizeof(pages[0]); index++)
    {
        aqm_ui_open(pages[index]);
        lv_refr_now(NULL);
        for (int y = 12; y <= 23; y++)
        {
            int same = memcmp(baseline + (y - 12) * 25, pixels + y * 50 + 25, 25);
            assert(same == 0);
        }
    }

    data.online_standby = true;
    update_fixture();
    aqm_ui_open(AQM_HOME);
    check_ota_header("home-ota-before", "home-ota-status");
    aqm_ui_open(AQM_SETTINGS);
    unsigned previous = requests;
    click("ota_status");
    assert(requests == previous + 1 && last_command == AQM_OTA);
    aqm_ui_open(AQM_WIFI);
    data.ota_busy = false;
    update_fixture();
    check_ota_header("wifi-ota-before", "wifi-ota-active");

    aqm_ui_open(AQM_OTA_PAGE);
    lv_obj_t *ota = aqm_ui_find_control("ota_status");
    assert(!ota);
    save("firmware-ota-active");
    data.ota_busy = false;
    data.online_standby = false;
    update_fixture();
    aqm_ui_open(AQM_HOME);
    save("home-ota-cleared");
    puts("PASS: common status glyphs across settings pages, shutdown and non-overlapping OTA targets");
}
static void empty(void)
{
 memset(&data,0,sizeof(data));data.demo=false;data.battery_mv=-1;data.vbus_mv=-1;
 data.home_cards = aqm_home_cards_create(AQM_ACCOUNT_MAX);
 assert(data.home_cards);
 data.wifi_status=AQM_WIFI_UNAVAILABLE;snprintf(data.version,sizeof(data.version),"0.15.1");
 const char *names[]={"DeepSeek","Codex","Claude Code","Antigravity"};
 data.account_count=4;for(unsigned i=0;i<4;i++)data.account_slots[i]=i;
 for(int i=0;i<4;i++){snprintf(fixture_providers[i].name,24,"%s",names[i]);fixture_providers[i].remaining_percent=-1;}
}
static void exercise_wide_layouts(void)
{
 data.demo = false;
 data.account_count = 2;
 data.account_slots[0] = 0;
 data.account_slots[1] = 1;
 const char *providers[] = {"codex", "antigravity"};
 const char *accounts[] = {"主力账号", "工作账号"};
 const char *plans[] = {"Plus", "Pro"};
 const int percentages[][2] = {{52, 82}, {76, 88}};
 for (unsigned i = 0; i < 2; i++)
 {
  card_data_t *provider = &fixture_providers[i];
  memset(provider, 0, sizeof(*provider));
  snprintf(provider->provider, sizeof(provider->provider), "%s", providers[i]);
  snprintf(provider->account_name, sizeof(provider->account_name), "%s", accounts[i]);
  snprintf(provider->plan_name, sizeof(provider->plan_name), "%s", plans[i]);
  provider->valid = true;
  provider->status_icon = CARD_STATUS_ICON_LEFT;
  provider->metric_count = 2;
  card_layout_t *layout = &fixture_layouts[i];
  *layout = (card_layout_t){
   .valid = true,
   .width = AQM_CARD_WIDE_WIDTH,
   .height = AQM_CARD_WIDE_HEIGHT,
   .count = 10,
   .schema_version = 3,
   .widgets = {
    {.visible=true, .x=17, .y=4, .width=135, .height=25, .font=18, .type=CARD_TEXT, .binding=CARD_PROVIDER_NAME},
    {.visible=true, .x=156, .y=7, .width=81, .height=20, .font=14, .type=CARD_TEXT, .binding=CARD_ACCOUNT_NAME},
    {.visible=true, .x=239, .y=7, .width=53, .height=20, .font=12, .type=CARD_BADGE, .binding=CARD_PLAN_NAME},
    {.visible=true, .x=10, .y=33, .width=360, .height=1, .type=CARD_LINE},
   }
  };
  for (unsigned j = 0; j < 2; j++)
  {
   card_metric_t *metric = &provider->metrics[j];
   const char *tag = j ? "week" : "five-hour";
   const char *label = j ? "每周额度" : "5 小时额度";
   snprintf(metric->tag, sizeof(metric->tag), "%s", tag);
   snprintf(metric->label, sizeof(metric->label), "%s", label);
   metric->available = true;
   metric->remaining_percent = percentages[i][j];
   unsigned x = 12 + 185 * j;
   unsigned first = 4 + 3 * j;
   layout->widgets[first] = (card_widget_t){
    .visible=true, .x=x, .y=45, .width=100, .height=22, .font=14, .type=CARD_TEXT, .binding=CARD_METRIC_LABEL,
   };
   layout->widgets[first + 1] = (card_widget_t){
    .visible=true, .x=x+110, .y=42, .width=57, .height=30, .font=24, .type=CARD_VALUE, .binding=CARD_PERCENT,
   };
   layout->widgets[first + 2] = (card_widget_t){
    .visible=true, .x=x, .y=76, .width=168, .height=5, .type=CARD_BAR, .binding=CARD_PERCENT,
   };
   for (unsigned k = first; k < first + 3; k++)
   {
    card_widget_t *widget = &layout->widgets[k];
    snprintf(widget->metric_tag, sizeof(widget->metric_tag), "%s", tag);
   }
  }
 }
 update_fixture();
 aqm_ui_show_account(0, true);
 save("home-stacked");
 aqm_card_view_t view;
 for (unsigned i = 0; i < 2; i++)
 {
  bool visible = aqm_ui_card_view(i, &view);
  assert(visible && view.x == 9 && view.y == 43 + 110 * (int)i &&
         view.width == AQM_CARD_WIDE_WIDTH && view.height == AQM_CARD_WIDE_HEIGHT);
 }
 aqm_ui_set_vertical(false);
 save("home-missing-side");
 bool visible = aqm_ui_card_view(0, &view);
 assert(visible && view.revision == 0 && view.width == AQM_CARD_NARROW_WIDTH);
 lv_obj_t *card = aqm_ui_find_control("card_a");
 assert(card);
 bool has_reading = label_contains(card, "52%");
 assert(has_reading);
 has_reading = label_contains(card, "5 小时额度");
 assert(has_reading);
 fixture_layouts[0].width = AQM_CARD_LEGACY_NARROW_WIDTH;
 fixture_layouts[0].height = AQM_CARD_LEGACY_NARROW_HEIGHT;
 fixture_layouts[0].revision = 41;
 update_fixture();
 visible = aqm_ui_card_view(0, &view);
 assert(visible && view.revision == 0);
 fixture_layouts[0].width = AQM_CARD_NARROW_WIDTH;
 fixture_layouts[0].height = AQM_CARD_NARROW_HEIGHT;
 fixture_layouts[0].schema_version = 1;
 update_fixture();
 visible = aqm_ui_card_view(0, &view);
 assert(visible && view.revision == 0);
 fixture_layouts[0].schema_version = 3;
 fixture_layouts[0].count = 1;
 fixture_layouts[0].widgets[0] = (card_widget_t){.visible = true, .x = 10, .y = 63,
     .width = 166, .height = 20, .font = 14, .type = CARD_VALUE, .binding = CARD_VALUE_UNIT};
 snprintf(fixture_layouts[0].widgets[0].metric_tag, sizeof(fixture_layouts[0].widgets[0].metric_tag), "missing");
 update_fixture();
 visible = aqm_ui_card_view(0, &view);
 assert(visible && view.revision == 0);
 data.card_preview_active = true;
 data.card_preview_slot = 0;
 update_fixture();
 visible = aqm_ui_card_view(0, &view);
 assert(visible && view.revision == 41);
 card = aqm_ui_find_control("card_a");
 has_reading = label_contains(card, "52%");
 assert(!has_reading);
 data.card_preview_active = false;
 snprintf(fixture_layouts[0].widgets[0].metric_tag, sizeof(fixture_layouts[0].widgets[0].metric_tag), "five-hour");
 update_fixture();
 visible = aqm_ui_card_view(0, &view);
 assert(visible && view.revision == 41 && view.width == AQM_CARD_NARROW_WIDTH);
 card = aqm_ui_find_control("card_a");
 has_reading = label_contains(card, "52%");
 assert(has_reading);

 fixture_providers[0].metrics[0].available = false;
 update_fixture();
 visible = aqm_ui_card_view(0, &view);
 assert(visible && view.revision == 0);
 card = aqm_ui_find_control("card_a");
 has_reading = label_contains(card, "82%");
 assert(has_reading);
 fixture_providers[0].metrics[0].available = true;
 update_fixture();
 visible = aqm_ui_card_view(0, &view);
 assert(visible && view.revision == 41);

 fixture_layouts[0].widgets[0].metric_tag[0] = '\0';
 snprintf(fixture_providers[0].value, sizeof(fixture_providers[0].value), "17.5");
 snprintf(fixture_providers[0].unit, sizeof(fixture_providers[0].unit), "USD");
 update_fixture();
 visible = aqm_ui_card_view(0, &view);
 assert(visible && view.revision == 41);
 card = aqm_ui_find_control("card_a");
 has_reading = label_contains(card, "$17.5");
 assert(has_reading);

 aqm_ui_set_vertical(true);
 fixture_layouts[0].width = AQM_CARD_LEGACY_WIDE_WIDTH;
 fixture_layouts[0].height = AQM_CARD_LEGACY_WIDE_HEIGHT;
 update_fixture();
 visible = aqm_ui_card_view(0, &view);
 assert(visible && view.revision == 0 && view.width == AQM_CARD_WIDE_WIDTH);
 fixture_providers[0].valid = false;
 update_fixture();
 visible = aqm_ui_card_view(0, &view);
 assert(!visible);
 card = aqm_ui_find_control("card_a");
 bool has_instruction = label_contains(card, "请从上位机下发卡片");
 assert(has_instruction);
 puts("PASS: valid custom layouts and candidate previews are preserved; unavailable layouts show stored readings or the missing-layout instruction");
}
static void exercise_dense_pages(void)
{
 data.demo = false;
 data.account_count = 6;
 for (unsigned i = 0; i < data.account_count; i++)
 {
  data.account_slots[i] = i;
  card_layout_t *layout = &fixture_layouts[i];
  *layout = (card_layout_t){
   .valid = true,
   .width = AQM_CARD_NARROW_WIDTH,
   .height = AQM_CARD_NARROW_HEIGHT,
   .count = CARD_MAX_WIDGETS,
   .schema_version = 3,
  };
  for (unsigned j = 0; j < CARD_MAX_WIDGETS; j++)
  {
   card_widget_t *widget = &layout->widgets[j];
   *widget = (card_widget_t){
    .visible = true,
    .x = 4U + (j % 2U) * 88U,
    .y = 6U + (j / 2U) * 15U,
    .width = 83,
    .height = 14,
    .font = 12,
    .type = CARD_BADGE,
   };
   snprintf(widget->text, sizeof(widget->text), "Card %u / %u", i, j);
  }
 }
 update_fixture();
 aqm_ui_show_account(0, false);
 service(5);
 bool valid_layout = aqm_ui_validate_layout();
 assert(valid_layout);
 swipe_card(-65, 0, false);
 assert(notified_home_page == 1);
 aqm_card_view_t view;
 bool visible = aqm_ui_card_view(0, &view);
 assert(visible && view.account == 2 && view.x == 9 && view.y == 43 &&
        view.width == AQM_CARD_NARROW_WIDTH && view.height == AQM_CARD_NARROW_HEIGHT);
 swipe_card(-65, 0, false);
 visible = aqm_ui_card_view(0, &view);
 assert(visible && view.account == 4);
 swipe_card(65, 0, false);
 visible = aqm_ui_card_view(0, &view);
 assert(visible && view.account == 2);
 lv_mem_monitor_t memory;
 lv_mem_monitor(&memory);
 printf("PASS: two dense card pages coexist during swipe; LVGL heap peak %zu bytes\n", memory.max_used);
}
static void exercise_key_steps(unsigned destination)
{
    auto_present = false;
    lv_refr_now(NULL);
    present_frame();
    enum { PAGE_LABEL_OFFSET = 266 * 50, PAGE_LABEL_BYTES = 26 * 50, TURN_FRAMES = 6 };
    uint8_t original_label[PAGE_LABEL_BYTES];
    memcpy(original_label, pixels + PAGE_LABEL_OFFSET, sizeof(original_label));
    lv_obj_t *previous = aqm_ui_find_control("card_a");
    assert(previous);
    lv_area_t start;
    lv_obj_get_coords(previous, &start);
    uint32_t old_epoch = aqm_ui_frame_epoch();
    aqm_ui_key(AQM_LEFT);
    aqm_ui_process();
    uint32_t epoch = aqm_ui_frame_epoch();
    assert(epoch != old_epoch);
    uint32_t start_time = lv_tick_get();
    unsigned initial_frames = flush_count;
    unsigned initial_requests = requests;
    unsigned initial_notifications = home_page_notifications;
    for (int frame = 1; frame <= TURN_FRAMES; frame++)
    {
        lv_refr_now(NULL);
        assert(present_pending && present_paced && flush_count == initial_frames + frame);
        bool moving = aqm_ui_home_moving();
        assert(moving);
        aqm_card_view_t view;
        bool can_capture = aqm_ui_card_view(0, &view);
        int same_label = memcmp(original_label, pixels + PAGE_LABEL_OFFSET, sizeof(original_label));
        if (frame < TURN_FRAMES)
        {
            assert(home_page_notifications == initial_notifications);
            lv_area_t moved;
            lv_obj_get_coords(previous, &moved);
            assert(moved.x1 == start.x1 + frame * AQM_CARD_PAGE_WIDTH / TURN_FRAMES);
            assert(!can_capture && same_label == 0);
        }
        else
        {
            assert(home_page_notifications == initial_notifications + 1);
            assert(notified_home_page == 0);
            assert(can_capture && view.account == destination && same_label != 0);
            aqm_ui_key(AQM_RIGHT);
            aqm_ui_process();
            aqm_ui_key(AQM_LEFT_LONG);
            aqm_ui_process();
            assert(requests == initial_requests);
        }
        lv_tick_inc(frame % 2 ? 62 : 63);
        aqm_ui_process();
        uint32_t unchanged_epoch = aqm_ui_frame_epoch();
        assert(unchanged_epoch == epoch);
        lv_refr_now(NULL);
        assert(flush_count == initial_frames + frame);
        present_frame();
    }
    uint32_t end_time = lv_tick_get();
    bool moving = aqm_ui_home_moving();
    bool scheduled = aqm_ui_home_animating();
    assert(end_time - start_time == 375 && !moving && !scheduled);
    lv_refr_now(NULL);
    assert(flush_count == initial_frames + TURN_FRAMES);
    auto_present = true;
    puts("PASS: exactly six TE-paced slide frames, final page number on frame six, no autonomous redraw");
}
static void exercise_full_account_limit(void)
{
    memset(fixture_providers, 0, sizeof(fixture_providers));
    memset(fixture_layouts, 0, sizeof(fixture_layouts));
    data.account_count = AQM_ACCOUNT_MAX;
    for (unsigned i = 0; i < data.account_count; i++)
    {
        data.account_slots[i] = i;
        card_layout_t *layout = &fixture_layouts[i];
        *layout = (card_layout_t){.valid = true, .revision = i + 1, .schema_version = 3,
                                  .width = AQM_CARD_NARROW_WIDTH, .height = AQM_CARD_NARROW_HEIGHT,
                                  .count = 1};
        layout->widgets[0] = (card_widget_t){.visible = true, .x = 10, .y = 38,
                                             .width = 150, .height = 30, .font = 18,
                                             .type = CARD_TEXT, .binding = CARD_NAME};
        card_data_t *card = &fixture_providers[i];
        snprintf(card->id, sizeof(card->id), "account-%u", i + 1);
        snprintf(card->name, sizeof(card->name), "Account %u", i + 1);
        card->remaining_percent = -1;
    }
    unsigned last = AQM_ACCOUNT_MAX - 1;
    card_widget_t *value = &fixture_layouts[last].widgets[0];
    value->type = CARD_VALUE;
    value->binding = CARD_AMOUNT;
    snprintf(value->metric_tag, sizeof(value->metric_tag), "quota-%u", CARD_MAX_METRICS);
    card_data_t *last_card = &fixture_providers[last];
    last_card->valid = true;
    last_card->metric_count = CARD_MAX_METRICS;
    for (unsigned i = 0; i < CARD_MAX_METRICS; i++)
    {
        card_metric_t *metric = &last_card->metrics[i];
        snprintf(metric->tag, sizeof(metric->tag), "quota-%u", i + 1);
        snprintf(metric->value, sizeof(metric->value), "Reading %u", i + 1);
        metric->available = true;
        metric->remaining_percent = -1;
    }
    update_fixture();
    aqm_ui_show_account(0, false);
    for (unsigned i = 0; i < data.account_count; i += 2)
    {
        aqm_card_view_t left, right;
        bool left_visible = aqm_ui_card_view(0, &left);
        bool right_visible = aqm_ui_card_view(1, &right);
        assert(left_visible && right_visible && left.account == i && right.account == i + 1);
        assert(left.revision == i + 1 && right.revision == i + 2);
        assert(left.data->metric_count == 0);
        click("next");
        service(55);
    }

    aqm_ui_show_account(last, false);
    aqm_card_view_t left, right;
    bool left_visible = aqm_ui_card_view(0, &left);
    bool right_visible = aqm_ui_card_view(1, &right);
    assert(left_visible && right_visible && left.account == last - 1 && right.account == last);
    int first_id = strcmp(left.data->id, "account-31");
    int last_id = strcmp(right.data->id, "account-32");
    assert(first_id == 0 && last_id == 0 && left.data->metric_count == 0);
    assert(right.data->metric_count == CARD_MAX_METRICS);
    lv_obj_t *right_control = aqm_ui_find_control("card_b");
    bool present = label_contains(right_control, "Reading 32");
    assert(present);
    card_metric_t *last_metric = &last_card->metrics[CARD_MAX_METRICS - 1];
    snprintf(last_metric->value, sizeof(last_metric->value), "Latest reading");
    uint32_t generation = aqm_ui_generation();
    update_fixture();
    uint32_t updated_generation = aqm_ui_generation();
    present = label_contains(right_control, "Latest reading");
    assert(present && generation == updated_generation);

    data.card_preview_active = true;
    data.card_preview_slot = last;
    uint32_t normal_revision = fixture_layouts[last].revision;
    fixture_layouts[last].revision = 0x80000000U | normal_revision;
    snprintf(last_metric->value, sizeof(last_metric->value), "Candidate reading");
    update_fixture();
    right_visible = aqm_ui_card_view(1, &right);
    assert(right_visible && right.revision == fixture_layouts[last].revision);
    int candidate = strcmp(right.data->metrics[CARD_MAX_METRICS - 1].value, "Candidate reading");
    assert(candidate == 0);

    data.card_preview_active = false;
    data.card_preview_slot = 0;
    aqm_home_cards_clear(data.home_cards, last, true);
    aqm_ui_update(&data);
    right_visible = aqm_ui_card_view(1, &right);
    assert(right_visible && right.revision == normal_revision);
    int restored = strcmp(right.data->metrics[CARD_MAX_METRICS - 1].value, "Latest reading");
    assert(restored == 0);

    fixture_layouts[last].revision = normal_revision;
    last_card->metric_count = 0;
    update_fixture();
    right_visible = aqm_ui_card_view(1, &right);
    assert(right_visible && right.data->metric_count == 0);
    puts("PASS: all 32 account slots navigate and wrap, both simultaneous captures stay distinct, and the final metric updates and survives candidate preview");
}

#if defined(_MSC_VER) && defined(_DEBUG)
static management_account_t memory_account;
static card_data_t memory_response;
static card_layout_t memory_layout;
static bool memory_response_ready;
static size_t memory_failure_size;
static unsigned memory_failures;

unsigned management_account_limit(void)
{
    return 1;
}

bool management_home_snapshot(management_account_t *accounts, management_home_order_t *order, uint32_t timeout_ms)
{
    (void)timeout_ms;
    accounts[0] = memory_account;
    *order = (management_home_order_t){.count = 1, .slots = {0}};
    return true;
}

const char *management_account_display_name(const management_account_t *account)
{
    return account->account_name;
}

const char *management_account_display_remark(const management_account_t *account)
{
    return account->remark;
}

bool management_card_layout_read(unsigned account, bool stacked, card_layout_t *out)
{
    assert(account == 0 && !stacked);
    *out = memory_layout;
    return true;
}

bool query_card_for_account(unsigned account, const char *expected_id, card_data_t *out, uint32_t timeout_ms)
{
    (void)timeout_ms;
    int match = strcmp(expected_id, memory_account.id);
    assert(account == 0 && match == 0);
    if (memory_response_ready)
    {
        *out = memory_response;
    }
    return memory_response_ready;
}

static int memory_alloc_hook(int operation, void *data, size_t bytes, int block_type,
                             long request, const unsigned char *file, int line)
{
    (void)data;
    (void)request;
    (void)file;
    (void)line;
    if (operation == _HOOK_ALLOC && block_type == _NORMAL_BLOCK &&
        (memory_failure_size == SIZE_MAX || bytes == memory_failure_size))
    {
        memory_failures++;
        return 0;
    }
    return 1;
}

static void collect_home_memory(aqm_snapshot_t *snapshot, int64_t wall_time, size_t fail_size)
{
    management_home_order_t order = {0};
    management_account_t account[1] = {0};
    memory_failure_size = fail_size;
    memory_failures = 0;
    _CRT_ALLOC_HOOK previous = _CrtSetAllocHook(memory_alloc_hook);
    bool collected = aqm_home_collect(snapshot, account, &order, false, wall_time, 0);
    _CRT_ALLOC_HOOK removed = _CrtSetAllocHook(previous);
    assert(removed == memory_alloc_hook && collected);
    assert((memory_failures != 0) == (fail_size != 0));
    aqm_ui_update(snapshot);
}

static void exercise_home_memory(void)
{
    aqm_snapshot_t snapshot = {.home_cards = aqm_home_cards_create(1)};
    assert(snapshot.home_cards);
    memory_account = (management_account_t){.present = true, .enabled = true,
        .id = "original", .provider = "openai", .account_name = "First account"};
    memory_response = (card_data_t){.valid = true, .metric_count = 1, .remaining_percent = -1,
        .metrics = {{.tag = "quota", .value = "41", .available = true, .remaining_percent = -1}}};
    memory_response_ready = true;
    memory_layout = (card_layout_t){.valid = true, .schema_version = AQM_CARD_DEVICE_SCHEMA_VERSION,
        .width = AQM_CARD_NARROW_WIDTH, .height = AQM_CARD_NARROW_HEIGHT, .count = 1,
        .widgets = {{.x = 8, .y = 12, .width = 100, .height = 24, .font = 14, .type = CARD_VALUE,
            .binding = CARD_AMOUNT, .visible = true, .metric_tag = "quota"}}};

    aqm_ui_set_vertical(false);
    const int64_t wall_time = 1800000000;
    const size_t two_metrics = 2 * sizeof(card_metric_t);
    collect_home_memory(&snapshot, wall_time, 0);
    aqm_ui_show_account(0, false);
    lv_obj_t *control = aqm_ui_find_control("card_a");
    bool old_reading = label_contains(control, "41");
    assert(old_reading);

    memory_response.metric_count = 2;
    memory_response.metrics[0] = (card_metric_t){.tag = "quota", .value = "73", .available = true,
        .remaining_percent = -1};
    memory_response.metrics[1] = (card_metric_t){.tag = "other", .value = "12", .available = true,
        .remaining_percent = -1};
    collect_home_memory(&snapshot, wall_time + 60, two_metrics);
    aqm_card_view_t view;
    bool visible = aqm_ui_card_view(0, &view);
    assert(visible && view.data->metric_count == 1 && view.data->now == wall_time + 60);
    int stale_caption = strcmp(view.data->caption, "STALE / DISPLAY_NO_MEMORY");
    assert(stale_caption == 0);
    control = aqm_ui_find_control("card_a");
    bool stale = label_contains(control, "额度已过期");
    old_reading = label_contains(control, "41");
    assert(stale && old_reading);

    memory_response_ready = false;
    collect_home_memory(&snapshot, wall_time + 120, 0);
    control = aqm_ui_find_control("card_a");
    stale = label_contains(control, "额度已过期");
    assert(stale);
    memory_response_ready = true;
    collect_home_memory(&snapshot, wall_time + 180, 0);
    control = aqm_ui_find_control("card_a");
    stale = label_contains(control, "额度已过期");
    bool new_reading = label_contains(control, "73");
    assert(!stale && new_reading);

    memory_account = (management_account_t){.present = true, .enabled = true,
        .id = "replacement", .provider = "openai", .account_name = "Second account"};
    memory_response.metrics[0] = (card_metric_t){.tag = "quota", .value = "19", .available = true,
        .remaining_percent = -1};
    collect_home_memory(&snapshot, wall_time + 240, two_metrics);
    visible = aqm_ui_card_view(0, &view);
    assert(visible && !view.data->valid && view.data->metric_count == 0);
    int new_id = strcmp(view.data->id, "replacement");
    assert(new_id == 0);
    control = aqm_ui_find_control("card_a");
    bool unavailable = label_contains(control, "内存不足，额度未加载");
    new_reading = label_contains(control, "73");
    assert(unavailable && !new_reading);

    aqm_home_cards_clear(snapshot.home_cards, 0, false);
    collect_home_memory(&snapshot, wall_time + 300, SIZE_MAX);
    visible = aqm_ui_card_view(0, &view);
    control = aqm_ui_find_control("card_a");
    unavailable = label_contains(control, "内存不足，额度未加载");
    assert(!visible && unavailable);

    collect_home_memory(&snapshot, wall_time + 360, 0);
    control = aqm_ui_find_control("card_a");
    unavailable = label_contains(control, "内存不足，额度未加载");
    new_reading = label_contains(control, "19");
    assert(!unavailable && new_reading);

    aqm_ui_update(&data);
    aqm_home_cards_destroy(snapshot.home_cards);
    puts("PASS: quota allocation failures mark old readings stale, protect replacement accounts, and recover after retry");
}
#endif

int main(void)
{
 setvbuf(stdout,NULL,_IONBF,0);
#ifdef _WIN32
 _set_error_mode(_OUT_TO_STDERR);
 _set_abort_behavior(0,_WRITE_ABORT_MSG|_CALL_REPORTFAULT);
#endif
 lv_init();lv_display_t *display=lv_display_create(400,300);
 lv_display_set_color_format(display,LV_COLOR_FORMAT_I1);
 lv_display_set_buffers(display,draw,NULL,sizeof(draw),LV_DISPLAY_RENDER_MODE_DIRECT);lv_display_set_flush_cb(display,flush);
 lv_timer_set_period(lv_display_get_refr_timer(display), 16);
 lv_indev_t *input=lv_indev_create();lv_indev_set_type(input,LV_INDEV_TYPE_POINTER);lv_indev_set_read_cb(input,read_pointer);
 empty();publish_fixture();aqm_ui_init(&data,request,NULL);save("home-empty");
 unsigned idle_frames=flush_count;for(unsigned i=0;i<30;i++){data.display_frames++;data.bus_touch++;update_fixture();service(5);}assert(flush_count==idle_frames);
 cancel_contact();
 aqm_page_t page = aqm_ui_page();
 assert(page == AQM_HOME);
 unsigned previous = requests;
 swipe_card(-65, 0, false);
 page = aqm_ui_page();
 assert(page == AQM_HOME && requests == previous);
 click("card_a");
 page = aqm_ui_page();
 assert(page == AQM_HOME && requests == previous + 1 && last_command == AQM_REFRESH && last_provider == 2);
 previous = requests;
 swipe_card(65, 0, false);
 page = aqm_ui_page();
 assert(page == AQM_HOME && requests == previous);
 swipe_card(-20, 0, false);
 swipe_card(-50, 72, false);
 swipe_card(-65, 0, true);
 assert(requests == previous);
 click("card_a");
 page = aqm_ui_page();
 assert(page == AQM_HOME && requests == previous + 1 && last_provider == 0);
 point.x = 90;
 point.y = 100;
 down = true;
 service(55);
 down = false;
 service(7);
 assert(requests == previous + 1);
 lv_obj_t *old_tab = aqm_ui_find_control("tab_wifi");
 assert(!old_tab);
 click("tab_settings");
 page = aqm_ui_page();
 assert(page == AQM_SETTINGS);
 click("network");
 page = aqm_ui_page();
 assert(page == AQM_WIFI);
 exercise_proxy_controls();
 save("wifi-unavailable");
 click("setup");assert(aqm_ui_page()==AQM_DIALOG&&last_command==AQM_START_SETUP);save("wifi-unavailable-dialog");
 click("cancel");assert(aqm_ui_page()==AQM_WIFI);
 click("back");assert(aqm_ui_page()==AQM_SETTINGS);save("settings");
 click("display");assert(aqm_ui_page()==AQM_DISPLAY);save("display-layout");
 click("stack");assert(aqm_ui_vertical());aqm_ui_open(AQM_DISPLAY);click("side");aqm_ui_open(AQM_SETTINGS);click("display");click("back");assert(aqm_ui_page()==AQM_SETTINGS);
 click("device");assert(aqm_ui_page()==AQM_INFO);save("device-info");assert(!aqm_ui_find_control("upgrade"));click("storage");save("device-storage");exercise_storage_snapshot();exercise_sd_controls();click("back");click("diagnostics");assert(aqm_ui_page()==AQM_DIAGNOSTICS);save("device-diagnostics");click("back");assert(aqm_ui_page()==AQM_INFO);click("back");assert(aqm_ui_page()==AQM_SETTINGS);
 exercise_touch_firmware();
 click("power");
 save("power");
 exercise_power_history();
 assert(data.touch_sleep_seconds == 0);
 static const char *sleep_ids[] = {"touch_30s", "touch_2min", "touch_10min", "touch_never"};
 static const unsigned sleep_seconds[] = {30, 120, 600, 0};
 for (unsigned i = 0; i < 4; i++)
 {
     previous = requests;
     click(sleep_ids[i]);
     assert(requests == previous + 1 && last_command == AQM_SAVE_TOUCH_SLEEP);
     assert(last_provider == sleep_seconds[i]);
     data.touch_sleep_seconds = (uint16_t)last_provider;
     update_fixture();
     if (i == 0)
     {
         save("power-touch-30s");
     }
 }
 aqm_ui_key(AQM_LEFT);
 aqm_ui_key(AQM_SELECT);
 aqm_ui_process();
 assert(last_command == AQM_SAVE_TOUCH_SLEEP && last_provider == 600);
 puts("PASS: power page default, all four touch idle choices and key selection");
 click("shutdown");assert(aqm_ui_page()==AQM_DIALOG);previous=requests;aqm_ui_key(AQM_SELECT);aqm_ui_process();assert(requests==previous&&aqm_ui_page()==AQM_POWER);
 click("shutdown");save("power-confirm");click("confirm");assert(last_command==AQM_SHUTDOWN);
 exercise_power_confirmation();
 exercise_low_battery();
 aqm_ui_open(AQM_HOME);click("tab_settings");aqm_ui_key(AQM_RIGHT);aqm_ui_key(AQM_RIGHT);aqm_ui_key(AQM_RIGHT);aqm_ui_key(AQM_SELECT);aqm_ui_process();assert(aqm_ui_page()==AQM_AUDIO);
 aqm_ui_key(AQM_POWER_LONG);aqm_ui_process();aqm_ui_key(AQM_SELECT);aqm_ui_process();assert(aqm_ui_page()==AQM_AUDIO);
 data.power_busy=true;update_fixture();previous=requests;click("tone");assert(requests==previous);data.power_busy=false;update_fixture();
 data.demo=true;data.battery_mv=3970;data.vbus_mv=5000;data.charging=true;snprintf(data.device_id,sizeof(data.device_id),"AQM-123456ABCDEF");data.usb_present=true;data.touch_online=true;data.wifi_status=AQM_WIFI_CONNECTED;data.wifi_rssi_valid=true;data.wifi_rssi=-55;
 fixture_providers[0].valid=true;snprintf(fixture_providers[0].value,24,"28.60");snprintf(fixture_providers[0].unit,32,"CNY 可用余额");snprintf(fixture_providers[0].caption,64,"余额正常 · 示例账户");snprintf(fixture_providers[0].updated,40,"更新于 09:41 · 演示数据");
 fixture_providers[1].valid=true;snprintf(fixture_providers[1].value,24,"72%%");snprintf(fixture_providers[1].unit,32,"5H 剩余额度");fixture_providers[1].remaining_percent=72;
 update_fixture();aqm_ui_open(AQM_DISPLAY);click("side");aqm_ui_open(AQM_HOME);save("home-demo");click("card_a");assert(aqm_ui_page()==AQM_HOME);save("home-query");
 exercise_online_standby(lv_display_get_default());
 exercise_retained_oauth_cards();
 exercise_header_status();
 exercise_header_pages();
 data.wifi_rssi=-80;update_fixture();save("home-weak-wifi");
 data.wifi_link_issue=true;update_fixture();save("home-wifi-issue");
 data.usb_present=false;data.wifi_link_issue=false;data.wifi_rssi_valid=false;data.wifi_status=AQM_WIFI_UNCONFIGURED;update_fixture();
 aqm_ui_open(AQM_WIFI);save("wifi-setup");data.wifi_status=AQM_WIFI_SETUP;data.portal_active=true;snprintf(data.ap_password,sizeof(data.ap_password),"ESP01234");snprintf(data.ap_ssid,40,"AQM-SETUP-DEMO");snprintf(data.setup_url,80,"http://192.168.4.1");update_fixture();click("setup");assert(aqm_ui_page()==AQM_WIFI_GUIDE);save("wifi-phone-guide");
 data.wifi_status=AQM_WIFI_CONNECTED;data.wifi_saved=true;snprintf(data.ssid,40,"Studio-2.4G");snprintf(data.ip,48,"192.168.1.86");update_fixture();assert(aqm_ui_page()==AQM_WIFI);save("wifi-connected-demo");
 data.wifi_saved=false;update_fixture();save("wifi-pending-save-demo");
 data.wifi_saved=true;update_fixture();
 previous=requests;click("setup");assert(aqm_ui_page()==AQM_WIFI_GUIDE&&requests==previous+1&&last_command==AQM_START_SETUP);
 data.portal_active=false;data.ap_password[0]=0;update_fixture();assert(aqm_ui_page()==AQM_WIFI);
 unsigned gen=aqm_ui_generation();data.portal_active=true;snprintf(data.ap_password,sizeof(data.ap_password),"ESP56789");update_fixture();assert(aqm_ui_generation()!=gen);
 data.wifi_status=AQM_WIFI_CONNECTING;data.portal_active=false;update_fixture();previous=requests;click("setup");assert(requests==previous);save("wifi-connecting-demo");
 data.wifi_status=AQM_WIFI_ERROR;snprintf(data.wifi_error,96,"密码不正确，请重新配置");update_fixture();save("wifi-error-demo");
 data.battery_mv=3970;data.vbus_mv=5000;data.charging=true;data.boot_from_deep_sleep=true;data.boot_from_power_key=true;data.light_sleep_enabled=true;data.light_sleep_count=248;data.light_sleep_seconds=186;update_fixture();aqm_ui_open(AQM_SETTINGS);save("settings-demo");click("power");save("power-demo");click("back");click("device");save("device-info-demo");click("diagnostics");save("device-diagnostics-demo");
 unsigned diagnostics_invalidations = 0;
 lv_display_t *diagnostics_display = lv_display_get_default();
 lv_display_add_event_cb(diagnostics_display, count_invalidations, LV_EVENT_INVALIDATE_AREA, &diagnostics_invalidations);
 data.raw_x++;
 update_fixture();
 assert(diagnostics_invalidations == 0);
 lv_display_remove_event_cb_with_user_data(diagnostics_display, count_invalidations, &diagnostics_invalidations);
 data.boot_from_power_key = false;
 update_fixture();
 save("device-diagnostics-other-wake");
 data.boot_from_deep_sleep = false;
 data.light_sleep_enabled = false;
 data.online_standby = false;
 data.light_sleep_usb_blocked = false;
 update_fixture();
 save("device-diagnostics-active-history");
 lv_obj_t *diagnostics_screen = lv_screen_active();
 bool history_visible = label_contains(diagnostics_screen, "248次 / 186秒  交互");
 assert(history_visible);
 data.light_sleep_usb_blocked = true;
 update_fixture();
 save("device-diagnostics-usb-history");
 history_visible = label_contains(diagnostics_screen, "248次 / 186秒  USB保时钟");
 assert(history_visible);
 data.light_sleep_usb_blocked = false;
 data.light_sleep_enabled = true;
 update_fixture();
 history_visible = label_contains(diagnostics_screen, "248次 / 186秒  允许");
 assert(history_visible);
 save("device-diagnostics-normal-boot");
 data.boot_from_deep_sleep = true;
 data.boot_from_power_key = true;
 data.light_sleep_enabled = true;
 update_fixture();

 for(int pass=0;pass<8;pass++)for(int p=AQM_HOME;p<AQM_DIALOG;p++){aqm_ui_open((aqm_page_t)p);assert(aqm_ui_validate_layout());service(2);}
 puts("PASS: native pointer navigation, history/focus, cancel-default, unavailable WiFi, busy gate, swipe/cancel, connecting-state repeat prevention, bounds/hit-target overlap, idle telemetry causes no redraw, repeated screen rebuild");
 aqm_ui_open(AQM_DISPLAY);click("side");aqm_ui_open(AQM_HOME);
 fixture_layouts[0]=(card_layout_t){.valid=true,.revision=1,.schema_version=3,.width=186,.height=211,.count=2};
 fixture_layouts[0].widgets[0]=(card_widget_t){.visible=true,.x=8,.y=8,.width=160,.height=28,.font=24,.type=CARD_TEXT,.binding=CARD_NAME};
 fixture_layouts[0].widgets[1]=(card_widget_t){.visible=true,.x=8,.y=46,.width=160,.height=48,.font=40,.type=CARD_VALUE,.binding=CARD_AMOUNT,.metric_tag="quota"};
 fixture_providers[0].metric_count = 1;
 fixture_providers[0].metrics[0] = (card_metric_t){.tag="quota", .value="28.60", .available=true};
 gen=aqm_ui_generation();update_fixture();assert(aqm_ui_generation()!=gen);save("home-custom-card");
 unsigned idle_phase = compare_card_pixels(false);
 assert(idle_phase == 0);
 fixture_providers[0].status_icon = CARD_STATUS_ICON_LEFT;
 snprintf(fixture_providers[0].caption, sizeof(fixture_providers[0].caption), "QUERY_RUNNING");
 auto_present = false;
 update_fixture();
 unsigned first_phase = compare_card_pixels(true);
 uint32_t spinner_start = lv_tick_get();
 for (unsigned frame = 1; frame <= AQM_CARD_STATUS_PHASE_COUNT; frame++)
 {
   lv_tick_inc(frame % 2 ? 62 : 63);
   aqm_ui_process();
   unsigned before = compare_card_pixels(true);
   assert(before == (first_phase + frame - 1) % AQM_CARD_STATUS_PHASE_COUNT);
   present_frame();
   unsigned after = compare_card_pixels(true);
   assert(after == (first_phase + frame) % AQM_CARD_STATUS_PHASE_COUNT);
 }
 uint32_t spinner_end = lv_tick_get();
 assert(spinner_end - spinner_start == 750);
 fixture_providers[0].status_icon = CARD_STATUS_ICON_NONE;
 fixture_providers[0].caption[0] = '\0';
 update_fixture();
 auto_present = true;
 puts("PASS: spinner advances at 16 Hz (12 phases per 750 ms), matches captured pixels and stays still between completions");
 gen=aqm_ui_generation();snprintf(fixture_providers[0].value,24,"19.80");update_fixture();assert(aqm_ui_generation()==gen);service(3);
 fixture_layouts[0].revision=2;fixture_layouts[0].widgets[1].y=68;update_fixture();assert(aqm_ui_generation()!=gen);save("home-custom-card-moved");
 aqm_ui_open(AQM_DISPLAY);click("stack");aqm_ui_open(AQM_HOME);save("home-custom-size-fallback");
 puts("PASS custom cards: live layout rebuild, data-only refresh, size mismatch fallback");
 data.account_count=7;const unsigned map[]={15,2,9,1,12,5,8};
 for(unsigned i=0;i<7;i++)
 {
  data.account_slots[i]=map[i];
  fixture_layouts[map[i]]=(card_layout_t){.valid=true,.revision=1,.schema_version=3,
   .width=AQM_CARD_NARROW_WIDTH,.height=AQM_CARD_NARROW_HEIGHT};
 }
 update_fixture();aqm_ui_show_account(15,false);
 aqm_ui_set_home_page_listener(record_home_page);
 assert(notified_home_page == 0 && home_page_notifications == 1);
 unsigned account;const card_data_t *card;uint32_t revision;
 assert(aqm_ui_visible_card(0,&account,&card,&revision)&&account==15);
 click("next");assert(aqm_ui_home_moving()&&!aqm_ui_visible_card(0,&account,&card,&revision));
 assert(notified_home_page == 0 && home_page_notifications == 1);
 service(55);assert(aqm_ui_visible_card(0,&account,&card,&revision)&&account==9);
 assert(notified_home_page == 1 && home_page_notifications == 2);
 static uint8_t second_page[sizeof(pixels)];
 memcpy(second_page, pixels, sizeof(pixels));
 uint32_t page_generation = aqm_ui_generation();
 const char *query_states[] = {"QUERY_QUEUED", "QUERY_RUNNING", "ok"};
 for (unsigned stage = 0; stage < 3; stage++)
 {
     snprintf(fixture_providers[15].caption, sizeof(fixture_providers[15].caption), "%s", query_states[stage]);
     snprintf(fixture_providers[15].value, sizeof(fixture_providers[15].value), "%u", 32 + stage);
     update_fixture();
     service(8);
     bool left_visible = aqm_ui_visible_card(0, &account, &card, &revision);
     assert(left_visible && account == 9);
     bool right_visible = aqm_ui_visible_card(1, &account, &card, &revision);
     assert(right_visible && account == 1);
     uint32_t current_generation = aqm_ui_generation();
     int card_pixels = memcmp(second_page + 50 * 54, pixels + 50 * 54, 50 * 196);
     assert(current_generation == page_generation && card_pixels == 0);
 }
 puts("PASS: background query queued/running/success preserves the visible accounts and their pixels");
 exercise_key_steps(15);
 unsigned before_reorder = home_page_notifications;
 data.account_slots[0] = 2;
 data.account_slots[1] = 15;
 update_fixture();
 assert(home_page_notifications == before_reorder + 1 && notified_home_page == 0);
 bool reordered_visible = aqm_ui_visible_card(0, &account, &card, &revision);
 assert(reordered_visible && account == 2);
 aqm_ui_show_account(8, false);
 assert(notified_home_page == 3);
 data.account_count = 3;
 update_fixture();
 assert(notified_home_page == 1);
 data.account_count = 7;
 for (unsigned i = 0; i < 7; i++)
 {
  data.account_slots[i] = map[i];
 }
 update_fixture();
 aqm_ui_show_account(15, false);
 assert(notified_home_page == 0);
 fixture_providers[9].status_icon = CARD_STATUS_ICON_LEFT;
 snprintf(fixture_providers[9].caption, sizeof(fixture_providers[9].caption), "QUERY_RUNNING");
 update_fixture();
 bool hidden_spinner_scheduled = aqm_ui_home_animating();
 assert(!hidden_spinner_scheduled);
 fixture_providers[9].status_icon = CARD_STATUS_ICON_NONE;
 fixture_providers[9].caption[0] = '\0';
 update_fixture();
 aqm_ui_show_account(8,false);assert(aqm_ui_visible_card(0,&account,&card,&revision)&&account==8);
 assert(!aqm_ui_visible_card(1,&account,&card,&revision));click("next");service(55);assert(aqm_ui_visible_card(0,&account,&card,&revision)&&account==15);
 aqm_ui_open(AQM_DISPLAY);click("side");assert(!saved_vertical&&!aqm_ui_vertical());
 settings_fail=true;click("stack");assert(!saved_vertical&&!aqm_ui_vertical()&&aqm_ui_page()==AQM_DIALOG);settings_fail=false;
 click("cancel");click("stack");assert(saved_vertical&&aqm_ui_vertical());
 unsigned setting_requests=requests;aqm_ui_show_account(15,false);assert(!aqm_ui_vertical()&&saved_vertical&&requests==setting_requests);
 aqm_ui_set_vertical(saved_vertical);assert(aqm_ui_vertical()&&requests==setting_requests);
 puts("PASS display settings: explicit save requests, failure preserves direction, temporary card.show and restoration never save");
 exercise_wide_layouts();
 exercise_dense_pages();
 exercise_full_account_limit();
 data.account_count=0;update_fixture();assert(!aqm_ui_visible_card(0,&account,&card,&revision));assert(!aqm_ui_find_control("card_a"));
 puts("PASS accounts: sparse stable slots, dynamic four-page navigation, odd final page, wrap, empty registry");
 assert(partial_count > 0);
 puts("PASS: unified swipe, arrow and hardware-key transitions, retained I1 surface receives dirty areas");
 exercise_codex_card_conditions();
 exercise_status_title_updates(display);
#if defined(_MSC_VER) && defined(_DEBUG)
  exercise_home_memory();
#endif
 aqm_home_cards_destroy(data.home_cards);
 lv_deinit();return 0;
}
