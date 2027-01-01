#ifndef ESP_DMX_V51_NATIVE_PML_H
#define ESP_DMX_V51_NATIVE_PML_H
#ifdef ESP_DMX_V51_PML
#include "dmx/include/types.h"
#include "rdm/include/types.h"
#include "rdm_v51_pml.h"
struct dmx_driver_t;
#ifdef __cplusplus
extern "C" {
#endif
/* Only actual channel definition owner may supply immutable descriptor and
 * generation. Return false for unsupported query scope/PID. No allocations,
 * side effects or reentrant calls during lookup. Version ledger is external. */
typedef bool (*v51_pml_lookup_t)(void *,rdm_sub_device_t,rdm_pid_t,v51_pml_channel_t *,uint64_t *);
bool rdm_v51_register_pml(dmx_port_t,v51_pml_lookup_t,void *);
bool rdm_v51_register_pml_subdevice(dmx_port_t,rdm_sub_device_t);
bool rdm_v51_reserve_sub_pid_locked(struct dmx_driver_t *,rdm_pid_t);
#ifdef __cplusplus
}
#endif
#endif
#endif
