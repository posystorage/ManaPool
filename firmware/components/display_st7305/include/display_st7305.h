#pragma once

#include <stdint.h>
#include <stdbool.h>
#include "esp_err.h"

#define ST7305_WIDTH 400
#define ST7305_HEIGHT 300
#define ST7305_FRAMEBUFFER_SIZE 15000
#define ST7305_STATUS_ROWS 36

typedef enum {
    ST7305_PIXEL_BLACK = 0,
    ST7305_PIXEL_WHITE = 1,
} st7305_pixel_t;

esp_err_t st7305_init(void);
void st7305_clear(st7305_pixel_t color);
esp_err_t st7305_blank_for_restart(void);
void st7305_set_pixel(uint16_t x, uint16_t y, st7305_pixel_t color);
void st7305_draw_test_pattern(void);
esp_err_t st7305_refresh(uint32_t te_timeout_ms);

/* Convert an LVGL I1 image (MSB-first, one byte per 8 horizontal pixels). */
esp_err_t st7305_blit_i1(const uint8_t *src, uint32_t src_stride, uint16_t width, uint16_t height);
/* Inclusive pixel bounds within a retained full-size I1 image. */
esp_err_t st7305_blit_i1_region(const uint8_t *src, uint32_t src_stride,
                               uint16_t x1, uint16_t y1, uint16_t x2, uint16_t y2);
esp_err_t st7305_submit_i1_region(const uint8_t *src, uint32_t src_stride,
                                 uint16_t x1, uint16_t y1, uint16_t x2, uint16_t y2,
                                 uint32_t render_us, bool paced, uint32_t *submitted_request);

/* The returned pointer may only be accessed until st7305_release_framebuffer(). */
esp_err_t st7305_acquire_framebuffer(uint32_t timeout_ms, uint8_t **framebuffer);
esp_err_t st7305_release_framebuffer(void);

typedef struct {
    uint32_t frames, failures, timeouts, requested, skipped;
    uint32_t pack_us, max_pack_us, te_wait_us, send_us, total_us, max_total_us, actual_spi_khz;
    uint32_t te_edges, te_period_us, late_te, stale_te;
    uint32_t fallback_frames;
    /* Commanded panel rate, rounded to integer Hz. Zero denotes unknown. */
    uint32_t scan_hz, rate_changes, rate_faults;
    uint64_t te_guard_us;
} st7305_stats_t;
/* True when this build and panel profile allow LPM and no fault has latched. */
bool st7305_idle_available(void);
/* Requests only. The LCD worker serializes transitions with completed frames. */
void st7305_set_standby(bool standby);
esp_err_t st7305_start_refresh_task(void);
void st7305_stop_refresh_task(void);
/* Runs on the LCD task after a submitted frame is sent or deduplicated. */
void st7305_set_frame_complete_callback(void (*callback)(uint32_t request, bool success));
void st7305_request_refresh(void);
st7305_stats_t st7305_stats(void);
typedef struct {
    uint32_t sequence, finished_us, te_edge, te_to_spi_us, request;
    uint32_t render_us, pack_us, spi_us;
    uint32_t ready_us, epoch, pixels;
    uint16_t regions;
    bool bitmap;
    bool unsynchronized;
} st7305_frame_sample_t;
unsigned st7305_read_frame_samples(uint32_t after, st7305_frame_sample_t *out, unsigned capacity);

typedef enum
{
    ST7305_TRACE_KEY = 1,
    ST7305_TRACE_KEY_DISPATCH,
    ST7305_TRACE_COLLECT,
    ST7305_TRACE_CARD_UPDATE,
    ST7305_TRACE_PREWARM,
    ST7305_TRACE_SNAPSHOT,
    ST7305_TRACE_PRESENT,
    ST7305_TRACE_PAINT,
    ST7305_TRACE_ACCOUNT_READ,
    ST7305_TRACE_DISPLAY_READ
} st7305_trace_kind_t;

typedef struct
{
    uint32_t sequence, start_us, duration_us, detail;
    st7305_trace_kind_t kind;
} st7305_trace_span_t;

void st7305_trace_span(st7305_trace_kind_t kind, uint32_t start_us, uint32_t end_us, uint32_t detail);
unsigned st7305_read_trace_spans(uint32_t after, st7305_trace_span_t *out, unsigned capacity, uint32_t *latest);

typedef struct
{
    uint16_t x1, y1, x2, y2;
} st7305_region_t;

typedef struct
{
    uint32_t render_us, epoch, pixels;
    bool bitmap, paced;
} st7305_render_t;

esp_err_t st7305_submit_i1_regions(const uint8_t *src, uint32_t src_stride,
                                  const st7305_region_t *regions, unsigned count,
                                  const st7305_render_t *render, uint32_t *submitted_request);
esp_err_t st7305_set_sleep(bool asleep);

/* Sole runtime owner of GPIO41. Caller must stop all transactions to the touch controller first.
   Restores LCD registers and latest framebuffer before returning. */
esp_err_t st7305_reset_shared_panel(void);
/* Local touch update only. The caller pauses the touch reader, puts the LCD
 * to sleep and finishes with st7305_reset_shared_panel() on every exit. */
esp_err_t st7305_touch_update_pulse(bool enter_boot);
