
#include "dmx/include/service.h"

#include <assert.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>

#include "dmx/include/driver.h"
#include "rdm/responder/include/queue_internal.h"
#include "rdm/v51/native_controls.h"

static bool dmx_parameter_data_is_owned(uint8_t type) {
  return type == DMX_PARAMETER_TYPE_DYNAMIC ||
         type == DMX_PARAMETER_TYPE_NON_VOLATILE ||
         type == DMX_PARAMETER_TYPE_NON_VOLATILE_STAGED;
}

static void dmx_parameter_destroy(dmx_parameter_t *parameter) {
  if (parameter == NULL) {
    return;
  }

  if (!parameter->data_in_block && dmx_parameter_data_is_owned(parameter->type)) {
    free(parameter->data);
  }

  free(parameter);
}

void dmx_device_destroy_contents(dmx_device_t *device) {
  if (device == NULL) {
    return;
  }

  for (size_t i = 0; i < device->parameter_count; ++i) {
    dmx_parameter_destroy(device->parameters[i]);
  }

  free(device->parameters);
  device->parameters = NULL;
  device->parameter_count = 0;
  device->parameter_capacity = 0;
}

_Static_assert(RDM_SUB_DEVICE_MAX <= 32768, "subdevice count exceeds union field");

static void set_root_membership_locked(dmx_driver_t *driver, rdm_pid_t pid,
                                       bool present) {
  const size_t i = rdm_sub_pid_lower_bound(driver, pid);
  if (i < driver->rdm.supported.sub_count &&
      driver->rdm.supported.sub_pids[i].pid == pid)
    driver->rdm.supported.sub_pids[i].in_root = present;
}

static void discard_root_at_locked(dmx_driver_t *driver, size_t index) {
  dmx_device_t *root = &driver->device.root;
  const size_t last = root->parameter_count - 1;
  dmx_parameter_t *parameter = root->parameters[index];
  if (index != last)
    memmove(root->parameters + index, root->parameters + index + 1,
            (last - index) * sizeof(*root->parameters));
  root->parameters[last] = NULL;
  --root->parameter_count;
  ++driver->device.registration_generation;
  set_root_membership_locked(driver, parameter->pid, false);
  dmx_parameter_destroy(parameter);
}

void dmx_parameter_discard_last_root_locked(dmx_driver_t *driver, rdm_pid_t pid) {
  const dmx_device_t *root = &driver->device.root;
  if (root->parameter_count && root->parameters[root->parameter_count - 1]->pid == pid)
    discard_root_at_locked(driver, root->parameter_count - 1);
}

#ifdef ESP_DMX_V52_NETWORK
void dmx_parameter_discard_network_locked(dmx_driver_t *driver, uint16_t mask) {
  dmx_device_t *root = &driver->device.root;
  for (size_t i = root->parameter_count; i; --i) {
    rdm_pid_t pid = root->parameters[i - 1]->pid;
    if (pid >= 0x700 && pid <= 0x70d && (mask & (1u << (pid - 0x700))))
      discard_root_at_locked(driver, i - 1);
  }
  driver->rdm.supported.next = 0;
  driver->rdm.supported.staged = false;
}
#endif

#if defined(ESP_DMX_V51_TAGS) || defined(ESP_DMX_V51_DESCRIPTIONS) || defined(ESP_DMX_V51_DIAGNOSTICS) || defined(ESP_DMX_V51_METADATA) || defined(ESP_DMX_V51_CONTROLS) || defined(ESP_DMX_V52_NETWORK) || defined(ESP_DMX_V54_NATIVE_POLICY)
/* Roll back only entries just appended by native tag registration under mux. */
void dmx_parameter_discard_provider_tail_locked(dmx_driver_t *d,dmx_device_t *dev,rdm_pid_t pid) {
  if(dev==&d->device.root){dmx_parameter_discard_last_root_locked(d,pid);return;}
  if(!dev->parameter_count)return;
  size_t last=dev->parameter_count-1;
  dmx_parameter_t *p=dev->parameters[last];
  if(p->pid!=pid)return;
  if(p->definition){
    size_t i=rdm_sub_pid_lower_bound(d,pid);
    rdm_sub_pid_t *u=d->rdm.supported.sub_pids;
    if(i<d->rdm.supported.sub_count&&u[i].pid==pid&&--u[i].devices==0){
      --d->rdm.supported.sub_count;
      memmove(u+i,u+i+1,(d->rdm.supported.sub_count-i)*sizeof(*u));
    }
  }
  dev->parameters[last]=NULL;dev->parameter_count--;
  ++d->device.registration_generation;
  d->rdm.supported.next=0;d->rdm.supported.staged=false;
  dmx_parameter_destroy(p);
}
#endif

static void dmx_device_destroy(dmx_device_t *device) {
  if (device == NULL) {
    return;
  }

  dmx_device_destroy_contents(device);
  free(device);
}

