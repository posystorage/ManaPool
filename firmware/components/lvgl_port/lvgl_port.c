#include "lvgl_port.h"
#include "board.h"

#include "aqm_ui.h"
#include "card_capture.h"
#include "display_st7305.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "lvgl.h"
#include "lvgl_psram.h"
#include "power_control.h"
#include "ui.h"
#include "ui_events.h"
#include <stdatomic.h>
#include <string.h>
extern uint32_t ui_preview_job(unsigned id);

static const char *TAG = "lvgl_port";
#define LVGL_I1_PALETTE_BYTES (2U * sizeof(lv_color32_t))
#define LVGL_I1_IMAGE_BYTES (LVGL_I1_PALETTE_BYTES + ST7305_FRAMEBUFFER_SIZE)
#define HOME_ROWS (AQM_CARD_NARROW_HEIGHT + 2 * AQM_CARD_BORDER)
#define HOME_STRIDE (ST7305_WIDTH / 8)
#define HOME_BYTES (HOME_ROWS * HOME_STRIDE)
#define HOME_DRAW_BYTES (LVGL_I1_PALETTE_BYTES + HOME_BYTES)
#define DIRTY_REGION_CAPACITY 32U

typedef struct
{
  lv_draw_buf_t draw;
  unsigned page;
  uint32_t revision;
  uint32_t used;
  bool valid;
} home_bitmap_t;

typedef struct
{
  SemaphoreHandle_t ready;
  esp_err_t result;
} lvgl_startup_t;

static lv_display_t *s_display;
static uint8_t *s_draw_buf;
static void *s_object_pool;
static bool s_initialized;
static st7305_region_t s_dirty[DIRTY_REGION_CAPACITY];
static unsigned s_dirty_count;
static bool s_repaint_requested;
static bool s_frame_pending;
static bool s_frame_paced;
static uint32_t s_submitted_request;
static uint32_t s_submitted_epoch;
static uint32_t s_render_us;
static uint32_t s_paint_pixels;
static bool s_bitmap_frame;
static int64_t s_retry_publish_at;
static _Atomic(uint32_t) s_completed_request;
static _Atomic(uint32_t) s_failed_request;
static _Atomic(TaskHandle_t) s_lvgl_task;
static _Atomic(bool) s_display_running;
static home_bitmap_t s_home_neighbors[2];
static lv_draw_buf_t s_home_current;
static uint32_t s_bitmap_use;
static uint32_t s_visible_generation;
static int64_t s_warm_retry_at;
static bool s_visible_home;
static bool s_bitmap_active;
static bool s_bitmap_pending;
static bool s_bitmap_final;
static int s_bitmap_offset;
static const uint8_t *s_bitmap_target;
static lv_obj_t *s_bitmap_track;

void *aqm_lvgl_object_pool(size_t size)
{
  (void)size;
  return s_object_pool;
}
static struct
{
  bool valid;
  unsigned account;
  uint32_t revision;
  uint32_t job;
  uint32_t generation;
  int64_t time_us;
  char caption[sizeof(((card_data_t *)0)->caption)];
} s_last_capture[2];

static uint32_t tick_ms(void) {
  return (uint32_t)(esp_timer_get_time() / 1000);
}

static void capture_visible_cards(const uint8_t *pixels)
{
  uint32_t generation = aqm_ui_generation();
  int64_t now = esp_timer_get_time();
  for (unsigned slot = 0; slot < 2; slot++)
  {
    aqm_card_view_t view;
    bool visible = aqm_ui_card_view(slot, &view);
    if (!visible)
    {
      s_last_capture[slot].valid = false;
      continue;
    }
    uint32_t job = ui_preview_job(view.account);
    int same_caption = strcmp(s_last_capture[slot].caption, view.data->caption);
    if (s_last_capture[slot].valid && s_last_capture[slot].account == view.account &&
        s_last_capture[slot].revision == view.revision && s_last_capture[slot].job == job &&
        s_last_capture[slot].generation == generation && same_caption == 0 &&
        now - s_last_capture[slot].time_us < 400000)
    {
      continue;
    }
    card_capture_publish(view.account, pixels, ST7305_WIDTH / 8, view.x, view.y,
                         view.width, view.height, view.data, view.revision, job);
    s_last_capture[slot].valid = true;
    s_last_capture[slot].account = view.account;
    s_last_capture[slot].revision = view.revision;
    s_last_capture[slot].job = job;
    s_last_capture[slot].generation = generation;
    s_last_capture[slot].time_us = now;
    memcpy(s_last_capture[slot].caption, view.data->caption, sizeof(s_last_capture[slot].caption));
  }
}

