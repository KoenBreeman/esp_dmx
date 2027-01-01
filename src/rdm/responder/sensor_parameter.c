
#include "rdm/responder/include/sensor_parameter.h"

#include <string.h>

#include "dmx/include/driver.h"
#include "dmx/include/parameter.h"
#include "dmx/include/service.h"
#include "dmx/include/types.h"
#include "rdm/include/driver.h"
#include "rdm/responder/include/utils.h"

typedef struct rdm_sensors_t {
  uint8_t sensor_count;
  rdm_sensor_value_t sensor_value[];
} rdm_sensors_t;

#ifdef ESP_DMX_V51_SENSOR_SUBSCRIBE
#include "rdm/v51/sensor_subscribe_native.inc"
#endif

static rdm_sensors_t *rdm_get_sensors(dmx_port_t dmx_num,
                                      rdm_sub_device_t sub_device) {
  return dmx_parameter_get_data(dmx_num, sub_device, RDM_PID_SENSOR_VALUE);
}

static rdm_nr_t sensor_validate_all(dmx_port_t port, rdm_sub_device_t sd,
                                     const void *value, size_t size) {
  if (size != 1) return RDM_NR_FORMAT_ERROR;
  const rdm_sensors_t *sensors = rdm_get_sensors(port, sd);
  if (!sensors || !sensors->sensor_count) return RDM_NR_ALL_CALL_SET_FAIL;
  const uint8_t sensor = *(const uint8_t *)value;
  return sensor == RDM_SENSOR_NUM_MAX || sensor < sensors->sensor_count ?
      0 : RDM_NR_DATA_OUT_OF_RANGE;
}

static void sensor_apply(dmx_port_t port, rdm_sensors_t *sensors,
                         uint8_t selector, bool record_only) {
  const size_t first = selector == RDM_SENSOR_NUM_MAX ? 0 : selector;
  const size_t count = selector == RDM_SENSOR_NUM_MAX ? sensors->sensor_count : first + 1;
  for (size_t i = first; i < count; ++i) {
    taskENTER_CRITICAL(DMX_SPINLOCK(port));
    rdm_sensor_value_t *sensor = &sensors->sensor_value[i];
    sensor->recorded_value = sensor->present_value;
    if (!record_only) {
      sensor->lowest_value = sensor->present_value;
      sensor->highest_value = sensor->present_value;
    }
    taskEXIT_CRITICAL(DMX_SPINLOCK(port));
  }
}

static void sensor_reset_all(dmx_port_t port, rdm_sub_device_t sd,
                             const void *value, size_t size) {
  (void)size;
  sensor_apply(port, rdm_get_sensors(port, sd), *(const uint8_t *)value, false);
}

static void sensor_record_all(dmx_port_t port, rdm_sub_device_t sd,
                              const void *value, size_t size) {
  (void)size;
  sensor_apply(port, rdm_get_sensors(port, sd), *(const uint8_t *)value, true);
}

static size_t rdm_rhd_get_set_sensor_value(
    dmx_port_t dmx_num, const rdm_parameter_definition_t *definition,
    const rdm_header_t *header, const dmx_rx_lease_t *lease) {
  const struct rdm_command_t *command =
      header->cc == RDM_CC_SET_COMMAND ? &definition->set : &definition->get;

  uint8_t sensor_num;
  if (header->pdl != 1 || !rdm_read_pd_with_lease(dmx_num, lease, command->request.format, &sensor_num,
                   sizeof(sensor_num))) {
    return rdm_write_nack_reason(dmx_num, header, RDM_NR_FORMAT_ERROR);
  }

  rdm_sensors_t *sensors = rdm_get_sensors(dmx_num, header->sub_device);
  if (sensors == NULL) {
    return rdm_write_nack_reason(dmx_num, header, RDM_NR_HARDWARE_FAULT);
  }

  if (sensor_num >= sensors->sensor_count &&
      sensor_num != RDM_SENSOR_NUM_MAX) {
    return rdm_write_nack_reason(dmx_num, header, RDM_NR_DATA_OUT_OF_RANGE);
  }

  if (header->cc == RDM_CC_GET_COMMAND && sensor_num == RDM_SENSOR_NUM_MAX) {
    return rdm_write_nack_reason(dmx_num, header,
                                 RDM_NR_UNSUPPORTED_COMMAND_CLASS);
  }
  if (header->cc == RDM_CC_SET_COMMAND) {
    sensor_apply(dmx_num, sensors, sensor_num, false);
  }
  rdm_sensor_value_t response = {.sensor_num = sensor_num};
  if (sensor_num != RDM_SENSOR_NUM_MAX) {
    taskENTER_CRITICAL(DMX_SPINLOCK(dmx_num));
    response = sensors->sensor_value[sensor_num];
    taskEXIT_CRITICAL(DMX_SPINLOCK(dmx_num));
  }
  return rdm_write_ack(dmx_num, header, command->response.format, &response,
                       sizeof(response));
}

