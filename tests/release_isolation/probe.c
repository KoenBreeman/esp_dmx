#include <assert.h>
#include "rdm/v51/rdm_v51_shapes.h"
#include "rdm/v51/rdm_v51_transaction.h"
#ifdef ESP_DMX_V52_NETWORK
#include "rdm/v52/rdm_v52_ipv4.h"

static void check_hostname_controller(void) {
  const uint8_t qualified[] = "rig.example";
  uint8_t result[63];
  v51_tx_engine_t engine;
  v51_tx_slot_t slot;
  v51_tx_action_t action;
  uint64_t id;
  v51_tx_request_t request = {.uid = 1, .pid = 0x070c, .cc = 0x30,
      .pd = qualified, .pdl = sizeof(qualified) - 1, .deadline_us = 1000,
      .poll_interval_us = 10, .max_requests = 1, .wire_cost_us = 10,
      .result = result, .result_capacity = sizeof(result)};
  assert(v51_tx_init(&engine, &slot, 1));
  assert(!v51_tx_submit(&engine, &request, 0, &id));
  request.cc = 0x20;
  request.pd = NULL;
  request.pdl = 0;
  assert(v51_tx_submit(&engine, &request, 0, &id));
  assert(v51_tx_take(&engine, 0, 100, &action));
  const v51_tx_reply_t reply = {.ticket = action.ticket, .uid = action.uid, .pid = action.pid,
      .cc = 0x21, .pd = qualified, .pdl = sizeof(qualified) - 1,
      .wire_valid = true, .payload_valid = true};
  assert(v51_tx_complete(&engine, &reply, 1));
  assert(slot.state == V51_PROTOCOL && slot.length == 0);
}
#endif
#ifdef ESP_DMX_V54_CONTROLLER_INVENTORY
#include "rdm/v54/rdm_v54_controller.h"

static void check_endpoint_change(void) {
  const v54_endpoint_t first[] = {{1, 1}, {2, 1}};
  const v54_endpoint_t same[] = {{1, 1}, {2, 1}};
  const v54_endpoint_t changed[] = {{1, 0}, {2, 1}};
  const v54_endpoint_t invalid[] = {{1, 0}, {1, 1}};
  v54_view_t view;
  assert(v54_view_endpoints_next(&view, NULL, first, 2, 1));
  assert(view.endpoints.change == 0);
  assert(v54_view_endpoints_next(&view, &view, same, 2, 2));
  assert(view.endpoints.change == 0);
  assert(!v54_view_endpoints_next(&view, &view, changed, 2, 2));
  assert(!v54_view_endpoints_next(&view, &view, invalid, 2, 3));
  assert(view.generation == 2 && view.endpoints.entries == same);
  assert(v54_view_endpoints_next(&view, &view, changed, 2, 3));
  assert(view.endpoints.change == 1);
  const v54_endpoints_t pre_wrap = {changed, 2, UINT32_MAX};
  assert(v54_view_endpoints(&view, &pre_wrap, 4));
  assert(v54_view_endpoints_next(&view, &view, first, 1, 5));
  assert(view.endpoints.change == 0);
  uint8_t reply[7];
  size_t written, next;
  assert(v54_view_page(&view, 5, 0, reply, sizeof(reply), &written, &next) == V54_FINAL);
  assert(written == 7 && next == 1 && reply[0] == 0 && reply[3] == 0 && reply[5] == 1);
}
#endif

#ifdef ESP_DMX_V51_SESSION
static void check_lock_requests(void) {
  v51_tx_engine_t engine;
  v51_tx_slot_t slot;
  const uint8_t set[] = {0, 0, 2};
  const uint8_t description[] = {2};
  uint64_t id;
  v51_tx_request_t request = {
      .uid = 1, .pid = 0x0641, .sd = 1, .cc = 0x30, .pdl = sizeof(set), .pd = set,
      .lock_count_known = true, .declared_lock_count = 1, .deadline_us = 1000,
      .poll_interval_us = 10, .max_requests = 1, .wire_cost_us = 10,
  };
  assert(v51_tx_init(&engine, &slot, 1));
  assert(!v51_tx_submit(&engine, &request, 0, &id));
  request.declared_lock_count = 2;
  assert(v51_tx_submit(&engine, &request, 0, &id));
  assert(v51_tx_cancel(&engine, id) && v51_tx_release(&engine, id, false));
  request.pid = 0x0642;
  request.cc = 0x20;
  request.pd = description;
  request.pdl = sizeof(description);
  request.declared_lock_count = 1;
  assert(!v51_tx_submit(&engine, &request, 0, &id));
  request.lock_count_known = false;
  assert(v51_tx_submit(&engine, &request, 0, &id));
}
#endif

int main(void) {
#ifdef ESP_DMX_V51_SESSION
  assert(rdm_v51_shape_check(0x1000, 0x30, 0, RDM_V51_PHASE_REQUEST, 1) == RDM_V51_SHAPE_OK);
#ifdef ESP_DMX_V52_NETWORK
  assert(rdm_v51_shape_check(0x0700, 0x20, 0, RDM_V51_PHASE_REQUEST, 0) == RDM_V51_SHAPE_OK);
  assert(v52_ipv4_check(0x070c, 0x20, 0, V52_ACK, (const uint8_t *) "1-Rig", 5) == V52_OK);
  assert(v52_ipv4_check(0x070c, 0x30, 0, V52_REQUEST, (const uint8_t *) "-rig", 4) == V52_VALUE);
  assert(v52_ipv4_check(0x070c, 0x30, 0, V52_REQUEST, (const uint8_t *) "rig-", 4) == V52_VALUE);
  assert(v52_ipv4_check(0x070c, 0x20, 0, V52_ACK, (const uint8_t *) "rig_1", 5) == V52_VALUE);
  assert(v52_ipv4_check(0x070d, 0x30, 0, V52_REQUEST, NULL, 0) == V52_OK);
  check_hostname_controller();
#else
  assert(rdm_v51_shape_check(0x0700, 0x20, 0, RDM_V51_PHASE_REQUEST, 0) == RDM_V51_SHAPE_UNKNOWN_PID);
#endif
#ifdef ESP_DMX_V54_CONTROLLER_INVENTORY
  assert(rdm_v51_shape_check(0x0900, 0x20, 0, RDM_V51_PHASE_REQUEST, 0) == RDM_V51_SHAPE_OK);
  check_endpoint_change();
#else
  assert(rdm_v51_shape_check(0x0900, 0x20, 0, RDM_V51_PHASE_REQUEST, 0) == RDM_V51_SHAPE_UNKNOWN_PID);
#endif
  check_lock_requests();
#endif
  return 0;
}