static int64_t s_render_start;

static void lvgl_render_start(lv_event_t *event)
{
  (void)event;
  s_render_start = esp_timer_get_time();
  s_paint_pixels = 0;
}

static void lvgl_repaint_requested(lv_event_t *event)
{
  (void)event;
  s_repaint_requested = true;
}

static void frame_complete(uint32_t request, bool success)
{
  if (success)
  {
    atomic_store(&s_completed_request, request);
  }
  else
  {
    atomic_store(&s_failed_request, request);
  }
  TaskHandle_t task = atomic_load(&s_lvgl_task);
  if (task)
  {
    xTaskNotifyGive(task);
  }
}

static void submit_dirty_pixels(const uint8_t *pixels)
{
  bool paced = aqm_ui_home_animating();
  uint32_t epoch = aqm_ui_frame_epoch();
  uint32_t request;
  const st7305_render_t render = {s_render_us, epoch, s_paint_pixels, s_bitmap_frame, paced};
  esp_err_t ret = st7305_submit_i1_regions(pixels, ST7305_WIDTH / 8, s_dirty, s_dirty_count, &render, &request);
  if (ret == ESP_OK)
  {
    s_dirty_count = 0;
    s_frame_pending = true;
    s_frame_paced = paced;
    s_submitted_request = request;
    s_submitted_epoch = epoch;
    capture_visible_cards(pixels);
  }
  else
  {
    int64_t now = esp_timer_get_time();
    s_retry_publish_at = now + 75000;
    const char *error = esp_err_to_name(ret);
    ESP_LOGW(TAG, "submit failed: %s", error);
  }
}

static void mark_dirty(const lv_area_t *area)
{
  const st7305_region_t region = {area->x1, area->y1, area->x2, area->y2};
  for (unsigned index = 0; index < s_dirty_count; index++)
  {
    const st7305_region_t *existing = &s_dirty[index];
    if (existing->x1 <= region.x1 && existing->y1 <= region.y1 &&
        existing->x2 >= region.x2 && existing->y2 >= region.y2)
    {
      return;
    }
  }
  if (s_dirty_count == DIRTY_REGION_CAPACITY)
  {
    /* Preserve changes if a retry or the final bitmap adds to all LVGL regions. */
    s_dirty[0] = (st7305_region_t){0, 0, ST7305_WIDTH - 1, ST7305_HEIGHT - 1};
    s_dirty_count = 1;
    return;
  }
  s_dirty[s_dirty_count++] = region;
}

static uint8_t *home_pixels(void)
{
  return s_draw_buf + LVGL_I1_PALETTE_BYTES + AQM_CARD_HOME_TOP * HOME_STRIDE;
}

static home_bitmap_t *find_home_bitmap(unsigned page, uint32_t revision)
{
  for (unsigned index = 0; index < 2; index++)
  {
    home_bitmap_t *entry = &s_home_neighbors[index];
    if (entry->valid && entry->page == page && entry->revision == revision)
    {
      return entry;
    }
  }
  return NULL;
}

static bool snapshot_home(lv_obj_t *panel, lv_draw_buf_t *draw, bool prewarm)
{
  uint32_t start = (uint32_t)esp_timer_get_time();
  lv_result_t result = lv_snapshot_take_to_draw_buf(panel, LV_COLOR_FORMAT_I1, draw);
  uint32_t end = (uint32_t)esp_timer_get_time();
  st7305_trace_span(ST7305_TRACE_SNAPSHOT, start, end, prewarm);
  return result == LV_RESULT_OK && draw->header.w == ST7305_WIDTH &&
         draw->header.h == HOME_ROWS && draw->header.stride == HOME_STRIDE;
}

static home_bitmap_t *cache_home_bitmap(lv_obj_t *panel, unsigned page, uint32_t revision, bool prewarm)
{
  home_bitmap_t *entry = find_home_bitmap(page, revision);
  if (!entry && panel)
  {
    home_bitmap_t *first = &s_home_neighbors[0];
    home_bitmap_t *second = &s_home_neighbors[1];
    entry = !first->valid || (second->valid && first->used <= second->used) ? first : second;
    entry->valid = snapshot_home(panel, &entry->draw, prewarm);
    if (!entry->valid)
    {
      return NULL;
    }
    entry->page = page;
    entry->revision = revision;
  }
  if (entry)
  {
    entry->used = ++s_bitmap_use;
  }
  return entry;
}

