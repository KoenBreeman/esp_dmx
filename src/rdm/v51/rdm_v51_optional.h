#ifndef RDM_V51_OPTIONAL_H
#define RDM_V51_OPTIONAL_H
#include "rdm_v51_responder.h"
/* Provider callbacks access actual definition registry, immutable while read.
 * Existing text codec negotiates encoding and enforces 32-byte bound.
 * No invented vendor or standard descriptions. */
typedef bool (*v51_label_lookup_t)(void *,uint16_t pid,uint16_t sd,uint16_t code,uint32_t index,
    uint32_t *max_index,uint8_t label[32],size_t *len);
v51_r_result_t v51_description_get(uint16_t pid,uint16_t sd,const uint8_t *pd,size_t pdl,
    v51_label_lookup_t,void *,uint8_t out[231],size_t *written);
typedef struct {uint16_t seconds;uint64_t started_us,last_us;bool active,off_event_pending;} v51_identify_t;
/* The actual identify owner calls start/stop on accepted state transitions;
 * repeated ON does not reset start by default (explicit review policy). */
bool v51_identify_set(v51_identify_t *,bool active,uint64_t now);
bool v51_identify_timeout(v51_identify_t *,uint16_t seconds,uint64_t now);
/* Serialized owner contract: check due before attempting the actual output.
 * Confirm only a successful action, using the same sample and no intervening
 * mutation. Rejection leaves the entire state (including the clock) intact. */
bool v51_identify_due(const v51_identify_t *, uint64_t now);
bool v51_identify_confirm_off(v51_identify_t *, uint64_t now, bool accepted);
typedef bool (*v51_identify_off_t)(void *);
typedef bool (*v51_identify_event_t)(void *);
/* Actual off action must succeed before logical state off. Queuing may fail:
 * retain retry flag, never re-run off action solely for queue backpressure.
 * Call under existing task owner, not timer ISR. */
bool v51_identify_service(v51_identify_t *,uint64_t now,v51_identify_off_t,v51_identify_event_t,void *);
#endif
