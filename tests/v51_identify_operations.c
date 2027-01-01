#include "rdm/v51/identify_operation.h"

#include <assert.h>
#include <stdio.h>

static void admission_and_identity(void) {
  v51_identify_ops_t owner = {0};
  v51_identify_op_t slots[2];
  v51_identify_op_id_t root, sub, extra;
  assert(!v51_identify_ops_init(&owner, slots, 2, 0));
  assert(v51_identify_ops_init(&owner, slots, 2, 1));
  assert(!v51_identify_ops_init(&owner, slots, 2, 2));
  assert(v51_identify_op_reserve(&owner, 0, true, V51_IDENTIFY_OP_UNICAST, &root));
  assert(!v51_identify_op_reserve(&owner, 0, false, V51_IDENTIFY_OP_BROADCAST, &extra));
  assert(v51_identify_op_reserve(&owner, 1, true, V51_IDENTIFY_OP_BROADCAST, &sub));
  assert(!v51_identify_op_reserve(&owner, 2, true, V51_IDENTIFY_OP_UNICAST, &extra));
  assert(!v51_identify_op_start(&owner, root));
  assert(!v51_identify_op_arm(&owner, root, 0));
  assert(!v51_identify_op_arm(&owner, sub, 99));
  assert(v51_identify_op_arm(&owner, root, 99));
  assert(v51_identify_op_arm(&owner, sub, 0));
  assert(v51_identify_op_start(&owner, root));
  assert(!v51_identify_op_start(&owner, root));
  v51_identify_op_id_t wrong = root;
  wrong.sub_device = 1;
  assert(!v51_identify_op_confirm(&owner, wrong, V51_IDENTIFY_RESULT_SUCCESS));
  assert(v51_identify_op_confirm(&owner, root, V51_IDENTIFY_RESULT_REJECTED));
  assert(!v51_identify_op_confirm(&owner, root, V51_IDENTIFY_RESULT_SUCCESS));
  assert(v51_identify_op_find(&owner, root)->state == V51_IDENTIFY_OP_REJECTED);
  assert(v51_identify_op_start(&owner, sub));
  assert(v51_identify_op_confirm(&owner, sub, V51_IDENTIFY_RESULT_SUCCESS));
  assert(v51_identify_op_find(&owner, sub)->state == V51_IDENTIFY_OP_SUCCEEDED);
  assert(v51_identify_op_release(&owner, root));
  assert(v51_identify_op_release(&owner, sub));
  assert(!v51_identify_op_find(&owner, root));
}

static void cancellation_and_reconciliation(void) {
  v51_identify_ops_t owner = {0};
  v51_identify_op_t slots[2];
  v51_identify_op_id_t running, waiting, newer;
  assert(v51_identify_ops_init(&owner, slots, 2, 1));
  assert(v51_identify_op_reserve(&owner, 0, false, V51_IDENTIFY_OP_EXPIRY, &running));
  assert(v51_identify_op_arm(&owner, running, 0));
  assert(v51_identify_op_start(&owner, running));
  assert(v51_identify_op_reserve(&owner, 1, true, V51_IDENTIFY_OP_UNICAST, &waiting));
  assert(v51_identify_op_arm(&owner, waiting, 47));
  v51_identify_ops_close(&owner);
  assert(v51_identify_op_find(&owner, waiting)->state == V51_IDENTIFY_OP_CANCELLED);
  assert(v51_identify_op_find(&owner, running)->state == V51_IDENTIFY_OP_UNCERTAIN);
  assert(!v51_identify_op_start(&owner, waiting));
  assert(!v51_identify_op_confirm(&owner, running, V51_IDENTIFY_RESULT_SUCCESS));
  assert(!v51_identify_op_release(&owner, running));
  assert(!v51_identify_ops_reopen(&owner));
  assert(v51_identify_op_release(&owner, waiting));
  assert(v51_identify_op_reconcile(&owner, running, true));
  assert(v51_identify_op_find(&owner, running)->state == V51_IDENTIFY_OP_RECONCILED_APPLIED);
  assert(!v51_identify_op_reconcile(&owner, running, false));
  assert(v51_identify_op_release(&owner, running));
  assert(v51_identify_ops_reopen(&owner));
  assert(v51_identify_op_reserve(&owner, 0, true, V51_IDENTIFY_OP_BROADCAST, &newer));
  assert(newer.generation != running.generation && newer.id != running.id);
  assert(!v51_identify_op_confirm(&owner, running, V51_IDENTIFY_RESULT_SUCCESS));
  assert(v51_identify_op_cancel(&owner, newer));
  assert(v51_identify_op_release(&owner, newer));
}

static void uncertainty_and_limits(void) {
  v51_identify_ops_t owner = {0};
  v51_identify_op_t slot[1];
  v51_identify_op_id_t op, ignored;
  assert(v51_identify_ops_init(&owner, slot, 1, 1));
  assert(!v51_identify_op_reserve(&owner, 513, true, V51_IDENTIFY_OP_UNICAST, &op));
  assert(!v51_identify_op_reserve(&owner, 0, true, V51_IDENTIFY_OP_EXPIRY, &op));
  assert(v51_identify_op_reserve(&owner, 512, false, V51_IDENTIFY_OP_EXPIRY, &op));
  assert(v51_identify_op_arm(&owner, op, 0));
  assert(v51_identify_op_start(&owner, op));
  assert(v51_identify_op_confirm(&owner, op, V51_IDENTIFY_RESULT_UNCERTAIN));
  assert(!v51_identify_op_reserve(&owner, 512, true, V51_IDENTIFY_OP_BROADCAST, &ignored));
  assert(!v51_identify_op_start(&owner, op));
  assert(!v51_identify_op_release(&owner, op));
  assert(v51_identify_op_reconcile(&owner, op, false));
  assert(v51_identify_op_find(&owner, op)->state == V51_IDENTIFY_OP_RECONCILED_UNCHANGED);
  assert(v51_identify_op_release(&owner, op));
  assert(v51_identify_op_reserve(&owner, 0, true, V51_IDENTIFY_OP_BROADCAST, &op));
  assert(v51_identify_op_arm(&owner, op, 0));
  assert(v51_identify_op_start(&owner, op));
  assert(v51_identify_op_confirm(&owner, op, V51_IDENTIFY_RESULT_SUCCESS));
  assert(v51_identify_op_cancel(&owner, op));
  assert(v51_identify_op_find(&owner, op)->state == V51_IDENTIFY_OP_REVOKED_SUCCEEDED);
  assert(!v51_identify_op_release(&owner, op));
  assert(v51_identify_op_reconcile(&owner, op, false));
  assert(v51_identify_op_release(&owner, op));
  owner.last_id = UINT64_MAX;
  assert(!v51_identify_op_reserve(&owner, 0, true, V51_IDENTIFY_OP_UNICAST, &op));
  v51_identify_ops_close(&owner);
  owner.generation = UINT64_MAX;
  assert(!v51_identify_ops_reopen(&owner));
}

int main(void) {
  admission_and_identity();
  cancellation_and_reconciliation();
  uncertainty_and_limits();
  puts("Identify operation ownership: 3 cases passed");
  return 0;
}
