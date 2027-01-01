#pragma once
#include "ftc_messages.h"
#include "ftc_upload.h"
#include <string.h>

enum {
  FTC_FLAG_TEST_MODE = 0x0001,
  FTC_FLAG_DOWNLOAD = 0x0002,
  FTC_FLAG_RESERVED = 0x07fc
};

static inline void ftc_write_word(uint8_t *pd, uint16_t value) {
  pd[0] = (uint8_t) (value >> 8);
  pd[1] = (uint8_t) value;
}

static inline uint16_t ftc_read_word(const uint8_t *pd) {
  return (uint16_t) ((uint16_t) pd[0] << 8) | pd[1];
}

static inline bool ftc_initiate_set_valid(uint8_t session, uint8_t file, uint16_t flags,
                                          uint32_t size, uint16_t file_crc) {
  return session && session != 255 && file != 255 && !(flags & FTC_FLAG_RESERVED) &&
         (!(flags & FTC_FLAG_DOWNLOAD) || (!size && !file_crc && !(flags & FTC_FLAG_TEST_MODE)));
}

/* E1.37-4:2026 13.1.1 and 13.1.3, controller request PDL only.
 * The owner supplies session identity, negotiated version and file CRC.
 * Upload prefix must contain min(file size, 16) bytes. For download it
 * holds the optional owner-supplied key and file size/CRC must be zero. */
static inline bool ftc_encode_initiate_get(uint8_t file, uint16_t version,
                                          uint16_t flags, uint8_t *pd, size_t capacity) {
  if (!pd || capacity < 6 || file == 255 || (flags & FTC_FLAG_RESERVED)) return false;
  pd[0] = 0;
  pd[1] = file;
  ftc_write_word(pd + 2, version);
  ftc_write_word(pd + 4, flags);
  return true;
}

static inline bool ftc_encode_initiate_set(uint8_t session, uint8_t file, uint16_t version,
                                          uint16_t flags, uint32_t size, uint16_t file_crc,
                                          const uint8_t *prefix, size_t length,
                                          uint8_t *pd, size_t capacity) {
  if (!pd || capacity < 30 || length > 16 || (length && !prefix) ||
      !ftc_initiate_set_valid(session, file, flags, size, file_crc) ||
      (!(flags & FTC_FLAG_DOWNLOAD) && length != (size < 16 ? size : 16))) return false;
  if (length) memmove(pd + 10, prefix, length);
  memset(pd + 10 + length, 0, 16 - length);
  pd[0] = session;
  pd[1] = file;
  ftc_write_word(pd + 2, version);
  ftc_write_word(pd + 4, flags);
  ftc_write_word(pd + 6, (uint16_t) (size >> 16));
  ftc_write_word(pd + 8, (uint16_t) size);
  ftc_write_word(pd + 26, file_crc);
  ftc_write_word(pd + 28, ftc_packet_crc(pd, 28));
  return true;
}

typedef struct {
  uint8_t session, file;
  uint16_t version, flags, file_crc;
  uint32_t size;
  const uint8_t *prefix;
  size_t prefix_length;
} ftc_initiate_request_t;

/* E1.37-4:2026 13.1.3. Syntax only, after validating the addressed command.
 * The prefix is borrowed. Download exposes the fixed-width key field,
 * including padding; upload exposes just the offered file bytes. */
static inline bool ftc_decode_initiate_set(const uint8_t *pd, size_t length,
                                          ftc_initiate_request_t *out) {
  if (!out || !pd || !ftc_message_length(FTC_INITIATE, 0x30, length) ||
      ftc_read_word(pd + 28) != ftc_packet_crc(pd, 28)) return false;
  const uint16_t flags = ftc_read_word(pd + 4);
  const uint32_t size = ((uint32_t) ftc_read_word(pd + 6) << 16) | ftc_read_word(pd + 8);
  const uint16_t file_crc = ftc_read_word(pd + 26);
  if (!ftc_initiate_set_valid(pd[0], pd[1], flags, size, file_crc)) return false;
  const size_t n = (flags & FTC_FLAG_DOWNLOAD) || size >= 16 ? 16 : size;
  for (size_t i = n; i < 16; ++i)
    if (pd[10 + i]) return false;
  out->session = pd[0];
  out->file = pd[1];
  out->version = ftc_read_word(pd + 2);
  out->flags = flags;
  out->file_crc = file_crc;
  out->size = size;
  out->prefix = pd + 10;
  out->prefix_length = n;
  return true;
}

/* Sections 13.3.1/3: for both GET and SET, match the initiating mode and
 * direction. Encoding does not authorize or execute firmware activation. */
static inline bool ftc_encode_commit_request(uint8_t session, uint16_t initiate_flags,
                                             uint16_t flags, uint8_t *pd, size_t capacity) {
  if (!pd || capacity < 3 || !session || session == 255 ||
      (flags & FTC_FLAG_RESERVED) ||
      ((flags ^ initiate_flags) & (FTC_FLAG_TEST_MODE | FTC_FLAG_DOWNLOAD))) return false;
  pd[0] = session;
  ftc_write_word(pd + 1, flags);
  return true;
}

typedef struct {
  ftc_status_t status;
  uint16_t flags, calculated_crc;
  uint8_t expected_uid[6];
} ftc_commit_reply_t;

/* Only decode the complete, specified six-byte UID layout. A 14-byte
 * GET ACK still supports ftc_decode_status(), not full interpretation. */
static inline bool ftc_decode_commit_reply(uint8_t cc, const uint8_t *pd, size_t length,
                                           uint16_t expected_flags, ftc_commit_reply_t *out) {
  ftc_status_t status;
  if (!out || length != 15 || !ftc_decode_status(FTC_COMMIT, cc, pd, length, &status))
    return false;
  const uint16_t flags = ftc_read_word(pd + 5);
  if (flags != expected_flags) return false;
  out->status = status;
  out->flags = flags;
  out->calculated_crc = ftc_read_word(pd + 7);
  memcpy(out->expected_uid, pd + 9, sizeof(out->expected_uid));
  return true;
}