static void warm_home_bitmap(void)
{
  int64_t now = esp_timer_get_time();
  if (now < s_warm_retry_at)
  {
    return;
  }
  static const int directions[] = {1, -1};
  for (unsigned index = 0; index < 2; index++)
  {
    unsigned page = AQM_ACCOUNT_MAX;
    uint32_t revision = 0;
    lv_obj_t *panel = aqm_ui_home_bitmap_neighbor(directions[index], false, &page, &revision);
    if (page == AQM_ACCOUNT_MAX)
    {
      return;
    }
    home_bitmap_t *entry = find_home_bitmap(page, revision);
    if (!entry)
    {
      if (!panel)
      {
        panel = aqm_ui_home_bitmap_neighbor(directions[index], true, &page, &revision);
      }
      home_bitmap_t *warmed = cache_home_bitmap(panel, page, revision, true);
      uint32_t end = (uint32_t)esp_timer_get_time();
      st7305_trace_span(ST7305_TRACE_PREWARM, (uint32_t)now, end, page);
      if (!warmed)
      {
        s_warm_retry_at = now + 500000;
      }
      return;
    }
  }
}

static bool present_home_bitmap(lv_obj_t *current, lv_obj_t *neighbor, unsigned page,
                                uint32_t revision, int offset, bool final)
{
  lv_obj_t *track = aqm_ui_home_bitmap_track();
  if (!s_bitmap_active || track != s_bitmap_track)
  {
    uint32_t generation = aqm_ui_generation();
    if (s_visible_home && s_visible_generation == generation)
    {
      const uint8_t *pixels = home_pixels();
      memcpy(s_home_current.data + LVGL_I1_PALETTE_BYTES, pixels, HOME_BYTES);
    }
    else
    {
      bool rendered = snapshot_home(current, &s_home_current, false);
      if (!rendered)
      {
        s_bitmap_active = false;
        s_bitmap_pending = false;
        return false;
      }
    }
  }
  const uint8_t *target = NULL;
  if (offset)
  {
    home_bitmap_t *entry = cache_home_bitmap(neighbor, page, revision, false);
    if (!entry)
    {
      s_bitmap_active = false;
      s_bitmap_pending = false;
      return false;
    }
    target = entry->draw.data + LVGL_I1_PALETTE_BYTES;
  }
  s_bitmap_track = track;
  s_bitmap_active = true;
  s_bitmap_pending = true;
  s_bitmap_final = final;
  s_bitmap_offset = offset;
  s_bitmap_target = target;
  return true;
}

static void composite_home_bitmap(void)
{
  uint8_t *output = home_pixels();
  const uint8_t *current = s_home_current.data + LVGL_I1_PALETTE_BYTES;
  int offset = s_bitmap_offset;
  if (!offset || offset <= -ST7305_WIDTH || offset >= ST7305_WIDTH)
  {
    const uint8_t *pixels = offset ? s_bitmap_target : current;
    memcpy(output, pixels, HOME_BYTES);
  }
  else
  {
    const uint8_t *left = offset < 0 ? current : s_bitmap_target;
    const uint8_t *right = offset < 0 ? s_bitmap_target : current;
    unsigned start = offset < 0 ? (unsigned)-offset : (unsigned)(ST7305_WIDTH - offset);
    unsigned skip = start / 8;
    unsigned shift = start % 8;
    unsigned left_bytes = HOME_STRIDE - skip;
    for (unsigned row = 0; row < HOME_ROWS; row++)
    {
      if (!shift)
      {
        memcpy(output, left + skip, left_bytes);
        memcpy(output + left_bytes, right, skip);
      }
      else
      {
        uint8_t joined[2 * HOME_STRIDE];
        memcpy(joined, left, HOME_STRIDE);
        memcpy(joined + HOME_STRIDE, right, HOME_STRIDE);
        const uint8_t *window = joined + skip;
        for (unsigned i = 0; i < HOME_STRIDE; i++)
        {
          output[i] = (uint8_t)((window[i] << shift) | (window[i + 1] >> (8 - shift)));
        }
      }
      left += HOME_STRIDE;
      right += HOME_STRIDE;
      output += HOME_STRIDE;
    }
  }
  const lv_area_t area = {0, AQM_CARD_HOME_TOP, ST7305_WIDTH - 1, AQM_CARD_HOME_TOP + HOME_ROWS - 1};
  mark_dirty(&area);
}

