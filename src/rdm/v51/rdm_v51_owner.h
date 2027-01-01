#ifndef RDM_V51_OWNER_H
#define RDM_V51_OWNER_H
#ifdef __cplusplus
extern "C" {
#endif
#include "rdm_v51_discovery.h"
#include "rdm_v51_cap_probe.h"
/* One task/port, caller-owned fixed storage. No transport, timing task or
 * duplicate inventory. Reinitialization only after all leases/transactions end. */
typedef struct {
    uint64_t uid,seen_generation;
    v51_caps_t capabilities;
    uint8_t mute[8],mute_length;
    bool present;
} v51_owner_entry_t;
typedef struct {
    v51_tx_engine_t tx;
    v51_discovery_t scan;
    v51_owner_entry_t *entries;
    size_t capacity;
    uint64_t generation;
    bool scanning,full;
} v51_owner_t;
bool v51_owner_init(v51_owner_t *,v51_tx_slot_t *,size_t,v51_owner_entry_t *,size_t);
bool v51_owner_scan_begin(v51_owner_t *,v51_range_t *,size_t,bool,uint64_t,uint64_t,size_t);
/* Call once terminal. Even native DONE is not authority to evict a UID:
 * the underlying transport cannot distinguish every local failure from silence. */
bool v51_owner_scan_finish(v51_owner_t *);
/* Explicit owner reconciliation only; no automatic eviction from silence. */
bool v51_owner_forget(v51_owner_t *,uint64_t,bool verified_absent);
v51_owner_entry_t *v51_owner_lookup(v51_owner_t *,uint64_t);
bool v51_owner_submit(v51_owner_t *,const v51_tx_request_t *,uint8_t wanted,uint64_t,uint64_t *);
#ifdef __cplusplus
}
#endif
#endif
