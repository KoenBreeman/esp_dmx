#ifndef RDM_V53_TRANSFER_H
#define RDM_V53_TRANSFER_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
/* Owner-side only. No FTC wire mapping or PID registration.
 * Zero-initialize once per boot; do not reinitialize to clear faults. Calls
 * and callbacks are serialized and non-reentrant, never ISR/RDM task. */
typedef enum {V53_IDLE,V53_RECEIVING,V53_VERIFIED,V53_COMMITTED,V53_FAULT} v53_state_t;
typedef enum {V53_RECOVERY_NONE,V53_RECOVERY_ABORT_UNCERTAIN,
              V53_RECOVERY_ACTIVATION_UNCERTAIN,V53_RECOVERY_COMMITTED} v53_recovery_t;
typedef struct {
  uint64_t id;
  uint64_t size;
  uint8_t digest[32];
} v53_manifest_t;
typedef struct {
  void *ctx;
  bool (*authorize)(void *,const v53_manifest_t *);
  bool (*begin)(void *,const v53_manifest_t *);
  bool (*write)(void *,uint64_t,const uint8_t *,size_t);
  bool (*verify)(void *,const v53_manifest_t *);
  bool (*activate)(void *,const v53_manifest_t *);
  /* True only when the owner proved that no unresolved update remains. */
  bool (*abort)(void *);
} v53_ops_t;
typedef struct {
  v53_ops_t ops;
  v53_manifest_t manifest;
  uint64_t limit,offset,last_id;
  size_t chunk_limit;
  v53_state_t state;
  bool initialized;
  v53_recovery_t recovery;
} v53_transfer_t;
bool v53_init(v53_transfer_t *,const v53_ops_t *,uint64_t,size_t);
bool v53_begin(v53_transfer_t *,const v53_manifest_t *,bool);
bool v53_write(v53_transfer_t *,uint64_t,uint64_t,const uint8_t *,size_t,bool);
bool v53_verify(v53_transfer_t *,uint64_t,bool);
bool v53_activate(v53_transfer_t *,uint64_t,bool,bool);
bool v53_cancel(v53_transfer_t *,uint64_t);
/* Product admission wrapper: existing owner proves clean boot and authenticates
 * the caller (UID alone is not authentication). No new OTA or persistence.
 * All access serialized in owner task; zero-init once. Never expose core to bus. */
typedef struct {
  v53_transfer_t core;
  uint64_t epoch,principal;
  bool closed;
} v53_product_t;
typedef bool (*v53_recovery_proof_t)(void *,uint64_t);
bool v53_product_init(v53_product_t *,const v53_ops_t *,uint64_t,size_t,uint64_t,v53_recovery_proof_t);
bool v53_product_begin(v53_product_t *,uint64_t,uint64_t,const v53_manifest_t *,bool);
bool v53_product_write(v53_product_t *,uint64_t,uint64_t,uint64_t,uint64_t,const uint8_t *,size_t,bool);
bool v53_product_verify(v53_product_t *,uint64_t,uint64_t,uint64_t,bool);
bool v53_product_activate(v53_product_t *,uint64_t,uint64_t,uint64_t,bool,bool);
bool v53_product_cancel(v53_product_t *,uint64_t,uint64_t,uint64_t);
/* Application owner revokes a specific active authenticated session, e.g.
 * on credential loss. No remote PID, no activation, no rollback after an
 * ambiguous/committed activation. A failed abort stays faulted. */
bool v53_product_revoke(v53_product_t *,uint64_t epoch,uint64_t principal,
                        uint64_t id,bool locally_authorized);
/* Local lifecycle fence. Close admission permanently and cancel only a
 * reversible transfer; FAULT remains quarantined, COMMITTED stays committed. */
bool v53_product_close(v53_product_t *);
/* Owner-only reconciliation of an abort fault. Proof runs on the original
 * provider context and must establish durable cleanup, released exclusion,
 * and unchanged boot selection for this exact epoch and transfer. No retry
 * of a write, abort or activation. A closed owner stays closed. */
typedef bool (*v53_abort_proof_t)(void *,uint64_t epoch,uint64_t id);
bool v53_product_recover_abort(v53_product_t *,uint64_t epoch,uint64_t id,
                               v53_abort_proof_t);
typedef struct {
  v53_state_t state;
  v53_recovery_t recovery;
  uint64_t epoch,id,accepted,total;
  bool closed;
} v53_status_t;
/* Local owner inspection, including faults with no authenticated principal. */
bool v53_product_status(const v53_product_t *,v53_status_t *);
/* Transport must authenticate the caller before passing the live gate. */
bool v53_product_progress(const v53_product_t *,uint64_t epoch,uint64_t principal,
                          uint64_t id,bool authorized,v53_status_t *);
#ifdef __cplusplus
}
#endif
#endif
