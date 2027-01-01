
#include "include/parameter.h"

#include <stdlib.h>
#include <string.h>

#include "dmx/hal/include/nvs.h"
#include "dmx/include/driver.h"
#include "dmx/include/service.h"
#include "rdm/include/driver.h"
#include "rdm/v51/native_controls.h"

int dmx_sub_device_get_count(dmx_port_t dmx_num) {
  DMX_DRIVER_GUARD_OR_RETURN(dmx_num, 0);
  assert(dmx_num < DMX_NUM_MAX);
  assert(dmx_driver_is_accessible(dmx_num));

  dmx_driver_t *const driver = dmx_driver[dmx_num];

  if (!xSemaphoreTakeRecursive(driver->mux, portMAX_DELAY)) return 0;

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

  if (!xSemaphoreTakeRecursive(driver->mux, portMAX_DELAY)) return false;
  bool exists = dmx_device_find(driver, device_num) != NULL;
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

  if (!xSemaphoreTakeRecursive(driver->mux, portMAX_DELAY)) return 0;

  dmx_device_t *device = dmx_device_find(driver, sub_device);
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

  if (!xSemaphoreTakeRecursive(driver->mux, portMAX_DELAY)) return 0;

  dmx_parameter_t *entry = dmx_entry_locked(dmx_device_find(driver, sub_device), pid);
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

  if (!xSemaphoreTakeRecursive(driver->mux, portMAX_DELAY)) return NULL;

  dmx_parameter_t *entry = dmx_entry_locked(dmx_device_find(driver, sub_device), pid);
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

  if (!xSemaphoreTakeRecursive(driver->mux, portMAX_DELAY)) return 0;

  dmx_parameter_t *entry = dmx_entry_locked(dmx_device_find(driver, sub_device), pid);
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

static dmx_parameter_t *snapshot_entry(dmx_driver_t *driver,
                                        const dmx_parameter_snapshot_item_t *item) {
  return dmx_entry_locked(dmx_device_find(driver, item->sub_device), item->pid);
}

static bool copy_snapshot(dmx_port_t port, dmx_driver_t *driver, bool try_only,
    const dmx_parameter_snapshot_item_t *items, size_t count,
    uint64_t *generation) {
  if (!generation || (count && !items) || (unsigned)port >= DMX_NUM_MAX)
    return false;

  if (!xSemaphoreTakeRecursive(driver->mux, try_only ? 0 : portMAX_DELAY)) return false;
  bool success = false;
  if (driver->device.preparing_set_all) goto done;
  for (size_t i = 0; i < count; ++i) {
    const dmx_parameter_snapshot_item_t *item = &items[i];
    if (!item->pid || item->sub_device >= RDM_SUB_DEVICE_MAX ||
        !item->destination || !item->size) goto done;
    const dmx_parameter_t *entry = snapshot_entry(driver, item);
    if (!entry || !entry->data || entry->size != item->size ||
        (entry->type != DMX_PARAMETER_TYPE_DYNAMIC &&
         entry->type != DMX_PARAMETER_TYPE_NON_VOLATILE &&
         entry->type != DMX_PARAMETER_TYPE_NON_VOLATILE_STAGED)) goto done;
  }
  for (size_t i = 0; i < count; ++i) {
    const dmx_parameter_t *entry = snapshot_entry(driver, &items[i]);
    taskENTER_CRITICAL(DMX_SPINLOCK(port));
    memcpy(items[i].destination, entry->data, items[i].size);
    taskEXIT_CRITICAL(DMX_SPINLOCK(port));
  }
  *generation = driver->device.value_generation;
  if (try_only) *generation += driver->device.registration_generation;
  success = true;
done:
  xSemaphoreGiveRecursive(driver->mux);
  return success;
}

bool dmx_parameter_copy_snapshot(dmx_port_t port,
    const dmx_parameter_snapshot_item_t *items, size_t count,
    uint64_t *generation) {
  DMX_DRIVER_GUARD_OR_RETURN(port, false);
  return copy_snapshot(port, _dmx_driver_guard.driver, false, items, count, generation);
}

bool dmx_parameter_try_snapshot(dmx_port_t port,
    const dmx_parameter_snapshot_item_t *items, size_t count,
    uint64_t *version) {
  DMX_DRIVER_GUARD_OR_RETURN(port, false);
  return copy_snapshot(port, _dmx_driver_guard.driver, true, items, count, version);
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

  if (!xSemaphoreTakeRecursive(driver->mux, portMAX_DELAY)) return 0;
  if (driver->device.preparing_set_all) {
    xSemaphoreGiveRecursive(driver->mux);
    return 0;
  }

  dmx_parameter_t *entry = dmx_entry_locked(dmx_device_find(driver, sub_device), pid);
  if (entry == NULL || entry->data == NULL
#ifdef ESP_DMX_V51_CONTROLS
      || (pid == RDM_PID_IDENTIFY_DEVICE && rdm_v51_identify_owned_locked(entry))
#endif
  ) {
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
  ++driver->device.value_generation;
  if (pid == RDM_PID_DMX_PERSONALITY) {
    driver->rdm.supported.next = 0;
    driver->rdm.supported.staged = false;
  }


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
  uint64_t generation = 0;

  if (!xSemaphoreTakeRecursive(driver->mux, portMAX_DELAY)) return 0;
  if (driver->device.preparing_set_all || driver->device.nvs_commit_active) {
    xSemaphoreGiveRecursive(driver->mux);
    return 0;
  }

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

      generation = driver->device.value_generation;
      driver->device.nvs_commit_active = true;

      sub_device = device->num;
      pid = parameter->pid;
      size = parameter->size;
      break;
    }
  }

  xSemaphoreGiveRecursive(driver->mux);

  if (pid == 0) return 0;
  const bool persisted = dmx_nvs_set(dmx_num, sub_device, pid, data_copy, size);
  free(data_copy);

  xSemaphoreTakeRecursive(driver->mux, portMAX_DELAY);
  if (persisted && generation == driver->device.value_generation) {
    dmx_parameter_t *entry = dmx_parameter_get_entry(dmx_num, sub_device, pid);
    if (entry && entry->type == DMX_PARAMETER_TYPE_NON_VOLATILE_STAGED) {
      entry->type = DMX_PARAMETER_TYPE_NON_VOLATILE;
      --driver->device.parameter_count.staged;
    }
  }
  driver->device.nvs_commit_active = false;
  xSemaphoreGiveRecursive(driver->mux);
  return persisted ? pid : 0;
}
