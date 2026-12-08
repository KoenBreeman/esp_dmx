#include "dmx/include/service.h"

#include <string.h>

#include "dmx/include/driver.h"

dmx_device_t *dmx_device_get(dmx_port_t dmx_num, dmx_device_num_t device_num) {
  assert(dmx_num < DMX_NUM_MAX);
  assert(device_num < RDM_SUB_DEVICE_MAX);
  assert(dmx_driver_is_installed(dmx_num));

  dmx_device_t *device = &dmx_driver[dmx_num]->device.root;
  while (device->num != device_num) {
    device = device->next;
    if (device == NULL) {
      return NULL;  // Sub-device does not exist
    }
  }

  return device;
}

static dmx_device_t *dmx_device_create(dmx_port_t dmx_num, dmx_device_num_t device_num) {
  assert(dmx_num < DMX_NUM_MAX);
  assert(device_num > RDM_SUB_DEVICE_ROOT && device_num < RDM_SUB_DEVICE_MAX);
  assert(dmx_driver_is_installed(dmx_num));

  dmx_driver_t *const driver = dmx_driver[dmx_num];
  const uint32_t sub_device_param_size =
      sizeof(dmx_device_t) + (driver->device.parameter_count.sub_devices * sizeof(dmx_parameter_t));

  // Allocate memory for the new device
  dmx_device_t *new_device = malloc(sub_device_param_size);
  if (new_device == NULL) {
    DMX_ERR("failed to allocate memory for sub-device");
    return NULL;
  }

  // Initialize the new device
  new_device->num = device_num;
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
  while (current->next != NULL && current->next->num < device_num) {
    current = current->next;
  }

  // Insert the new device
  new_device->next = current->next;
  current->next = new_device;

  return new_device;
}

bool dmx_parameter_add(dmx_port_t dmx_num, dmx_device_num_t device_num,
                       rdm_pid_t pid, int type, void *data, size_t size) {
  assert(dmx_num < DMX_NUM_MAX);
  assert(device_num < RDM_SUB_DEVICE_MAX);
  assert(pid > 0);
  assert(dmx_driver_is_installed(dmx_num));

  dmx_driver_t *const driver = dmx_driver[dmx_num];

  // Find or create the sub-device
  dmx_device_t *device = dmx_device_get(dmx_num, device_num);
  if (device == NULL) {
    // Device does not exist - create it if it's a sub-device
    if (device_num == RDM_SUB_DEVICE_ROOT) {
      return false;  // Root device should always exist
    }
    if (driver->device.parameter_count.sub_devices == 0) {
      return false;  // No sub-device parameter slots configured
    }
    device = dmx_device_create(dmx_num, device_num);
    if (device == NULL) {
      return false;  // Failed to create device
    }
  }

  // Iterate through parameters until an empty parameter is found
  const uint32_t parameter_count =
      device_num == RDM_SUB_DEVICE_ROOT
          ? driver->device.parameter_count.root
          : driver->device.parameter_count.sub_devices;
  for (int i = 0; i < parameter_count; ++i) {
    if (device->parameters[i].pid == pid) {
      return true;  // Parameter already exists
    } else if (device->parameters[i].pid == 0) {
      // Initialize parameter memory
      switch (type) {
        case DMX_PARAMETER_TYPE_DYNAMIC:
        case DMX_PARAMETER_TYPE_NON_VOLATILE:
          device->parameters[i].data = malloc(size);
          if (device->parameters[i].data == NULL) {
            DMX_ERR("parameter malloc error");
            return false;
          }
          if (data == NULL) {
            memset(device->parameters[i].data, 0, size);
          } else {
            memcpy(device->parameters[i].data, data, size);
          }
          break;
        case DMX_PARAMETER_TYPE_STATIC:
          device->parameters[i].data = data;
          break;
        case DMX_PARAMETER_TYPE_NULL:
          device->parameters[i].data = NULL;
          break;
        default:
          return false;
      }

      device->parameters[i].pid = pid;
      device->parameters[i].size = size;
      device->parameters[i].type = type;
      device->parameters[i].definition = NULL;
      device->parameters[i].callback = NULL;
      return true;
    }
  }

  return false;  // No more parameters available on this sub-device
}

dmx_parameter_t *dmx_parameter_get_entry(dmx_port_t dmx_num,
                                         dmx_device_num_t device_num,
                                         rdm_pid_t pid) {
  assert(dmx_num < DMX_NUM_MAX);
  assert(device_num < RDM_SUB_DEVICE_MAX);
  assert(pid > 0);
  assert(dmx_driver_is_installed(dmx_num));

  dmx_device_t *const device = dmx_device_get(dmx_num, device_num);
  if (device == NULL) {
    return NULL;  // Sub-device does not exist
  }

  // Get the parameter count for the requested device
  const int param_count =
      (device_num == RDM_SUB_DEVICE_ROOT)
          ? dmx_driver[dmx_num]->device.parameter_count.root
          : dmx_driver[dmx_num]->device.parameter_count.sub_devices;

  // Iterate the device's parameters
  for (int i = 0; i < param_count; ++i) {
    if (device->parameters[i].pid == pid) {
      return &device->parameters[i];
    }
  }

  return NULL;  // Parameter does not exist
}

bool dmx_sub_device_exists(dmx_port_t dmx_num, rdm_sub_device_t sub_device) {
  assert(dmx_num < DMX_NUM_MAX);
  assert(sub_device < RDM_SUB_DEVICE_MAX);
  assert(dmx_driver_is_installed(dmx_num));

  if (sub_device == RDM_SUB_DEVICE_ROOT) {
    return true;  // Root device always exists
  }

  return dmx_device_get(dmx_num, sub_device) != NULL;
}

int dmx_sub_device_get_count(dmx_port_t dmx_num) {
  assert(dmx_num < DMX_NUM_MAX);
  assert(dmx_driver_is_installed(dmx_num));

  int count = 0;
  dmx_device_t *device = dmx_driver[dmx_num]->device.root.next;  // Skip root device
  while (device != NULL) {
    ++count;
    device = device->next;
  }

  return count;
}
