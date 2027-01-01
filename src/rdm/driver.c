#include <ctype.h>
#include <string.h>

#include "dmx/hal/include/timer.h"
#include "dmx/hal/include/uart.h"
#include "dmx/include/driver.h"
#include "dmx/include/parameter.h"
#include "dmx/include/service.h"
#include "endian.h"
#include "rdm/include/driver.h"
#include "rdm/include/uid.h"
#include "rdm/lease_access.h"

#include "esp_idf_version.h"
#include <stdlib.h>

static bool rdm_rx_lease_lock(dmx_driver_t *driver,
                              const dmx_rx_lease_t *lease) {
  if (lease == NULL) return true;
  if (!xSemaphoreTakeRecursive(driver->mux, 0)) return false;
  bool matches;
  taskENTER_CRITICAL(DMX_SPINLOCK(driver->dmx_num));
  /* Only the responder's explicitly registered private view may bypass
   * pool validation. The recursive mutex protects its lifetime. */
  const bool private_view =
      lease == driver->rx_responder_snapshot &&
      lease->owner == NULL && lease->valid &&
      lease->data != NULL && lease->metadata.size > 0 &&
      lease->metadata.size <= sizeof(driver->rx_pending_rdm_data);
  matches = lease->kind == DMX_RX_FRAME_KIND_RDM &&
      (private_view || dmx_rx_pool_lease_is_valid(&driver->rx_pool, lease));
  taskEXIT_CRITICAL(DMX_SPINLOCK(driver->dmx_num));
  if (!matches) xSemaphoreGiveRecursive(driver->mux);
  return matches;
}

static size_t rdm_format_encode(void *restrict dest,
                                const char *restrict format,
                                const void *restrict src, size_t src_size,
                                size_t dest_size, bool encode_nulls) {
  assert(dest != NULL);
  assert(rdm_format_is_valid(format));
  assert(src != NULL);

  if (format == NULL || *format == '\0') return 0;
  size_t encoded = 0;
  while (src_size > 0) {
    const size_t before = src_size;
    const char *f = format;
    for (char c = *f; c != '\0'; c = *(++f)) {
      // Skip whitespaces
      if (c == ' ') {
        continue;
      }

      // Check for terminator
      if (c == '$') {
        return encoded;
      }

      // Copy the token to the destination buffer
      size_t token_size;
      if (c >= 'A' && c <= 'Z') {
        c = c - 'A' + 'a';  // Convert token to lowercase
      }
      if (c == 'b') {
        token_size = sizeof(uint8_t);
        if (src_size < token_size) return SIZE_MAX;
        if (dest_size < token_size) return encoded;
        memcpy(dest, src, token_size);
        // Don't need to swap endianness on single byte
        encoded += token_size;
      } else if (c == 'w') {
        token_size = sizeof(uint16_t);
        if (src_size < token_size) return SIZE_MAX;
        if (dest_size < token_size) return encoded;
        uint16_t word;
        memcpy(&word, src, sizeof(word));
        word = bswap16(word);
        memcpy(dest, &word, sizeof(word));
        encoded += token_size;
      } else if (c == 'd') {
        token_size = sizeof(uint32_t);
        if (src_size < token_size) return SIZE_MAX;
        if (dest_size < token_size) return encoded;
        uint32_t word;
        memcpy(&word, src, sizeof(word));
        word = bswap32(word);
        memcpy(dest, &word, sizeof(word));
        encoded += token_size;
      } else if (c == 'u' || c == 'v') {
        token_size = sizeof(rdm_uid_t);
        if (c == 'v' && src_size < token_size) {
          /* A partial UID is malformed, not an absent optional UID. */
          return SIZE_MAX;
        }
        if (c == 'v' && rdm_uid_is_null(src)) {
          // Handle condition where an optional UID was not provided
          if (encode_nulls && dest_size >= token_size) {
            memset(dest, 0, token_size);
            encoded += token_size;
          }
          return encoded;
        }
        if (src_size < token_size) return SIZE_MAX;
        if (dest_size < token_size) return encoded;
        memcpy(dest, src, token_size);
        rdm_uid_t *const uid = dest;
        uid->man_id = bswap16(uid->man_id);
        uid->dev_id = bswap32(uid->dev_id);
        encoded += token_size;
        if (c == 'v') {
          return encoded;
        }
      } else if (c == 'a') {
        token_size = strnlen(src, (src_size < 32 ? src_size : 32));
        if (dest_size == 0) return encoded;
        const size_t capacity = dest_size - (encode_nulls ? 1 : 0);
        if (token_size > capacity) token_size = capacity;
        memcpy(dest, src, token_size);
        if (encode_nulls) {
          // Only null-terminate the string if desired by the caller
          ((uint8_t *)dest)[token_size] = '\0';
          token_size += 1;
        }
        encoded += token_size;
        return encoded;
      } else if (c == 'x') {
        // Copy the hex literal format string to a null-terminated string
        char str[3];
        str[2] = '\0';
        memcpy(str, (f + 1), 2);

        // Get the hex literal as an integer and copy it to the destination
        token_size = sizeof(uint8_t);
        if (dest_size < token_size) return encoded;
        const uint8_t literal = (uint8_t)strtol(str, NULL, 16);
        memcpy(dest, &literal, token_size);
        encoded += token_size;
        // Don't need to swap endianness on single byte
        f += 2;  // Skip to the next token
      } else {
        abort(); /* Unknown format token */
      }

      // Update cursor
      dest += token_size;
      src += token_size;
      src_size -= token_size;
      dest_size -= token_size;
      if (src_size == 0) {
        /* An absent optional UID still initializes the caller's output. */
        const char *next = f + 1;
        while (*next == ' ') ++next;
        if (encode_nulls && (*next == 'v' || *next == 'V') &&
            dest_size >= sizeof(rdm_uid_t)) {
          memset(dest, 0, sizeof(rdm_uid_t));
          encoded += sizeof(rdm_uid_t);
        }
        return encoded;
      }
    }
    if (src_size == before) return encoded;
  }

  return encoded;
}

