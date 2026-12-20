/* Link production queue.c. Stub only the driver guard and request transport.
 * test_controller_dub.c separately exercises wire matching and decoding. */
#include <assert.h>
#include <string.h>
#include "dmx/include/service.h"
#include "rdm/controller/include/queue.h"
#include "rdm/controller/include/utils.h"
#include "rdm/include/uid.h"

const char *TAG = "controller-queue-test";
static dmx_driver_t driver;
static const rdm_uid_t dest = {0x05e0, 0x01020304};
static unsigned calls, guards;
static uint8_t expected_status;
static rdm_ack_t reply;
static size_t transport_result;

bool dmx_driver_guard_acquire(dmx_port_t port, dmx_driver_guard_t *guard) {
  if (port != 0) return false;
  guard->driver = &driver;
  guard->port = port;
  ++guards;
  return true;
}
void dmx_driver_guard_release(dmx_driver_guard_t *guard) {
  assert(guard->driver == &driver && guards == 1);
  guard->driver = NULL;
  --guards;
}
bool dmx_driver_is_installed(dmx_port_t port) { return port == 0; }

size_t rdm_send_request(dmx_port_t port, const rdm_request_t *req,
                        const char *format, void *pd, size_t size,
                        rdm_ack_t *ack) {
  ++calls;
  assert(port == 0 && guards == 1 && ack && pd);
  assert(req->dest_uid->man_id == dest.man_id && req->dest_uid->dev_id == dest.dev_id);
  assert(req->pid == RDM_PID_QUEUED_MESSAGE && req->cc == RDM_CC_GET_COMMAND);
  assert(req->sub_device == RDM_SUB_DEVICE_ROOT && req->pdl == 1);
  assert(!strcmp(req->format, "b") && *(const uint8_t *)req->pd == expected_status);
  assert(!strcmp(format, "b") && size == RDM_PD_SIZE_MAX);
  *ack = reply;
  if (reply.type == RDM_RESPONSE_TYPE_ACK || reply.type == RDM_RESPONSE_TYPE_ACK_OVERFLOW) {
    for (size_t i = 0; i < reply.pdl && i < size; ++i)
      ((uint8_t *)pd)[i] = (uint8_t)(0xa5 ^ i);
  }
  return transport_result;
}

static rdm_queued_message_t msg;
static rdm_ack_t ack;

static void poll_queue(uint8_t status, size_t expected, bool with_ack) {
  const unsigned before = calls;
  expected_status = status;
  memset(&msg, 0xff, sizeof msg);
  assert(rdm_get_queued_message(0, &dest, status, &msg, with_ack ? &ack : NULL) == expected);
  assert(calls == before + 1 && guards == 0);
  if (with_ack) {
    assert(ack.type == reply.type && ack.err == reply.err);
    assert(ack.message_count == reply.message_count);
  }
  if (!expected) {
    const unsigned char zero[sizeof msg] = {0};
    assert(!memcmp(&msg, zero, sizeof msg));
    return;
  }
  assert(msg.pid == reply.pid && msg.cc == reply.cc && msg.sub_device == reply.sub_device);
  assert(msg.status_type == status && msg.response_type == reply.type);
  assert(msg.pdl == reply.pdl);
  for (size_t i = 0; i < msg.pdl; ++i) assert(msg.pd[i] == (uint8_t)(0xa5 ^ i));
}

int main(void) {
  reply = (rdm_ack_t){.err = DMX_OK, .pid = RDM_PID_DEVICE_LABEL,
      .cc = RDM_CC_GET_COMMAND_RESPONSE, .sub_device = 7,
      .type = RDM_RESPONSE_TYPE_ACK, .message_count = 2};
  for (size_t n = 0; n <= RDM_PD_SIZE_MAX; ++n) {
    reply.pdl = n;
    transport_result = n ? n : 1;
    poll_queue(RDM_STATUS_ADVISORY, transport_result, true);
    reply.type = RDM_RESPONSE_TYPE_ACK_OVERFLOW;
    transport_result = 0;
    poll_queue(RDM_STATUS_GET_LAST_MESSAGE, n, false);
    reply.type = RDM_RESPONSE_TYPE_ACK;
  }

  /* Inconsistent transport results must never leak a partial message. */
  reply.pdl = 3;
  transport_result = 2;
  poll_queue(RDM_STATUS_ERROR, 0, true);
  reply.type = RDM_RESPONSE_TYPE_ACK_OVERFLOW;
  poll_queue(RDM_STATUS_ERROR, 0, true);
  transport_result = 0;
  reply.pdl = RDM_PD_SIZE_MAX + 1;
  poll_queue(RDM_STATUS_WARNING, 0, true);
  reply.type = RDM_RESPONSE_TYPE_ACK_TIMER;
  reply.timer = 37;
  poll_queue(RDM_STATUS_ERROR, 0, true);
  assert(ack.timer == 37);
  reply.type = RDM_RESPONSE_TYPE_NACK_REASON;
  reply.nack_reason = RDM_NR_HARDWARE_FAULT;
  poll_queue(RDM_STATUS_ERROR, 0, true);
  assert(ack.nack_reason == RDM_NR_HARDWARE_FAULT);
  reply.type = RDM_RESPONSE_TYPE_NONE;
  reply.err = DMX_ERR_TIMEOUT;
  poll_queue(RDM_STATUS_ERROR, 0, true);

  reply = (rdm_ack_t){.err = DMX_OK, .pid = RDM_PID_DMX_START_ADDRESS,
      .cc = RDM_CC_SET_COMMAND_RESPONSE, .sub_device = RDM_SUB_DEVICE_ALL,
      .type = RDM_RESPONSE_TYPE_ACK, .message_count = 1, .pdl = 0};
  transport_result = 1;
  poll_queue(RDM_STATUS_WARNING, 1, true);
  reply.pid = RDM_PID_STATUS_MESSAGE;
  reply.cc = RDM_CC_GET_COMMAND_RESPONSE;
  reply.sub_device = RDM_SUB_DEVICE_ROOT;
  reply.message_count = 0;
  poll_queue(RDM_STATUS_ERROR, 1, true);
  assert(ack.message_count == 0 && msg.pdl == 0);
  const unsigned before = calls;
  assert(!rdm_get_queued_message(0, &dest, RDM_STATUS_NONE, &msg, &ack));
  assert(!rdm_get_queued_message(0, &dest, RDM_STATUS_ERROR_CLEARED, &msg, &ack));
  assert(!rdm_get_queued_message(0, &dest, RDM_STATUS_ERROR, NULL, NULL));
  assert(!rdm_get_queued_message(0, NULL, RDM_STATUS_ERROR, &msg, NULL));
  assert(!rdm_get_queued_message(0, &RDM_UID_BROADCAST_ALL, RDM_STATUS_ERROR, &msg, NULL));
  assert(calls == before && guards == 0);
  printf("Production queue wrapper passed (%u transactions)\n", calls);
  return 0;
}
