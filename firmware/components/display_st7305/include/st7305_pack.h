#pragma once
#include <stdint.h>
#include <stddef.h>
/* A group of four I1 bytes covers four controller tiles. */
static inline void st7305_pack_i1_region(uint8_t *dst, const uint8_t *src, size_t stride,
                                        unsigned x1, unsigned y1, unsigned x2, unsigned y2)
{
    unsigned first_group = (299U - y2) / 4U;
    unsigned last_group = (299U - y1) / 4U;
    for (unsigned col = x1 / 8U; col <= x2 / 8U; col++)
    {
        uint8_t *out = dst + col * 300U;
        for (unsigned group = first_group; group <= last_group; group++)
        {
            const uint8_t *row = src + (299U - group * 4U) * stride + col;
            unsigned a = *row;
            unsigned b = *(row - stride);
            unsigned c = *(row - stride * 2U);
            unsigned d = *(row - stride * 3U);
            out[group] = (uint8_t)((a & 0xc0U) | ((b & 0xc0U) >> 2) | ((c & 0xc0U) >> 4) | (d >> 6));
            out[group + 75U] = (uint8_t)(((a & 0x30U) << 2) | (b & 0x30U) | ((c & 0x30U) >> 2) | ((d & 0x30U) >> 4));
            out[group + 150U] = (uint8_t)(((a & 0x0cU) << 4) | ((b & 0x0cU) << 2) | (c & 0x0cU) | ((d & 0x0cU) >> 2));
            out[group + 225U] = (uint8_t)(((a & 0x03U) << 6) | ((b & 0x03U) << 4) | ((c & 0x03U) << 2) | (d & 0x03U));
        }
    }
}

static inline void st7305_pack_i1(uint8_t *dst, const uint8_t *src, size_t stride)
{
    st7305_pack_i1_region(dst, src, stride, 0, 0, 399, 299);
}
