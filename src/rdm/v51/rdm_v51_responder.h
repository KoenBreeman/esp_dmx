/* V51-04/06/07 candidate. Existing registry/provider and driver lock are owners.
 * All APIs task context. No UART, ISR, queue, persistence, heap or second registry.
 */
#ifndef RDM_V51_RESPONDER_H
#define RDM_V51_RESPONDER_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
typedef enum {V51_R_ACK,V51_R_NACK,V51_R_DROP} v51_r_status_t;
typedef struct {v51_r_status_t status;uint16_t reason;} v51_r_result_t;
enum {V51_NR_UNKNOWN_PID=0,V51_NR_FORMAT=1,V51_NR_RANGE=6,V51_NR_BUFFER=7,
      V51_NR_SD=9,V51_NR_UNSUPPORTED_CC=5,V51_NR_PACKING=0x17,V51_NR_PACKED_ITEM=0x18,V51_NR_ALL=0x20};
typedef enum {V51_PACK_FORBIDDEN,V51_PACK_PROFILE,V51_PACK_EDITION_REVIEW} v51_pack_policy_t;
v51_pack_policy_t v51_pack_policy(uint16_t pid);

/* Pure capability state for one existing inventory entry, not a second cache.
 * verified is set only by real transport/profile matching, not untrusted PD.
 * Invalidation on UID/profile generation or explicit refresh is caller-owned. */
typedef struct {uint64_t uid,generation;uint8_t flags;bool confirmed;} v51_caps_t;
void v51_caps_reset(v51_caps_t *,uint64_t uid,uint64_t generation);
bool v51_caps_accept(v51_caps_t *,uint64_t uid,uint64_t generation,uint16_t sd,
    uint16_t pid,uint8_t cc,uint8_t type,const uint8_t *pd,size_t pdl,bool verified);
uint8_t v51_caps_request(const v51_caps_t *,uint64_t uid,uint64_t generation,uint8_t wanted,bool broadcast);
v51_r_result_t v51_caps_responder(uint8_t requested,uint8_t implemented);
v51_r_result_t v51_caps_get(uint8_t cc,uint16_t sd,size_t pdl,uint8_t implemented,uint8_t *out);

/* One common registry transaction protocol for packed SET and subscriptions.
 * begin false -> no held resources; stage may reserve, MUST NOT visibly mutate.
 * ready stages ACK & verifies current request/generation; false -> safe DROP.
 * commit must be atomic, nonfailing; release callbacks/events outside lock.
 * abort cancels all reservations incl partially prepared failing stage.
 * Caller owns real driver lock, stale lease and persistence policy. */
typedef enum {V51_OP_PACK_SUB,V51_OP_PACK_INDEX,V51_OP_SUBSCRIBE} v51_op_t;
typedef struct {v51_op_t kind;uint16_t pid,sd,index;const uint8_t *pd;size_t pdl;} v51_item_t;
typedef struct {
    void *ctx;
    bool (*supports)(void *,v51_op_t,uint16_t,uint8_t); /* cross-edition explicit approval */
    bool (*begin)(void *);
    bool (*stage)(void *,const v51_item_t *);
    bool (*ready)(void *);
    void (*commit)(void *);
    void (*abort)(void *);
} v51_batch_ops_t;
v51_r_result_t v51_packed_set(v51_op_t kind,uint16_t sd,uint16_t sub_count,
    const uint8_t *pd,size_t pdl,const v51_batch_ops_t *);
v51_r_result_t v51_subscribe_set(uint16_t sd,uint16_t sub_count,
    const uint8_t *pd,size_t pdl,const v51_batch_ops_t *);

/* Reuse sensor registry storage, optional caller-owned 32-byte subscription mask.
 * Prepare into separate staging bytes, then existing registry transaction commits.
 * count 0..255; selector 255 is ALL, not representable in GET or mask. */
bool v51_sensor_mask_prepare(const uint8_t current[32],uint8_t count,
    const uint8_t *pd,size_t pdl,uint8_t staged[32]);
bool v51_sensor_subscribed(const uint8_t mask[32],uint8_t count,uint8_t sensor);
/* Cursor is next sensor index, 0..255; caller stages progression with package 03. */
bool v51_sensor_mask_page(const uint8_t mask[32],uint8_t count,size_t cursor,
    uint8_t *out,size_t cap,size_t *written,size_t *next,bool *final);

/* GET snapshot: no live handler recursion. Caller keeps immutable provider
 * snapshot/generation until continuation completes. read() is deterministic,
 * side-effect-free, full embedded normal ACK PD, capacity 231.
 * next_index enumerates strictly increasing available selectors >= first,
 * returns false only on exhaustion; finite count must be satisfiable. */
typedef struct {
    void *ctx;
    bool (*supports)(void *,v51_op_t,uint16_t,uint8_t);
    bool (*next_index)(void *,uint16_t sd,uint16_t pid,uint16_t first,size_t ordinal,uint16_t *);
    bool (*read)(void *,uint16_t sd,uint16_t pid,uint16_t index,uint8_t out[231],size_t *);
} v51_get_ops_t;
typedef struct {uint16_t selector;uint8_t pdl;bool end;} v51_pack_entry_t;
typedef struct {
    v51_op_t kind;
    uint16_t pid,sd,index;
    uint64_t generation;
    v51_pack_entry_t *entries;
    size_t count;
    bool prefix_only,valid;
} v51_pack_plan_t;
/* Workspace owned by existing continuation, never exposed as second registry.
 * Failure leaves plan invalid; no ACK_OVERFLOW emitted before full validation.
 * Request and workspace must not alias. */
v51_r_result_t v51_packed_plan(v51_op_t kind,uint16_t sd,uint16_t sub_count,
    const uint8_t *pd,size_t pdl,uint64_t generation,
    v51_pack_entry_t *workspace,size_t capacity,const v51_get_ops_t *,v51_pack_plan_t *);
/* cursor 0 is first response, n+1 is next record n on continuation.
 * No cursor mutation here; use package 03 stage/complete. Failure after preflight
 * means snapshot/provider contract broken; abort sequence, do not send late NACK. */
bool v51_packed_emit(const v51_pack_plan_t *,uint64_t generation,size_t cursor,
    const v51_get_ops_t *,uint8_t out[231],size_t *pdl,size_t *next,bool *final);
#endif
