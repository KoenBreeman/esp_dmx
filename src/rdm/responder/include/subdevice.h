/**
 * @file rdm/responder/include/subdevice.h
 * @brief RDM sub-device support for multi-subdevice management
 */

#pragma once

#include <stdbool.h>

#include "dmx/include/types.h"
#include "rdm/include/types.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Appends the next contiguous sub-device number. The first is 1.
 * 
 * @param dmx_num The DMX port number.
 * @param sub_device The sub-device number (1 to RDM_SUB_DEVICE_MAX-1).
 * @return true on success.
 * @return false if the sub-device already exists or parameters are invalid.
 */
bool rdm_register_sub_device(dmx_port_t dmx_num, rdm_sub_device_t sub_device);

/**
 * @brief Unregisters the highest sub-device. Other devices keep their addresses.
 * 
 * @param dmx_num The DMX port number.
 * @param sub_device The sub-device number.
 * @return true on success.
 * @return false if the sub-device does not exist.
 */
bool rdm_unregister_sub_device(dmx_port_t dmx_num, rdm_sub_device_t sub_device);

/**
 * @brief Gets the total number of registered sub-devices on a port.
 * 
 * @param dmx_num The DMX port number.
 * @return The number of sub-devices (0 if only root device exists).
 */
int rdm_get_sub_device_count(dmx_port_t dmx_num);

/**
 * @brief Checks if a sub-device is valid and registered.
 * 
 * @param dmx_num The DMX port number.
 * @param sub_device The sub-device number to check.
 * @return true if the sub-device exists or sub_device is RDM_SUB_DEVICE_ROOT.
 * @return false otherwise.
 */
bool rdm_is_sub_device_valid(dmx_port_t dmx_num, rdm_sub_device_t sub_device);

#ifdef __cplusplus
}
#endif
