#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* BREAK through the final stop bit, with 8N2 slots. */
static inline bool dmx_packet_duration_valid(uint32_t break_us, uint32_t mab_us,
                                             size_t slots, uint32_t baud) {
  if (baud == 0 || slots == 0 || slots > 513) return false;
  const uint64_t bits_us = (uint64_t)slots * 11 * 1000000;
  const uint64_t slot_us = (bits_us + baud - 1) / baud;
  return (uint64_t)break_us + mab_us + slot_us <= 1000000;
}
