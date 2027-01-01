#ifndef RDM_V54_CONTROLLER_H
#define RDM_V54_CONTROLLER_H
#include "rdm_v54_inventory.h"
#ifdef __cplusplus
extern "C" {
#endif
/* Controller-side inventory only. Transport, deadlines and reassembly belong
 * to the existing session engine. No independent transaction/cache/owner. */
bool v54_inventory_pid(uint16_t pid);
bool v54_inventory_list(uint16_t pid);
bool v54_inventory_shape(uint16_t pid,bool request,bool continuation,size_t pdl);
bool v54_inventory_request(uint16_t pid,const uint8_t *pd,size_t pdl);
/* prior is the immutable aggregate of already accepted pages; no scan of
 * unused buffer space. Incoming lists may be unordered. Duplicate IDs/UIDs
 * are rejected, including across pages. Caller sizes the result buffer and
 * request budget to its measured processing/slack constraints. */
bool v54_inventory_ack(uint16_t pid,const uint8_t *selector,size_t selector_size,
                       const uint8_t *prior,size_t prior_size,
                       const uint8_t *pd,size_t pdl,bool more);
typedef struct {
  uint16_t endpoint; /* zero for endpoint list */
  uint32_t change;
  size_t count;
} v54_inventory_result_t;
/* Only call with V51_OK result bytes under the existing result lease.
 * No pointer retained; iteration can use the original packed wire bytes. */
bool v54_inventory_result(uint16_t pid,const uint8_t *pd,size_t pdl,
                          v54_inventory_result_t *out);
/* Same gateway UID and connection generation must be checked by the owner.
 * Equality only: wraps and resets are not ordered by the controller. */
bool v54_inventory_matches(uint16_t list_pid,const v54_inventory_result_t *list,
                           const uint8_t *change_pd,size_t change_pdl);
#ifdef __cplusplus
}
#endif
#endif
