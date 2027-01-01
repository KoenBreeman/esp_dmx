#include "rdm/v54/rdm_v54_route.h"

/* One instance per admitted upstream call; the transport keeps its call
 * identity and result buffer until the ticket is consumed. */
bool example_begin_read(v54_route_ticket_t *ticket, v51_owner_t *controller,
                        v54_pinned_t *inventory, uint64_t published_scan, uint16_t endpoint,
                        const v51_tx_request_t *request, uint64_t now) {
  return request && request->cc == 0x20 &&
         v54_admit_route(ticket, controller, inventory, published_scan, endpoint, request, 0, now);
}

bool example_collect_read(v54_route_ticket_t *ticket, v54_route_publish_t reply, void *upstream,
                          v54_route_proof_t reconcile, void *controller_context) {
  return v54_collect_route(ticket, reply, upstream, reconcile, controller_context);
}
