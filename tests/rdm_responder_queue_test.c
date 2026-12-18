/* Exercise the production RDM queue and queued-message handler. Only the
 * parameter storage, registry and wire encoder are mocked on the host. */
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "dmx/include/service.h"
#include "rdm/include/driver.h"
#include "rdm/responder/include/queue_status.h"
#include "rdm/responder/include/utils.h"
#include "rdm/responder/include/queue_internal.h"
#include "rdm/lease_access.h"

int64_t dmx_timer_get_micros_since_boot(void) { return 1000; }
static dmx_driver_t drivers[DMX_NUM_MAX];
dmx_driver_t *dmx_driver[DMX_NUM_MAX];
static void *storage[DMX_NUM_MAX];
static const rdm_parameter_definition_t *definitions[DMX_NUM_MAX];
static bool read_ok = true;
static uint8_t status_type = RDM_STATUS_ERROR;
static rdm_pid_t reply_pid;
static rdm_nr_t reply_nack;
static unsigned replies;
const char *TAG = "responder-queue-test";

/* Match the real FreeRTOS TickType_t signature. */
BaseType_t xSemaphoreTakeRecursive(SemaphoreHandle_t mux, TickType_t ticks) {
  (void)ticks;
  return mux != NULL ? pdTRUE : pdFALSE;
}
BaseType_t xSemaphoreGiveRecursive(SemaphoreHandle_t mux) {
  return mux != NULL ? pdTRUE : pdFALSE;
}

