#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// ANSI E1.37-4:2026 10.4, Appendix D
static inline uint16_t ftc_packet_crc(const uint8_t *bytes, size_t count) {
  uint16_t crc = 0xffff;
  for (size_t i = 0; i < count; ++i) {
    crc ^= bytes[i];
    for (unsigned bit = 0; bit < 8; ++bit)
      crc = (crc >> 1) ^ ((crc & 1) ? 0xa001 : 0);
  }
  return crc;
}

// Section 13.2.1. Borrow the PD only until the caller releases its RX lease.
// The application owner handles authorization, duplicates and storage.
typedef struct {
  uint32_t offset;
  const uint8_t *data;
  size_t length;
} ftc_block_t;

static inline bool ftc_decode_upload(const uint8_t *pd, size_t length, uint8_t session,
                                     size_t block, uint32_t size, ftc_block_t *out) {
  if (!pd || !out || length < 7 || length > 231 || pd[0] != session || !block || block > 224)
    return false;
  uint32_t offset = ((uint32_t) pd[1] << 24) | ((uint32_t) pd[2] << 16) |
                    ((uint32_t) pd[3] << 8) | pd[4];
  size_t count = length - 7;
  if (offset > size || count > block || count > size - offset ||
      (count < block && count != size - offset))
    return false;
  uint16_t expected = ((uint16_t) pd[length - 2] << 8) | pd[length - 1];
  if (ftc_packet_crc(pd, length - 2) != expected)
    return false;
  out->offset = offset;
  out->data = pd + 5;
  out->length = count;
  return true;
}