static size_t rdm_rhd_set_record_sensors(
    dmx_port_t dmx_num, const rdm_parameter_definition_t *definition,
    const rdm_header_t *header, const dmx_rx_lease_t *lease) {
  uint8_t sensor_num;
  if (header->pdl != 1 || !rdm_read_pd_with_lease(dmx_num, lease, definition->set.request.format,
                   &sensor_num, sizeof(sensor_num))) {
    return rdm_write_nack_reason(dmx_num, header, RDM_NR_FORMAT_ERROR);
  }

  if (!rdm_sensor_record(dmx_num, header->sub_device, sensor_num)) {
    return rdm_write_nack_reason(dmx_num, header, RDM_NR_DATA_OUT_OF_RANGE);
  }

  return rdm_write_ack(dmx_num, header, NULL, NULL, 0);
}

static size_t rdm_rhd_get_sensor_definition(
    dmx_port_t dmx_num, const rdm_parameter_definition_t *definition,
    const rdm_header_t *header, const dmx_rx_lease_t *lease) {
  uint8_t sensor_num;
  if (header->pdl != 1 || !rdm_read_pd_with_lease(dmx_num, lease, definition->get.request.format,
                   &sensor_num, sizeof(sensor_num))) {
    return rdm_write_nack_reason(dmx_num, header, RDM_NR_FORMAT_ERROR);
  }

  rdm_sensors_t *sensors = rdm_get_sensors(dmx_num, header->sub_device);
  if (sensors == NULL ||
      (sensor_num >= sensors->sensor_count &&
       sensor_num != RDM_SENSOR_NUM_MAX)) {
    return rdm_write_nack_reason(dmx_num, header, RDM_NR_DATA_OUT_OF_RANGE);
  }

  if (sensor_num == RDM_SENSOR_NUM_MAX) {
    return rdm_write_nack_reason(dmx_num, header,
                                 RDM_NR_UNSUPPORTED_COMMAND_CLASS);
  }

  rdm_sensor_definition_t sensor_def;
  if (!rdm_sensor_definition_get(dmx_num, header->sub_device, sensor_num,
                                 &sensor_def)) {
    return rdm_write_nack_reason(dmx_num, header, RDM_NR_HARDWARE_FAULT);
  }

  return rdm_write_ack(dmx_num, header, definition->get.response.format,
                       &sensor_def, sizeof(sensor_def));
}

bool rdm_register_sensor_definition(dmx_port_t dmx_num, rdm_callback_t cb,
                                    void *context) {
  DMX_DRIVER_GUARD_OR_RETURN(dmx_num, false);
  DMX_CHECK(dmx_num < DMX_NUM_MAX, false, "dmx_num error");
  DMX_CHECK(dmx_driver_is_installed(dmx_num), false, "driver is not installed");

  dmx_driver_t *driver = dmx_driver[dmx_num];
  if (!xSemaphoreTakeRecursive(driver->mux, portMAX_DELAY)) return false;
  bool success = false;

  const rdm_sensors_t *sensors = rdm_get_sensors(dmx_num, RDM_SUB_DEVICE_ROOT);
  if (sensors == NULL) goto done;

  const rdm_pid_t pid = RDM_PID_SENSOR_DEFINITION;

  const bool first_time_func_called =
      dmx_parameter_exists(dmx_num, RDM_SUB_DEVICE_ROOT, pid);

  const uint8_t sensor_count = sensors->sensor_count;

  if (!dmx_parameter_add(dmx_num, RDM_SUB_DEVICE_ROOT, pid,
                         DMX_PARAMETER_TYPE_DYNAMIC, NULL,
                         sizeof(rdm_sensor_definition_t) * sensor_count)) {
    goto done;
  }

  if (!first_time_func_called) {
    rdm_sensor_definition_t *sensor_defs =
        dmx_parameter_get_data(dmx_num, RDM_SUB_DEVICE_ROOT, pid);

    if (sensor_defs == NULL) {
      goto done;
    }

    taskENTER_CRITICAL(DMX_SPINLOCK(dmx_num));
    for (int i = 0; i < sensor_count; ++i) {
      sensor_defs[i].num = 0xff;
    }
    taskEXIT_CRITICAL(DMX_SPINLOCK(dmx_num));
  }

  static const rdm_parameter_definition_t definition = {
      .pid_cc = RDM_CC_GET,
      .ds = RDM_DS_NOT_DEFINED,
      .get = {.handler = rdm_rhd_get_sensor_definition,
              .request.format = "b$",
              .response.format = "bbbbwwwwba"},
      .set = {.handler = NULL, .request.format = NULL, .response.format = NULL},
      .pdl_size = sizeof(uint8_t),
      .max_value = 0,
      .min_value = 0,
      .units = RDM_UNITS_NONE,
      .prefix = RDM_PREFIX_NONE,
      .description = NULL};

  success = rdm_definition_set(
      dmx_num, RDM_SUB_DEVICE_ROOT, pid, &definition) &&
      rdm_callback_set(dmx_num, RDM_SUB_DEVICE_ROOT, pid, cb, context);

done:
  xSemaphoreGiveRecursive(driver->mux);
  return success;
}

