#pragma once
/* AQM HID v3: fixed 64-byte reports, CRC32/IEEE, no report ID. */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#define AQM_REPORT_SIZE 64
#define AQM_PAYLOAD_SIZE 48
#define AQM_MESSAGE_MAX 32000
#define AQM_START 1
#define AQM_END 2
#define AQM_RESPONSE 4
#define AQM_ACK 8
static inline uint32_t aqm_u32(const uint8_t *p) {
  return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 |
         (uint32_t)p[3] << 24;
}
static inline void aqm_put32(uint8_t *p, uint32_t v) {
  for (unsigned i = 0; i < 4; i++)
    p[i] = (uint8_t)(v >> (8 * i));
}
static inline uint32_t aqm_crc_part(uint32_t crc, const uint8_t *p, size_t n) {
  while (n--) {
    crc ^= *p++;
    for (unsigned i = 0; i < 8; i++)
      crc = (crc >> 1) ^ (0xedb88320U & (0U - (crc & 1)));
  }
  return crc;
}
static inline uint32_t aqm_frame_crc(const uint8_t *p, size_t n) {
  return ~aqm_crc_part(aqm_crc_part(0xffffffffU, p, 12), p + 16, n);
}
static inline bool aqm_frame_valid(const uint8_t *p, size_t n) {
  return n == 64 && p[0] == 0x41 && p[1] == 0x51 && p[2] == 3 && p[10] <= 48 &&
         p[11] == 0 && aqm_u32(p + 12) == aqm_frame_crc(p, p[10]);
}
static inline void aqm_frame_make(uint8_t p[64], uint32_t id, uint16_t seq,
                                  uint8_t flags, const void *data, size_t n) {
  memset(p, 0, 64);
  p[0] = 0x41;
  p[1] = 0x51;
  p[2] = 3;
  p[3] = flags;
  aqm_put32(p + 4, id);
  p[8] = (uint8_t)seq;
  p[9] = (uint8_t)(seq >> 8);
  p[10] = (uint8_t)n;
  if (n)
    memcpy(p + 16, data, n);
  aqm_put32(p + 12, aqm_frame_crc(p, n));
}
