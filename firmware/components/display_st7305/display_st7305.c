#include "display_st7305.h"

#include <string.h>
#include "board.h"
#include "board_pins.h"
#include "st7305_pack.h"
#include "driver/gpio.h"
#include "driver/spi_master.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_pm.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "esp_timer.h"
#include "esp_rom_sys.h"

static const char *TAG = "st7305";
static uint8_t *s_fb;
static uint8_t *s_tx_fb;
static uint8_t *s_panel_fb;
static spi_device_handle_t s_spi;
static SemaphoreHandle_t s_te_sem;
static SemaphoreHandle_t s_refresh_mutex;
static SemaphoreHandle_t s_fb_mutex;
static bool s_initialized;
static bool s_te_handler_added;
static bool s_spi_bus_initialized;

static TaskHandle_t s_refresh_task;
static portMUX_TYPE s_stats_lock = portMUX_INITIALIZER_UNLOCKED;
static st7305_stats_t s_stats;
#define ST7305_TRACE_CAPACITY 128U
static st7305_frame_sample_t s_trace[ST7305_TRACE_CAPACITY];
#define ST7305_SPAN_CAPACITY 128U
static st7305_trace_span_t s_spans[ST7305_SPAN_CAPACITY];
static uint32_t s_span_count;
static st7305_render_t s_render;
static uint32_t s_ready_us;
static uint16_t s_regions;
static void (*s_frame_complete)(uint32_t request, bool success);
static bool s_paused;
static bool s_sleeping;
static bool s_panel_valid, s_compact;
static uint32_t s_actual_spi_khz;
static uint32_t s_reset_count;
static uint32_t s_last_te_us, s_used_te;
/* Start RAM writes near the rising edge, inside the observed 2.2 ms high pulse. */
#define ST7305_TE_START_BUDGET_US 1500U
#define ST7305_ACTIVE_FRAME_TIMEOUT_MS 75U

/* The captured 2A [12,2A] / 2B [00,C7] window and 36 48 walk compact
 * 12x2 cells in controller coordinates, or 2x12 in logical screen
 * coordinates. Three packed bytes form each cell (datasheet pp. 39–40).
 * MX=1 mirrors the requested CASET range. Payload bytes retain the same
 * bottom-to-top order as a full frame; RASET advances by logical x pair. */
enum
{
    WINDOW_COLUMN_LOW = 0x12,
    WINDOW_COLUMN_HIGH = 0x2a,
    WINDOW_CELL_BYTES = 3,
    WINDOW_CELL_HEIGHT = 12,
    WINDOW_X_PAIRS = ST7305_WIDTH / 2,
    WINDOW_COLUMNS = ST7305_HEIGHT / WINDOW_CELL_HEIGHT,
    WINDOW_PAIR_BYTES = WINDOW_COLUMNS * WINDOW_CELL_BYTES,
    WINDOW_STATUS_COLUMNS = ST7305_STATUS_ROWS / WINDOW_CELL_HEIGHT,
    WINDOW_BAND_COUNT = 2,
    WINDOW_DMA_ALIGNMENT = 4,
};

typedef struct
{
    /* Inclusive logical indices. cell=0 is the bottom of the screen. */
    unsigned pair_first, pair_last, cell_first, cell_last;
    bool valid;
} panel_window_t;

static const panel_window_t full_window = {0, WINDOW_X_PAIRS - 1, 0, WINDOW_COLUMNS - 1, true};
static panel_window_t s_retry_windows[WINDOW_BAND_COUNT];

_Static_assert(ST7305_HEIGHT % WINDOW_CELL_HEIGHT == 0 &&
               ST7305_STATUS_ROWS % WINDOW_CELL_HEIGHT == 0 &&
               WINDOW_COLUMN_HIGH - WINDOW_COLUMN_LOW + 1 == WINDOW_COLUMNS &&
               WINDOW_PAIR_BYTES * WINDOW_X_PAIRS == ST7305_FRAMEBUFFER_SIZE &&
               WINDOW_X_PAIRS % WINDOW_DMA_ALIGNMENT == 0,
               "ST7305 address window must match the compact framebuffer");

static size_t window_stride(const panel_window_t *window)
{
    size_t stride = (window->cell_last - window->cell_first + 1) * WINDOW_CELL_BYTES;
    return stride;
}

static void stage_panel_window(const panel_window_t *window, uint8_t *packed)
{
    const size_t stride = window_stride(window);
    const size_t offset = window->cell_first * WINDOW_CELL_BYTES;
    for (unsigned pair = window->pair_first; pair <= window->pair_last; pair++)
    {
        memcpy(packed, s_fb + pair * WINDOW_PAIR_BYTES + offset, stride);
        packed += stride;
    }
}

static void record_panel_window(const panel_window_t *window, const uint8_t *packed)
{
    const size_t stride = window_stride(window);
    const size_t offset = window->cell_first * WINDOW_CELL_BYTES;
    for (unsigned pair = window->pair_first; pair <= window->pair_last; pair++)
    {
        memcpy(s_panel_fb + pair * WINDOW_PAIR_BYTES + offset, packed, stride);
        packed += stride;
    }
}

static panel_window_t dirty_window(unsigned band)
{
    unsigned cell_first = band == 0 ? WINDOW_COLUMNS - WINDOW_STATUS_COLUMNS : 0;
    unsigned cell_last = band == 0 ? WINDOW_COLUMNS - 1 : WINDOW_COLUMNS - WINDOW_STATUS_COLUMNS - 1;
    panel_window_t window = s_retry_windows[band];
    if (!window.valid)
    {
        window = (panel_window_t){WINDOW_X_PAIRS, 0, cell_last, cell_first, false};
    }
    for (unsigned pair = 0; pair < WINDOW_X_PAIRS; pair++)
    {
        const uint8_t *next = s_fb + pair * WINDOW_PAIR_BYTES;
        const uint8_t *previous = s_panel_fb + pair * WINDOW_PAIR_BYTES;
        size_t first_offset = cell_first * WINDOW_CELL_BYTES;
        size_t length = (cell_last - cell_first + 1) * WINDOW_CELL_BYTES;
        int different = memcmp(next + first_offset, previous + first_offset, length);
        if (!different)
        {
            continue;
        }
        for (unsigned cell = cell_first; cell <= cell_last; cell++)
        {
            size_t offset = cell * WINDOW_CELL_BYTES;
            different = memcmp(next + offset, previous + offset, WINDOW_CELL_BYTES);
            if (different)
            {
                window.valid = true;
                if (cell < window.cell_first)
                {
                    window.cell_first = cell;
                }
                if (cell > window.cell_last)
                {
                    window.cell_last = cell;
                }
            }
        }
        if (pair < window.pair_first)
        {
            window.pair_first = pair;
        }
        if (pair > window.pair_last)
        {
            window.pair_last = pair;
        }
    }
    if (window.valid)
    {
        /* Send real pixels for padding, preserving the band boundary. The
         * DMA length and each window's starting pointer stay 4-byte aligned. */
        window.pair_first -= window.pair_first % WINDOW_DMA_ALIGNMENT;
        window.pair_last |= WINDOW_DMA_ALIGNMENT - 1;
        /* Avoid equal CASET endpoints, for which the datasheet's restriction
         * text and its parameter-range notation disagree. */
        if (window.cell_first == window.cell_last)
        {
            if (window.cell_last < cell_last)
            {
                window.cell_last++;
            }
            else
            {
                window.cell_first--;
            }
        }
    }
    return window;
}

