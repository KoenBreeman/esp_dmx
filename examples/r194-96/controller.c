#include "rdm/v51/rdm_v51_transaction.h"

/* All calls belong to the same application owner. Keep this object alive
 * until terminal collection; the transport borrows each action only once. */
typedef struct {
  v51_tx_engine_t tx;
  v51_tx_slot_t slot;
  v51_tx_stats_t stats;
  uint64_t id;
  uint8_t address[2];
} controller_example_t;

bool controller_example_init(controller_example_t *app) {
  *app = (controller_example_t){0};
  return v51_tx_init(&app->tx, &app->slot, 1) &&
         v51_tx_attach_stats(&app->tx, &app->stats);
}

bool controller_example_read(controller_example_t *app, uint64_t uid, uint16_t sd,
                             uint64_t now, uint64_t deadline, uint32_t wire_cost) {
  if (app->id) return false;
  const v51_tx_request_t request = {
      .uid = uid, .pid = 0x00f0, .sd = sd, .cc = 0x20, .deadline_us = deadline,
      .poll_interval_us = 1000, .max_requests = 2, .wire_cost_us = wire_cost,
      .result = app->address, .result_capacity = sizeof(app->address),
  };
  if (!v51_tx_submit(&app->tx, &request, now, &app->id)) return false;
  if (v51_tx_allow_get_retry(&app->tx, app->id, 1)) return true;
  v51_tx_cancel(&app->tx, app->id);
  if (v51_tx_release(&app->tx, app->id, false)) app->id = 0;
  return false;
}

/* Call after servicing DMX, with a conservative time until its next deadline.
 * Execute via the existing native owner or submit to an application transport
 * and report one exact-ticket completion with v51_tx_complete(). */
bool controller_example_take(controller_example_t *app, uint64_t now, uint64_t slack,
                             v51_tx_action_t *action) {
  return v51_tx_take(&app->tx, now, slack, action);
}

bool controller_example_collect(controller_example_t *app, bool reconciled,
                                v51_tx_state_t *outcome, uint16_t *address) {
  const v51_tx_slot_t *slot = v51_tx_find(&app->tx, app->id);
  if (!slot || slot->state < V51_OK || (slot->state == V51_OK && slot->length != 2)) return false;
  const v51_tx_state_t state = slot->state;
  if (!v51_tx_release(&app->tx, app->id, reconciled)) return false;
  app->id = 0;
  *outcome = state;
  if (state == V51_OK) *address = (uint16_t) ((uint16_t) app->address[0] << 8) | app->address[1];
  return true;
}
