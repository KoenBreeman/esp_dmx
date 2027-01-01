#pragma once
#ifdef ESP_DMX_V51_DESCRIPTIONS
#include "dmx/include/types.h"
#include "rdm/include/types.h"
#ifdef __cplusplus
extern "C" {
#endif
#include "rdm_v51_optional.h"
/* Real application lookup only. Vendor NACK descriptions are root scoped;
 * ENUM_LABEL must reference a live manufacturer-specific DS_ENUMERATION
 * definition with consistent maximum and label. ASCII profile, no bit 0. */
bool rdm_v51_register_description(dmx_port_t,rdm_sub_device_t,rdm_pid_t,v51_label_lookup_t,void *);
#ifdef __cplusplus
}
#endif
#endif