static bool DMX_ISR_ATTR rdm_read_header_impl(const uint8_t *data, size_t frame_size,
                                             rdm_header_t *header) {
  if (data == NULL || header == NULL || frame_size == 0) return false;

  uint16_t checksum = 0;

  // Check if packet is standard RDM packet or RDM discovery response packet
  if (frame_size >= 26 && data[0] == RDM_SC && data[1] == RDM_SUB_SC) {
    // Verify checksum
    const uint8_t message_len = data[2];
    if (message_len < 24 || message_len != 24 + data[23] || frame_size < (size_t)message_len + 2) return false;
    for (int i = 0; i < message_len; ++i) {
      checksum += data[i];
    }
    if (checksum != (((uint16_t)data[message_len] << 8) | data[message_len + 1])) {
      return false;
    }

    // Copy the header without function calls for IRAM ISR
    if (header != NULL) {
      for (int i = 0; i < sizeof(rdm_header_t); ++i) {
        ((uint8_t *)header)[i] = data[i];
      }
      header->dest_uid.man_id = bswap16(header->dest_uid.man_id);
      header->dest_uid.dev_id = bswap32(header->dest_uid.dev_id);
      header->src_uid.man_id = bswap16(header->src_uid.man_id);
      header->src_uid.dev_id = bswap32(header->src_uid.dev_id);
      header->sub_device = bswap16(header->sub_device);
      header->pid = bswap16(header->pid);
    }

    return true;
  } else if (*data == RDM_PREAMBLE || *data == RDM_DELIMITER) {
    // Get and verify the preamble length (must be <= 7 bytes)
    int preamble_len = 0;
    for (; preamble_len <= 7 && (size_t)preamble_len + 1 < frame_size; ++preamble_len) {
      if (data[preamble_len] == RDM_DELIMITER) break;
      if (data[preamble_len] != RDM_PREAMBLE) return false;
    }
    if (preamble_len > 7 ||
        frame_size < (size_t)preamble_len + 17 ||
        data[preamble_len] != RDM_DELIMITER) {
      return false;
    }
    data += preamble_len + 1;

    /* Validate the mandatory bit masks in all encoded UID
     * and checksum byte pairs before decoding them. */
    for (int i = 0; i < 16; i += 2) {
      if ((data[i] & 0xaa) != 0xaa ||
          (data[i + 1] & 0x55) != 0x55) {
        return false;
      }
    }

    // Verify checksum
    for (int i = 0; i < 12; ++i) {
      checksum += data[i];
    }
    if (checksum != (((data[12] & data[13]) << 8) | (data[14] & data[15]))) {
      return false;
    }

    // Copy the header without function calls for IRAM ISR
    if (header != NULL) {
      // Decode the EUID
      uint8_t euid_buf[6];
      for (int i = 0, j = 0; i < sizeof(euid_buf); ++i, j += 2) {
        euid_buf[i] = data[j] & data[j + 1];
      }

      for (int i = 0; i < sizeof(rdm_uid_t); ++i) {
        ((uint8_t *)&header->src_uid)[i] = euid_buf[i];
      }
      header->message_len = preamble_len + 17;
      header->dest_uid.man_id = RDM_UID_BROADCAST_ALL.man_id;
      header->dest_uid.dev_id = RDM_UID_BROADCAST_ALL.dev_id;
      header->src_uid.man_id = bswap16(header->src_uid.man_id);
      header->src_uid.dev_id = bswap32(header->src_uid.dev_id);
      header->tn = 0;
      header->response_type = RDM_RESPONSE_TYPE_ACK;
      header->message_count = 0;
      header->sub_device = RDM_SUB_DEVICE_ROOT;
      header->cc = RDM_CC_DISC_COMMAND_RESPONSE;
      header->pid = RDM_PID_DISC_UNIQUE_BRANCH;
      header->pdl = 0;
    }

    return true;
  }

  return false;
}

