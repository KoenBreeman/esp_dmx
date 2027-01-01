#ifndef RDM_V51_CAP_PROBE_H
#define RDM_V51_CAP_PROBE_H
#ifdef __cplusplus
extern "C" {
#endif
#include "rdm_v51_transaction.h"
#include "rdm_v51_responder.h"
/* One probe in existing port owner. No UID map; entry is caller-owned.
 * Stable address of result byte until slot release; do not copy workspace.
 * Explicit port_key and engine identity prevent cross-port reuse.
 * Quarantined GET requires existing engine reconciliation before release. */
typedef struct {
 v51_tx_engine_t *engine;
 uint64_t id,uid,generation;
 uint32_t port_key;
 uint8_t result;
} v51_cap_probe_t;
typedef enum {V51_CAP_WAIT,V51_CAP_CONFIRMED,V51_CAP_FAILED,V51_CAP_STALE,V51_CAP_QUARANTINE} v51_cap_outcome_t;
bool v51_cap_probe_start(v51_cap_probe_t *,v51_tx_engine_t *,v51_caps_t *,
 uint32_t port_key,uint64_t uid,uint64_t generation,uint64_t now,uint64_t deadline,uint32_t cost);
v51_cap_outcome_t v51_cap_probe_finish(v51_cap_probe_t *,v51_tx_engine_t *,v51_caps_t *,
 uint32_t port_key,uint64_t uid,uint64_t generation,bool reconciled);
bool v51_cap_authorize(v51_tx_request_t *,const v51_caps_t *,uint64_t generation,uint8_t wanted);
#ifdef __cplusplus
}
#endif
#endif
