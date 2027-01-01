#pragma once
#ifdef ESP_DMX_V51_DIMMER_BACKEND
#include "dmx/include/types.h"
#include "rdm_v51_dimmer.h"
#ifdef __cplusplus
extern "C" {
#endif
/* Root-only actual dimmer. Immutable profile and callbacks borrowed for port
 * lifetime. Callbacks run under existing responder owner: bounded, no reentry,
 * allocation, wait or driver uninstall. No simulated output or automatic
 * registration. Per-SD hardware/SET ALL requires separate atomic contract. */
bool rdm_v51_register_dimmer(dmx_port_t,const v51_dimmer_profile_t *,const v51_dimmer_backend_t *);
#ifdef __cplusplus
}
#endif
#endif
