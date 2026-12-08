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
 * @brief Get RX data pointer, preferring passed-in lease if available.
 * 
 * This is the shared lease-selection logic used by rdm_read_header
 * and rdm_read_pd. It encapsulates the critical concurrent-safety check:
 * - If a valid RDM lease is passed in and not NULL, use it
 * - Otherwise, fall back to driver->rx_current_rdm_lease (if set)
 * - Otherwise, fall back to driver->dmx.data for legacy compatibility
 * 
 * By accepting an explicit lease parameter instead of always reading from
 * the shared driver->rx_current_rdm_lease field, we avoid racecondititions where
 * the ISR or concurrent requests could overwrite the lease while this
 * function is executing.
 * 
 * @param driver The DMX driver instance
 * @param lease Optional RDM lease; if NULL, may fall back to driver->rx_current_rdm_lease
 * @return Pointer to RX data (either from lease or driver buffer)
 */
static inline const uint8_t* rdm_get_rx_data(
    const dmx_driver_t *driver,
    const dmx_rx_lease_t *lease) {
  /* Prefer to read from the passed-in RDM lease if available.
   * If no lease is passed in, fall back to driver->rx_current_rdm_lease
   * (which should be set and protected by spinlock during handler execution).
   * Finally, fall back to driver->dmx.data for legacy compatibility.
   */
  if (lease != NULL && lease->valid &&
      lease->kind == DMX_RX_FRAME_KIND_RDM) {
    return lease->data;
  } else if (driver->rx_current_rdm_lease.valid &&
             driver->rx_current_rdm_lease.kind == DMX_RX_FRAME_KIND_RDM) {
    return driver->rx_current_rdm_lease.data;
  } else {
    return driver->dmx.data;
  }
}

#ifdef __cplusplus
}
#endif
