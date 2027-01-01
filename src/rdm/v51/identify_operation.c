#include "identify_operation.h"

#include <string.h>

#define V51_IDENTIFY_MAX_SUBDEVICE 512u

static size_t find_index(const v51_identify_ops_t *owner, v51_identify_op_id_t id) {
  if (!owner || !owner->slots || !id.id || !id.generation) return SIZE_MAX;
  for (size_t i = 0; i < owner->capacity; ++i) {
    const v51_identify_op_t *op = &owner->slots[i];
    if (op->state != V51_IDENTIFY_OP_FREE && op->identity.id == id.id &&
        op->identity.generation == id.generation && op->identity.sub_device == id.sub_device)
      return i;
  }
  return SIZE_MAX;
}

static v51_identify_op_t *find(v51_identify_ops_t *owner, v51_identify_op_id_t id) {
  const size_t index = find_index(owner, id);
  return index == SIZE_MAX ? NULL : &owner->slots[index];
}

const v51_identify_op_t *v51_identify_op_find(const v51_identify_ops_t *owner,
                                              v51_identify_op_id_t id) {
  const size_t index = find_index(owner, id);
  return index == SIZE_MAX ? NULL : &owner->slots[index];
}

bool v51_identify_ops_init(v51_identify_ops_t *owner, v51_identify_op_t *slots, size_t capacity,
                           uint64_t generation) {
  if (!owner || owner->slots || !slots || !capacity || !generation ||
      capacity > V51_IDENTIFY_MAX_SUBDEVICE + 1u)
    return false;
  memset(slots, 0, capacity * sizeof(*slots));
  *owner = (v51_identify_ops_t){
      .slots = slots, .capacity = capacity, .generation = generation, .accepting = true};
  return true;
}

bool v51_identify_op_reserve(v51_identify_ops_t *owner, uint16_t sd, bool active,
                             v51_identify_op_kind_t kind, v51_identify_op_id_t *id) {
  if (!owner || !owner->slots || !owner->accepting || !id || sd > V51_IDENTIFY_MAX_SUBDEVICE ||
      kind < V51_IDENTIFY_OP_UNICAST || kind > V51_IDENTIFY_OP_EXPIRY ||
      (kind == V51_IDENTIFY_OP_EXPIRY && active) || owner->last_id == UINT64_MAX)
    return false;
  v51_identify_op_t *free_slot = NULL;
  for (size_t i = 0; i < owner->capacity; ++i) {
    v51_identify_op_t *op = &owner->slots[i];
    if (op->state == V51_IDENTIFY_OP_FREE) {
      if (!free_slot) free_slot = op;
    } else if (op->identity.sub_device == sd) {
      return false;
    }
  }
  if (!free_slot) return false;
  const v51_identify_op_id_t next = {++owner->last_id, owner->generation, sd};
  *free_slot = (v51_identify_op_t){
      .identity = next, .state = V51_IDENTIFY_OP_RESERVED, .kind = kind, .active = active};
  *id = next;
  return true;
}

bool v51_identify_op_arm(v51_identify_ops_t *owner, v51_identify_op_id_t id, uint64_t token) {
  v51_identify_op_t *op = find(owner, id);
  if (!op || !owner->accepting || id.generation != owner->generation ||
      op->state != V51_IDENTIFY_OP_RESERVED ||
      ((op->kind == V51_IDENTIFY_OP_UNICAST) != (token != 0)))
    return false;
  op->response_token = token;
  op->state = V51_IDENTIFY_OP_READY;
  return true;
}

bool v51_identify_op_start(v51_identify_ops_t *owner, v51_identify_op_id_t id) {
  v51_identify_op_t *op = find(owner, id);
  if (!op || !owner->accepting || id.generation != owner->generation ||
      op->state != V51_IDENTIFY_OP_READY) return false;
  op->state = V51_IDENTIFY_OP_RUNNING;
  return true;
}

bool v51_identify_op_confirm(v51_identify_ops_t *owner, v51_identify_op_id_t id,
                             v51_identify_result_t result) {
  v51_identify_op_t *op = find(owner, id);
  if (!op || !owner->accepting || id.generation != owner->generation ||
      op->state != V51_IDENTIFY_OP_RUNNING ||
      result < V51_IDENTIFY_RESULT_SUCCESS || result > V51_IDENTIFY_RESULT_UNCERTAIN)
    return false;
  op->state = result == V51_IDENTIFY_RESULT_SUCCESS ? V51_IDENTIFY_OP_SUCCEEDED :
              result == V51_IDENTIFY_RESULT_REJECTED ? V51_IDENTIFY_OP_REJECTED :
                                                       V51_IDENTIFY_OP_UNCERTAIN;
  return true;
}

bool v51_identify_op_cancel(v51_identify_ops_t *owner, v51_identify_op_id_t id) {
  v51_identify_op_t *op = find(owner, id);
  if (!op) return false;
  switch (op->state) {
    case V51_IDENTIFY_OP_RESERVED:
    case V51_IDENTIFY_OP_READY:
      op->state = V51_IDENTIFY_OP_CANCELLED;
      return true;
    case V51_IDENTIFY_OP_RUNNING:
      op->state = V51_IDENTIFY_OP_UNCERTAIN;
      return true;
    case V51_IDENTIFY_OP_SUCCEEDED:
      op->state = V51_IDENTIFY_OP_REVOKED_SUCCEEDED;
      return true;
    default:
      return false;
  }
}

bool v51_identify_op_reconcile(v51_identify_ops_t *owner, v51_identify_op_id_t id,
                               bool confirmed_applied) {
  v51_identify_op_t *op = find(owner, id);
  if (!op || (op->state != V51_IDENTIFY_OP_UNCERTAIN &&
              op->state != V51_IDENTIFY_OP_REVOKED_SUCCEEDED)) return false;
  op->state = confirmed_applied ? V51_IDENTIFY_OP_RECONCILED_APPLIED :
                                 V51_IDENTIFY_OP_RECONCILED_UNCHANGED;
  return true;
}

void v51_identify_ops_close(v51_identify_ops_t *owner) {
  if (!owner || !owner->slots || !owner->accepting) return;
  owner->accepting = false;
  for (size_t i = 0; i < owner->capacity; ++i) {
    v51_identify_op_t *op = &owner->slots[i];
    if (op->state != V51_IDENTIFY_OP_FREE) (void)v51_identify_op_cancel(owner, op->identity);
  }
}

bool v51_identify_ops_reopen(v51_identify_ops_t *owner) {
  if (!owner || !owner->slots || owner->accepting || owner->generation == UINT64_MAX) return false;
  for (size_t i = 0; i < owner->capacity; ++i)
    if (owner->slots[i].state != V51_IDENTIFY_OP_FREE) return false;
  ++owner->generation;
  owner->accepting = true;
  return true;
}

bool v51_identify_op_release(v51_identify_ops_t *owner, v51_identify_op_id_t id) {
  v51_identify_op_t *op = find(owner, id);
  if (!op || (op->state != V51_IDENTIFY_OP_SUCCEEDED && op->state != V51_IDENTIFY_OP_REJECTED &&
      op->state != V51_IDENTIFY_OP_CANCELLED && op->state != V51_IDENTIFY_OP_RECONCILED_UNCHANGED &&
      op->state != V51_IDENTIFY_OP_RECONCILED_APPLIED)) return false;
  memset(op, 0, sizeof(*op));
  return true;
}
