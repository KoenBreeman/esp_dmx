#include "rdm_v54_pinned.h"
#include "rdm_v54_route.h"
#include <assert.h>

static bool submit(void *ctx, uint64_t generation, uint16_t endpoint,
                   uint64_t uid, void *transaction) {
  unsigned *calls = ctx;
  ++*calls;
  assert(generation == 4 && endpoint == 2 && uid == *(uint64_t *)transaction);
  return *calls < 4;
}

int main(void) {
  const uint64_t base = UINT64_C(1) << 32;
  uint64_t ids[] = {base + 1, base + 3, base + 5};
  v54_responders_t inventory = {2, ids, 3, 0};
  v54_view_t view = {0};
  unsigned calls = 0;
  assert(v54_view_responders(&view, &inventory, 4));
  for (uint64_t uid = base; uid <= base + 6; ++uid) {
    assert(!v54_route(&view, 3, 2, uid, &uid, submit, &calls));
    assert(!v54_route(&view, 4, 1, uid, &uid, submit, &calls));
    assert(v54_route(&view, 4, 2, uid, &uid, submit, &calls) == (uid % 2 == 1));
  }
  assert(calls == 3);
  assert(!v54_route(&view, 4, 2, ids[0], ids, submit, &calls));
  uint64_t storage[3];
  v54_pinned_t owner = {.storage = storage, .capacity = 3};
  assert(!v54_pin_inventory(&owner));
  assert(v54_publish_inventory(&owner, 2, ids, 3));
  const v54_view_t *pin = v54_pin_inventory(&owner);
  assert(pin && pin->generation == 1);
  assert(v54_publish_inventory(&owner, 2, ids, 3));
  assert(!v54_publish_inventory(&owner, 2, ids, 2));
  assert(!v54_unpin_inventory(&owner, 2));
  assert(v54_unpin_inventory(&owner, 1));
  assert(!v54_unpin_inventory(&owner, 1));
  assert(v54_publish_inventory(&owner, 2, ids, 2));
  assert(owner.view.generation == 2 && owner.view.responders.change == 1);
  assert(!v54_route(&owner.view, 1, 2, ids[0], ids, submit, &calls));
  assert(calls == 4);
}
