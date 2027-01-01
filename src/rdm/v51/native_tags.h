#pragma once
#include <stdbool.h>
#include <stddef.h>
#include "dmx/include/types.h"
#include "rdm/include/types.h"
#ifdef __cplusplus
extern "C" {
#endif
/* Register before bus service. Volatile storage in existing parameter registry.
 * Capacity 1..32 per root/subdevice. ASCII request profile; Unicode bit stays off. */
bool rdm_v51_register_tags(dmx_port_t port,rdm_sub_device_t sd,size_t capacity);
#ifdef __cplusplus
}
#endif
