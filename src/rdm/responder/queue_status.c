#include "include/queue_status.h"

#include "dmx/include/driver.h"
#include "dmx/include/service.h"
#include "rdm/include/driver.h"
#include "rdm/responder/include/utils.h"

/**
 * @brief The implementation for the RDM queue. The RDM queue is implemented
 * using a deque with an additional field to recall the previous PID which was
 * popped from the deque.
 */
typedef struct rdm_queue_t {
  uint16_t head;       // The head of the deque.
  uint16_t tail;       // The tail of the deque.
  rdm_pid_t previous;  // The PID that was previously popped from the RDM queue.
  uint16_t max_size;   // The maximum size of the RDM queue.
  uint16_t count;      // Live entries; head == tail can mean full or empty.
  rdm_pid_t data[];    // The buffer containing the RDM queue information.
} rdm_queue_t;

static rdm_queue_t *rdm_get_queue(dmx_port_t dmx_num) {
  return dmx_parameter_get_data(dmx_num, RDM_SUB_DEVICE_ROOT,
                           RDM_PID_QUEUED_MESSAGE);
}

static size_t rdm_rhd_get_queued_message(
    dmx_port_t dmx_num, const rdm_parameter_definition_t *definition,
    const rdm_header_t *header, const dmx_rx_lease_t *lease) {
  if (header->sub_device != RDM_SUB_DEVICE_ROOT) {
    // Requests may only be made to the root device
    return rdm_write_nack_reason(dmx_num, header,
                                 RDM_NR_SUB_DEVICE_OUT_OF_RANGE);
  }

  // Verify status type is valid
  uint8_t status_type;
  if (!rdm_read_pd_with_lease(dmx_num, lease, definition->get.request.format, &status_type,
                   sizeof(status_type))) {
    return rdm_write_nack_reason(dmx_num, header, RDM_NR_FORMAT_ERROR);
  }
  if (status_type < definition->min_value ||
      status_type > definition->max_value) {
    return rdm_write_nack_reason(dmx_num, header, RDM_NR_DATA_OUT_OF_RANGE);
  }

  // Pop directly; do not check queue size separately because that races.
  rdm_pid_t pid = rdm_queue_pop(dmx_num);
  rdm_header_t response_header = *header;
  const rdm_parameter_definition_t *response_definition;

  if (pid != 0) {
    response_definition =
        rdm_definition_get(dmx_num, RDM_SUB_DEVICE_ROOT, pid);

    if (response_definition == NULL ||
        response_definition->get.handler == NULL) {
      return rdm_write_nack_reason(dmx_num, header,
                                   RDM_NR_HARDWARE_FAULT);
    }
  } else {
    pid = RDM_PID_STATUS_MESSAGE;
    response_definition =
        rdm_definition_get(dmx_num, RDM_SUB_DEVICE_ROOT, pid);

    if (response_definition == NULL ||
        response_definition->get.handler == NULL) {
      response_header.pid = RDM_PID_STATUS_MESSAGE;
      return rdm_write_ack(dmx_num, &response_header, NULL, NULL, 0);
    }
  }

  response_header.pid = pid;
  return response_definition->get.handler(dmx_num, response_definition,
                                          &response_header, lease);
}

bool rdm_register_queued_message(dmx_port_t dmx_num, uint32_t max_count,
                                 rdm_callback_t cb, void *context) {
  DMX_DRIVER_GUARD_OR_RETURN(dmx_num, false);
  DMX_CHECK(dmx_num < DMX_NUM_MAX, false, "dmx_num error");
  DMX_CHECK(max_count > 0, false, "max_count error");
  DMX_CHECK(dmx_driver_is_accessible(dmx_num), false, "driver is not installed");

  // Ensure max_count fits in uint16_t (queue->max_size is uint16_t)
  DMX_CHECK(max_count <= UINT16_MAX, false, "max_count exceeds uint16_t range");

  const rdm_pid_t pid = RDM_PID_QUEUED_MESSAGE;

  /* Serialize registration, including repeated registration. Parameter add
   * returns success for an existing PID without resizing its storage. */
  dmx_driver_t *const driver = _dmx_driver_guard.driver;
  if (!xSemaphoreTakeRecursive(driver->mux, portMAX_DELAY)) return false;
  rdm_queue_t *queue = rdm_get_queue(dmx_num);
  if (queue == NULL) {
    const size_t size = sizeof(rdm_queue_t) + sizeof(rdm_pid_t) * max_count;
    if (!dmx_parameter_add(dmx_num, RDM_SUB_DEVICE_ROOT, pid,
                           DMX_PARAMETER_TYPE_DYNAMIC, NULL, size)) {
      xSemaphoreGiveRecursive(driver->mux);
      return false;
    }
    queue = rdm_get_queue(dmx_num);
    if (queue == NULL) {
      xSemaphoreGiveRecursive(driver->mux);
      return false;
    }
    taskENTER_CRITICAL(DMX_SPINLOCK(dmx_num));
    queue->max_size = (uint16_t)max_count;
    taskEXIT_CRITICAL(DMX_SPINLOCK(dmx_num));
  } else if (queue->max_size != max_count) {
    xSemaphoreGiveRecursive(driver->mux);
    return false;
  }

  // Define the parameter
  static const rdm_parameter_definition_t definition = {
      .pid_cc = RDM_CC_GET,
      .ds = RDM_DS_NOT_DEFINED,
      .get = {.handler = rdm_rhd_get_queued_message,
              .request.format = "b$",
              .response.format = "b$"},
      .set = {.handler = NULL, .request.format = NULL, .response.format = NULL},
      .pdl_size = sizeof(uint8_t),
      .max_value = RDM_STATUS_ERROR,
      .min_value = RDM_STATUS_GET_LAST_MESSAGE,
      .units = RDM_UNITS_NONE,
      .prefix = RDM_PREFIX_NONE,
      .description = NULL};
  const bool success =
      rdm_definition_set(dmx_num, RDM_SUB_DEVICE_ROOT, pid, &definition) &&
      rdm_callback_set(dmx_num, RDM_SUB_DEVICE_ROOT, pid, cb, context);
  xSemaphoreGiveRecursive(driver->mux);
  return success;
}