bool rdm_register_sensor_value(dmx_port_t dmx_num, uint8_t sensor_count,
                               rdm_callback_t cb, void *context) {
  DMX_DRIVER_GUARD_OR_RETURN(dmx_num, false);
  DMX_CHECK(dmx_num < DMX_NUM_MAX, false, "dmx_num error");
  DMX_CHECK(dmx_driver_is_installed(dmx_num), false, "driver is not installed");
  DMX_CHECK(sensor_count > 0, false, "sensor_count error");

  dmx_driver_t *driver = dmx_driver[dmx_num];
  if (!xSemaphoreTakeRecursive(driver->mux, portMAX_DELAY)) return false;
  bool success = false;

  const rdm_pid_t pid = RDM_PID_SENSOR_VALUE;

  const size_t size =
      sizeof(rdm_sensors_t) + sizeof(rdm_sensor_value_t) * sensor_count;

  if (!dmx_parameter_add(dmx_num, RDM_SUB_DEVICE_ROOT, pid,
                         DMX_PARAMETER_TYPE_DYNAMIC, NULL, size)) {
    goto done;
  }

  // An existing PID keeps its original storage. The definition array also
  // depends on this count, so reject changes before touching either table.
  dmx_parameter_t *entry = dmx_parameter_get_entry(dmx_num, RDM_SUB_DEVICE_ROOT, pid);
  if (entry == NULL || entry->type != DMX_PARAMETER_TYPE_DYNAMIC ||
      entry->size != size || entry->data == NULL) {
    goto done;
  }
  rdm_sensors_t *sensors = entry->data;
  taskENTER_CRITICAL(DMX_SPINLOCK(dmx_num));
  sensors->sensor_count = sensor_count;

  for (int i = 0; i < sensor_count; ++i) {
    sensors->sensor_value[i].sensor_num = i;
  }
  taskEXIT_CRITICAL(DMX_SPINLOCK(dmx_num));

  static const rdm_parameter_definition_t definition = {
      .pid_cc = RDM_CC_GET_SET,
      .ds = RDM_DS_NOT_DEFINED,
      .get = {.handler = rdm_rhd_get_set_sensor_value,
              .request.format = "b$",
              .response.format = "bwwww$"},
      .set = {.handler = rdm_rhd_get_set_sensor_value,
              .request.format = "b$",
              .response.format = "bwwww$"},
      .pdl_size = sizeof(uint8_t),
      .max_value = 0,
      .min_value = 0,
      .units = RDM_UNITS_NONE,
      .prefix = RDM_PREFIX_NONE,
      .description = NULL,
      .validate_all = sensor_validate_all,
      .apply_all = sensor_reset_all};

  success = rdm_definition_set(
      dmx_num, RDM_SUB_DEVICE_ROOT, pid, &definition) &&
      rdm_callback_set(dmx_num, RDM_SUB_DEVICE_ROOT, pid, cb, context);

done:
  xSemaphoreGiveRecursive(driver->mux);
  return success;
}

