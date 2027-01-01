#ifndef RDM_V52_APPLY_H
#define RDM_V52_APPLY_H
#include "rdm_v52_owner.h"
#ifdef __cplusplus
extern "C" {
#endif
/* Preparation for application-task execution. Not a wire registration.
 * Existing owner exclusively owns persisted configuration and undo state.
 * begin may reserve only, execute is the owner-specific operation, verify
 * compares the requested outcome (staged or active as appropriate).
 * Restore must also be verified. No automatic retry or positive ACK here.
 * Caller serializes all access and retains job through queue completion. */
typedef struct {
  void *ctx;
  bool (*begin)(void *,uint16_t,const uint8_t *,size_t,uint64_t *);
  bool (*execute)(void *,uint64_t);
  bool (*verify)(void *,uint64_t);
  bool (*restore)(void *,uint64_t);
  bool (*verify_restored)(void *,uint64_t);
  void (*end)(void *,uint64_t,v52_owner_result_t);
  uint16_t set_mask;
} v52_apply_ops_t;
typedef enum {V52_JOB_EMPTY,V52_JOB_READY,V52_JOB_RUNNING,V52_JOB_TERMINAL,V52_JOB_QUARANTINED} v52_job_state_t;
typedef struct {
  v52_apply_ops_t ops;
  v52_job_state_t state;
  v52_owner_result_t result;
  uint64_t response_token;
  uint16_t pid;
  uint8_t pd[231],length;
  bool (*finish)(void *,uint64_t,v52_owner_result_t);
} v52_apply_job_t;
/* Zero-initialize before first use. Rebinding requires an empty job and a
 * quiesced previous owner. Callbacks are serialized and non-reentrant.
 * begin false proves no outstanding reservation; true with ticket 0 means
 * uncertain admission. A new boot must resolve durable state before init. */
bool v52_apply_init(v52_apply_job_t *,const v52_apply_ops_t *);
/* Supply finish instead of ops.end; false means durable outcome uncertain. */
bool v52_apply_init_durable(v52_apply_job_t *,const v52_apply_ops_t *,
                            bool (*finish)(void *,uint64_t,v52_owner_result_t));
bool v52_apply_submit(v52_apply_job_t *,uint64_t response_token,uint16_t pid,uint16_t sd,
                       const uint8_t *,size_t,bool broadcast);
bool v52_apply_cancel(v52_apply_job_t *);
bool v52_apply_run(v52_apply_job_t *,bool execution_gate);
/* Recheck the live grant after begin reserves, immediately before execute.
 * A denied reservation is ended with CANCELLED, without restore. */
bool v52_apply_run_guarded(v52_apply_job_t *,bool (*allowed)(void *),void *);
bool v52_apply_result(const v52_apply_job_t *,uint64_t *,v52_owner_result_t *);
bool v52_apply_release(v52_apply_job_t *,uint64_t response_token,bool completion_accepted);
/* After accounting for the terminal reply, reopen only on positive durable
 * owner evidence for the exact response token. Never repeats mutation. */
bool v52_apply_recover(v52_apply_job_t *,uint64_t response_token,
                       bool (*prove_recovered)(void *,uint64_t),void *);
#ifdef __cplusplus
}
#endif
#endif
