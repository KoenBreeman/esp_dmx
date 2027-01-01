#ifndef RDM_V54_INVENTORY_H
#define RDM_V54_INVENTORY_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
/* E1.37-7-2019 sections 6.1/6.2/6.12/6.13. No native registration.
 * Owner provides sorted, unique, immutable inventory for the whole continuation.
 * No generated endpoint or inferred downstream UID. */
typedef struct {uint16_t id;uint8_t type;} v54_endpoint_t;
typedef struct {const v54_endpoint_t *entries;size_t count;uint32_t change;} v54_endpoints_t;
typedef struct {uint16_t endpoint;const uint64_t *uids;size_t count;uint32_t change;} v54_responders_t;
typedef enum {V54_INVALID,V54_FINAL,V54_MORE} v54_page_t;
bool v54_endpoint_valid(uint16_t);
bool v54_endpoints_valid(const v54_endpoints_t *);
bool v54_responders_valid(const v54_responders_t *);
v54_page_t v54_endpoint_page(const v54_endpoints_t *,size_t,uint8_t *,size_t,size_t *,size_t *);
v54_page_t v54_responder_page(const v54_responders_t *,size_t,uint8_t *,size_t,size_t *,size_t *);
bool v54_endpoint_change(const v54_endpoints_t *,uint8_t *,size_t);
bool v54_responder_change(const v54_responders_t *,uint8_t *,size_t);
/* Owner validates once outside the deadline path. The borrowed arrays must
 * remain immutable and alive until all continuation TX completions quiesce.
 * Only the owner may construct or invalidate the view. Each page is bounded
 * by PDL (231 bytes), independent of total inventory size. No new cursor. */
typedef enum {V54_VIEW_NONE,V54_VIEW_ENDPOINTS,V54_VIEW_RESPONDERS} v54_view_kind_t;
typedef struct {
  uint64_t generation;
  v54_view_kind_t kind;
  v54_endpoints_t endpoints;
  v54_responders_t responders;
} v54_view_t;
bool v54_view_endpoints(v54_view_t *,const v54_endpoints_t *,uint64_t generation);
/* Build a new immutable endpoint view from owner storage. Previous must be a
 * validated endpoint view from this owner, or NULL for startup. Generation
 * must advance; an unchanged list keeps its wire change number. The owner
 * controls backing storage lifetime and queues notifications on change. */
bool v54_view_endpoints_next(v54_view_t *,const v54_view_t *previous,
                             const v54_endpoint_t *,size_t count,uint64_t generation);
bool v54_view_responders(v54_view_t *,const v54_responders_t *,uint64_t generation);
v54_page_t v54_view_page(const v54_view_t *,uint64_t generation,size_t pos,uint8_t *,size_t,size_t *,size_t *);
#ifdef __cplusplus
}
#endif
#endif