st7305_stats_t st7305_stats(void) {
    portENTER_CRITICAL(&s_stats_lock);
    st7305_stats_t result = s_stats;
    portEXIT_CRITICAL(&s_stats_lock);
    return result;
}
unsigned st7305_read_frame_samples(uint32_t after, st7305_frame_sample_t *out, unsigned capacity)
{
    portENTER_CRITICAL(&s_stats_lock);
    uint32_t last = s_stats.frames;
    uint32_t first = last > ST7305_TRACE_CAPACITY ? last - ST7305_TRACE_CAPACITY : 0;
    uint32_t cursor = after > first ? after : first;
    unsigned count = 0;
    while (cursor < last && count < capacity)
    {
        out[count] = s_trace[cursor % ST7305_TRACE_CAPACITY];
        count++;
        cursor++;
    }
    portEXIT_CRITICAL(&s_stats_lock);
    return count;
}

void st7305_trace_span(st7305_trace_kind_t kind, uint32_t start_us, uint32_t end_us, uint32_t detail)
{
    portENTER_CRITICAL(&s_stats_lock);
    st7305_trace_span_t *span = &s_spans[s_span_count % ST7305_SPAN_CAPACITY];
    *span = (st7305_trace_span_t){s_span_count + 1, start_us, end_us - start_us, detail, kind};
    s_span_count++;
    portEXIT_CRITICAL(&s_stats_lock);
}

unsigned st7305_read_trace_spans(uint32_t after, st7305_trace_span_t *out, unsigned capacity, uint32_t *latest)
{
    portENTER_CRITICAL(&s_stats_lock);
    uint32_t last = s_span_count;
    uint32_t first = last > ST7305_SPAN_CAPACITY ? last - ST7305_SPAN_CAPACITY : 0;
    uint32_t cursor = after > first ? after : first;
    unsigned count = 0;
    while (cursor < last && count < capacity)
    {
        out[count++] = s_spans[cursor++ % ST7305_SPAN_CAPACITY];
    }
    *latest = last;
    portEXIT_CRITICAL(&s_stats_lock);
    return count;
}
static TickType_t remaining_ticks(int64_t deadline) {
    int64_t us = deadline - esp_timer_get_time();
    return us > 0 ? pdMS_TO_TICKS((us + 999) / 1000) : 0;
}
_Static_assert(CONFIG_ST7305_OSC_FIRST_BYTE == 0x80 || CONFIG_ST7305_OSC_FIRST_BYTE == 0xA6,
               "Use a documented/captured oscillator profile");
_Static_assert(ST7305_FRAMEBUFFER_SIZE == (ST7305_WIDTH * ST7305_HEIGHT / 8),
               "ST7305 framebuffer size does not match geometry");

static void IRAM_ATTR te_isr(void *arg) {
    (void)arg;
    uint32_t now = (uint32_t)esp_timer_get_time();
    portENTER_CRITICAL_ISR(&s_stats_lock);
    uint32_t period = now - s_last_te_us;
    /* The interrupt is masked with no frame pending. Exclude the idle gap. */
    if (s_stats.te_edges && period <= (ST7305_ACTIVE_FRAME_TIMEOUT_MS * 1000U))
    {
        s_stats.te_period_us = period;
    }
    s_last_te_us = now;
    s_stats.te_edges++;
    portEXIT_CRITICAL_ISR(&s_stats_lock);
    BaseType_t hp_task_woken = pdFALSE;
    xSemaphoreGiveFromISR(s_te_sem, &hp_task_woken);
    if (hp_task_woken) {
        portYIELD_FROM_ISR();
    }
}

static esp_err_t spi_write_flags(const uint8_t *data, size_t len, uint32_t flags) {
    if (len == 0)
        return ESP_OK;
    spi_transaction_t trans = {
        .flags = flags,
        .length = len * 8,
        .tx_buffer = data,
    };
    if (len <= 4) {
        trans.flags |= SPI_TRANS_USE_TXDATA;
        trans.tx_buffer = NULL;
        memcpy(trans.tx_data, data, len);
        return spi_device_polling_transmit(s_spi, &trans);
    }
    /* Large transfer uses hardware SPI DMA; no temporary per-frame allocation. */
    return spi_device_transmit(s_spi, &trans);
}

static esp_err_t spi_write(const uint8_t *data, size_t len) { return spi_write_flags(data, len, 0); }

static esp_err_t write_cmd(uint8_t cmd)
{
    esp_err_t result = gpio_set_level(BOARD_LCD_DC_GPIO, 0);
    if (result == ESP_OK)
    {
        result = spi_write(&cmd, 1);
    }
    return result;
}

static esp_err_t write_cmd_data(uint8_t cmd, const uint8_t *data, size_t len)
{
    esp_err_t ret = write_cmd(cmd);
    if (ret != ESP_OK || len == 0)
    {
        return ret;
    }
    ret = gpio_set_level(BOARD_LCD_DC_GPIO, 1);
    if (ret == ESP_OK)
    {
        ret = spi_write(data, len);
    }
    return ret;
}

static esp_err_t write_panel_ram(const uint8_t *pixels, size_t length)
{
    esp_err_t result = write_cmd(0x2C);
    if (result == ESP_OK)
    {
        result = gpio_set_level(BOARD_LCD_DC_GPIO, 1);
    }
    if (result == ESP_OK)
    {
        result = spi_write_flags(pixels, length, SPI_TRANS_DMA_BUFFER_ALIGN_MANUAL);
    }
    return result;
}

static esp_err_t write_panel_window(const panel_window_t *window, const uint8_t *pixels, size_t length)
{
    const uint8_t col[] = {WINDOW_COLUMN_HIGH - window->cell_last, WINDOW_COLUMN_HIGH - window->cell_first};
    const uint8_t row[] = {window->pair_first, window->pair_last};
    esp_err_t result = write_cmd_data(0x2A, col, sizeof(col));
    if (result == ESP_OK)
    {
        result = write_cmd_data(0x2B, row, sizeof(row));
    }
    if (result == ESP_OK)
    {
        result = write_panel_ram(pixels, length);
    }
    return result;
}

/* All panel changes use s_refresh_mutex. UI callers only publish intent
 * under s_stats_lock and never wait for an in-flight SPI transfer. */
static bool s_idle_requested;
static bool s_rate_faulted;
static bool s_lpm_possible;
static bool s_check_hpm_te;
static int64_t s_reenter_after;
static const uint8_t s_c1[] = {0x69, 0x69, 0x69, 0x69};
static const uint8_t s_c2[] = {0x19, 0x19, 0x19, 0x19};
static const uint8_t s_c4[] = {0x4B, 0x4B, 0x4B, 0x4B};
static const uint8_t s_c5[] = {0x19, 0x19, 0x19, 0x19};
/* Legacy oscillator profile is fixed at nominal 25.5 Hz. */
enum { BASE_HZ = CONFIG_ST7305_OSC_FIRST_BYTE == 0xA6 ? 16 : 26 };
/* Only after a changed background frame wakes an idle panel, coalesce
 * updates within two HPM scans. Initial standby has no software delay. */