bool dmx_driver_guard_acquire(dmx_port_t port, dmx_driver_guard_t *guard) {
  if (port >= DMX_NUM_MAX || dmx_driver[port] == NULL) return false;
  guard->driver = dmx_driver[port];
  guard->port = port;
  return true;
}
void dmx_driver_guard_release(dmx_driver_guard_t *guard) { guard->driver = NULL; }
bool dmx_driver_is_installed(dmx_port_t port) {
  return port < DMX_NUM_MAX && dmx_driver[port] != NULL;
}
bool dmx_driver_is_accessible(dmx_port_t port) {
  return dmx_driver_is_installed(port);
}
bool dmx_parameter_add(dmx_port_t port, dmx_device_num_t device, rdm_pid_t pid,
                       int type, void *data, size_t size) {
  assert(port < DMX_NUM_MAX && device == RDM_SUB_DEVICE_ROOT);
  assert(pid == RDM_PID_QUEUED_MESSAGE && type == DMX_PARAMETER_TYPE_DYNAMIC);
  if (storage[port] != NULL) return true;
  storage[port] = calloc(1, size);
  if (storage[port] != NULL && data != NULL) memcpy(storage[port], data, size);
  return storage[port] != NULL;
}
void *dmx_parameter_get_data(dmx_port_t port, dmx_device_num_t device,
                             rdm_pid_t pid) {
  assert(port < DMX_NUM_MAX && device == RDM_SUB_DEVICE_ROOT);
  return pid == RDM_PID_QUEUED_MESSAGE ? storage[port] : NULL;
}
bool rdm_definition_set(dmx_port_t port, rdm_sub_device_t device, rdm_pid_t pid,
                        const rdm_parameter_definition_t *definition) {
  assert(port < DMX_NUM_MAX && device == RDM_SUB_DEVICE_ROOT);
  assert(pid == RDM_PID_QUEUED_MESSAGE);
  definitions[port] = definition;
  return true;
}
bool rdm_callback_set(dmx_port_t port, rdm_sub_device_t device, rdm_pid_t pid,
                      rdm_callback_t callback, void *context) {
  (void)port; (void)device; (void)pid; (void)callback; (void)context;
  return true;
}
size_t rdm_read_pd_with_lease(dmx_port_t port, const dmx_rx_lease_t *lease,
                              const char *format, void *destination, size_t size) {
  (void)port; (void)lease;
  assert(strcmp(format, "b$") == 0 && size >= 1);
  if (!read_ok) return 0;
  *(uint8_t *)destination = status_type;
  return 1;
}
static rdm_header_t wire_header;
static bool encode_fails;
size_t rdm_write(dmx_port_t port, const rdm_header_t *header,
                 const char *format, const void *pd) {
  (void)format;
  if (encode_fails) return 0;
  wire_header = *header;
  reply_pid = header->pid;
  reply_nack = 0;
  if (header->pdl) memcpy(drivers[port].dmx.data + 24, pd, header->pdl);
  if (header->response_type == RDM_RESPONSE_TYPE_NACK_REASON)
    reply_nack = ((uint16_t)drivers[port].dmx.data[24] << 8) | drivers[port].dmx.data[25];
  ++replies;
  return 26 + header->pdl;
}
bool rdm_read_header_from_data(const uint8_t *data, size_t n, rdm_header_t *header) {
  (void)data;
  if (n != (size_t)26 + wire_header.pdl) return false;
  *header = wire_header;
  return true;
}
size_t rdm_write_ack(dmx_port_t port, const rdm_header_t *header,
                     const char *format, const void *pd, size_t pdl) {
  rdm_header_t response = *header;
  response.cc = header->cc | 1;
  response.response_type = RDM_RESPONSE_TYPE_ACK;
  response.pdl = pdl;
  return rdm_write(port, &response, format, pd);
}
size_t rdm_write_nack_reason(dmx_port_t port, const rdm_header_t *header,
                             rdm_nr_t reason) {
  rdm_header_t response = *header;
  response.cc = header->cc | 1;
  response.response_type = RDM_RESPONSE_TYPE_NACK_REASON;
  response.pdl = 2;
  const uint8_t pd[] = {reason >> 8, reason & 0xFF};
  return rdm_write(port, &response, "b", pd);
}
static size_t test_get(dmx_port_t port, const rdm_parameter_definition_t *def,
                       const rdm_header_t *header, const dmx_rx_lease_t *lease) {
  (void)def; (void)lease;
  return rdm_write_ack(port, header, NULL, NULL, 0);
}
const rdm_parameter_definition_t *rdm_definition_get(
    dmx_port_t port, rdm_sub_device_t device, rdm_pid_t pid) {
  assert(port < DMX_NUM_MAX && device == RDM_SUB_DEVICE_ROOT);
  static const rdm_parameter_definition_t definition = {.get.handler = test_get};
  if (pid == RDM_PID_QUEUED_MESSAGE) return definitions[port];
  return pid == 0x1234 ? &definition : NULL;
}
static void clear_port(dmx_port_t port) {
  rdm_queue_reset_locked(&drivers[port]);
  drivers[port].rdm.queue = NULL;
  free(storage[port]);
  storage[port] = NULL;
  definitions[port] = NULL;
}
static void request_queue(dmx_port_t port, rdm_sub_device_t device) {
  rdm_header_t header = {.pid = RDM_PID_QUEUED_MESSAGE, .sub_device = device,
                         .cc = RDM_CC_GET_COMMAND, .pdl = 1};
  unsigned before = replies;
  assert(definitions[port]->get.handler(port, definitions[port], &header, NULL) > 0);
  assert(replies > before);
  rdm_queue_finish_locked(&drivers[port], true);
}
int main(void) {
  for (dmx_port_t p = 0; p < DMX_NUM_MAX; ++p) {
    dmx_driver[p] = &drivers[p];
    drivers[p].mux = (SemaphoreHandle_t)(uintptr_t)1;
    drivers[p].is_enabled = true;
  }
  assert(!rdm_queue_push(0, 1));
  assert(rdm_queue_size(0) == 0 && rdm_queue_pop(0) == 0);
  assert(!rdm_register_queued_message(0, 0, NULL, NULL));
  assert(!rdm_register_queued_message(0, 65536, NULL, NULL));
  assert(rdm_register_queued_message(0, 4, NULL, NULL));
  assert(rdm_queue_push(0, 1) && rdm_queue_push(0, 2) && rdm_queue_push(0, 3));
  assert(rdm_queue_pop(0) == 1);
  assert(rdm_queue_push(0, 4)); /* ring head wraps to zero */
  assert(rdm_queue_push(0, 2)); /* existing live PID */
  assert(rdm_queue_size(0) == 3);
  assert(rdm_queue_push(0, 5)); /* fourth live PID: documented capacity */
  assert(!rdm_queue_push(0, 6));
  assert(rdm_queue_push(0, 4)); /* duplicate succeeds even when full */
  for (rdm_pid_t p = 2; p <= 5; ++p) assert(rdm_queue_pop(0) == p);
  assert(rdm_queue_pop(0) == 0 && rdm_queue_previous(0) == 5);
  assert(rdm_queue_push(0, 1)); /* stale slot must not be seen as duplicate */
  assert(rdm_queue_pop(0) == 1);
  puts("PASS: wrapped FIFO, full capacity, deduplication and previous PID");

  clear_port(0);
  assert(rdm_register_queued_message(0, 1, NULL, NULL));
  assert(rdm_register_queued_message(1, 2, NULL, NULL));
  assert(rdm_queue_push(0, 0x1234) && !rdm_queue_push(0, 0x2345));
  assert(rdm_queue_push(1, 0x2345));
  assert(rdm_queue_size(0) == 1 && rdm_queue_size(1) == 1);
  assert(!rdm_register_queued_message(0, 2, NULL, NULL));
  assert(rdm_register_queued_message(0, 1, NULL, NULL));
  assert(rdm_queue_size(0) == 1 && rdm_queue_pop(1) == 0x2345);
  read_ok = false;
  request_queue(0, RDM_SUB_DEVICE_ROOT);
  assert(reply_nack == RDM_NR_FORMAT_ERROR && rdm_queue_size(0) == 1);
  read_ok = true;
  status_type = 255;
  request_queue(0, RDM_SUB_DEVICE_ROOT);
  assert(reply_nack == RDM_NR_DATA_OUT_OF_RANGE && rdm_queue_size(0) == 1);
  status_type = RDM_STATUS_ERROR;
  request_queue(0, 1);
  assert(reply_nack == RDM_NR_SUB_DEVICE_OUT_OF_RANGE && rdm_queue_size(0) == 1);
  const rdm_header_t failed_request = {.pid = RDM_PID_QUEUED_MESSAGE,
      .cc = RDM_CC_GET_COMMAND, .pdl = 1};
  encode_fails = true;
  assert(definitions[0]->get.handler(0, definitions[0], &failed_request, NULL) == 0);
  rdm_queue_finish_locked(&drivers[0], false);
  assert(rdm_queue_size(0) == 1);
  encode_fails = false;
  request_queue(0, RDM_SUB_DEVICE_ROOT);
  assert(reply_pid == 0x1234 && reply_nack == 0 && rdm_queue_size(0) == 0);
  request_queue(0, RDM_SUB_DEVICE_ROOT);
  assert(reply_pid == RDM_PID_STATUS_MESSAGE && reply_nack == 0);
  assert(rdm_queue_push(0, 0x2345));
  request_queue(0, RDM_SUB_DEVICE_ROOT);
  assert(reply_nack == RDM_NR_HARDWARE_FAULT && rdm_queue_size(0) == 0);
  puts("PASS: single-slot queue, port isolation and actual queued-message dispatch");

  clear_port(0);
  assert(rdm_register_queued_message(0, 300, NULL, NULL));
  for (rdm_pid_t p = 1; p <= 300; ++p) assert(rdm_queue_push(0, p));
  assert(rdm_queue_size(0) == 255 && !rdm_queue_push(0, 301));
  for (rdm_pid_t p = 1; p <= 300; ++p) assert(rdm_queue_pop(0) == p);
  assert(rdm_queue_size(0) == 0 && rdm_queue_previous(0) == 300);
  for (dmx_port_t p = 0; p < DMX_NUM_MAX; ++p) clear_port(p);
  puts("PASS: large queue count clamps to wire field, full drain");
  return 0;
}