bool rdm_read_header_from_data(const uint8_t *data, size_t frame_size,
                               rdm_header_t *header) {
  return rdm_read_header_impl(data, frame_size, header);
}

bool rdm_read_header_with_lease(dmx_port_t dmx_num, const dmx_rx_lease_t *lease,
                     rdm_header_t *header) {
  DMX_DRIVER_GUARD_OR_RETURN(dmx_num, false);
  if (!rdm_rx_lease_lock(_dmx_driver_guard.driver, lease)) return false;
  bool valid = rdm_read_header_impl(rdm_get_rx_data(_dmx_driver_guard.driver, lease), lease != NULL ? lease->metadata.size : 0, header);
  if (lease != NULL)
    xSemaphoreGiveRecursive(_dmx_driver_guard.driver->mux);
  return valid;
}

/* UART ISR-only entrypoint. The UART teardown disables and synchronizes its
 * ISR before driver storage is released; task callers must use the guarded API. */
bool DMX_ISR_ATTR rdm_read_header_isr(dmx_port_t dmx_num, size_t frame_size,
                                      rdm_header_t *header) {
  if (dmx_num >= DMX_NUM_MAX) return false;
  dmx_driver_t *driver = dmx_driver[dmx_num];
  return driver != NULL &&
      rdm_read_header_impl(driver->rx_staging_data, frame_size, header);
}