static bool dmx_device_reserve_parameters(dmx_device_t *device,
                                          size_t required_capacity) {
  if (required_capacity <= device->parameter_capacity) {
    return true;
  }

  size_t new_capacity =
      device->parameter_capacity > 0 ? device->parameter_capacity : 4;

  while (new_capacity < required_capacity) {
    if (new_capacity > SIZE_MAX / 2) {
      new_capacity = required_capacity;
      break;
    }
    new_capacity *= 2;
  }

  if (new_capacity > SIZE_MAX / sizeof(*device->parameters)) {
    return false;
  }

  dmx_parameter_t **new_parameters =
      realloc(device->parameters, new_capacity * sizeof(*new_parameters));

  if (new_parameters == NULL) {
    DMX_ERR("%s", "failed to grow parameter array");
    return false;
  }

  device->parameters = new_parameters;
  device->parameter_capacity = new_capacity;

  return true;
}

bool dmx_sub_device_set_index_capacity(dmx_port_t dmx_num, size_t highest) {
  if (dmx_num >= DMX_NUM_MAX || highest >= RDM_SUB_DEVICE_MAX) return false;
  DMX_DRIVER_GUARD_OR_RETURN(dmx_num, false);
  dmx_driver_t *driver = dmx_driver[dmx_num];
  if (xSemaphoreTakeRecursive(driver->mux, portMAX_DELAY) != pdTRUE) return false;

  if (highest != driver->device.index_capacity) {
    dmx_device_t **table = NULL;
    if (highest != 0) {
      table = calloc(highest, sizeof(*table));
      if (table == NULL) {
        xSemaphoreGiveRecursive(driver->mux);
        return false;
      }
      for (dmx_device_t *p = driver->device.root.next; p && p->num <= highest;
           p = p->next) {
        table[p->num - 1] = p;
      }
    }
    free(driver->device.index);
    driver->device.index = table;
    driver->device.index_capacity = highest;
  }
  xSemaphoreGiveRecursive(driver->mux);
  return true;
}

dmx_device_t *dmx_device_get(dmx_port_t dmx_num,
                             dmx_device_num_t device_num) {
  DMX_DRIVER_GUARD_OR_RETURN(dmx_num, NULL);
  assert(dmx_num < DMX_NUM_MAX);
  assert(device_num < RDM_SUB_DEVICE_MAX);
  assert(dmx_driver_is_accessible(dmx_num));

  dmx_driver_t *driver = dmx_driver[dmx_num];
  if (xSemaphoreTakeRecursive(driver->mux, portMAX_DELAY) != pdTRUE) return NULL;
  dmx_device_t *device = dmx_device_find(driver, device_num);
  xSemaphoreGiveRecursive(driver->mux);
  return device;
}

static dmx_device_t *dmx_device_create(dmx_port_t dmx_num,
                                       dmx_device_num_t device_num) {
  assert(dmx_num < DMX_NUM_MAX);
  assert(device_num > RDM_SUB_DEVICE_ROOT);
  assert(device_num < RDM_SUB_DEVICE_MAX);

  dmx_driver_t *const driver = dmx_driver[dmx_num];

  dmx_device_t *new_device = calloc(1, sizeof(*new_device));
  if (new_device == NULL) {
    DMX_ERR("%s", "failed to allocate memory for sub-device");
    return NULL;
  }

  new_device->num = device_num;

  // Use the configured sub-device capacity as the initial allocation.
  const size_t initial_capacity = driver->device.parameter_count.sub_devices;
  if (initial_capacity > 0 &&
      !dmx_device_reserve_parameters(new_device, initial_capacity)) {
    dmx_device_destroy(new_device);
    return NULL;
  }

  return new_device;
}

// Caller holds the driver mutex. Publish only after initialization succeeds.
static void dmx_device_link(dmx_driver_t *driver, dmx_device_t *new_device) {
  ++driver->device.registration_generation;
  const dmx_device_num_t device_num = new_device->num;
  dmx_device_t *last = driver->device.tail ?
      driver->device.tail : &driver->device.root;
  last->next = new_device;
  driver->device.tail = new_device;
  if (driver->rdm.supported.pid == RDM_PID_SUPPORTED_PARAMETERS_ENHANCED) {
    driver->rdm.supported.next = 0;
    driver->rdm.supported.staged = false;
  }
  if (device_num > 0 && device_num <= driver->device.index_capacity) {
    driver->device.index[device_num - 1] = new_device;
  }
}

static bool dmx_device_can_append(const dmx_driver_t *driver,
                                  dmx_device_num_t device_num) {
  const dmx_device_t *last = driver->device.tail ?
      driver->device.tail : &driver->device.root;
  return device_num == last->num + 1;
}

