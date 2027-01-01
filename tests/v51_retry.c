#include "rdm/v51/rdm_v51_transaction.h"
#include <assert.h>
#include <stdio.h>

int main(void) {
  v51_tx_engine_t engine;
  v51_tx_slot_t slot;
  v51_tx_stats_t stats = {0};
  v51_tx_action_t action;
  uint8_t address[2] = {0, 7};
  uint8_t result[2];
  uint64_t id;
  v51_tx_request_t request = {.uid = 0x123400000001, .pid = 0xf0, .sd = 1,
      .cc = 0x20, .deadline_us = 100, .poll_interval_us = 10, .max_requests = 2,
      .wire_cost_us = 5, .result = result, .result_capacity = sizeof(result)};

  assert(v51_tx_init(&engine, &slot, 1) && v51_tx_attach_stats(&engine, &stats));
  assert(v51_tx_submit(&engine, &request, 1, &id));
  assert(!v51_tx_allow_get_retry(&engine, id, 2));
  assert(v51_tx_allow_get_retry(&engine, id, 1));
  assert(v51_tx_take(&engine, 2, 5, &action) && !action.poll && action.sd == 1);
  const uint64_t old = action.ticket;
  assert(v51_tx_complete(&engine, &(v51_tx_reply_t){.ticket = old, .no_response = true}, 3));
  assert(!v51_tx_take(&engine, 12, 5, &action));
  assert(!v51_tx_take(&engine, 13, 4, &action));
  assert(v51_tx_take(&engine, 13, 5, &action) && action.ticket != old);
  assert(!v51_tx_complete(&engine, &(v51_tx_reply_t){.ticket = old, .no_response = true}, 14));
  assert(v51_tx_complete(&engine, &(v51_tx_reply_t){.ticket = action.ticket, .wire_valid = true,
        .payload_valid = true, .uid = request.uid, .pid = request.pid, .sd = request.sd,
        .cc = 0x21, .pd = address, .pdl = 2, .received_us = 14}, 14));
  assert(slot.state == V51_OK && slot.length == 2 && result[1] == 7);
  assert(v51_tx_release(&engine, id, false));

  for (unsigned scenario = 0; scenario < 5; scenario++) {
    const uint64_t now = 20 + scenario * 100;
    request.cc = scenario == 3 ? 0x30 : 0x20;
    request.pd = address;
    request.pdl = scenario == 3 ? 2 : 0;
    request.deadline_us = now + (scenario == 2 ? 10 : 80);
    request.allow_overflow = scenario == 4;
    request.pid = request.allow_overflow ? 0x0050 : 0x00f0;
    assert(v51_tx_submit(&engine, &request, now, &id));
    assert(v51_tx_allow_get_retry(&engine, id, 1) == (scenario < 3));
    assert(v51_tx_take(&engine, now + 1, 5, &action));
    if (scenario == 1) assert(v51_tx_cancel(&engine, id));
    assert(v51_tx_complete(&engine, &(v51_tx_reply_t){.ticket = action.ticket,
          .no_response = scenario != 0}, now + 2));
    assert(slot.state == (scenario == 1 ? V51_CANCELLED : V51_TIMEOUT));
    assert(slot.maybe_applied == (scenario == 3) && slot.sent == 1);
    assert(!v51_tx_release(&engine, id, false) && v51_tx_release(&engine, id, true));
  }
  assert(stats.admitted == 6 && stats.actions == 7 && stats.replies == 1 &&
         stats.retries == 1 && stats.no_response == 5 && stats.terminal[V51_OK] == 1 &&
         stats.terminal[V51_TIMEOUT] == 4 && stats.terminal[V51_CANCELLED] == 1);
  request.pid = 0x00f0;
  request.allow_overflow = false;
  request.deadline_us = 1000;
  assert(v51_tx_submit(&engine, &request, 600, &id) && v51_tx_allow_get_retry(&engine, id, 1));
  assert(v51_tx_take(&engine, 601, 5, &action));
  assert(v51_tx_complete(&engine, &(v51_tx_reply_t){.ticket = action.ticket, .no_response = true}, 602));
  assert(v51_tx_take(&engine, 612, 5, &action) && !action.poll);
  const uint8_t timer[2] = {0, 1};
  assert(v51_tx_complete(&engine, &(v51_tx_reply_t){.ticket = action.ticket, .wire_valid = true,
        .payload_valid = true, .uid = request.uid, .pid = request.pid, .sd = request.sd,
        .cc = 0x21, .response_type = 1, .pd = timer, .pdl = 2, .received_us = 613}, 613));
  assert(slot.state == V51_PROTOCOL && slot.quarantine);
  assert(!v51_tx_take(&engine, 800, 5, &action) && v51_tx_release(&engine, id, true));
  puts("v51 bounded GET retry, deadline, cancellation, SET uncertainty and counters: PASS");
}