size_t rdm_read_pd_with_lease(dmx_port_t dmx_num, const dmx_rx_lease_t *lease,
                   const char *format, void *destination, size_t size) {
  DMX_DRIVER_GUARD_OR_RETURN(dmx_num, 0);
  DMX_CHECK(dmx_num < DMX_NUM_MAX, 0, "dmx_num error");
  DMX_CHECK(rdm_format_is_valid(format), 0, "format is invalid");
  DMX_CHECK(format != NULL || destination == NULL, 0, "format is null");
  DMX_CHECK(dmx_driver_is_installed(dmx_num), 0, "driver is not installed");

  dmx_driver_t *const driver = _dmx_driver_guard.driver;

  if (!rdm_rx_lease_lock(driver, lease)) return 0;

  /* Get RX data, preferring passed-in lease if available */
  const uint8_t *data = rdm_get_rx_data(driver, lease);
  if (data == NULL) {
    if (lease != NULL) xSemaphoreGiveRecursive(driver->mux);
    return 0;
  }

  // Validate PDL against the captured frame length.
  const size_t frame_size = lease != NULL ? lease->metadata.size : 0;
  if (frame_size < 26 || data[0] != RDM_SC || data[1] != RDM_SUB_SC) {
    if (lease != NULL) xSemaphoreGiveRecursive(driver->mux);
    return 0;
  }
  const size_t pdl = data[23];
  if (pdl > 231 || pdl > frame_size - 26) {
    if (lease != NULL) xSemaphoreGiveRecursive(driver->mux);
    return 0;
  }

  // Deserialize the parameter data into the destination buffer
  if (destination != NULL) {
    const bool encode_nulls = true;
    const uint8_t *pd = &data[24];
    if (rdm_format_encode(destination, format, pd, pdl, size, encode_nulls) == SIZE_MAX) {
      xSemaphoreGiveRecursive(driver->mux);
      return 0;
    }
  }

  if (lease != NULL) xSemaphoreGiveRecursive(driver->mux);
  return pdl;
}

