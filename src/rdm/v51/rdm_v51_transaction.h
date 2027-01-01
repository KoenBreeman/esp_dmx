/* V51-03 isolated logical transaction engine; task context only, no transport.
 * Exactly one owner per port. Caller synchronizes all calls, including completion.
 * Slot storage, request descriptor, and result buffers must not alias each other.
 * Existing transport validates checksum/TN/source/destination and frees leases
 * BEFORE complete(). The event consumer sees every queue response independently.
 */
#ifndef RDM_V51_TRANSACTION_H
#define RDM_V51_TRANSACTION_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
typedef enum {
    V51_FREE=0, V51_READY, V51_DEFERRED, V51_OVERFLOW, V51_IN_FLIGHT,
    V51_OK, V51_NACK, V51_TIMEOUT, V51_PROTOCOL, V51_NO_SPACE,
    V51_BUDGET, V51_CANCELLED, V51_AMBIGUOUS
} v51_tx_state_t;
typedef struct {
    uint64_t uid; /* lower 48 bits; unicast only */
    uint16_t pid, sd;
    uint8_t cc, flags, confirmed_flags, pdl;
    const uint8_t *pd;
    bool protocol_2025, vendor_contract, allow_overflow;
    bool last_replay; /* Explicit root GET STATUS/QUEUED LAST; single reply only. */
    /* Optional current LOCK_STATE count for this UID/subdevice. For ALL,
     * supply the minimum only when the count for every addressed SD is known. */
    bool lock_count_known;
    uint8_t declared_lock_count;
    uint64_t deadline_us, poll_interval_us;
    uint32_t max_requests, wire_cost_us;
    uint8_t *result;
    size_t result_capacity;
} v51_tx_request_t;
typedef struct {
    v51_tx_request_t request;
    uint8_t request_copy[231];
    uint64_t id, not_before, issued_us;
    size_t length;
    uint32_t sent;
    uint16_t nack;
    uint16_t replay_pid,replay_sd;
    uint8_t replay_cc,replay_type,replay_message_count; /* valid only on replay V51_OK */
    uint8_t get_retries;
    v51_tx_state_t state, previous;
    bool quarantine, maybe_applied, cancel_pending; /* maybe_applied: SET may already have executed */
    bool immediate_get;
} v51_tx_slot_t;
typedef struct {
    uint64_t admitted, actions, replies, retries, no_response;
    uint64_t terminal[V51_AMBIGUOUS + 1]; /* indexed by terminal state */
} v51_tx_stats_t;
typedef struct {
    v51_tx_slot_t *slots;
    size_t count, cursor;
    uint64_t next_id, next_ticket, in_flight, last_now;
    size_t flight_index;
    v51_tx_stats_t *stats;
} v51_tx_engine_t;
typedef struct {
    uint64_t id, ticket, uid;
    uint16_t pid, sd;
    uint8_t cc, flags, pdl, pd[231];
    bool poll;
} v51_tx_action_t;
typedef struct {
    uint64_t ticket, uid;
    uint16_t pid, sd;
    uint8_t cc, response_type, message_count;
    const uint8_t *pd;
    size_t pdl;
    bool wire_valid, payload_valid;
    /* Queue consumer accepted the event synchronously.
     * Independent of payload validity and correlation. */
    bool queue_accepted;
    /* False unless an explicit PID-specific correlation contract establishes
     * completion or application verifies it. Matching tuple alone NEVER suffices. */
    bool correlated;
    uint64_t received_us; /* conservative end-of-receive anchor */
    bool no_response; /* TX confirmed; complete response-start window elapsed without activity */
} v51_tx_reply_t;
bool v51_tx_init(v51_tx_engine_t *,v51_tx_slot_t *,size_t);
/* Optional caller-owned counters; attach before first admission. Serialized
 * with the engine, saturating, never sampled concurrently with mutation. */
bool v51_tx_attach_stats(v51_tx_engine_t *,v51_tx_stats_t *);
bool v51_tx_submit(v51_tx_engine_t *,const v51_tx_request_t *,uint64_t now,uint64_t *id);
/* Opt a known read-only, immediate GET into loss retries before issuing it.
 * The owner must know this responder will not queue work for this GET. The
 * existing request budget, deadline and poll interval still apply. An
 * unexpected ACK_TIMER quarantines the request rather than issuing a poll. */
bool v51_tx_allow_get_retry(v51_tx_engine_t *,uint64_t id,uint8_t retries);
/* slack_us: conservative time until next DMX deadline; caller sends DMX first.
 * No transport call inside. Caller submits exactly returned action once, then
 * calls complete even for timeout/failure. Ticket is not the on-wire TN. */
bool v51_tx_take(v51_tx_engine_t *,uint64_t now,uint64_t slack_us,v51_tx_action_t *);
bool v51_tx_complete(v51_tx_engine_t *,const v51_tx_reply_t *,uint64_t now);
bool v51_tx_cancel(v51_tx_engine_t *,uint64_t id);
const v51_tx_slot_t *v51_tx_find(const v51_tx_engine_t *,uint64_t id);
/* Result bytes are valid only on V51_OK. Terminal slot releases after consumer
 * reads result. Quarantined slot needs explicit verified external reconciliation
 * (drained queue / reset + verification), never a time-only escape. */
bool v51_tx_release(v51_tx_engine_t *,uint64_t id,bool reconciled);
#endif