static void lvgl_flush_cb(lv_display_t *display, const lv_area_t *area,
                          uint8_t *px_map)
{
  (void)px_map;
  mark_dirty(area);
  int32_t area_pixels = lv_area_get_size(area);
  s_paint_pixels += (uint32_t)area_pixels;
  bool last = lv_display_flush_is_last(display);
  if (last)
  {
    int64_t now = esp_timer_get_time();
    s_render_us = (uint32_t)(now - s_render_start);
    st7305_trace_span(ST7305_TRACE_PAINT, (uint32_t)s_render_start, (uint32_t)now, s_paint_pixels);
  }
  lv_display_flush_ready(display);
}

static bool wait_for_pending_frame(void)
{
  if (!s_frame_pending)
  {
    return false;
  }
  uint32_t completed = atomic_load(&s_completed_request);
  uint32_t failed = atomic_load(&s_failed_request);
  if ((int32_t)(failed - s_submitted_request) >= 0)
  {
    s_frame_pending = false;
    const lv_area_t full = {0, 0, ST7305_WIDTH - 1, ST7305_HEIGHT - 1};
    mark_dirty(&full);
    s_retry_publish_at = esp_timer_get_time() + 1000000;
    return false;
  }
  if ((int32_t)(completed - s_submitted_request) < 0)
  {
    return true;
  }
  s_frame_pending = false;
  uint32_t epoch = aqm_ui_frame_epoch();
  if (s_frame_paced && s_submitted_epoch == epoch)
  {
    aqm_ui_frame_advance();
  }
  return false;
}

static void draw_pending_frame(void)
{
  bool waiting = wait_for_pending_frame();
  if (waiting)
  {
    return;
  }

  aqm_page_t page = aqm_ui_page();
  lv_obj_t *track = aqm_ui_home_bitmap_track();
  bool home_motion = aqm_ui_home_moving();
  if (s_bitmap_active && (page != AQM_HOME || track != s_bitmap_track || (!home_motion && !s_bitmap_final)))
  {
    s_bitmap_active = false;
    s_bitmap_pending = false;
  }
  if (s_bitmap_pending)
  {
    int64_t start = esp_timer_get_time();
    s_paint_pixels = 0;
    if (s_bitmap_final && s_repaint_requested)
    {
      /* Draw pending chrome and the new page number with the card tree out of the render pass. */
      lv_display_enable_invalidation(s_display, false);
      lv_obj_add_flag(track, LV_OBJ_FLAG_HIDDEN);
      lv_display_enable_invalidation(s_display, true);
      s_repaint_requested = false;
      lv_display_refr_timer(NULL);
      lv_display_enable_invalidation(s_display, false);
      lv_obj_remove_flag(track, LV_OBJ_FLAG_HIDDEN);
      lv_obj_update_layout(track);
      lv_display_enable_invalidation(s_display, true);
    }
    composite_home_bitmap();
    int64_t end = esp_timer_get_time();
    s_render_us = (uint32_t)(end - start);
    s_bitmap_frame = true;
    uint32_t epoch = aqm_ui_frame_epoch();
    st7305_trace_span(ST7305_TRACE_PRESENT, (uint32_t)start, (uint32_t)end, epoch);
    s_bitmap_pending = false;
    if (s_bitmap_final)
    {
      s_visible_home = true;
      s_visible_generation = aqm_ui_generation();
      s_bitmap_active = false;
      s_bitmap_final = false;
    }
  }
  else if (s_repaint_requested && !s_bitmap_active)
  {
    s_repaint_requested = false;
    s_bitmap_frame = false;
    /* The port owns the only display. Its periodic LVGL refresh timer was removed. */
    lv_display_refr_timer(NULL);
    s_visible_home = page == AQM_HOME;
    s_visible_generation = aqm_ui_generation();
  }
  if (s_dirty_count)
  {
    int64_t now = esp_timer_get_time();
    if (now >= s_retry_publish_at)
    {
      submit_dirty_pixels(s_draw_buf + LVGL_I1_PALETTE_BYTES);
    }
  }
  if (!s_bitmap_active && !home_motion && !s_repaint_requested && s_visible_home)
  {
    warm_home_bitmap();
  }
}

void lvgl_port_start_frames(void)
{
  atomic_store(&s_display_running, true);
  TaskHandle_t task = atomic_load(&s_lvgl_task);
  if (task)
  {
    xTaskNotifyGive(task);
  }
}