size_t DMX_RDM_TASK_ATTR rdm_write(dmx_port_t dmx_num, const rdm_header_t *header,
                 const char *format, const void *pd) {
  DMX_DRIVER_GUARD_OR_RETURN(dmx_num, 0);
  DMX_CHECK(dmx_num < DMX_NUM_MAX, 0, "dmx_num error");
  DMX_CHECK(header != NULL, 0, "header is null");
  DMX_CHECK(
      header->message_len >= 24 && header->message_len == 24 + header->pdl, 0,
      "header->message_len error");
  DMX_CHECK(rdm_cc_is_valid(header->cc), 0, "header->cc error");
  DMX_CHECK(header->pdl <= 231, 0, "header->pdl error");
  if (rdm_cc_is_request(header->cc)) {
    DMX_CHECK(header->sub_device <= RDM_SUB_DEVICE_WIRE_MAX ||
                  (header->sub_device == RDM_SUB_DEVICE_ALL &&
                   header->cc == RDM_CC_SET_COMMAND),
              0, "header->sub_device error");
    DMX_CHECK(header->port_id > 0, 0, "header->port_id error");
  } else {
    DMX_CHECK(header->sub_device <= RDM_SUB_DEVICE_WIRE_MAX ||
                  header->sub_device == RDM_SUB_DEVICE_ALL ||
                  header->response_type == RDM_RESPONSE_TYPE_NACK_REASON,
              0, "header->sub_device error");
    DMX_CHECK(rdm_response_type_is_valid(header->response_type), 0,
              "header->response_type error");
  }
  DMX_CHECK(rdm_format_is_valid(format), 0, "format is invalid");
  DMX_CHECK(header->pdl == 0 || (format != NULL && pd != NULL), 0,
            "pd or format is null");
  DMX_CHECK(dmx_driver_is_installed(dmx_num), 0, "driver is not installed");

  dmx_driver_t *const driver = dmx_driver[dmx_num];

  if (!xSemaphoreTakeRecursive(driver->mux, 0)) {
    return 0;
  }

  taskENTER_CRITICAL(DMX_SPINLOCK(dmx_num));
  const TaskHandle_t owner_task = xTaskGetCurrentTaskHandle();

  const bool owner_allowed =
#ifdef DMX_HAS_AUTO_TX
      (!driver->automatic || (driver->controller_owner == owner_task &&
                              dmx_auto_granted_locked(driver))) &&
#endif
      (driver->controller_owner == NULL ||
       driver->controller_owner == owner_task) &&
      (driver->discovery_owner == NULL ||
       driver->discovery_owner == owner_task);
  const bool tx_allowed =
      owner_allowed && driver->dmx.status != DMX_STATUS_SENDING;
  taskEXIT_CRITICAL(DMX_SPINLOCK(dmx_num));

  if (!tx_allowed) {
    xSemaphoreGiveRecursive(driver->mux);
    return 0;
  }

  /* Encode privately, then publish the complete packet atomically. */
  _Static_assert(sizeof(rdm_header_t) == 24 && sizeof(rdm_uid_t) == 6,
                 "RDM encoder requires packed wire types");
  _Static_assert(RDM_PD_SIZE_MAX == 231, "invalid RDM payload limit");
  uint8_t encoded[24 + RDM_PD_SIZE_MAX + 2] = {0};

  // Encode a standard RDM packet or a RDM_CC_DISC_COMMAND_RESPONSE packet
  size_t written;
  const bool encode_nulls = false;
  if (header->cc == RDM_CC_DISC_COMMAND_RESPONSE &&
      header->pid == RDM_PID_DISC_UNIQUE_BRANCH) {
    // Encode the preamble bytes
    const size_t preamble_len = 7;
    memset(encoded, RDM_PREAMBLE, preamble_len);
    encoded[preamble_len] = RDM_DELIMITER;
    uint8_t *data = &encoded[preamble_len + 1];

    // Encode the UID and calculate the checksum
    uint8_t uid[6];
    ((rdm_uid_t *)uid)->man_id = bswap16(header->src_uid.man_id);
    ((rdm_uid_t *)uid)->dev_id = bswap32(header->src_uid.dev_id);
    uint16_t checksum = 0;
    for (int i = 0, j = 0; j < sizeof(rdm_uid_t); i += 2, ++j) {
      data[i] = uid[j] | 0xaa;
      data[i + 1] = uid[j] | 0x55;
      checksum += uid[j] + (0xaa | 0x55);
    }

    // Encode the checksum
    const int cs_offset = sizeof(rdm_uid_t) * 2;
    data[cs_offset + 0] = (uint8_t)(checksum >> 8) | 0xaa;
    data[cs_offset + 1] = (uint8_t)(checksum >> 8) | 0x55;
    data[cs_offset + 2] = (uint8_t)(checksum) | 0xaa;
    data[cs_offset + 3] = (uint8_t)(checksum) | 0x55;

    // Update written size
    written = preamble_len + 1 + 16;
  } else {
    // Serialize the fixed RDM wire header directly.
    // Parameter data continues to use the generic encoder.
    encoded[0] = RDM_SC;
    encoded[1] = RDM_SUB_SC;
    encoded[2] = header->message_len;

    encoded[3] = (uint8_t)(header->dest_uid.man_id >> 8);
    encoded[4] = (uint8_t)header->dest_uid.man_id;
    encoded[5] = (uint8_t)(header->dest_uid.dev_id >> 24);
    encoded[6] = (uint8_t)(header->dest_uid.dev_id >> 16);
    encoded[7] = (uint8_t)(header->dest_uid.dev_id >> 8);
    encoded[8] = (uint8_t)header->dest_uid.dev_id;

    encoded[9] = (uint8_t)(header->src_uid.man_id >> 8);
    encoded[10] = (uint8_t)header->src_uid.man_id;
    encoded[11] = (uint8_t)(header->src_uid.dev_id >> 24);
    encoded[12] = (uint8_t)(header->src_uid.dev_id >> 16);
    encoded[13] = (uint8_t)(header->src_uid.dev_id >> 8);
    encoded[14] = (uint8_t)header->src_uid.dev_id;

    encoded[15] = header->tn;
    encoded[16] = header->port_id;
    encoded[17] = header->message_count;
    encoded[18] = (uint8_t)(header->sub_device >> 8);
    encoded[19] = (uint8_t)header->sub_device;
    encoded[20] = header->cc;
    encoded[21] = (uint8_t)(header->pid >> 8);
    encoded[22] = (uint8_t)header->pid;
    encoded[23] = header->pdl;
    size_t message_len;
    void *data = &encoded[24];
    if (pd != NULL && header->pdl > 0) {
      size_t pdl =
          rdm_format_encode(data, format, pd, header->pdl, sizeof(encoded) - 26, encode_nulls);
      if (pdl == 0 || pdl > sizeof(encoded) - 26) {
        xSemaphoreGiveRecursive(driver->mux);
        return 0;
      }
      if (header->pdl != pdl) {
        message_len = 24 + pdl;
        encoded[2] = message_len;  // Encode updated message_len
        encoded[23] = pdl;         // Encode updated pdl
      } else {
        message_len = header->message_len;
      }
      data += pdl;
    } else {
      message_len = 24;
    }

    if (message_len > sizeof(encoded) - 2 || data != encoded + message_len) {
      xSemaphoreGiveRecursive(driver->mux);
      return 0;
    }
    // Calculate and serialize the checksum
    uint16_t checksum = RDM_SC + RDM_SUB_SC;
    for (int i = 2; i < message_len; ++i) {
      checksum += encoded[i];
    }
    checksum = bswap16(checksum);
    memcpy(data, &checksum, sizeof(checksum));

    written = message_len + 2;
  }

  taskENTER_CRITICAL(DMX_SPINLOCK(dmx_num));

  if (driver->dmx.status == DMX_STATUS_SENDING ||
      written == 0 || written > sizeof(encoded)) {
    taskEXIT_CRITICAL(DMX_SPINLOCK(dmx_num));
    xSemaphoreGiveRecursive(driver->mux);
    return 0;
  }

  memcpy(driver->dmx.data, encoded, written);

  taskEXIT_CRITICAL(DMX_SPINLOCK(dmx_num));
  xSemaphoreGiveRecursive(driver->mux);

  return written;
}