bool rdm_register_record_sensors(dmx_port_t dmx_num, rdm_callback_t cb,
                                 void *context) {
  DMX_DRIVER_GUARD_OR_RETURN(dmx_num, false);
  DMX_CHECK(dmx_num < DMX_NUM_MAX, false, "dmx_num error");
  DMX_CHECK(dmx_driver_is_installed(dmx_num), false, "driver is not installed");

  const rdm_pid_t pid = RDM_PID_RECORD_SENSORS;

  if (!dmx_parameter_add(dmx_num, RDM_SUB_DEVICE_ROOT, pid,
                         DMX_PARAMETER_TYPE_STATIC, NULL, 0)) {
    return false;
  }

  static const rdm_parameter_definition_t definition = {
      .pid_cc = RDM_CC_SET,
      .ds = RDM_DS_NOT_DEFINED,
      .get = {.handler = NULL, .request.format = NULL, .response.format = NULL},
      .set = {.handler = rdm_rhd_set_record_sensors,
              .request.format = "b$",
              .response.format = NULL},
      .pdl_size = sizeof(uint8_t),
      .max_value = 0,
      .min_value = 0,
      .units = RDM_UNITS_NONE,
      .prefix = RDM_PREFIX_NONE,
      .description = NULL,
      .validate_all = sensor_validate_all,
      .apply_all = sensor_record_all};

  rdm_definition_set(dmx_num, RDM_SUB_DEVICE_ROOT, pid, &definition);

  return rdm_callback_set(dmx_num, RDM_SUB_DEVICE_ROOT, pid, cb, context);
}

uint8_t rdm_sensor_get_count(dmx_port_t dmx_num, rdm_sub_device_t sub_device) {
  DMX_DRIVER_GUARD_OR_RETURN(dmx_num, 0);
  DMX_CHECK(dmx_num < DMX_NUM_MAX, 0, "dmx_num error");
  DMX_CHECK(sub_device < RDM_SUB_DEVICE_MAX, 0, "sub_device error");
  DMX_CHECK(dmx_driver_is_installed(dmx_num), 0, "driver is not installed");

  dmx_driver_t *driver = dmx_driver[dmx_num];
  if (!xSemaphoreTakeRecursive(driver->mux, portMAX_DELAY)) return 0;
  rdm_sensors_t *sensors = rdm_get_sensors(dmx_num, sub_device);
  const uint8_t count = sensors ? sensors->sensor_count : 0;
  xSemaphoreGiveRecursive(driver->mux);
  return count;
}

size_t rdm_sensor_get(dmx_port_t dmx_num, rdm_sub_device_t sub_device,
                      uint8_t sensor_num, rdm_sensor_value_t *sensor_value) {
  DMX_DRIVER_GUARD_OR_RETURN(dmx_num, 0);
  DMX_CHECK(dmx_num < DMX_NUM_MAX, 0, "dmx_num error");
  DMX_CHECK(sub_device < RDM_SUB_DEVICE_MAX, 0, "sub_device error");
  DMX_CHECK(dmx_driver_is_installed(dmx_num), 0, "driver is not installed");
  DMX_CHECK(sensor_value != NULL, 0, "sensor_value is null");
  DMX_CHECK(sensor_num < rdm_sensor_get_count(dmx_num, sub_device), 0,
            "sensor_num error");

  dmx_driver_t *driver = dmx_driver[dmx_num];
  if (!xSemaphoreTakeRecursive(driver->mux, portMAX_DELAY)) return 0;
  rdm_sensors_t *sensors = rdm_get_sensors(dmx_num, sub_device);
  if (sensors == NULL || sensor_num >= sensors->sensor_count) {
    xSemaphoreGiveRecursive(driver->mux);
    return 0;
  }

  taskENTER_CRITICAL(DMX_SPINLOCK(dmx_num));
  *sensor_value = sensors->sensor_value[sensor_num];
  taskEXIT_CRITICAL(DMX_SPINLOCK(dmx_num));

  xSemaphoreGiveRecursive(driver->mux);
  return sizeof(*sensor_value);
}

