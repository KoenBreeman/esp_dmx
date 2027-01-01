/* Candidate replacement contract for the existing responder supported-list cursor.
 * One owner under existing driver lock, no independent registry or data buffer.
 * Caller owns stable snapshot / generation and validates the whole GET upfront.
 * Cursor is an opaque monotonic progress marker, not necessarily a record index:
 * a prefix-only fragment must advance the marker to the "prefix sent" phase.
 * Zero-init once; keep token counter until driver and callbacks fully quiesce.
 * Key descriptor and input PD must not alias state storage.
 */
#ifndef RDM_V51_CONTINUATION_H
#define RDM_V51_CONTINUATION_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
typedef struct {
    uint64_t source_uid,target_uid,generation;
    uint16_t sd,pid;
    uint8_t port,cc,pdl;
    const uint8_t *pd;
} v51_cont_key_t;
typedef struct {
    v51_cont_key_t key;
    uint8_t request_copy[231];
    uint64_t deadline_us,token,next_token;
    size_t cursor,staged_cursor;
    bool active,pending,staged_final;
} v51_cont_t;
/* Only when no staged TX is outstanding. Replaces old state on different
 * directed logical request or expired generation. Returns current cursor.
 * New requests after abort/restart begin at zero. No TN in the key. */
bool v51_cont_open(v51_cont_t *,const v51_cont_key_t *,uint64_t now,uint64_t deadline,size_t *cursor);
bool v51_cont_stage(v51_cont_t *,size_t next,bool final,uint64_t now,uint64_t *token);
/* Failed TX aborts whole continuation (controller cannot safely append retry).
 * A stale token never mutates current state. On final successful TX, abort/reset.
 * Caller must ensure TX completion quiesced before teardown. */
bool v51_cont_complete(v51_cont_t *,uint64_t token,bool tx_done,uint64_t now);
bool v51_cont_abort(v51_cont_t *); /* false when pending; first quiesce/complete */
#ifdef __cplusplus
}
#endif
#endif
