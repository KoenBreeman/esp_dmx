
/**
 * @file rdm/responder/subdevice.c
 * @brief RDM sub-device management implementation
 */

#include "include/subdevice.h"

#include "dmx/include/driver.h"
#include "dmx/include/parameter.h"
#include "dmx/include/service.h"
#include "rdm/include/types.h"

bool rdm_register_sub_device(dmx_port_t dmx_num,
                             rdm_sub_device_t sub_device) {
  DMX_DRIVER_GUARD_OR_RETURN(dmx_num, false);
  DMX_CHECK(dmx_num < DMX_NUM_MAX, false, "dmx_num error");
  DMX_CHECK(dmx_driver_is_installed(dmx_num), false,
            "driver is not installed");
  DMX_CHECK(sub_device > RDM_SUB_DEVICE_ROOT &&
                sub_device < RDM_SUB_DEVICE_MAX,
            false, "sub_device out of range");

  return dmx_device_add(dmx_num, sub_device);
}

bool rdm_unregister_sub_device(dmx_port_t dmx_num,
                               rdm_sub_device_t sub_device) {
  DMX_DRIVER_GUARD_OR_RETURN(dmx_num, false);
  DMX_CHECK(dmx_num < DMX_NUM_MAX, false, "dmx_num error");
  DMX_CHECK(dmx_driver_is_installed(dmx_num), false,
            "driver is not installed");
  DMX_CHECK(sub_device > RDM_SUB_DEVICE_ROOT &&
                sub_device < RDM_SUB_DEVICE_MAX,
            false, "sub_device out of range");

  return dmx_device_remove(dmx_num, sub_device);
}

int rdm_get_sub_device_count(dmx_port_t dmx_num) {
  DMX_DRIVER_GUARD_OR_RETURN(dmx_num, 0);
  DMX_CHECK(dmx_num < DMX_NUM_MAX, 0, "dmx_num error");
  DMX_CHECK(dmx_driver_is_installed(dmx_num), 0, "driver is not installed");

  return dmx_sub_device_get_count(dmx_num);
}

bool rdm_is_sub_device_valid(dmx_port_t dmx_num, rdm_sub_device_t sub_device) {
  DMX_DRIVER_GUARD_OR_RETURN(dmx_num, false);
  DMX_CHECK(dmx_num < DMX_NUM_MAX, false, "dmx_num error");
  DMX_CHECK(dmx_driver_is_installed(dmx_num), false, "driver is not installed");

  if (sub_device == RDM_SUB_DEVICE_ROOT) {
    return true;
  }

  if (sub_device >= RDM_SUB_DEVICE_MAX) {
    return false;
  }

  return dmx_sub_device_exists(dmx_num, sub_device);
}
