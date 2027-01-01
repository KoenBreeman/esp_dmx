#ifndef RDM_V54_CONTINUATION_H
#define RDM_V54_CONTINUATION_H
#include "rdm_v54_inventory.h"
#include "../v51/rdm_v51_continuation.h"
#ifdef __cplusplus
extern "C" {
#endif
/* Owner passes its existing continuation slot, a validated immutable view
 * and a directed GET key. Keep view/lease until completion or quiesced abort.
 * Only emit staged bytes after success; call existing v51_cont_complete for TX.
 * No PID advertisement or native driver registration in this layer. */
v54_page_t v54_stage_page(v51_cont_t *,const v54_view_t *,const v51_cont_key_t *,
                         uint64_t now,uint64_t deadline,uint8_t *,size_t,
                         size_t *written,uint64_t *token);
#ifdef __cplusplus
}
#endif
#endif
