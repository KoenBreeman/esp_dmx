#include "rdm/v53/rdm_v53_transfer.h"

/* The authenticated transport supplies identity and the live grant;
 * the existing firmware owner supplies durable reservation and verification. */
bool example_stage_image(v53_product_t *product, uint64_t epoch, uint64_t principal,
                         const v53_manifest_t *manifest, bool authorized) {
  return v53_product_begin(product, epoch, principal, manifest, authorized);
}

bool example_reconcile_abort(v53_product_t *product, uint64_t epoch, uint64_t transfer_id,
                             v53_abort_proof_t owner_proof) {
  return v53_product_recover_abort(product, epoch, transfer_id, owner_proof);
}
