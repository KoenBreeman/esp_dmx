/**
 * @file rdm/lease_access.h
 * @brief Shared RDM data access via lease or driver buffer.
 * 
 * This header provides the common lease-selection logic used by both
 * rdm_read_header() and rdm_read_pd() to safely access RX data:
 * - Prefer RX lease if available and valid RDM type
 * - Fall back to driver->dmx.data for legacy compatibility
 * - Shared by production code and host tests (single source of truth)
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
 * @brief Get RX data pointer, using passed-in lease or legacy driver buffer.
 * 
 * This is the shared lease-selection logic used by rdm_read_header
 * and rdm_read_pd. It encapsulates the concurrent-safety check:
 * - If a valid RDM lease is passed in and not NULL, use it exclusively
 * - Otherwise, fall back to driver->dmx.data for legacy compatibility
 * 
 * By accepting an explicit lease parameter, we avoid race conditions where
 * concurrent ISR writes or other tasks could overwrite a shared lease.
 * Callers must pass the lease they acquired and want to read from; there is
 * no implicit fallback to a shared driver->rx_current_rdm_lease field.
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