enum { UPDATE_BURST_US = 2 * 1000000 / BASE_HZ };
static unsigned s_scan_hz = BASE_HZ;

bool st7305_idle_available(void)
{
#if CONFIG_ST7305_IDLE_LPM
    portENTER_CRITICAL(&s_stats_lock);
    bool available = BASE_HZ == 16 && s_stats.rate_faults == 0;
    portEXIT_CRITICAL(&s_stats_lock);
    return available;
#else
    return false;
#endif
}

void st7305_set_standby(bool standby)
{
    if (standby)
    {
        standby = st7305_idle_available();
    }
    portENTER_CRITICAL(&s_stats_lock);
    bool changed = standby != s_idle_requested;
    s_idle_requested = standby;
    portEXIT_CRITICAL(&s_stats_lock);
    if (changed && s_refresh_task)
    {
        BaseType_t notified = xTaskNotifyGive(s_refresh_task);
        (void)notified;
    }
}

static void record_scan_hz(unsigned hz, bool fault)
{
    portENTER_CRITICAL(&s_stats_lock);
    if (s_scan_hz != hz)
    {
        s_stats.rate_changes++;
    }
    s_scan_hz = hz;
    s_stats.scan_hz = hz;
    if (fault)
    {
        s_stats.rate_faults++;
    }
    portEXIT_CRITICAL(&s_stats_lock);
}

