#pragma once
#include "rdm_v54_inventory.h"
#include <string.h>

// Single serialized owner. Stable address for the entire endpoint lifetime.
// The caller supplies permanent storage disjoint from discovery scratch.
// Use the existing continuation slot to retain a pin through TX completion.
typedef struct {
  v54_view_t view;
  uint64_t *storage;
  size_t capacity;
  size_t pins;
} v54_pinned_t;

static inline bool v54_publish_inventory(v54_pinned_t *owner, uint16_t endpoint,
                                         const uint64_t *uids, size_t count) {
  if (!owner || !owner->storage || (count && !uids) ||
      count > owner->capacity || count > UINT16_MAX ||
      count > SIZE_MAX / sizeof(uint64_t))
    return false;
  const v54_responders_t *old = &owner->view.responders;
  v54_responders_t next = {endpoint, uids, count, old->change};
  if (owner->view.generation) {
    if (endpoint != old->endpoint)
      return false;
    // An identical list inherits the validation of the published view.
    if (count == old->count && (!count || !memcmp(old->uids, uids, count * sizeof(uint64_t))))
      return true;
    ++next.change;
  }
  if (owner->pins || owner->view.generation == UINT64_MAX)
    return false;
  v54_view_t prepared;
  if (!v54_view_responders(&prepared, &next, owner->view.generation + 1))
    return false;
  if (count)
    memmove(owner->storage, uids, count * sizeof(uint64_t));
  prepared.responders.uids = owner->storage;
  owner->view = prepared;
  return true;
}

static inline const v54_view_t *v54_pin_inventory(v54_pinned_t *owner) {
  if (!owner || !owner->view.generation || owner->pins == SIZE_MAX)
    return NULL;
  ++owner->pins;
  return &owner->view;
}

static inline bool v54_unpin_inventory(v54_pinned_t *owner, uint64_t generation) {
  if (!owner || !owner->pins || owner->view.generation != generation)
    return false;
  --owner->pins;
  return true;
}