bool rdm_sensor_set(dmx_port_t dmx_num, rdm_sub_device_t sub_device,
                    uint8_t sensor_num, int16_t value) {
  DMX_DRIVER_GUARD_OR_RETURN(dmx_num, false);
  DMX_CHECK(dmx_num < DMX_NUM_MAX, false, "dmx_num error");
  DMX_CHECK(sub_device < RDM_SUB_DEVICE_MAX,
            false, "sub_device error");
  DMX_CHECK(dmx_driver_is_installed(dmx_num), false, "driver is not installed");

  dmx_driver_t *driver = dmx_driver[dmx_num];
  if (!xSemaphoreTakeRecursive(driver->mux, portMAX_DELAY)) return false;
  if (driver->device.preparing_set_all) {
    xSemaphoreGiveRecursive(driver->mux);
    return false;
  }
  rdm_sensors_t *sensors = rdm_get_sensors(dmx_num, sub_device);
  if (sensors == NULL ||
      (sensor_num >= sensors->sensor_count &&
       sensor_num != RDM_SENSOR_NUM_MAX)) {
    xSemaphoreGiveRecursive(driver->mux);
    return false;
  }

  if (sensor_num != RDM_SENSOR_NUM_MAX) {
    taskENTER_CRITICAL(DMX_SPINLOCK(dmx_num));
    sensors->sensor_value[sensor_num].present_value = value;
    taskEXIT_CRITICAL(DMX_SPINLOCK(dmx_num));
  } else {
    for (int i = 0; i < sensors->sensor_count; ++i) {
      taskENTER_CRITICAL(DMX_SPINLOCK(dmx_num));
      sensors->sensor_value[i].present_value = value;
      taskEXIT_CRITICAL(DMX_SPINLOCK(dmx_num));
    }
  }

  xSemaphoreGiveRecursive(driver->mux);
  return true;
}

bool rdm_sensor_record(dmx_port_t dmx_num, rdm_sub_device_t sub_device,
                       uint8_t sensor_num) {
  DMX_DRIVER_GUARD_OR_RETURN(dmx_num, false);
  DMX_CHECK(dmx_num < DMX_NUM_MAX, false, "dmx_num error");
  DMX_CHECK(sub_device < RDM_SUB_DEVICE_MAX,
            false, "sub_device error");
  DMX_CHECK(dmx_driver_is_installed(dmx_num), false, "driver is not installed");

  dmx_driver_t *driver = dmx_driver[dmx_num];
  if (!xSemaphoreTakeRecursive(driver->mux, portMAX_DELAY)) return false;
  if (driver->device.preparing_set_all) {
    xSemaphoreGiveRecursive(driver->mux);
    return false;
  }
  rdm_sensors_t *sensors = rdm_get_sensors(dmx_num, sub_device);
  if (sensors == NULL ||
      (sensor_num >= sensors->sensor_count &&
       sensor_num != RDM_SENSOR_NUM_MAX)) {
    xSemaphoreGiveRecursive(driver->mux);
    return false;
  }

  const int first = sensor_num == RDM_SENSOR_NUM_MAX ? 0 : sensor_num;
  const int last = sensor_num == RDM_SENSOR_NUM_MAX
                       ? sensors->sensor_count
                       : sensor_num + 1;

  for (int i = first; i < last; ++i) {
    taskENTER_CRITICAL(DMX_SPINLOCK(dmx_num));
    sensors->sensor_value[i].recorded_value =
        sensors->sensor_value[i].present_value;
    taskEXIT_CRITICAL(DMX_SPINLOCK(dmx_num));
  }

  xSemaphoreGiveRecursive(driver->mux);
  return true;
}

bool rdm_sensor_reset(dmx_port_t dmx_num, rdm_sub_device_t sub_device,
                      uint8_t sensor_num) {
  DMX_DRIVER_GUARD_OR_RETURN(dmx_num, false);
  DMX_CHECK(dmx_num < DMX_NUM_MAX, false, "dmx_num error");
  DMX_CHECK(sub_device < RDM_SUB_DEVICE_MAX,
            false, "sub_device error");
  DMX_CHECK(dmx_driver_is_installed(dmx_num), false, "driver is not installed");

  dmx_driver_t *driver = dmx_driver[dmx_num];
  if (!xSemaphoreTakeRecursive(driver->mux, portMAX_DELAY)) return false;
  if (driver->device.preparing_set_all) {
    xSemaphoreGiveRecursive(driver->mux);
    return false;
  }
  rdm_sensors_t *sensors = rdm_get_sensors(dmx_num, sub_device);
  if (sensors == NULL ||
      (sensor_num >= sensors->sensor_count &&
       sensor_num != RDM_SENSOR_NUM_MAX)) {
    xSemaphoreGiveRecursive(driver->mux);
    return false;
  }

  const int first = sensor_num == RDM_SENSOR_NUM_MAX ? 0 : sensor_num;
  const int last = sensor_num == RDM_SENSOR_NUM_MAX
                       ? sensors->sensor_count
                       : sensor_num + 1;

  for (int i = first; i < last; ++i) {
    taskENTER_CRITICAL(DMX_SPINLOCK(dmx_num));
    sensors->sensor_value[i].present_value = 0;
    sensors->sensor_value[i].lowest_value = 0;
    sensors->sensor_value[i].highest_value = 0;
    sensors->sensor_value[i].recorded_value = 0;
    taskEXIT_CRITICAL(DMX_SPINLOCK(dmx_num));
  }

  xSemaphoreGiveRecursive(driver->mux);
  return true;
}

