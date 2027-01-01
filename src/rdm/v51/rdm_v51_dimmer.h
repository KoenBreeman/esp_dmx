#ifndef RDM_V51_DIMMER_H
#define RDM_V51_DIMMER_H
#include "rdm_v51_responder.h"
/* Optional actual dimmer provider, never automatically registered for DMX channels.
 * Storage is provided by the owning output driver/registry. SET returns candidate
 * only; commit/output application through same native batch contract. */
typedef struct {const uint8_t *label;uint8_t length;uint32_t hz;} v51_dimmer_option_t;
typedef struct {
    uint16_t min_lo,min_hi,max_lo,max_hi,fixed_min;
    uint8_t resolution;
    bool min_supported,max_supported,split,on_configurable,fixed_min_only;
    const v51_dimmer_option_t *options[3];uint8_t count[3];
    /* Each device reports shared option numbering. Actual support is per target. */
    bool (*supports_option)(void *,unsigned family,uint8_t one_based);
    void *ctx;
} v51_dimmer_profile_t;
typedef struct {uint16_t min_up,min_down,max;bool on_below;uint8_t selected[3];} v51_dimmer_state_t;
bool v51_dimmer_profile_valid(const v51_dimmer_profile_t *);
v51_r_result_t v51_dimmer_get(const v51_dimmer_profile_t *,const v51_dimmer_state_t *,
    uint16_t pid,const uint8_t *request,size_t pdl,uint8_t out[231],size_t *written);
v51_r_result_t v51_dimmer_prepare(const v51_dimmer_profile_t *,const v51_dimmer_state_t *,
    uint16_t pid,const uint8_t *request,size_t pdl,v51_dimmer_state_t *staged);
/* Actual output owner implements compare-and-apply, not a second dimmer state.
 * expected generation prevents lost updates; rejected apply MUST leave output
 * unchanged. APPLIED is only returned after synchronous physical acceptance.
 * A subsequent failed readback is ambiguous and must NOT be retried automatically.
 * These are task-context owner operations, not automatic RDM registration. */
typedef enum {V51_DIM_REJECTED,V51_DIM_APPLIED,V51_DIM_UNKNOWN} v51_dimmer_apply_t;
typedef struct {
    void *ctx;
    bool (*read)(void *,v51_dimmer_state_t *,uint64_t *generation);
    v51_dimmer_apply_t (*apply)(void *,uint64_t expected,const v51_dimmer_state_t *);
} v51_dimmer_backend_t;
typedef enum {V51_DIM_OK,V51_DIM_NACK,V51_DIM_BACKEND_FAULT,V51_DIM_AMBIGUOUS} v51_dimmer_outcome_t;
v51_dimmer_outcome_t v51_dimmer_backend_get(const v51_dimmer_profile_t *,
    const v51_dimmer_backend_t *,uint16_t,const uint8_t *,size_t,uint8_t out[231],size_t *,uint16_t *);
v51_dimmer_outcome_t v51_dimmer_backend_set(const v51_dimmer_profile_t *,
    const v51_dimmer_backend_t *,uint16_t,const uint8_t *,size_t,uint16_t *);
#endif
