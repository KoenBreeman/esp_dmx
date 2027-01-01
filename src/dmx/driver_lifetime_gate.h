#pragma once

#include <stdbool.h>

/* Caller holds the registry lock around these state transitions. Keeping the
 * predicate shared with host tests ensures every deleter uses the same gate. */
static inline bool dmx_driver_lifetime_delete_reserve(
    bool driver_present, bool *deleting, unsigned guards, unsigned leases) {
  if (!driver_present || deleting == NULL || *deleting || guards != 0 ||
      leases != 0) {
    return false;
  }
  *deleting = true;
  return true;
}

static inline void dmx_driver_lifetime_delete_cancel(bool *deleting) {
  if (deleting != NULL) *deleting = false;
}
