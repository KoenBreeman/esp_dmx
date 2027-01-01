#pragma once
#include "ftc_messages.h"
#include "ftc_upload.h"

/* E1.37-4:2026 13.5-13.6. Standard download commands only. The caller
 * owns authentication, sequence, timing, retry limits and storage. */
enum {
  FTC_DOWNLOAD_NEXT = 1,
  FTC_DOWNLOAD_RESEND = 2,
  FTC_DOWNLOAD_FILE_CRC = 3
};

static inline bool ftc_encode_download_request(uint8_t session, uint8_t command,
                                               uint8_t *out, size_t capacity) {
  if (!out || capacity < 6 || !session || session == 255 ||
      command < FTC_DOWNLOAD_NEXT || command > FTC_DOWNLOAD_FILE_CRC)
    return false;
  out[0] = session;
  out[1] = command;
  out[2] = out[3] = out[4] = out[5] = 0;
  return true;
}

typedef struct {
  uint8_t status;
  uint32_t response_data;
  const uint8_t *data;
  size_t length;
} ftc_download_reply_t;

/* Borrowed wire bytes, not a transfer-completion or trust decision.
 * The owner interprets the returned status before consuming file bytes. */
static inline bool ftc_decode_download_reply(const uint8_t *pd, size_t length,
                                             uint8_t session, bool packet_crc,
                                             ftc_download_reply_t *out) {
  ftc_status_t status;
  if (!out || !session || session == 255 ||
      !ftc_decode_status(FTC_TRANSFER_DOWNLOAD, 0x21, pd, length, &status) || pd[5] != session)
    return false;
  uint16_t crc = (uint16_t) ((uint16_t) pd[length - 2] << 8) | pd[length - 1];
  if (crc != (packet_crc ? ftc_packet_crc(pd, length - 2) : 0))
    return false;
  out->status = status.code;
  out->response_data = status.data;
  out->data = pd + 6;
  out->length = length - 8;
  return true;
}

typedef struct {
  uint8_t id;
  uint32_t capabilities;
  const uint8_t *description;  /* exactly 32 bytes, not necessarily terminated */
  const uint8_t *suffix;       /* exactly 6 bytes, not necessarily terminated */
} ftc_file_entry_t;

/* Validate one page against a caller-owned 32-byte ID bitmap accumulated
 * for this response sequence. Reset the bitmap before requesting page one.
 * On failure no IDs are added and the page must not be consumed. */
static inline bool ftc_filelist_page(const uint8_t *pd, size_t length, uint8_t seen[32]) {
  if (!pd || !seen || !ftc_message_length(FTC_FILELIST, 0x21, length))
    return false;
  for (size_t i = 0; i < length; i += 43) {
    uint8_t id = pd[i];
    if (!id || id == 255 || (seen[id / 8] & (1u << (id % 8))))
      return false;
    for (size_t j = 0; j < i; j += 43)
      if (pd[j] == id)
        return false;
  }
  for (size_t i = 0; i < length; i += 43)
    seen[pd[i] / 8] |= (uint8_t) (1u << (pd[i] % 8));
  return true;
}

/* Iterate an already validated page; the returned text is borrowed. */
static inline bool ftc_filelist_entry(const uint8_t *pd, size_t length, size_t index,
                                      ftc_file_entry_t *out) {
  if (!pd || !out || !ftc_message_length(FTC_FILELIST, 0x21, length) || index >= length / 43)
    return false;
  const uint8_t *p = pd + index * 43;
  out->id = p[0];
  out->capabilities = ((uint32_t) p[1] << 24) | ((uint32_t) p[2] << 16) |
                       ((uint32_t) p[3] << 8) | p[4];
  out->description = p + 5;
  out->suffix = p + 37;
  return true;
}
