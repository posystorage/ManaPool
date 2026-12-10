#pragma once

/* LVGL includes this hook after its private blend descriptor and color helpers. */
static inline lv_result_t aqm_lvgl_i1_fill(const lv_draw_sw_blend_fill_dsc_t *dsc)
{
    if (dsc->dest_w <= 0 || dsc->dest_h <= 0)
    {
        return LV_RESULT_OK;
    }

    uint8_t luminance = lv_color_luminance(dsc->color);
    uint8_t fill_byte = luminance > LV_DRAW_SW_I1_LUM_THRESHOLD ? UINT8_MAX : 0U;

    /* dest_buf starts at the first byte containing the clipped fill. */
    uint32_t first_bit = (uint32_t)dsc->relative_area.x1 % 8U;
    uint32_t last_bit = first_bit + (uint32_t)dsc->dest_w - 1U;
    uint32_t last_byte = last_bit / 8U;
    uint8_t first_mask = (uint8_t)(UINT8_MAX >> first_bit);
    uint8_t last_mask = (uint8_t)(UINT8_MAX << (7U - last_bit % 8U));

    /* Combine the masks when the entire fill lies within one byte. */
    if (last_byte == 0U)
    {
        first_mask &= last_mask;
        last_mask = UINT8_MAX;
    }

    uint32_t first_full_byte = first_mask == UINT8_MAX ? 0U : 1U;
    uint32_t end_full_byte = last_byte + (last_mask == UINT8_MAX ? 1U : 0U);
    uint32_t full_bytes = end_full_byte - first_full_byte;
    uint8_t first_bits = fill_byte & first_mask;
    uint8_t last_bits = fill_byte & last_mask;
    uint8_t *dest = dsc->dest_buf;

    for (int32_t y = 0; y < dsc->dest_h; ++y)
    {
        uint8_t *row = dest + (size_t)y * (size_t)dsc->dest_stride;
        if (first_mask != UINT8_MAX)
        {
            row[0] = (uint8_t)((row[0] & (uint8_t)~first_mask) | first_bits);
        }
        if (full_bytes != 0U)
        {
            lv_memset(row + first_full_byte, fill_byte, full_bytes);
        }
        if (last_mask != UINT8_MAX)
        {
            row[last_byte] = (uint8_t)((row[last_byte] & (uint8_t)~last_mask) | last_bits);
        }
    }

    return LV_RESULT_OK;
}

#define LV_DRAW_SW_COLOR_BLEND_TO_I1(dsc) aqm_lvgl_i1_fill((dsc))