static void lvgl_wake(void)
{
  TaskHandle_t task = atomic_load(&s_lvgl_task);
  if (task)
  {
    xTaskNotifyGive(task);
  }
}

static void lvgl_task(void *arg)
{
  lvgl_startup_t *startup = arg;
  SemaphoreHandle_t ready = startup->ready;
  esp_err_t initialized = ui_init();
  startup->result = initialized;
  if (initialized != ESP_OK)
  {
    xSemaphoreGive(ready);
    vTaskDelete(NULL);
    return;
  }
  aqm_ui_set_home_bitmap_presenter(present_home_bitmap);
  TaskHandle_t task = xTaskGetCurrentTaskHandle();
  atomic_store(&s_lvgl_task, task);
  ui_events_set_wake_handler(lvgl_wake);
  ui_task_ready();
  xSemaphoreGive(ready);
  /* Keep first paint and account collection out of the OTA health-check window. */
  while (!atomic_load(&s_display_running))
  {
    ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
  }
  bool previous_standby = false;
  bool previous_idle_scan = false;
  power_idle_policy_t power_policy = {0};
  while (true)
  {
    unsigned events = ui_events_take();
    bool standby = board_online_standby();
    if (standby != previous_standby)
    {
      previous_standby = standby;
      events |= UI_EVENT_DATA;
    }
    if ((events & UI_EVENT_INPUT) != 0)
    {
      ui_prepare_input();
    }
    ui_tick(events);
    bool idle_scan = ui_lcd_idle_requested(standby);
    bool scan_changed = idle_scan != previous_idle_scan;
    previous_idle_scan = idle_scan;
    bool animating = aqm_ui_home_animating();
    uint32_t delay_ms = 30000;
    if (!standby || animating || events != 0 || scan_changed)
    {
      delay_ms = lv_timer_handler();
    }
    bool current_standby = board_online_standby();
    if (current_standby != standby)
    {
      standby = current_standby;
      ui_events_post(UI_EVENT_DATA);
    }
    uint32_t touch_wait_ms = ui_touch_sleep_update(standby);
    bool background_work = power_control_update_idle(&power_policy, standby);
    draw_pending_frame();
    /* The worker waits for submitted frames, but cannot see an icon still
     * waiting for a previous frame, a bitmap composite or a submit retry. */
    bool paint_waiting = s_repaint_requested || s_bitmap_pending;
    st7305_set_standby(idle_scan && standby && !paint_waiting && s_dirty_count == 0);
    if (!standby)
    {
      if (delay_ms < 5)
      {
        delay_ms = 5;
      }
      if (delay_ms > 10)
      {
        delay_ms = 10;
      }
    }
    else
    {
      /* A paced frame, including a duplicate, notifies on completion. Touch
       * also notifies directly. Leave a bounded watchdog for a lost update. */
      delay_ms = background_work || animating ? 500 : 30000;
      /* A repaint can be raised while composing the final frame, after the
       * last completion notification. Recheck it before the long idle wait. */
      if (idle_scan && paint_waiting && !s_dirty_count)
      {
        delay_ms = 100;
      }
      if (s_dirty_count)
      {
        int64_t now = esp_timer_get_time();
        int64_t remaining = s_retry_publish_at - now;
        if (remaining <= 0)
        {
          delay_ms = 5;
        }
        else if (remaining < (int64_t)delay_ms * 1000)
        {
          delay_ms = (uint32_t)((remaining + 999) / 1000);
        }
      }
    }
    if (touch_wait_ms < delay_ms)
    {
      delay_ms = touch_wait_ms;
    }
    TickType_t delay = pdMS_TO_TICKS(delay_ms);
    ulTaskNotifyTake(pdTRUE, delay);
  }
}

