/*
 * ESP-DMX v5.1.0: isolated candidate for the existing RDM codec/queue layer.
 * Original project-specific code; no external implementation used.
 * This module is NOT integrated into esp_dmx yet.
 */
#ifndef RDM_V51_WIRE_H
#define RDM_V51_WIRE_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum { RDM_V51_FLAG_UNICODE = 1u, RDM_V51_FLAG_HIRES = 2u,
       RDM_V51_FLAG_KNOWN = 3u, RDM_V51_ACK_TIMER = 1u,
       RDM_V51_ACK_TIMER_HI_RES = 4u, RDM_V51_PD_MAX = 231u };

/* E1.37-5 section 4.16. User-defined personalities use a paired sentinel. */
static inline bool rdm_v51_personality_id_valid(uint16_t major, uint16_t minor) {
  return (major <= 0x7fffu && minor <= 0x7fffu) ||
         (major == UINT16_MAX && minor == UINT16_MAX);
}

/* E1.37-1 section 3.3. A zero span checks a base before the footprint is known. */
static inline bool rdm_v51_block_fits(uint16_t base, uint16_t footprint) {
  return base >= 1 && base <= 512 && (uint32_t)base + footprint <= 513u;
}

typedef struct {
  uint8_t response_type;
  uint8_t pd[2];
  uint64_t delay_us;
} rdm_v51_timer_wire_t;

/* A controller never emits reserved bits and requests only confirmed flags. */
uint8_t rdm_v51_request_flags(uint8_t wanted, uint8_t confirmed);
/* A responder ignores reserved bits; false means known unsupported capability. */
bool rdm_v51_flags_allowed(uint8_t requested, uint8_t supported);
/* Nonzero delay, <= 6553500 ms; HiRes only if both requested and supported. */
bool rdm_v51_timer_encode(uint32_t delay_ms, uint8_t requested, uint8_t supported,
                          rdm_v51_timer_wire_t *out);
/* Exact wire length/type; incoming zero is valid as a raw unsigned duration. */
bool rdm_v51_timer_decode(uint8_t type, const uint8_t *pd, size_t pdl,
                          uint8_t requested, uint8_t confirmed, uint64_t *delay_us);

/* Generic PACKED_SUB / PACKED_INDEX record iterator. Bounded by caller-owned PD.
 * No parameter mutations, handler calls, allocation, or second registry.
 * Validate the specific PID prefix, record IDs, indexed limits, duplicate targets,
 * caps and atomic operation contract at the existing RDM provider boundary. */
typedef struct {
  uint16_t selector;
  const uint8_t *pd;
  uint8_t pdl;
} rdm_v51_pack_record_t;

typedef enum { RDM_V51_PACK_END, RDM_V51_PACK_RECORD, RDM_V51_PACK_MALFORMED } rdm_v51_pack_status_t;
rdm_v51_pack_status_t rdm_v51_pack_next(const uint8_t *pd, size_t pdl,
                                       size_t *offset, rdm_v51_pack_record_t *record);
/* Shared SET preflight. The controller supplies the wire limit and the
 * responder supplies its actual population. INDEX selectors use all 16 bits. */
typedef enum {
  RDM_V51_PACK_VALID, RDM_V51_PACK_BAD_FRAME, RDM_V51_PACK_BAD_SELECTOR
} rdm_v51_pack_check_t;
rdm_v51_pack_check_t rdm_v51_pack_check_set(const uint8_t *pd, size_t pdl,
                                            bool sub, uint16_t last_subdevice);
/* Fit exactly one record, nothing written if it cannot fit. */
bool rdm_v51_pack_append(uint8_t *out, size_t cap, size_t *used,
                         uint16_t selector, const uint8_t *pd, size_t pdl);
/* Text field only, not a whole binary PID. Incoming may terminate at NUL;
 * outbound is exact bytes, without NUL. No truncation or transliteration.
 * Strict UTF-8 scalar validity; not a grapheme/normalization engine. */
bool rdm_v51_text_valid(const uint8_t *,size_t,bool unicode,bool incoming,size_t *visible);
#ifdef ESP_DMX_V51_UNICODE
/* Application label storage: bounded, zero-padded, no truncation.
 * Accept a length-delimited label or NUL-terminated buffer (max 33 bytes).
 * Failure leaves output untouched. */
bool rdm_v51_label_store(char out[33],const char *source,size_t size);
#endif
bool rdm_v51_text_select(const uint8_t *ascii,size_t ascii_len,
    const uint8_t *utf8,size_t utf8_len,bool unicode,size_t limit,
    const uint8_t **selected,size_t *length);
/* Text response field offsets for E1.20 and E1.37. Independent JSON/URI
 * and fixed language codes do not use this variable-label grammar. */
bool rdm_v51_label_layout(uint16_t pid,size_t *prefix,size_t *limit);
bool rdm_v51_label_response(uint16_t pid,const uint8_t *,size_t,bool unicode);
bool rdm_v51_tag_page_text_valid(const uint8_t *,size_t,bool unicode);
/* Negotiated controller text subset: DEVICE_LABEL SET, tag family and listed GET labels. */
bool rdm_v51_text_pid(uint16_t pid,uint8_t cc,bool response,
    const uint8_t *pd,size_t pdl);
#endif
