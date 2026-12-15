#pragma once
#include <stdint.h>
static inline uint16_t bswap16(uint16_t v) { return (uint16_t)((v << 8) | (v >> 8)); }
static inline uint32_t bswap32(uint32_t v) { return ((v & UINT32_C(0xff)) << 24) | ((v & UINT32_C(0xff00)) << 8) | ((v & UINT32_C(0xff0000)) >> 8) | (v >> 24); }