bool dmx_device_add(dmx_port_t dmx_num, dmx_device_num_t device_num) {
  DMX_DRIVER_GUARD_OR_RETURN(dmx_num, false);
  assert(dmx_num < DMX_NUM_MAX);
  assert(device_num > RDM_SUB_DEVICE_ROOT);
  assert(device_num < RDM_SUB_DEVICE_MAX);
  assert(dmx_driver_is_accessible(dmx_num));

  dmx_driver_t *const driver = dmx_driver[dmx_num];

  if (xSemaphoreTakeRecursive(driver->mux, portMAX_DELAY) != pdTRUE) {
    return false;
  }

  bool success = false;

  if (!driver->device.preparing_set_all &&
      dmx_device_can_append(driver, device_num)) {
    dmx_device_t *device = dmx_device_create(dmx_num, device_num);
    if (device != NULL) {
      dmx_device_link(driver, device);
      success = true;
    }
  }

  xSemaphoreGiveRecursive(driver->mux);
  return success;
}

bool dmx_device_remove(dmx_port_t dmx_num, dmx_device_num_t device_num) {
  DMX_DRIVER_GUARD_OR_RETURN(dmx_num, false);
  assert(dmx_num < DMX_NUM_MAX);
  assert(device_num > RDM_SUB_DEVICE_ROOT);
  assert(device_num < RDM_SUB_DEVICE_MAX);
  assert(dmx_driver_is_accessible(dmx_num));

  dmx_driver_t *const driver = dmx_driver[dmx_num];

  if (xSemaphoreTakeRecursive(driver->mux, portMAX_DELAY) != pdTRUE) {
    return false;
  }

  dmx_device_t *previous = &driver->device.root;

  while (previous->next != NULL && previous->next->num != device_num) {
    previous = previous->next;
  }

  if (driver->device.preparing_set_all || driver->device.nvs_commit_active ||
      previous->next == NULL ||
      previous->next->next != NULL ||
#ifdef ESP_DMX_V51_STATUS
      !rdm_v51_status_can_remove_locked(driver) ||
#endif
      !rdm_queue_device_removed_locked(driver->rdm.queue, device_num)) {
    xSemaphoreGiveRecursive(driver->mux);
    return false;
  }

#ifdef ESP_DMX_V51_STATUS
  rdm_v51_status_removed_locked(driver, device_num);
#endif
#ifdef ESP_DMX_V51_CONTROLS
  rdm_v51_identify_removed_locked(driver, device_num);
#endif
  dmx_device_t *removed = previous->next;
  previous->next = NULL;
  driver->device.tail = previous == &driver->device.root ? NULL : previous;
  ++driver->device.value_generation;
  if (device_num > 0 && device_num <= driver->device.index_capacity) {
    driver->device.index[device_num - 1] = NULL;
  }

  for (size_t i = 0; i < removed->parameter_count; ++i) {
    const dmx_parameter_t *parameter = removed->parameters[i];
    if (parameter->definition != NULL) {
      rdm_sub_pid_t *pids = driver->rdm.supported.sub_pids;
      for (size_t j = 0; j < driver->rdm.supported.sub_count; ++j) {
        if (pids[j].pid != parameter->pid) continue;
        if (--pids[j].devices == 0) {
          --driver->rdm.supported.sub_count;
          memmove(&pids[j], &pids[j + 1],
                  (driver->rdm.supported.sub_count - j) * sizeof(*pids));
        }
        break;
      }
    }
    if (parameter->type ==
        DMX_PARAMETER_TYPE_NON_VOLATILE_STAGED) {
      if (driver->device.parameter_count.staged > 0) {
        --driver->device.parameter_count.staged;
      }
    }
  }

  dmx_device_destroy(removed);
  if (!driver->rdm.supported.sub_count) {
    free(driver->rdm.supported.sub_pids);
    driver->rdm.supported.sub_pids = NULL;
    driver->rdm.supported.sub_capacity = 0;
  }
  driver->rdm.supported.next = 0;
  driver->rdm.supported.staged = false;

  xSemaphoreGiveRecursive(driver->mux);
  return true;
}

