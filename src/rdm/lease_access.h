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
#include "dmx/include/types.h"
#include "dmx/include/service.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Get RX data pointer, preferring lease if available.
 * 
 * This is the shared lease-selection logic used by rdm_read_header
 * and rdm_read_pd. It encapsulates the critical concurrent-safety check:
 * - If a valid RDM lease exists in rx_current_rdm_lease, use it
 * - Otherwise, fall back to driver->dmx.data
 * 
 * @param driver The DMX driver instance
 * @return Pointer to RX data (either from lease or driver buffer)
 */
static inline const uint8_t* rdm_get_rx_data(const dmx_driver_t *driver) {
  /* Prefer to read from the current RDM lease (from pool) if available,
   * which protects against ISR modifying driver->dmx.data concurrently.
   * Fall back to driver->dmx.data for legacy compatibility.
   */
  if (driver->rx_current_rdm_lease.valid &&
      driver->rx_current_rdm_lease.kind == DMX_RX_FRAME_KIND_RDM) {
    return driver->rx_current_rdm_lease.data;
  } else {
    return driver->dmx.data;
  }
}

#ifdef __cplusplus
}
#endif
