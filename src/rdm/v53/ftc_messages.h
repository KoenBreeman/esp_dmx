#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// ANSI E1.37-4:2026 Appendix A, section 13. Only positive ACK shapes.
// Call after transport checks. This table does not advertise any PID.
enum {
  FTC_INITIATE = 0x1200,
  FTC_TRANSFER_UPLOAD = 0x1201,
  FTC_COMMIT = 0x1202,
  FTC_CANCEL = 0x1203,
  FTC_FILELIST = 0x1204,
  FTC_TRANSFER_DOWNLOAD = 0x1205
};

static inline bool ftc_message_length(uint16_t pid, uint8_t cc, size_t n) {
  const bool get = cc == 0x20 || cc == 0x21;
  const bool response = cc == 0x21 || cc == 0x31;
  if (!get && cc != 0x30 && cc != 0x31)
    return false;
  switch (pid) {
    case FTC_INITIATE:
      return n == (response ? 34u : (get ? 6u : 30u));
    case FTC_TRANSFER_UPLOAD:
      if (response)
        return n == 9;
      return get ? n == 1 : (n >= 7 && n <= 231);
    case FTC_COMMIT:
      return response ? (n == 15 || (get && n == 14)) : n == 3;
    case FTC_CANCEL:
      return !get && n == (response ? 5u : 1u);
    case FTC_FILELIST:
      return get && (response ? (n >= 43 && n <= 215 && n % 43 == 0) : n == 0);
    case FTC_TRANSFER_DOWNLOAD:
      return get && (response ? (n >= 8 && n <= 231) : n == 6);
    default:
      return false;
  }
}

typedef struct {
  uint8_t code;
  uint32_t data;
} ftc_status_t;

/* ACK parameter data only. Call after transport identity and checksum
 * checks. Preserve unknown status codes without interpreting success. */
static inline bool ftc_decode_status(uint16_t pid, uint8_t cc, const uint8_t *pd,
                                     size_t length, ftc_status_t *out) {
  if (!pd || !out || (cc != 0x21 && cc != 0x31) || pid == FTC_FILELIST ||
      !ftc_message_length(pid, cc, length))
    return false;
  out->code = pd[0];
  out->data = ((uint32_t) pd[1] << 24) | ((uint32_t) pd[2] << 16) |
               ((uint32_t) pd[3] << 8) | pd[4];
  return true;
}

/* Both upload ACK variants carry the responder's offset after the status. */
static inline bool ftc_decode_upload_status(uint8_t cc, const uint8_t *pd,
                                            size_t length, ftc_status_t *status,
                                            uint32_t *offset) {
  if (!offset || !ftc_decode_status(FTC_TRANSFER_UPLOAD, cc, pd, length, status))
    return false;
  *offset = ((uint32_t) pd[5] << 24) | ((uint32_t) pd[6] << 16) |
             ((uint32_t) pd[7] << 8) | pd[8];
  return true;
}