bool rdm_sensor_definition_add(dmx_port_t dmx_num, rdm_sub_device_t sub_device,
                               const rdm_sensor_definition_t *definition) {
  DMX_DRIVER_GUARD_OR_RETURN(dmx_num, false);
  DMX_CHECK(dmx_num < DMX_NUM_MAX, false, "dmx_num error");
  DMX_CHECK(sub_device < RDM_SUB_DEVICE_MAX,
            false, "sub_device error");
  DMX_CHECK(definition != NULL, false, "definition is null");
  DMX_CHECK(dmx_driver_is_installed(dmx_num), false, "driver is not installed");

  dmx_driver_t *driver = dmx_driver[dmx_num];
  if (!xSemaphoreTakeRecursive(driver->mux, portMAX_DELAY)) return false;
  if (driver->device.preparing_set_all) {
    xSemaphoreGiveRecursive(driver->mux);
    return false;
  }
  rdm_sensors_t *sensors = rdm_get_sensors(dmx_num, sub_device);
  if (sensors == NULL || definition->num >= sensors->sensor_count) {
    xSemaphoreGiveRecursive(driver->mux);
    return false;
  }

  rdm_sensor_definition_t *sensor_defs = dmx_parameter_get_data(
      dmx_num, RDM_SUB_DEVICE_ROOT, RDM_PID_SENSOR_DEFINITION);

  if (sensor_defs == NULL) {
    xSemaphoreGiveRecursive(driver->mux);
    return false;
  }

  taskENTER_CRITICAL(DMX_SPINLOCK(dmx_num));
  if (sensor_defs[definition->num].num != 0xff) {
    taskEXIT_CRITICAL(DMX_SPINLOCK(dmx_num));
    xSemaphoreGiveRecursive(driver->mux);
    return false;
  }

  memcpy(&sensor_defs[definition->num], definition, sizeof(*definition));
  taskEXIT_CRITICAL(DMX_SPINLOCK(dmx_num));

  xSemaphoreGiveRecursive(driver->mux);
  return true;
}

bool rdm_sensor_definition_get(
    dmx_port_t dmx_num, rdm_sub_device_t sub_device, uint8_t sensor_num,
    rdm_sensor_definition_t *definition) {
  DMX_DRIVER_GUARD_OR_RETURN(dmx_num, false);
  DMX_CHECK(dmx_num < DMX_NUM_MAX, false, "dmx_num error");
  DMX_CHECK(sub_device < RDM_SUB_DEVICE_MAX,
            false, "sub_device error");
  DMX_CHECK(definition != NULL, false, "definition is null");
  DMX_CHECK(dmx_driver_is_installed(dmx_num), false, "driver is not installed");

  dmx_driver_t *driver = dmx_driver[dmx_num];
  if (!xSemaphoreTakeRecursive(driver->mux, portMAX_DELAY)) return false;
  rdm_sensors_t *sensors = rdm_get_sensors(dmx_num, sub_device);
  if (sensors == NULL || sensor_num >= sensors->sensor_count) {
    xSemaphoreGiveRecursive(driver->mux);
    return false;
  }

  rdm_sensor_definition_t *sensor_defs = dmx_parameter_get_data(
      dmx_num, RDM_SUB_DEVICE_ROOT, RDM_PID_SENSOR_DEFINITION);

  if (sensor_defs == NULL) {
    xSemaphoreGiveRecursive(driver->mux);
    return false;
  }

  taskENTER_CRITICAL(DMX_SPINLOCK(dmx_num));
  bool valid = sensor_defs[sensor_num].num != 0xff;
  if (valid) {
    *definition = sensor_defs[sensor_num];
  }
  taskEXIT_CRITICAL(DMX_SPINLOCK(dmx_num));

  xSemaphoreGiveRecursive(driver->mux);
  return valid;
}

#ifdef ESP_DMX_V51_PACKED
#include "rdm/v51/packed_sensor_provider.inc"
#endif
