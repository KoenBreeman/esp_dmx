/**
 * @file rdm/responder/subdevice.c
 * @brief RDM sub-device management implementation
 */

#include "include/subdevice.h"

#include "dmx/include/driver.h"
#include "dmx/include/parameter.h"
#include "dmx/include/service.h"
#include "rdm/include/types.h"

bool rdm_register_sub_device(dmx_port_t dmx_num, rdm_sub_device_t sub_device) {
  DMX_CHECK(dmx_num < DMX_NUM_MAX, false, "dmx_num error");
  DMX_CHECK(dmx_driver_is_installed(dmx_num), false, "driver is not installed");
  DMX_CHECK(sub_device > RDM_SUB_DEVICE_ROOT && sub_device < RDM_SUB_DEVICE_MAX,
            false, "sub_device out of range");

  // Check if sub-device already exists
  if (dmx_sub_device_exists(dmx_num, sub_device)) {
    return false;  // Sub-device already registered
  }

  // Create the sub-device (parameters will be added later)
  dmx_device_t *device = dmx_device_get(dmx_num, sub_device);
  if (device == NULL) {
    // Device doesn't exist yet, need to create it
    // This is handled internally by dmx_parameter_add when first parameter is added
    return true;  // Return true as placeholder; actual device creation happens when first param is added
  }

  return true;
}

bool rdm_unregister_sub_device(dmx_port_t dmx_num, rdm_sub_device_t sub_device) {
  DMX_CHECK(dmx_num < DMX_NUM_MAX, false, "dmx_num error");
  DMX_CHECK(dmx_driver_is_installed(dmx_num), false, "driver is not installed");
  DMX_CHECK(sub_device > RDM_SUB_DEVICE_ROOT && sub_device < RDM_SUB_DEVICE_MAX,
            false, "sub_device out of range");

  dmx_device_t *device = dmx_device_get(dmx_num, sub_device);
  if (device == NULL) {
    return false;  // Sub-device does not exist
  }

  // Note: Actual device removal is not implemented in the current architecture.
  // This is a placeholder for future implementation.
  return true;
}

int rdm_get_sub_device_count(dmx_port_t dmx_num) {
  DMX_CHECK(dmx_num < DMX_NUM_MAX, 0, "dmx_num error");
  DMX_CHECK(dmx_driver_is_installed(dmx_num), 0, "driver is not installed");

  return dmx_sub_device_get_count(dmx_num);
}

bool rdm_is_sub_device_valid(dmx_port_t dmx_num, rdm_sub_device_t sub_device) {
  DMX_CHECK(dmx_num < DMX_NUM_MAX, false, "dmx_num error");
  DMX_CHECK(dmx_driver_is_installed(dmx_num), false, "driver is not installed");

  if (sub_device == RDM_SUB_DEVICE_ROOT) {
    return true;  // Root device is always valid
  }

  if (sub_device >= RDM_SUB_DEVICE_MAX) {
    return false;  // Invalid sub-device number
  }

  return dmx_sub_device_exists(dmx_num, sub_device);
}
