#ifndef RDM_V54_ROUTE_H
#define RDM_V54_ROUTE_H
#include "rdm_v54_inventory.h"
#include "rdm_v54_pinned.h"
#include "../v51/rdm_v51_owner.h"

// Call on the serialized application owner with a pinned inventory view.
// submit borrows the existing controller transaction only for this call.
// The owner must compare generation again when admitting the transaction.
typedef bool (*v54_submit_t)(void *owner, uint64_t generation, uint16_t endpoint,
                             uint64_t uid, void *transaction);

static inline bool v54_route_contains(const v54_view_t *view,uint64_t generation,uint16_t endpoint,uint64_t uid) {
  if (!view || !generation || view->generation != generation ||
      view->kind != V54_VIEW_RESPONDERS || view->responders.endpoint != endpoint ||
      !view->responders.uids)
    return false;

  size_t low = 0;
  size_t high = view->responders.count;
  while (low < high) {
    size_t mid = low + (high - low) / 2;
    uint64_t candidate = view->responders.uids[mid];
    if (candidate == uid)
      return true;
    if (candidate < uid)
      low = mid + 1;
    else
      high = mid;
  }
  return false;
}

static inline bool v54_route(const v54_view_t *view, uint64_t generation,
                             uint16_t endpoint, uint64_t uid, void *transaction,
                             v54_submit_t submit, void *owner) {
  return transaction&&submit&&v54_route_contains(view,generation,endpoint,uid)&&
         submit(owner,generation,endpoint,uid,transaction);
}

typedef bool (*v54_route_publish_t)(void *,uint64_t,uint16_t,const v51_tx_slot_t *);
typedef bool (*v54_route_proof_t)(void *,const v51_tx_slot_t *);

/* Terminal result under a caller-held view and a serialized, non-reentrant
 * collector. A stale route retires without publication. Proof must establish
 * reconciliation and exclude late replies; sink false preserves ownership. */
static inline bool v54_collect_route_result(v51_tx_engine_t *tx,uint64_t id,const v54_view_t *view,
    uint64_t generation,uint16_t endpoint,v54_route_publish_t publish,void *ctx,
    v54_route_proof_t proof,void *proof_ctx) {
  const v51_tx_slot_t *slot=v51_tx_find(tx,id);
  if(!slot||slot->state<V51_OK||!publish)return false;
  const bool quarantine=slot->quarantine;
  if(quarantine&&(!proof||!proof(proof_ctx,slot)||v51_tx_find(tx,id)!=slot))return false;
  if(v54_route_contains(view,generation,endpoint,slot->request.uid)&&!publish(ctx,generation,endpoint,slot))
    return false;
  return v51_tx_release(tx,id,quarantine);
}

/* One ticket owns one existing controller slot and one inventory pin.
 * Zero-initialize, never copy a pending ticket or reinitialize its owner.
 * The transport owns its upstream identity and buffers until consumption. */
typedef struct {
  v51_owner_t *owner;
  v54_pinned_t *inventory;
  uint64_t id,generation;
  bool collecting;
} v54_route_ticket_t;

struct v54_route_admission {
  v51_owner_t *owner;
  const v51_tx_request_t *request;
  uint64_t now,*id;
  uint8_t wanted;
};
static inline bool v54_route_admit_(void *ctx,uint64_t generation,uint16_t endpoint,uint64_t uid,void *data) {
  (void)ctx;(void)generation;(void)endpoint;(void)uid;
  struct v54_route_admission *a=(struct v54_route_admission *)data;
  return v51_owner_submit(a->owner,a->request,a->wanted,a->now,a->id);
}
static inline bool v54_admit_route(v54_route_ticket_t *ticket,v51_owner_t *owner,v54_pinned_t *inventory,
    uint64_t published_scan,uint16_t endpoint,const v51_tx_request_t *request,uint8_t wanted,uint64_t now) {
  if(!ticket||ticket->owner||!owner||owner->scanning||!published_scan||
     published_scan!=owner->generation||!request)return false;
  const v54_view_t *view=v54_pin_inventory(inventory);
  if(!view)return false;
  uint64_t id=0;
  struct v54_route_admission admission={owner,request,now,&id,wanted};
  if(!v54_route(view,view->generation,endpoint,request->uid,&admission,v54_route_admit_,NULL)){
    v54_unpin_inventory(inventory,view->generation);
    return false;
  }
  ticket->owner=owner;ticket->inventory=inventory;ticket->id=id;ticket->generation=view->generation;
  return true;
}

static inline bool v54_route_ticket_valid_(const v54_route_ticket_t *ticket) {
  return ticket&&ticket->owner&&!ticket->collecting&&ticket->inventory&&ticket->inventory->pins&&
         ticket->inventory->view.generation==ticket->generation;
}
static inline bool v54_cancel_route(v54_route_ticket_t *ticket) {
  return v54_route_ticket_valid_(ticket)&&v51_tx_cancel(&ticket->owner->tx,ticket->id);
}
static inline bool v54_collect_route(v54_route_ticket_t *ticket,v54_route_publish_t publish,void *ctx,
                                    v54_route_proof_t proof,void *proof_ctx) {
  if(!v54_route_ticket_valid_(ticket))return false;
  ticket->collecting=true;
  const bool consumed=v54_collect_route_result(&ticket->owner->tx,ticket->id,&ticket->inventory->view,
      ticket->generation,ticket->inventory->view.responders.endpoint,publish,ctx,proof,proof_ctx);
  ticket->collecting=false;
  if(!consumed)return false;
  v54_unpin_inventory(ticket->inventory,ticket->generation);
  ticket->owner=NULL;ticket->inventory=NULL;ticket->id=0;ticket->generation=0;
  return true;
}
#endif
