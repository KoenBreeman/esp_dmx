/**
 * @file rdm/lease_access.h
 * @brief Shared RDM RX data access via an explicit lease.
 *
 * RX decoding requires a valid RDM lease; NULL is not a TX-buffer fallback.
 * The calling decoder is responsible for validating lifetime and ownership.
 */

#pragma once

#include <stdint.h>
#include <stddef.h>
#include "rdm/include/types.h"
#include "dmx/include/types.h"
#include "dmx/include/service.h"

#ifdef __cplusplus
extern "C" {
#endif

bool rdm_read_header_from_data(const uint8_t *data, size_t frame_size,
                               rdm_header_t *header);

/**
 * @brief Get RX data from a caller-supplied RDM lease.
 *
 * This helper checks the lease flag and kind, not pool generation or registry
 * ownership. The calling decoder must hold the required lifetime/lease lock.
 * A NULL lease is rejected; TX uses its separate TX-specific path.
 *
 * @param driver The DMX driver instance
 * @param lease Required valid RDM lease
 * @return Pointer to leased RX data, or NULL when the lease is invalid
 */
static inline const uint8_t* rdm_get_rx_data(
    const dmx_driver_t *driver,
    const dmx_rx_lease_t *lease) {
  (void)driver;
  /* RX parsing requires an explicit, valid RDM lease.
   * TX-buffer parsing must use a separate TX-specific path.
   */
  if (lease != NULL && lease->valid &&
      lease->kind == DMX_RX_FRAME_KIND_RDM) {
    return lease->data;
  } else {
    return NULL;
  }
}

#ifdef __cplusplus
}
#endif
