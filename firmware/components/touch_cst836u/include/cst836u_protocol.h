#pragma once
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

/* Capture-derived single-contact decoder. High-nibble metadata is not position. */
typedef enum { CST_RELEASED, CST_PRESSED, CST_MULTIPLE, CST_INVALID } cst_result_t;
typedef struct { uint16_t x, y, raw_x, raw_y; uint8_t count; } cst_point_t;

static inline cst_result_t cst836u_decode(const uint8_t *data, size_t size,
    uint16_t max_x, uint16_t max_y, bool swap, bool invert_x, bool invert_y, cst_point_t *point)
{
    if (!data || !point || size != 5 || !max_x || !max_y) return CST_INVALID;
    *point = (cst_point_t){.count = data[0]};
    if (data[0] == 0) return CST_RELEASED;
    if (data[0] == 2) return CST_MULTIPLE;
    if (data[0] != 1) return CST_INVALID;
    /* Capture: 0x81... while pressed, 0x41... upon release. */
    if ((data[1] >> 6) == 1) return CST_RELEASED;
    uint16_t x = ((uint16_t)(data[1] & 0x0f) << 8) | data[2];
    uint16_t y = ((uint16_t)(data[3] & 0x0f) << 8) | data[4];
    point->raw_x = x; point->raw_y = y;
    if (x > max_x || y > max_y) return CST_INVALID;
    if (swap) {
        uint16_t tmp = x; x = y; y = tmp;
        tmp = max_x; max_x = max_y; max_y = tmp;
    }
    point->x = ((uint32_t)x * 399U + max_x/2) / max_x;
    point->y = ((uint32_t)y * 299U + max_y/2) / max_y;
    if (invert_x) point->x = 399 - point->x;
    if (invert_y) point->y = 299 - point->y;
    return CST_PRESSED;
}
