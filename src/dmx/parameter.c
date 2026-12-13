
#include "include/parameter.h"

#include <stdlib.h>
#include <string.h>

#include "dmx/hal/include/nvs.h"
#include "dmx/include/driver.h"
#include "dmx/include/service.h"
#include "rdm/include/driver.h"

int dmx_sub_device_get_count(dmx_port_t dmx_num) {
  DMX_DRIVER_GUARD_OR_RETURN(dmx_num, 0);
  assert(dmx_num < DMX_NUM_MAX);
  assert(dmx_driver_is_accessible(dmx_num));

  dmx_driver_t *const driver = dmx_driver[dmx_num];

  xSemaphoreTakeRecursive(driver->mux, portMAX_DELAY);

  int count = 0;
  for (dmx_device_t *device = driver->device.root.next;
       device != NULL; device = device->next) {
    ++count;
  }

  xSemaphoreGiveRecursive(driver->mux);
  return count;
}

bool dmx_sub_device_exists(dmx_port_t dmx_num, dmx_device_num_t device_num) {
  DMX_DRIVER_GUARD_OR_RETURN(dmx_num, false);
  assert(dmx_num < DMX_NUM_MAX);
  assert(device_num < RDM_SUB_DEVICE_MAX);
  assert(dmx_driver_is_accessible(dmx_num));

  dmx_driver_t *const driver = dmx_driver[dmx_num];

  xSemaphoreTakeRecursive(driver->mux, portMAX_DELAY);
  bool exists = dmx_device_get(dmx_num, device_num) != NULL;
  xSemaphoreGiveRecursive(driver->mux);

  return exists;
}

bool dmx_parameter_exists(dmx_port_t dmx_num, rdm_sub_device_t sub_device,
                          rdm_pid_t pid) {
  DMX_DRIVER_GUARD_OR_RETURN(dmx_num, false);
  assert(dmx_num < DMX_NUM_MAX);
  assert(sub_device < RDM_SUB_DEVICE_MAX);
  assert(pid > 0);
  assert(dmx_driver_is_accessible(dmx_num));

  return dmx_parameter_get_entry(dmx_num, sub_device, pid) != NULL;
}

rdm_pid_t dmx_parameter_at(dmx_port_t dmx_num, rdm_sub_device_t sub_device,
                           uint32_t index) {
  DMX_DRIVER_GUARD_OR_RETURN(dmx_num, 0);
  assert(dmx_num < DMX_NUM_MAX);
  assert(sub_device < RDM_SUB_DEVICE_MAX);
  assert(dmx_driver_is_accessible(dmx_num));

  dmx_driver_t *const driver = dmx_driver[dmx_num];

  xSemaphoreTakeRecursive(driver->mux, portMAX_DELAY);

  dmx_device_t *device = dmx_device_get(dmx_num, sub_device);
  if (device == NULL || index >= device->parameter_count) {
    xSemaphoreGiveRecursive(driver->mux);
    return 0;
  }

  rdm_pid_t pid = device->parameters[index]->pid;

  xSemaphoreGiveRecursive(driver->mux);
  return pid;
}

size_t dmx_parameter_size(dmx_port_t dmx_num, rdm_sub_device_t sub_device,
                          rdm_pid_t pid) {
  DMX_DRIVER_GUARD_OR_RETURN(dmx_num, 0);
  assert(dmx_num < DMX_NUM_MAX);
  assert(sub_device < RDM_SUB_DEVICE_MAX);
  assert(pid > 0);
  assert(dmx_driver_is_accessible(dmx_num));

  dmx_driver_t *const driver = dmx_driver[dmx_num];

  xSemaphoreTakeRecursive(driver->mux, portMAX_DELAY);

  dmx_parameter_t *entry = dmx_parameter_get_entry(dmx_num, sub_device, pid);
  size_t size = entry != NULL ? entry->size : 0;

  xSemaphoreGiveRecursive(driver->mux);
  return size;
}

void *dmx_parameter_get_data(dmx_port_t dmx_num, rdm_sub_device_t sub_device,
                             rdm_pid_t pid) {
  DMX_DRIVER_GUARD_OR_RETURN(dmx_num, NULL);
  assert(dmx_num < DMX_NUM_MAX);
  assert(sub_device < RDM_SUB_DEVICE_MAX);
  assert(pid > 0);
  assert(dmx_driver_is_accessible(dmx_num));

  dmx_driver_t *const driver = dmx_driver[dmx_num];

  xSemaphoreTakeRecursive(driver->mux, portMAX_DELAY);

  dmx_parameter_t *entry = dmx_parameter_get_entry(dmx_num, sub_device, pid);
  void *data = entry != NULL ? entry->data : NULL;

  xSemaphoreGiveRecursive(driver->mux);
  return data;
}