esp_err_t lvgl_port_init(void) {
  if (s_initialized)
    return ESP_OK;
  if (!s_object_pool)
  {
    s_object_pool = heap_caps_aligned_alloc(8, LV_MEM_SIZE, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  }
  if (!s_object_pool)
  {
    return ESP_ERR_NO_MEM;
  }
  lv_init();
  s_draw_buf = heap_caps_aligned_alloc(4, LVGL_I1_IMAGE_BYTES,
                                       MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (s_draw_buf == NULL) {
    s_draw_buf = heap_caps_aligned_alloc(4, LVGL_I1_IMAGE_BYTES,
                                         MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
  }
  if (s_draw_buf == NULL)
  {
    lv_deinit();
    heap_caps_free(s_object_pool);
    s_object_pool = NULL;
    return ESP_ERR_NO_MEM;
  }

  memset(s_draw_buf, 0, LVGL_I1_IMAGE_BYTES);
  lv_color32_t *palette = (lv_color32_t *)s_draw_buf;
  palette[0] = lv_color32_make(0, 0, 0, 0xFF);
  palette[1] = lv_color32_make(0xFF, 0xFF, 0xFF, 0xFF);

  s_display = lv_display_create(ST7305_WIDTH, ST7305_HEIGHT);
  if (s_display == NULL)
  {
    lv_deinit();
    heap_caps_free(s_draw_buf);
    s_draw_buf = NULL;
    heap_caps_free(s_object_pool);
    s_object_pool = NULL;
    return ESP_ERR_NO_MEM;
  }
  lv_display_set_color_format(s_display, LV_COLOR_FORMAT_I1);
  lv_display_set_buffers(s_display, s_draw_buf, NULL, LVGL_I1_IMAGE_BYTES,
                         LV_DISPLAY_RENDER_MODE_DIRECT);
  lv_display_set_flush_cb(s_display, lvgl_flush_cb);
  lv_display_add_event_cb(s_display, lvgl_render_start, LV_EVENT_RENDER_START, NULL);
  lv_display_delete_refr_timer(s_display);
  lv_display_add_event_cb(s_display, lvgl_repaint_requested, LV_EVENT_REFR_REQUEST, NULL);
  s_repaint_requested = true;

  lv_tick_set_cb(tick_ms);
  st7305_set_frame_complete_callback(frame_complete);
  esp_err_t ret;
  lv_draw_buf_t *home_buffers[] = {&s_home_current, &s_home_neighbors[0].draw, &s_home_neighbors[1].draw};
  for (unsigned index = 0; index < sizeof(home_buffers) / sizeof(home_buffers[0]); index++)
  {
    void *memory = heap_caps_aligned_alloc(4, HOME_DRAW_BYTES, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!memory)
    {
      ret = ESP_ERR_NO_MEM;
      goto fail;
    }
    lv_result_t initialized = lv_draw_buf_init(home_buffers[index], ST7305_WIDTH, HOME_ROWS,
        LV_COLOR_FORMAT_I1, HOME_STRIDE, memory, HOME_DRAW_BYTES);
    if (initialized != LV_RESULT_OK)
    {
      heap_caps_free(memory);
      ret = ESP_ERR_INVALID_SIZE;
      goto fail;
    }
    memcpy(memory, s_draw_buf, LVGL_I1_PALETTE_BYTES);
  }
  ret = st7305_start_refresh_task();
  if (ret != ESP_OK)
  {
    goto fail;
  }
  SemaphoreHandle_t ready = xSemaphoreCreateBinary();
  if (!ready)
  {
    ret = ESP_ERR_NO_MEM;
    goto fail;
  }
  lvgl_startup_t startup = {ready, ESP_ERR_INVALID_STATE};
  BaseType_t started = xTaskCreate(lvgl_task, "lvgl", 8192, &startup, 4, NULL);
  if (started != pdPASS)
  {
    vSemaphoreDelete(ready);
    ret = ESP_ERR_NO_MEM;
    goto fail;
  }
  BaseType_t signaled = xSemaphoreTake(ready, portMAX_DELAY);
  vSemaphoreDelete(ready);
  if (signaled != pdTRUE)
  {
    ret = ESP_ERR_TIMEOUT;
    goto fail;
  }
  if (startup.result != ESP_OK)
  {
    ret = startup.result;
    goto fail;
  }
  s_initialized = true;
  ESP_LOGI(TAG, "LVGL 9.4.0 I1 direct rendering initialized with %u KiB object pool in PSRAM",
           (unsigned)(LV_MEM_SIZE / 1024U));
  return ESP_OK;
fail:
  st7305_stop_refresh_task();
  st7305_set_frame_complete_callback(NULL);
  for (unsigned index = 0; index < sizeof(home_buffers) / sizeof(home_buffers[0]); index++)
  {
    heap_caps_free(home_buffers[index]->data);
    memset(home_buffers[index], 0, sizeof(*home_buffers[index]));
  }
  lv_deinit();
  s_display = NULL;
  heap_caps_free(s_draw_buf);
  s_draw_buf = NULL;
  heap_caps_free(s_object_pool);
  s_object_pool = NULL;
  return ret;
}