static esp_err_t restore_panel_voltages(void)
{
    /* Both scan modes use the captured voltage groups. Do not
     * import bias settings from panels with a different glass stack. */
    static const uint8_t select = 0;
    esp_err_t result = write_cmd_data(0xC1, s_c1, sizeof(s_c1));
    if (result == ESP_OK)
    {
        result = write_cmd_data(0xC2, s_c2, sizeof(s_c2));
    }
    if (result == ESP_OK)
    {
        result = write_cmd_data(0xC4, s_c4, sizeof(s_c4));
    }
    if (result == ESP_OK)
    {
        result = write_cmd_data(0xC5, s_c5, sizeof(s_c5));
    }
    if (result == ESP_OK)
    {
        result = write_cmd_data(0xC9, &select, 1);
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    return result;
}

static esp_err_t restore_hpm(void)
{
    /* ST7305 §7.11. Stay in HPM for RAM writes. Never hold the TE power
     * lock or the framebuffer lock during the panel's settling delays. */
    esp_err_t result = ESP_OK;
    if (s_lpm_possible)
    {
        result = write_cmd(0x38);
        vTaskDelay(pdMS_TO_TICKS(300));
        if (result == ESP_OK)
        {
            result = restore_panel_voltages();
        }
        if (result != ESP_OK)
        {
            return result;
        }
        s_lpm_possible = false;
        s_check_hpm_te = true;
    }
    return result;
}

static void recover_panel_rate(void)
{
    s_rate_faulted = true;
    s_panel_valid = false;
    esp_err_t result = restore_hpm();
    record_scan_hz(result == ESP_OK ? BASE_HZ : 0, true);
}

static esp_err_t ensure_hpm(void)
{
    if (s_scan_hz == BASE_HZ)
    {
        return ESP_OK;
    }
    esp_err_t result = restore_hpm();
    if (result != ESP_OK)
    {
        /* Disable LPM after a fault. Retry with the current full
         * framebuffer, never pulse shared RST. */
        recover_panel_rate();
        return ESP_FAIL;
    }
    record_scan_hz(BASE_HZ, false);
    return ESP_OK;
}

static esp_err_t enter_lpm(uint32_t delivered)
{
    /* D8=A6 E9 and B2=02 select 16 Hz in HPM and 1 Hz in LPM.
     * Preserve these registers and all existing animation timing. */
    esp_err_t result = restore_panel_voltages();
    if (result == ESP_OK)
    {
        /* Input or a new frame may have arrived during voltage settling. */
        portENTER_CRITICAL(&s_stats_lock);
        bool idle = s_idle_requested && delivered == s_stats.requested;
        portEXIT_CRITICAL(&s_stats_lock);
        if (!idle)
        {
            return ESP_OK;
        }
        /* Even a failed SPI transaction may have reached the panel. */
        s_lpm_possible = true;
        result = write_cmd(0x39);
        vTaskDelay(pdMS_TO_TICKS(100));
    }
    if (result != ESP_OK)
    {
        recover_panel_rate();
        return ESP_FAIL;
    }
    record_scan_hz(1, false);
    return ESP_OK;
}

static TickType_t service_idle_scan(uint32_t delivered)
{
    BaseType_t locked = xSemaphoreTake(s_refresh_mutex, portMAX_DELAY);
    if (locked != pdTRUE)
    {
        return portMAX_DELAY;
    }
    portENTER_CRITICAL(&s_stats_lock);
    bool standby = s_idle_requested;
    bool pending = delivered != s_stats.requested;
    portEXIT_CRITICAL(&s_stats_lock);
    TickType_t wait = portMAX_DELAY;
    esp_err_t result = ESP_OK;
    if (!standby)
    {
        s_reenter_after = 0;
    }
    if (!s_paused && !pending && !s_rate_faulted)
    {
        if (!standby)
        {
            result = ensure_hpm();
        }
        else if (s_panel_valid && s_scan_hz != 1)
        {
            wait = remaining_ticks(s_reenter_after);
            if (wait == 0)
            {
                s_reenter_after = 0;
                wait = portMAX_DELAY;
                result = enter_lpm(delivered);
            }
        }
    }
    BaseType_t released = xSemaphoreGive(s_refresh_mutex);
    (void)released;
    if (result != ESP_OK)
    {
        st7305_request_refresh();
    }
    return wait;
}

#if CONFIG_PM_ENABLE
static esp_pm_lock_handle_t s_te_guard;
#endif

static esp_err_t start_te_guard(void)
{
#if CONFIG_PM_ENABLE
    /* GPIO6 is not a light-sleep wake source. Keep it out of the board's
     * key and touch wake replay path. Only actual transfers need the lock. */
    if (!s_te_guard)
    {
        esp_err_t created = esp_pm_lock_create(ESP_PM_NO_LIGHT_SLEEP, 0, "lcd_te", &s_te_guard);
        if (created != ESP_OK)
        {
            return created;
        }
    }
    esp_err_t result = esp_pm_lock_acquire(s_te_guard);
    return result;
#else
    return ESP_OK;
#endif
}

static void stop_te_guard(int64_t start)
{
#if CONFIG_PM_ENABLE
    esp_err_t result = esp_pm_lock_release(s_te_guard);
    if (result != ESP_OK)
    {
        ESP_LOGW(TAG, "TE power lock release failed: %d", (int)result);
    }
    int64_t end = esp_timer_get_time();
    portENTER_CRITICAL(&s_stats_lock);
    s_stats.te_guard_us += (uint64_t)(end - start);
    portEXIT_CRITICAL(&s_stats_lock);
#else
    (void)start;
#endif
}

static esp_err_t display_reset(void)
{
    esp_err_t result = gpio_set_level(BOARD_PANEL_RESET_GPIO, 1);
    if (result != ESP_OK)
    {
        return result;
    }
    vTaskDelay(pdMS_TO_TICKS(50));
    result = gpio_set_level(BOARD_PANEL_RESET_GPIO, 0);
    if (result != ESP_OK)
    {
        return result;
    }
    vTaskDelay(pdMS_TO_TICKS(20));
    result = gpio_set_level(BOARD_PANEL_RESET_GPIO, 1);
    if (result != ESP_OK)
    {
        return result;
    }
    /* Includes warm-reset recovery before sending Sleep Out. */
    vTaskDelay(pdMS_TO_TICKS(120));
    return ESP_OK;
}

static void init_cleanup(void) {
    if (s_spi != NULL) {
        spi_bus_remove_device(s_spi);
        s_spi = NULL;
    }
    if (s_spi_bus_initialized) {
        spi_bus_free(SPI3_HOST);
        s_spi_bus_initialized = false;
    }
    if (s_te_handler_added) {
        gpio_isr_handler_remove(BOARD_LCD_TE_GPIO);
        s_te_handler_added = false;
    }
    if (s_fb_mutex != NULL) {
        vSemaphoreDelete(s_fb_mutex);
        s_fb_mutex = NULL;
    }
    if (s_refresh_mutex != NULL) {
        vSemaphoreDelete(s_refresh_mutex);
        s_refresh_mutex = NULL;
    }
    if (s_te_sem != NULL) {
        vSemaphoreDelete(s_te_sem);
        s_te_sem = NULL;
    }
    heap_caps_free(s_tx_fb);
    s_tx_fb = NULL;
    heap_caps_free(s_panel_fb);
    s_panel_fb = NULL;
    heap_caps_free(s_fb);
    s_fb = NULL;
}

static esp_err_t display_init_sequence(void) {
    static const uint8_t d6[] = {0x17, 0x02};
    static const uint8_t c0[] = {0x11, 0x04};
    static const uint8_t d8[] = {CONFIG_ST7305_OSC_FIRST_BYTE, 0xE9};
    static const uint8_t b3[] = {0xE5, 0xF6, 0x05, 0x46, 0x77, 0x77, 0x77, 0x77, 0x76, 0x45};
    static const uint8_t b4[] = {0x05, 0x46, 0x77, 0x77, 0x77, 0x77, 0x76, 0x45};
    static const uint8_t b2[] = {0x02};
    static const uint8_t gray[] = {0x32, 0x03, 0x1F};
    static const uint8_t one_13[] = {0x13};
    static const uint8_t one_01[] = {0x01};
    static const uint8_t one_64[] = {0x64};
    static const uint8_t one_00[] = {0x00};
    static const uint8_t one_48[] = {0x48};
    static const uint8_t one_11[] = {0x11};
    static const uint8_t one_20[] = {0x20};
    static const uint8_t one_29[] = {0x29};

    esp_err_t ret = ESP_OK;
#define CMD(c)                                                                                               \
    do {                                                                                                     \
        ret = write_cmd((c));                                                                                \
        if (ret != ESP_OK)                                                                                   \
            return ret;                                                                                      \
    } while (0)
#define CMD_DATA(c, p)                                                                                       \
    do {                                                                                                     \
        ret = write_cmd_data((c), (p), sizeof(p));                                                           \
        if (ret != ESP_OK)                                                                                   \
            return ret;                                                                                      \
    } while (0)
    CMD_DATA(0xD6, d6);
    CMD_DATA(0xD1, one_01);
    CMD_DATA(0xC0, c0);
    CMD_DATA(0xC1, s_c1);
    CMD_DATA(0xC2, s_c2);
    CMD_DATA(0xC4, s_c4);
    CMD_DATA(0xC5, s_c5);
    CMD_DATA(0xD8, d8);
    CMD_DATA(0xB2, b2);
    CMD_DATA(0xB3, b3);
    CMD_DATA(0xB4, b4);
    CMD_DATA(0x62, gray);
    CMD_DATA(0xB7, one_13);
    CMD_DATA(0xB0, one_64);
    CMD(0x11);
    vTaskDelay(pdMS_TO_TICKS(200));
    CMD_DATA(0xC9, one_00);
    CMD_DATA(0x36, one_48);
    CMD_DATA(0x3A, one_11);
    CMD_DATA(0xB9, one_20);
    CMD_DATA(0xB8, one_29);
    CMD(0x21);
    static const uint8_t col[] = {WINDOW_COLUMN_LOW, WINDOW_COLUMN_HIGH};
    static const uint8_t row[] = {0x00, WINDOW_X_PAIRS - 1};
    CMD_DATA(0x2A, col);
    CMD_DATA(0x2B, row);
    CMD_DATA(0x35, one_00);
    static const uint8_t d0[] = {0xFF};
    CMD_DATA(0xD0, d0);
    CMD(0x38);
    s_lpm_possible = false;
    s_check_hpm_te = false;
    s_reenter_after = 0;
    record_scan_hz(BASE_HZ, false);
#undef CMD
#undef CMD_DATA
    s_compact = true;
    return ESP_OK;
}

esp_err_t st7305_init(void) {
    if (s_initialized)
        return ESP_OK;
    s_fb = heap_caps_calloc(1, ST7305_FRAMEBUFFER_SIZE, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (s_fb == NULL) {
        s_fb = heap_caps_calloc(1, ST7305_FRAMEBUFFER_SIZE, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    }
    s_tx_fb = heap_caps_aligned_alloc(4, ST7305_FRAMEBUFFER_SIZE,
                                      MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA | MALLOC_CAP_8BIT);
    s_panel_fb = heap_caps_malloc(ST7305_FRAMEBUFFER_SIZE, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (s_panel_fb == NULL)
    {
        s_panel_fb = heap_caps_malloc(ST7305_FRAMEBUFFER_SIZE, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    }
    if (s_fb == NULL || s_tx_fb == NULL || s_panel_fb == NULL)
    {
        init_cleanup();
        return ESP_ERR_NO_MEM;
    }

    s_te_sem = xSemaphoreCreateBinary();
    s_refresh_mutex = xSemaphoreCreateMutex();
    s_fb_mutex = xSemaphoreCreateMutex();
    if (!s_te_sem || !s_refresh_mutex || !s_fb_mutex) {
        init_cleanup();
        return ESP_ERR_NO_MEM;
    }

    gpio_config_t out_cfg = {
        .pin_bit_mask = (1ULL << BOARD_LCD_DC_GPIO) | (1ULL << BOARD_PANEL_RESET_GPIO),
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    esp_err_t ret = gpio_config(&out_cfg);
    if (ret != ESP_OK)
        goto fail;
    gpio_config_t te_cfg = {
        .pin_bit_mask = 1ULL << BOARD_LCD_TE_GPIO,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_POSEDGE,
    };
    ret = gpio_config(&te_cfg);
    if (ret != ESP_OK)
        goto fail;
    ret = gpio_install_isr_service(ESP_INTR_FLAG_IRAM);
    if (ret != ESP_OK && ret != ESP_ERR_INVALID_STATE)
        goto fail;
    ret = gpio_isr_handler_add(BOARD_LCD_TE_GPIO, te_isr, NULL);
    if (ret != ESP_OK)
        goto fail;
    s_te_handler_added = true;
    ret = gpio_intr_disable(BOARD_LCD_TE_GPIO);
    if (ret != ESP_OK)
    {
        goto fail;
    }

    spi_bus_config_t bus_cfg = {
        .mosi_io_num = BOARD_LCD_MOSI_GPIO,
        .miso_io_num = -1,
        .sclk_io_num = BOARD_LCD_SCK_GPIO,
        .quadwp_io_num = -1,
        .quadhd_io_num = -1,
        .max_transfer_sz = ST7305_FRAMEBUFFER_SIZE,
    };
    ret = spi_bus_initialize(SPI3_HOST, &bus_cfg, SPI_DMA_CH_AUTO);
    if (ret != ESP_OK)
        goto fail;
    s_spi_bus_initialized = true;
    spi_device_interface_config_t dev_cfg = {
        .clock_speed_hz = CONFIG_ST7305_SPI_CLOCK_HZ,
        .mode = 0,
        .spics_io_num = BOARD_LCD_CS_GPIO,
        .queue_size = 1,
        .flags = SPI_DEVICE_HALFDUPLEX,
        .pre_cb = NULL,
        .post_cb = NULL,
    };
    ret = spi_bus_add_device(SPI3_HOST, &dev_cfg, &s_spi);
    if (ret != ESP_OK)
        goto fail;

    int actual_khz = 0;
    ret = spi_device_get_actual_freq(s_spi, &actual_khz);
    if (ret != ESP_OK || actual_khz > 33333) {
        ret = ESP_ERR_INVALID_ARG;
        goto fail;
    }
    s_actual_spi_khz = (uint32_t)actual_khz;
    ESP_LOGI(TAG, "SPI actual=%d kHz (panel write period >=30 ns)", actual_khz);
    ret = display_reset();
    if (ret != ESP_OK)
        goto fail;
    ret = display_init_sequence();
    if (ret != ESP_OK)
        goto fail;
    memset(s_fb, 0xFF, ST7305_FRAMEBUFFER_SIZE);
    memset(s_tx_fb, 0xFF, ST7305_FRAMEBUFFER_SIZE);
    /* First RAM clear does not depend on TE before DISPON. */
    ret = write_panel_ram(s_tx_fb, ST7305_FRAMEBUFFER_SIZE);
    if (ret != ESP_OK)
    {
        goto fail;
    }
    /* Keep compact 3A11 format selected after first clear; no redundant per-frame setup. */
    ret = write_cmd(0x29);
    if (ret != ESP_OK)
        goto fail;
    memcpy(s_panel_fb, s_tx_fb, ST7305_FRAMEBUFFER_SIZE);
    s_panel_valid = true;
    s_initialized = true;
    ESP_LOGI(TAG, "initialized %dx%d, framebuffer=%u bytes, TE GPIO=%d", ST7305_WIDTH, ST7305_HEIGHT,
             ST7305_FRAMEBUFFER_SIZE, BOARD_LCD_TE_GPIO);
    return ESP_OK;

fail:
    ESP_LOGE(TAG, "initialization failed: %s", esp_err_to_name(ret));
    init_cleanup();
    return ret;
}

esp_err_t st7305_touch_update_pulse(bool enter_boot)
{
    if (!s_initialized)
    {
        return ESP_ERR_INVALID_STATE;
    }
    BaseType_t locked = xSemaphoreTake(s_refresh_mutex, pdMS_TO_TICKS(1000));
    if (locked != pdTRUE)
    {
        return ESP_ERR_TIMEOUT;
    }
    esp_err_t result = ESP_ERR_INVALID_STATE;
    int64_t released = 0;
    if (s_paused && s_sleeping)
    {
        esp_err_t low = gpio_set_level(BOARD_PANEL_RESET_GPIO, 0);
        esp_rom_delay_us(enter_boot ? 10000 : 20000);
        esp_err_t high = gpio_set_level(BOARD_PANEL_RESET_GPIO, 1);
        released = esp_timer_get_time();
        result = low != ESP_OK ? low : high;
    }
    BaseType_t unlocked = xSemaphoreGive(s_refresh_mutex);
    if (unlocked != pdTRUE || result != ESP_OK)
    {
        return ESP_FAIL;
    }
    esp_rom_delay_us(enter_boot ? 10000 : 2400);
    int64_t now = esp_timer_get_time();
    if (!enter_boot && now - released > 3000)
    {
        return ESP_ERR_TIMEOUT;
    }
    return ESP_OK;
}

esp_err_t st7305_reset_shared_panel(void)
{
    if (!s_initialized)
    {
        return ESP_ERR_INVALID_STATE;
    }
    BaseType_t locked = xSemaphoreTake(s_refresh_mutex, pdMS_TO_TICKS(1000));
    if (locked != pdTRUE)
    {
        return ESP_ERR_TIMEOUT;
    }
    s_paused = true;
    s_panel_valid = false;
    memset(s_retry_windows, 0, sizeof(s_retry_windows));
    esp_err_t ret = display_reset();
    if (ret == ESP_OK)
    {
        ret = display_init_sequence();
    }
    if (ret == ESP_OK)
    {
        locked = xSemaphoreTake(s_fb_mutex, portMAX_DELAY);
        if (locked == pdTRUE)
        {
            memcpy(s_tx_fb, s_fb, ST7305_FRAMEBUFFER_SIZE);
            xSemaphoreGive(s_fb_mutex);
            ret = write_panel_ram(s_tx_fb, ST7305_FRAMEBUFFER_SIZE);
        }
        else
        {
            ret = ESP_ERR_TIMEOUT;
        }
        if (ret == ESP_OK)
        {
            ret = write_cmd(0x29);
        }
        if (ret == ESP_OK)
        {
            memcpy(s_panel_fb, s_tx_fb, ST7305_FRAMEBUFFER_SIZE);
            s_panel_valid = true;
            s_sleeping = false;
        }
    }
    BaseType_t old_edge = xSemaphoreTake(s_te_sem, 0);
    (void)old_edge;
    s_reset_count++;
    /* Failed initialization stays paused; a later coordinated retry can recover it. */
    s_paused = ret != ESP_OK;
    xSemaphoreGive(s_refresh_mutex);
    if (ret == ESP_OK)
    {
        st7305_request_refresh();
    }
    return ret;
}

esp_err_t st7305_blank_for_restart(void)
{
    if (!s_initialized)
    {
        return ESP_ERR_INVALID_STATE;
    }
    BaseType_t acquired = xSemaphoreTake(s_refresh_mutex, pdMS_TO_TICKS(1000));
    if (acquired != pdTRUE)
    {
        return ESP_ERR_TIMEOUT;
    }
    /* The refresh task must not replace this final frame before reset. */
    s_paused = true;
    esp_err_t result = ESP_OK;
    if (!s_sleeping)
    {
        result = ensure_hpm();
        if (result == ESP_OK)
        {
            memset(s_tx_fb, 0xFF, ST7305_FRAMEBUFFER_SIZE);
            result = write_panel_window(&full_window, s_tx_fb, ST7305_FRAMEBUFFER_SIZE);
        }
        s_panel_valid = false;
    }
    xSemaphoreGive(s_refresh_mutex);
    return result;
}

void st7305_clear(st7305_pixel_t color) {
    if (!s_initialized)
        return;
    if (xSemaphoreTake(s_fb_mutex, portMAX_DELAY) == pdTRUE) {
        memset(s_fb, color == ST7305_PIXEL_WHITE ? 0xFF : 0x00, ST7305_FRAMEBUFFER_SIZE);
        xSemaphoreGive(s_fb_mutex);
    }
}

static inline void set_pixel_unlocked(uint16_t x, uint16_t y, st7305_pixel_t color) {
    if (x >= ST7305_WIDTH || y >= ST7305_HEIGHT)
        return;
    uint16_t inv_y = (ST7305_HEIGHT - 1) - y;
    size_t index = (x >> 1) * 75U + (inv_y >> 2);
    uint8_t bit = 7U - ((inv_y & 3U) * 2U + (x & 1U));
    if (color == ST7305_PIXEL_WHITE)
        s_fb[index] |= (uint8_t)(1U << bit);
    else
        s_fb[index] &= (uint8_t)~(1U << bit);
}

void st7305_set_pixel(uint16_t x, uint16_t y, st7305_pixel_t color) {
    if (!s_initialized || x >= ST7305_WIDTH || y >= ST7305_HEIGHT)
        return;
    if (xSemaphoreTake(s_fb_mutex, portMAX_DELAY) == pdTRUE) {
        set_pixel_unlocked(x, y, color);
        xSemaphoreGive(s_fb_mutex);
    }
}

void st7305_draw_test_pattern(void) {
    if (!s_initialized)
        return;
    if (xSemaphoreTake(s_fb_mutex, portMAX_DELAY) == pdTRUE) {
        memset(s_fb, 0xFF, ST7305_FRAMEBUFFER_SIZE);
        for (uint16_t y = 0; y < ST7305_HEIGHT; ++y) {
            for (uint16_t x = 0; x < ST7305_WIDTH; ++x) {
                if ((x / 16 + y / 16) & 1U) {
                    set_pixel_unlocked(x, y, ST7305_PIXEL_BLACK);
                }
            }
        }
        xSemaphoreGive(s_fb_mutex);
    }
}

esp_err_t st7305_submit_i1_regions(const uint8_t *src, uint32_t src_stride,
                                  const st7305_region_t *regions, unsigned count,
                                  const st7305_render_t *render, uint32_t *submitted_request)
{
    if (!s_initialized)
    {
        return ESP_ERR_INVALID_STATE;
    }
    if (!src || src_stride < ST7305_WIDTH / 8U || !regions || !count || count > UINT16_MAX)
    {
        return ESP_ERR_INVALID_ARG;
    }
    for (unsigned index = 0; index < count; index++)
    {
        const st7305_region_t *region = &regions[index];
        if (region->x1 > region->x2 || region->y1 > region->y2 ||
            region->x2 >= ST7305_WIDTH || region->y2 >= ST7305_HEIGHT)
        {
            return ESP_ERR_INVALID_ARG;
        }
    }
    BaseType_t locked = xSemaphoreTake(s_fb_mutex, portMAX_DELAY);
    if (locked != pdTRUE)
    {
        return ESP_ERR_TIMEOUT;
    }
    int64_t start = esp_timer_get_time();
    for (unsigned index = 0; index < count; index++)
    {
        const st7305_region_t *region = &regions[index];
        st7305_pack_i1_region(s_fb, src, src_stride, region->x1, region->y1, region->x2, region->y2);
    }
    int64_t end = esp_timer_get_time();
    uint32_t elapsed = (uint32_t)(end - start);
    portENTER_CRITICAL(&s_stats_lock);
    s_stats.pack_us = elapsed;
    if (elapsed > s_stats.max_pack_us)
    {
        s_stats.max_pack_us = elapsed;
    }
    if (render)
    {
        s_render = *render;
        s_ready_us = (uint32_t)end;
        s_regions = (uint16_t)count;
        s_stats.requested++;
        if (submitted_request)
        {
            *submitted_request = s_stats.requested;
        }
    }
    portEXIT_CRITICAL(&s_stats_lock);
    xSemaphoreGive(s_fb_mutex);
    if (render && s_refresh_task)
    {
        xTaskNotifyGive(s_refresh_task);
    }
    return ESP_OK;
}

esp_err_t st7305_blit_i1_region(const uint8_t *src, uint32_t src_stride,
                               uint16_t x1, uint16_t y1, uint16_t x2, uint16_t y2)
{
    const st7305_region_t region = {x1, y1, x2, y2};
    esp_err_t result = st7305_submit_i1_regions(src, src_stride, &region, 1, NULL, NULL);
    return result;
}

esp_err_t st7305_submit_i1_region(const uint8_t *src, uint32_t src_stride,
                                 uint16_t x1, uint16_t y1, uint16_t x2, uint16_t y2,
                                 uint32_t render_us, bool paced, uint32_t *submitted_request)
{
    const st7305_region_t region = {x1, y1, x2, y2};
    const st7305_render_t render = {.render_us = render_us, .paced = paced};
    esp_err_t result = st7305_submit_i1_regions(src, src_stride, &region, 1, &render, submitted_request);
    return result;
}

esp_err_t st7305_blit_i1(const uint8_t *src, uint32_t src_stride, uint16_t width, uint16_t height)
{
    if (width != ST7305_WIDTH || height != ST7305_HEIGHT)
    {
        return ESP_ERR_INVALID_ARG;
    }
    esp_err_t result = st7305_blit_i1_region(src, src_stride, 0, 0, width - 1, height - 1);
    return result;
}

static void count_late_te(void)
{
    portENTER_CRITICAL(&s_stats_lock);
    s_stats.late_te++;
    portEXIT_CRITICAL(&s_stats_lock);
}

static bool take_fresh_te(int64_t deadline, uint32_t armed_us, uint32_t *edge_us,
                          uint32_t *edge_number)
{
    for (;;)
    {
        TickType_t ticks = remaining_ticks(deadline);
        BaseType_t ready = xSemaphoreTake(s_te_sem, ticks);
        if (ready != pdTRUE)
        {
            return false;
        }
        portENTER_CRITICAL(&s_stats_lock);
        uint32_t edge = s_stats.te_edges;
        uint32_t timestamp = s_last_te_us;
        portEXIT_CRITICAL(&s_stats_lock);
        if (edge == s_used_te)
        {
            continue;
        }
        s_used_te = edge;
        uint32_t now = (uint32_t)esp_timer_get_time();
        if ((int32_t)(timestamp - armed_us) >= 0 && now - timestamp < ST7305_TE_START_BUDGET_US)
        {
            *edge_us = timestamp;
            *edge_number = edge;
            return true;
        }
        if ((int32_t)(timestamp - armed_us) < 0)
        {
            /* A queued edge from before this frame was ready wasn't a missed frame. */
            portENTER_CRITICAL(&s_stats_lock);
            s_stats.stale_te++;
            portEXIT_CRITICAL(&s_stats_lock);
        }
        else
        {
            count_late_te();
        }
    }
}

/* Only the panel worker under s_refresh_mutex owns this prediction. Never
 * substitute a timer for TE. Sleep through the early part of a known cycle,
 * then enable the original interrupt and enforce the same SPI start budget. */
static int64_t s_paced_edge_us;
static int64_t s_paced_period_us;

static void idle_before_te(bool paced, bool bitmap, int64_t deadline)
{
    if (!paced || bitmap || BASE_HZ != 16 || s_check_hpm_te ||
        s_paced_period_us < 50000 || s_paced_period_us > 72000)
    {
        return;
    }
    bool idle = board_online_standby();
    if (!idle)
    {
        return;
    }
    int64_t now = esp_timer_get_time();
    int64_t period = s_paced_period_us < 62500 ? s_paced_period_us : 62500;
    int64_t edge = s_paced_edge_us + period;
    int64_t slack = edge - now - 20000;
    if (slack >= 10000 && edge < deadline && now >= s_paced_edge_us)
    {
        TickType_t ticks = pdMS_TO_TICKS(slack / 1000);
        if (ticks > 0)
        {
            vTaskDelay(ticks);
        }
    }
}

static esp_err_t refresh_panel(uint32_t te_timeout_ms, bool allow_fallback, uint32_t *delivered)
{
    if (!s_initialized)
    {
        return ESP_ERR_INVALID_STATE;
    }
    int64_t start = esp_timer_get_time();
    int64_t deadline = start + (int64_t)te_timeout_ms * 1000;
    TickType_t ticks = remaining_ticks(deadline);
    BaseType_t locked = xSemaphoreTake(s_refresh_mutex, ticks);
    if (locked != pdTRUE)
    {
        return ESP_ERR_TIMEOUT;
    }
    esp_err_t ret = ESP_OK;
    bool sent = false, skipped = false;
    bool resumed_idle = false;
    bool timed_out = false, te_armed = false;
    bool guarded = false;
    int64_t te_start = 0;
    uint32_t wait_us = 0, send_us = 0, request = 0;
    st7305_frame_sample_t sample = {0};
    panel_window_t windows[WINDOW_BAND_COUNT] = {0};
    int64_t end;
    if (s_paused)
    {
        ret = ESP_ERR_INVALID_STATE;
        goto done;
    }
    ticks = remaining_ticks(deadline);
    locked = xSemaphoreTake(s_fb_mutex, ticks);
    if (locked != pdTRUE)
    {
        ret = ESP_ERR_TIMEOUT;
        goto done;
    }
    if (s_panel_valid)
    {
        for (unsigned band = 0; band < WINDOW_BAND_COUNT; band++)
        {
            windows[band] = dirty_window(band);
        }
        uint8_t *packed = s_tx_fb;
        for (unsigned band = 0; band < WINDOW_BAND_COUNT; band++)
        {
            const panel_window_t *window = &windows[band];
            if (window->valid)
            {
                stage_panel_window(window, packed);
                size_t stride = window_stride(window);
                packed += (window->pair_last - window->pair_first + 1) * stride;
            }
        }
    }
    else
    {
        windows[0] = full_window;
        memcpy(s_tx_fb, s_fb, ST7305_FRAMEBUFFER_SIZE);
    }
    bool different = windows[0].valid || windows[1].valid;
    portENTER_CRITICAL(&s_stats_lock);
    request = s_stats.requested;
    bool paced = delivered && s_render.paced;
    sample.render_us = s_render.render_us;
    sample.epoch = s_render.epoch;
    sample.bitmap = s_render.bitmap;
    sample.pixels = s_render.pixels;
    sample.ready_us = s_ready_us;
    sample.regions = s_regions;
    sample.pack_us = s_stats.pack_us;
    portEXIT_CRITICAL(&s_stats_lock);
    /* Freeze the DMA snapshot before TE. Later submissions update s_fb
     * independently while the LCD worker owns this snapshot. */
    xSemaphoreGive(s_fb_mutex);
    if (!different && !paced)
    {
        skipped = true;
        goto done;
    }
    if (s_scan_hz != BASE_HZ)
    {
        resumed_idle = s_scan_hz == 1;
        ret = ensure_hpm();
        if (ret != ESP_OK)
        {
            goto done;
        }
        /* The hardware mode change may outlast the entire TE wait budget. */
        int64_t settled = esp_timer_get_time();
        deadline = settled + (int64_t)te_timeout_ms * 1000;
    }
    if (!s_compact)
    {
        const uint8_t format = 0x11;
        ret = write_cmd_data(0x3A, &format, 1);
        if (ret != ESP_OK)
        {
            goto done;
        }
        s_compact = true;
    }
    idle_before_te(paced, sample.bitmap, deadline);
    int64_t previous_edge = s_paced_edge_us;
    s_paced_edge_us = 0;
    s_paced_period_us = 0;
    BaseType_t pending_edge = xSemaphoreTake(s_te_sem, 0);
    if (pending_edge == pdTRUE)
    {
        portENTER_CRITICAL(&s_stats_lock);
        s_stats.stale_te++;
        portEXIT_CRITICAL(&s_stats_lock);
    }
    ret = start_te_guard();
    if (ret != ESP_OK)
    {
        ret = ESP_FAIL;
        goto done;
    }
    guarded = true;
    te_start = esp_timer_get_time();
    ret = gpio_intr_enable(BOARD_LCD_TE_GPIO);
    if (ret != ESP_OK)
    {
        goto done;
    }
    te_armed = true;
    for (;;)
    {
        uint32_t edge_us;
        bool ready = take_fresh_te(deadline, (uint32_t)te_start, &edge_us, &sample.te_edge);
        if (!ready)
        {
            timed_out = true;
            if (!allow_fallback || s_check_hpm_te)
            {
                ret = ESP_ERR_TIMEOUT;
                goto done;
            }
            sample.unsynchronized = true;
            sample.te_edge = 0;
            sample.te_to_spi_us = 0;
            int64_t now = esp_timer_get_time();
            wait_us = (uint32_t)(now - te_start);
            break;
        }
        int64_t now = esp_timer_get_time();
        sample.te_to_spi_us = (uint32_t)now - edge_us;
        if (sample.te_to_spi_us < ST7305_TE_START_BUDGET_US)
        {
            if (paced && !sample.bitmap)
            {
                s_paced_edge_us = now - sample.te_to_spi_us;
                if (previous_edge && !s_check_hpm_te)
                {
                    s_paced_period_us = s_paced_edge_us - previous_edge;
                }
            }
            s_check_hpm_te = false;
            wait_us = (uint32_t)(now - te_start);
            break;
        }
        count_late_te();
    }
    if (!different)
    {
        skipped = true;
        goto done;
    }
    int64_t tx_start = esp_timer_get_time();
    const uint8_t *packed = s_tx_fb;
    for (unsigned band = 0; band < WINDOW_BAND_COUNT; band++)
    {
        const panel_window_t *window = &windows[band];
        if (!window->valid)
        {
            continue;
        }
        size_t stride = window_stride(window);
        size_t length = (window->pair_last - window->pair_first + 1) * stride;
        ret = write_panel_window(window, packed, length);
        if (ret != ESP_OK)
        {
            /* A failed RAM write may have reached the panel in part. Keep
             * the address range even if the next frame reverts its pixels. */
            if (s_panel_valid)
            {
                s_retry_windows[band] = *window;
            }
            break;
        }
        record_panel_window(window, packed);
        s_retry_windows[band].valid = false;
        packed += length;
    }
    int64_t tx_end = esp_timer_get_time();
    send_us = (uint32_t)(tx_end - tx_start);
    if (ret == ESP_OK)
    {
        if (!s_panel_valid)
        {
            memset(s_retry_windows, 0, sizeof(s_retry_windows));
        }
        sent = true;
        s_panel_valid = true;
    }
done:
    if (te_armed)
    {
        esp_err_t masked = gpio_intr_disable(BOARD_LCD_TE_GPIO);
        if (masked != ESP_OK)
        {
            ESP_LOGW(TAG, "TE interrupt mask failed: %d", (int)masked);
        }
    }
    if (guarded)
    {
        stop_te_guard(te_start);
        /* A missed TE at boot or during ordinary HPM is a frame timeout.
         * Only a failed check following 0x38 implicates the mode switch. */
        if (s_check_hpm_te && (timed_out || !te_armed))
        {
            /* An ACK-less SPI write may not have restored HPM. Retry the
             * exit sequence once, then use the original HPM fallback. */
            s_lpm_possible = true;
            recover_panel_rate();
            s_check_hpm_te = false;
        }
    }
    end = esp_timer_get_time();
    if (sent && (resumed_idle || s_reenter_after != 0))
    {
        s_reenter_after = end + UPDATE_BURST_US;
    }
    portENTER_CRITICAL(&s_stats_lock);
    if (sent)
    {
        sample.finished_us = (uint32_t)end;
        sample.sequence = s_stats.frames + 1;
        sample.request = request;
        sample.spi_us = send_us;
        s_trace[s_stats.frames % ST7305_TRACE_CAPACITY] = sample;
        s_stats.frames++;
        if (sample.unsynchronized)
        {
            s_stats.fallback_frames++;
        }
    }
    if (skipped)
    {
        s_stats.skipped++;
    }
    if (ret != ESP_OK)
    {
        s_stats.failures++;
    }
    if (timed_out || ret == ESP_ERR_TIMEOUT)
    {
        s_stats.timeouts++;
    }
    s_stats.te_wait_us = wait_us;
    s_stats.send_us = send_us;
    s_stats.actual_spi_khz = s_actual_spi_khz;
    s_stats.total_us = (uint32_t)(end - start);
    if (s_stats.total_us > s_stats.max_total_us)
    {
        s_stats.max_total_us = s_stats.total_us;
    }
    portEXIT_CRITICAL(&s_stats_lock);
    if (ret == ESP_OK && delivered)
    {
        *delivered = request;
    }
    xSemaphoreGive(s_refresh_mutex);
    return ret;
}

esp_err_t st7305_refresh(uint32_t te_timeout_ms)
{
    esp_err_t result = refresh_panel(te_timeout_ms, false, NULL);
    return result;
}

static void refresh_task(void *arg)
{
    (void)arg;
    uint32_t delivered = 0;
    unsigned failures = 0;
    for (;;)
    {
        for (;;)
        {
            st7305_stats_t stats = st7305_stats();
            if (stats.requested == delivered)
            {
                break;
            }
            esp_err_t result = refresh_panel(ST7305_ACTIVE_FRAME_TIMEOUT_MS, true, &delivered);
            if (result == ESP_ERR_INVALID_STATE)
            {
                /* Wake or coordinated panel reset will notify after resuming. */
                break;
            }
            if (result == ESP_OK)
            {
                failures = 0;
                portENTER_CRITICAL(&s_stats_lock);
                void (*callback)(uint32_t request, bool success) = s_frame_complete;
                portEXIT_CRITICAL(&s_stats_lock);
                if (callback)
                {
                    callback(delivered, true);
                }
            }
            else
            {
                failures++;
                if (failures >= 3)
                {
                    st7305_stats_t failed = st7305_stats();
                    delivered = failed.requested;
                    failures = 0;
                    portENTER_CRITICAL(&s_stats_lock);
                    void (*callback)(uint32_t request, bool success) = s_frame_complete;
                    portEXIT_CRITICAL(&s_stats_lock);
                    if (callback)
                    {
                        callback(delivered, false);
                    }
                    break;
                }
                vTaskDelay(pdMS_TO_TICKS(10));
            }
        }
        TickType_t wait = service_idle_scan(delivered);
        uint32_t notified = ulTaskNotifyTake(pdTRUE, wait);
        (void)notified;
    }
}
esp_err_t st7305_start_refresh_task(void) {
    if (!s_initialized)
        return ESP_ERR_INVALID_STATE;
    if (s_refresh_task)
        return ESP_OK;
    return xTaskCreate(refresh_task, "lcd_tx", 4096, NULL, 4, &s_refresh_task) == pdPASS ? ESP_OK
                                                                                         : ESP_ERR_NO_MEM;
}
void st7305_stop_refresh_task(void)
{
    if (s_refresh_task)
    {
        vTaskDelete(s_refresh_task);
        s_refresh_task = NULL;
    }
}

void st7305_set_frame_complete_callback(void (*callback)(uint32_t request, bool success))
{
    portENTER_CRITICAL(&s_stats_lock);
    s_frame_complete = callback;
    portEXIT_CRITICAL(&s_stats_lock);
}
void st7305_request_refresh(void) {
    portENTER_CRITICAL(&s_stats_lock);
    s_stats.requested++;
    portEXIT_CRITICAL(&s_stats_lock);
    if (s_refresh_task)
        xTaskNotifyGive(s_refresh_task);
}
esp_err_t st7305_set_sleep(bool asleep)
{
    if (!s_initialized)
    {
        return ESP_ERR_INVALID_STATE;
    }
    BaseType_t locked = xSemaphoreTake(s_refresh_mutex, pdMS_TO_TICKS(1000));
    if (locked != pdTRUE)
    {
        return ESP_ERR_TIMEOUT;
    }
    s_paused = true;
    s_sleeping = asleep;
    s_panel_valid = false;
    s_compact = false;
    esp_err_t ret = ensure_hpm();
    if (ret == ESP_OK)
    {
        ret = write_cmd(asleep ? 0x28 : 0x11);
    }
    if (ret == ESP_OK && asleep)
    {
        ret = write_cmd(0x10);
    }
    vTaskDelay(pdMS_TO_TICKS(120));
    if (ret == ESP_OK && !asleep)
    {
        ret = write_cmd(0x29);
    }
    if (!asleep && ret == ESP_OK)
    {
        s_paused = false;
    }
    xSemaphoreGive(s_refresh_mutex);
    if (!asleep && ret == ESP_OK)
    {
        st7305_request_refresh();
    }
    return ret;
}

esp_err_t st7305_acquire_framebuffer(uint32_t timeout_ms, uint8_t **framebuffer) {
    if (!s_initialized)
        return ESP_ERR_INVALID_STATE;
    if (framebuffer == NULL)
        return ESP_ERR_INVALID_ARG;
    if (xSemaphoreTake(s_fb_mutex, pdMS_TO_TICKS(timeout_ms)) != pdTRUE) {
        return ESP_ERR_TIMEOUT;
    }
    *framebuffer = s_fb;
    return ESP_OK;
}

esp_err_t st7305_release_framebuffer(void) {
    if (!s_initialized)
        return ESP_ERR_INVALID_STATE;
    return xSemaphoreGive(s_fb_mutex) == pdTRUE ? ESP_OK : ESP_ERR_INVALID_STATE;
}