bool rdm_format_is_valid(const char *format) {
  if (format == NULL) {
    return true;
  }

  size_t parameter_size = 0;

  bool format_is_terminated = false;
  for (char c = *format; c != '\0'; c = *(++format)) {
    // Skip spaces
    if (c == ' ') {
      continue;
    }

    // Get the size of the current token
    size_t token_size;
    switch (c) {
      case 'b':
      case 'B':
        token_size = sizeof(uint8_t);
        break;
      case 'w':
      case 'W':
        token_size = sizeof(uint16_t);
        break;
      case 'd':
      case 'D':
        token_size = sizeof(uint32_t);
        break;
      case 'u':
      case 'U':
        token_size = sizeof(rdm_uid_t);
        break;
      case 'v':
      case 'V':
        token_size = sizeof(rdm_uid_t);
        format_is_terminated = true;
        break;
      case 'x':
      case 'X':
        token_size = sizeof(uint8_t);
        for (int i = 0; i < 2; ++i) {
          c = *(++format);
          if (!isxdigit(c)) {
            return false;  // Hex literals must be 2 characters wide
          }
        }
        break;
      case 'a':
      case 'A':
        token_size = 32;  // ASCII fields can be up to 32 bytes
        format_is_terminated = true;
        break;
      case '$':
        token_size = 0;
        format_is_terminated = true;
        break;
      default:
        return false;  // Unknown symbol
    }

    // Update the parameter size with the new token
    parameter_size += token_size;
    if (parameter_size > 231) {
      return false;  // Parameter size is too big
    }

    // End loop if parameter is terminated
    if (format_is_terminated) {
      break;
    }
  }

  if (format_is_terminated) {
    ++format;
    if (*format != '\0' && *format != '$') {
      return false;  // Invalid token after terminator
    }
  } else {
    // Get the maximum possible size if parameter is unterminated
    if (parameter_size > 0) {
      parameter_size = 231 - (231 % parameter_size);
    }
  }

  return parameter_size > 0;
}