bool dmx_parameter_add(dmx_port_t dmx_num, dmx_device_num_t device_num,
                       rdm_pid_t pid, int type, void *data, size_t size) {
  DMX_DRIVER_GUARD_OR_RETURN(dmx_num, false);
  assert(dmx_num < DMX_NUM_MAX);
  assert(device_num < RDM_SUB_DEVICE_MAX);
  assert(pid > 0);
  assert(dmx_driver_is_accessible(dmx_num));

  if (type != DMX_PARAMETER_TYPE_DYNAMIC &&
      type != DMX_PARAMETER_TYPE_NON_VOLATILE &&
      type != DMX_PARAMETER_TYPE_STATIC &&
      type != DMX_PARAMETER_TYPE_NULL) {
    return false;
  }

  dmx_driver_t *const driver = dmx_driver[dmx_num];

  if (xSemaphoreTakeRecursive(driver->mux, portMAX_DELAY) != pdTRUE) {
    return false;
  }

  if (driver->device.preparing_set_all) {
    xSemaphoreGiveRecursive(driver->mux);
    return false;
  }
  bool success = false;
  dmx_device_t *device = dmx_device_find(driver, device_num);

  const bool implicit_device = device == NULL;
  if (implicit_device) {
    if (device_num == RDM_SUB_DEVICE_ROOT ||
        !dmx_device_can_append(driver, device_num)) {
      goto cleanup;
    }

    device = dmx_device_create(dmx_num, device_num);
    if (device == NULL) {
      goto cleanup;
    }
  }

  // Return success if this PID is already registered.
  for (size_t i = 0; i < device->parameter_count; ++i) {
    if (device->parameters[i]->pid == pid) {
      success = true;
      goto cleanup;
    }
  }

  if (!dmx_device_reserve_parameters(device, device->parameter_count + 1)) {
    goto cleanup;
  }

  // Small sub-device values (e.g. DMX addresses) share the entry's
  // lifetime. Preserve malloc alignment and fall back to separate blocks
  // if the heap cannot satisfy the larger contiguous request.
  dmx_parameter_t *parameter = NULL;
  if (device_num != RDM_SUB_DEVICE_ROOT && type == DMX_PARAMETER_TYPE_DYNAMIC &&
      size > 0 && size <= sizeof(uint32_t)) {
    const size_t alignment = _Alignof(max_align_t);
    const size_t offset =
        ((sizeof(*parameter) + alignment - 1) / alignment) * alignment;
    parameter = calloc(1, offset + size);
    if (parameter != NULL) {
      parameter->data_in_block = true;
      parameter->data = (uint8_t *)parameter + offset;
    }
  }
  if (parameter == NULL) parameter = calloc(1, sizeof(*parameter));
  if (parameter == NULL) {
    DMX_ERR("%s", "failed to allocate parameter");
    goto cleanup;
  }

  switch (type) {
    case DMX_PARAMETER_TYPE_DYNAMIC:
    case DMX_PARAMETER_TYPE_NON_VOLATILE:
      if (size > 0) {
        if (!parameter->data_in_block) parameter->data = malloc(size);
        if (parameter->data == NULL) {
          free(parameter);
          DMX_ERR("%s", "parameter data allocation error");
          goto cleanup;
        }

        if (data == NULL) {
          memset(parameter->data, 0, size);
        } else {
          memcpy(parameter->data, data, size);
        }
      }
      break;

    case DMX_PARAMETER_TYPE_STATIC:
      parameter->data = data;
      break;

    case DMX_PARAMETER_TYPE_NULL:
      parameter->data = NULL;
      break;

    default:
      free(parameter);
      goto cleanup;
  }

  parameter->pid = pid;
  parameter->size = size;
  parameter->type = type;
  parameter->definition = NULL;
  parameter->callback = NULL;
  parameter->context = NULL;

  device->parameters[device->parameter_count++] = parameter;
  ++driver->device.registration_generation;
  if (device_num == RDM_SUB_DEVICE_ROOT)
    set_root_membership_locked(driver, pid, true);
  // Root insertion shifts the sub-union portion of the combined enumeration.
  if (device_num == RDM_SUB_DEVICE_ROOT &&
      (driver->rdm.supported.sub_device ||
       driver->rdm.supported.pid == RDM_PID_SUPPORTED_PARAMETERS_ENHANCED)) {
    driver->rdm.supported.next = 0;
    driver->rdm.supported.staged = false;
  }

  success = true;

cleanup:
  if (implicit_device && device != NULL) {
    if (success) {
      dmx_device_link(driver, device);
    } else {
      dmx_device_destroy(device);
    }
  }
  xSemaphoreGiveRecursive(driver->mux);
  return success;
}

dmx_parameter_t *dmx_parameter_get_entry(dmx_port_t dmx_num,
                                         dmx_device_num_t device_num,
                                         rdm_pid_t pid) {
  DMX_DRIVER_GUARD_OR_RETURN(dmx_num, NULL);
  assert(dmx_num < DMX_NUM_MAX);
  assert(device_num < RDM_SUB_DEVICE_MAX);
  assert(pid > 0);
  assert(dmx_driver_is_accessible(dmx_num));

  dmx_driver_t *const driver = dmx_driver[dmx_num];

  if (xSemaphoreTakeRecursive(driver->mux, portMAX_DELAY) != pdTRUE) {
    return NULL;
  }

  dmx_device_t *device = dmx_device_find(driver, device_num);
  dmx_parameter_t *result = dmx_entry_locked(device, pid);
  xSemaphoreGiveRecursive(driver->mux);
  return result;
}