size_t dmx_parameter_copy(dmx_port_t dmx_num, rdm_sub_device_t sub_device,
                          rdm_pid_t pid, void *destination, size_t size) {
  DMX_DRIVER_GUARD_OR_RETURN(dmx_num, 0);
  assert(dmx_num < DMX_NUM_MAX);
  assert(sub_device < RDM_SUB_DEVICE_MAX);
  assert(pid > 0);
  assert(dmx_driver_is_accessible(dmx_num));

  if (destination == NULL || size == 0) {
    return 0;
  }

  dmx_driver_t *const driver = dmx_driver[dmx_num];

  xSemaphoreTakeRecursive(driver->mux, portMAX_DELAY);

  dmx_parameter_t *entry = dmx_parameter_get_entry(dmx_num, sub_device, pid);
  if (entry == NULL || entry->data == NULL) {
    xSemaphoreGiveRecursive(driver->mux);
    return 0;
  }

  if (size > entry->size) {
    size = entry->size;
  }

  taskENTER_CRITICAL(DMX_SPINLOCK(dmx_num));
  memcpy(destination, entry->data, size);
  taskEXIT_CRITICAL(DMX_SPINLOCK(dmx_num));

  xSemaphoreGiveRecursive(driver->mux);
  return size;
}

size_t dmx_parameter_set(dmx_port_t dmx_num, rdm_sub_device_t sub_device,
                         rdm_pid_t pid, const void *source, size_t size) {
  DMX_DRIVER_GUARD_OR_RETURN(dmx_num, 0);
  assert(dmx_num < DMX_NUM_MAX);
  assert(sub_device < RDM_SUB_DEVICE_MAX);
  assert(pid > 0);
  assert(dmx_driver_is_accessible(dmx_num));

  if (source == NULL || size == 0) {
    return 0;
  }

  dmx_driver_t *const driver = dmx_driver[dmx_num];

  xSemaphoreTakeRecursive(driver->mux, portMAX_DELAY);

  dmx_parameter_t *entry = dmx_parameter_get_entry(dmx_num, sub_device, pid);
  if (entry == NULL || entry->data == NULL) {
    xSemaphoreGiveRecursive(driver->mux);
    return 0;
  }

  if (size > entry->size) {
    size = entry->size;
  }

  taskENTER_CRITICAL(DMX_SPINLOCK(dmx_num));
  memcpy(entry->data, source, size);

  if (entry->type == DMX_PARAMETER_TYPE_NON_VOLATILE) {
    entry->type = DMX_PARAMETER_TYPE_NON_VOLATILE_STAGED;
    ++driver->device.parameter_count.staged;
  }

  taskEXIT_CRITICAL(DMX_SPINLOCK(dmx_num));

  xSemaphoreGiveRecursive(driver->mux);
  return size;
}

rdm_pid_t dmx_parameter_commit(dmx_port_t dmx_num) {
  DMX_DRIVER_GUARD_OR_RETURN(dmx_num, 0);
  assert(dmx_num < DMX_NUM_MAX);
  assert(dmx_driver_is_accessible(dmx_num));

  dmx_driver_t *const driver = dmx_driver[dmx_num];

  rdm_sub_device_t sub_device = RDM_SUB_DEVICE_ROOT;
  rdm_pid_t pid = 0;
  size_t size = 0;
  void *data_copy = NULL;

  xSemaphoreTakeRecursive(driver->mux, portMAX_DELAY);

  if (driver->device.parameter_count.staged == 0) {
    xSemaphoreGiveRecursive(driver->mux);
    return 0;
  }

  for (dmx_device_t *device = &driver->device.root;
       device != NULL && pid == 0; device = device->next) {
    for (size_t i = 0; i < device->parameter_count; ++i) {
      dmx_parameter_t *parameter = device->parameters[i];

      if (parameter->type != DMX_PARAMETER_TYPE_NON_VOLATILE_STAGED) {
        continue;
      }

      if (parameter->data == NULL || parameter->size == 0) {
        continue;
      }

      data_copy = malloc(parameter->size);
      if (data_copy == NULL) {
        break;
      }

      taskENTER_CRITICAL(DMX_SPINLOCK(dmx_num));
      memcpy(data_copy, parameter->data, parameter->size);
      taskEXIT_CRITICAL(DMX_SPINLOCK(dmx_num));

      parameter->type = DMX_PARAMETER_TYPE_NON_VOLATILE;
      --driver->device.parameter_count.staged;

      sub_device = device->num;
      pid = parameter->pid;
      size = parameter->size;
      break;
    }
  }

  xSemaphoreGiveRecursive(driver->mux);

  if (pid > 0) {
    dmx_nvs_set(dmx_num, sub_device, pid, data_copy, size);
  }

  free(data_copy);
  return pid;
}