bool rdm_queue_push(dmx_port_t dmx_num, rdm_pid_t pid) {
  DMX_DRIVER_GUARD_OR_RETURN(dmx_num, false);
  DMX_CHECK(dmx_num < DMX_NUM_MAX, false, "dmx_num error");
  DMX_CHECK(pid > 0, false, "pid error");
  DMX_CHECK(dmx_driver_is_installed(dmx_num), false, "driver is not installed");

  rdm_queue_t *queue = rdm_get_queue(dmx_num);
  if (queue == NULL) {
    return false;
  }

  bool success = false;
  bool already_queued = false;
  taskENTER_CRITICAL(DMX_SPINLOCK(dmx_num));
  // Iterate the queue to ensure that the PID isn't already queued
  uint16_t index = queue->tail;
  for (uint32_t remaining = queue->count; remaining > 0; --remaining) {
    if (queue->data[index] == pid) {
      already_queued = true;
      success = true;
      break;
    }
    if (++index == queue->max_size) index = 0;
  }

  // Push the new PID and increment the queue head
  if (!already_queued && queue->count < queue->max_size) {
    queue->data[queue->head] = pid;
    ++queue->head;
    if (queue->head == queue->max_size) {
      queue->head = 0;
    }
    ++queue->count;
    success = true;
  }
  taskEXIT_CRITICAL(DMX_SPINLOCK(dmx_num));

  return success;
}

rdm_pid_t rdm_queue_pop(dmx_port_t dmx_num) {
  DMX_DRIVER_GUARD_OR_RETURN(dmx_num, 0);
  DMX_CHECK(dmx_num < DMX_NUM_MAX, 0, "dmx_num error");
  DMX_CHECK(dmx_driver_is_installed(dmx_num), 0, "driver is not installed");

  rdm_queue_t *queue = rdm_get_queue(dmx_num);
  if (queue == NULL) {
    return 0;
  }

  rdm_pid_t pid = 0;

  taskENTER_CRITICAL(DMX_SPINLOCK(dmx_num));
  if (queue->count > 0) {
    pid = queue->data[queue->tail];
    ++queue->tail;
    if (queue->tail == queue->max_size) {
      queue->tail = 0;
    }
    --queue->count;
    queue->previous = pid;
  }
  taskEXIT_CRITICAL(DMX_SPINLOCK(dmx_num));

  return pid;
}

uint8_t rdm_queue_size(dmx_port_t dmx_num) {
  DMX_DRIVER_GUARD_OR_RETURN(dmx_num, 0);
  DMX_CHECK(dmx_num < DMX_NUM_MAX, 0, "dmx_num error");
  DMX_CHECK(dmx_driver_is_installed(dmx_num), 0, "driver is not installed");

  rdm_queue_t *queue = rdm_get_queue(dmx_num);
  if (queue == NULL) {
    return 0;
  }

  // Read the live entry count atomically with push and pop.
  taskENTER_CRITICAL(DMX_SPINLOCK(dmx_num));
  uint16_t size = queue->count;
  taskEXIT_CRITICAL(DMX_SPINLOCK(dmx_num));

  // Clamp the queue size to 255
  if (size > 255) {
    size = 255;
  }

  return size;
}

rdm_pid_t rdm_queue_previous(dmx_port_t dmx_num) {
  DMX_DRIVER_GUARD_OR_RETURN(dmx_num, 0);
  DMX_CHECK(dmx_num < DMX_NUM_MAX, 0, "dmx_num error");
  DMX_CHECK(dmx_driver_is_installed(dmx_num), 0, "driver is not installed");

  rdm_queue_t *queue = rdm_get_queue(dmx_num);
  if (queue == NULL) {
    return 0;
  }

  rdm_pid_t pid;
  taskENTER_CRITICAL(DMX_SPINLOCK(dmx_num));
  pid = queue->previous;
  taskEXIT_CRITICAL(DMX_SPINLOCK(dmx_num));

  return pid;
}
