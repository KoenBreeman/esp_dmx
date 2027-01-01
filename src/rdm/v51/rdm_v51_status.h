#ifndef RDM_V51_STATUS_H
#define RDM_V51_STATUS_H
#include "rdm_v51_responder.h"
enum {V51_STATUS_NONE=0,V51_STATUS_LAST=1,V51_STATUS_ADVISORY=2,V51_STATUS_WARNING=3,V51_STATUS_ERROR=4};
/* This is the normative STATUS_MESSAGES reporting store, NOT a second
 * QUEUED_MESSAGE queue. Caller owns storage and existing driver mux.
 * Last response bytes are owned by the native adapter, never here.
 * No removal at TX_DONE: previous records are acknowledged by next valid
 * non-LAST status/queue request. For STATUS_NONE threshold, suppress future reports. */
typedef struct {uint16_t sd,id;int16_t data1,data2;uint8_t type,mark;uint64_t sequence;} v51_status_record_t;
typedef struct {v51_status_record_t *records;size_t count,capacity;uint64_t sequence,token;bool pending,has_sent,has_staged;} v51_status_t;
bool v51_status_init(v51_status_t *,v51_status_record_t *,size_t);
bool v51_status_requested(uint8_t requested);
bool v51_status_threshold_valid(uint8_t threshold);
bool v51_status_matches(uint8_t requested,uint8_t type);
/* False on full or invalid; no silent drop. Suppressed report is accepted/no-op. */
bool v51_status_report(v51_status_t *,uint8_t threshold,uint16_t sd,uint8_t type,
    uint16_t id,int16_t data1,int16_t data2);
/* Called once at the beginning of each valid non-LAST STATUS or QUEUED poll.
 * A LAST request uses native response history; no status mutation. */
bool v51_status_confirm_previous(v51_status_t *,uint8_t requested);
/* Caller freezes upper_sequence at initial request and keeps it with existing
 * continuation key; later appended records belong to next logical query. */
bool v51_status_page(v51_status_t *,uint8_t requested,uint64_t upper_sequence,
    uint8_t out[225],size_t *pdl,bool *overflow,uint64_t *token);
bool v51_status_tx_done(v51_status_t *,uint64_t token,bool sent);
/* CLEAR uses actual application's persistent condition snapshot. Validate
 * capacity and scope first; pass entries from external stable snapshot (not alias).
 * NOT a second database of actual hardware conditions. */
/* Non-mutating preflight; caller holds same mux through validated commit. */
bool v51_status_clear_can_apply(const v51_status_t *,uint16_t sd,const v51_status_record_t *persisting,size_t n);
bool v51_status_clear(v51_status_t *,uint16_t sd,const v51_status_record_t *persisting,size_t n);
/* Invalidate delivery marks after history reset; never reuse an old token. */
void v51_status_reset_delivery(v51_status_t *);
#endif
