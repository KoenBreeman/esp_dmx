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

  // Create the sub-device by allocating it with necessary parameter slots
  dmx_driver_t *const driver = dmx_driver[dmx_num];
  if (driver->device.parameter_count.sub_devices == 0) {
    return false;  // No sub-device parameter slots configured
  }

  // Allocate memory for the new sub-device
  const uint32_t sub_device_param_size =
      sizeof(dmx_device_t) + (driver->device.parameter_count.sub_devices * sizeof(dmx_parameter_t));
  dmx_device_t *new_device = malloc(sub_device_param_size);
  if (new_device == NULL) {
    DMX_ERR("failed to allocate memory for sub-device");
    return false;
  }

  // Initialize the new device
  new_device->num = sub_device;
  new_device->next = NULL;
  for (int i = 0; i < driver->device.parameter_count.sub_devices; ++i) {
    new_device->parameters[i].pid = 0;
    new_device->parameters[i].size = 0;
    new_device->parameters[i].data = NULL;
    new_device->parameters[i].type = DMX_PARAMETER_TYPE_NULL;
    new_device->parameters[i].definition = NULL;
    new_device->parameters[i].callback = NULL;
  }

  // Find the insertion point in the linked list (keep list sorted by device number)
  dmx_device_t *current = &driver->device.root;
  while (current->next != NULL && current->next->num < sub_device) {
    current = current->next;
  }

  // Insert the new device
  new_device->next = current->next;
  current->next = new_device;

  return true;
}

bool rdm_unregister_sub_device(dmx_port_t dmx_num, rdm_sub_device_t sub_device) {
  DMX_CHECK(dmx_num < DMX_NUM_MAX, false, "dmx_num error");
  DMX_CHECK(dmx_driver_is_installed(dmx_num), false, "driver is not installed");
  DMX_CHECK(sub_device > RDM_SUB_DEVICE_ROOT && sub_device < RDM_SUB_DEVICE_MAX,
            false, "sub_device out of range");

  dmx_driver_t *const driver = dmx_driver[dmx_num];
  dmx_device_t *device = &driver->device.root;

  // Find the device before the one we want to remove
  while (device->next != NULL && device->next->num != sub_device) {
    device = device->next;
  }

  // Check if the device was found
  if (device->next == NULL || device->next->num != sub_device) {
    return false;  // Sub-device does not exist
  }

  // Remove the device from the linked list
  dmx_device_t *removed_device = device->next;
  device->next = removed_device->next;

  // Free parameter data
  for (int i = 0; i < driver->device.parameter_count.sub_devices; ++i) {
    if (removed_device->parameters[i].pid != 0 &&
        removed_device->parameters[i].type == DMX_PARAMETER_TYPE_DYNAMIC) {
      free(removed_device->parameters[i].data);
    }
  }

  // Free the device itself
  free(removed_device);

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
