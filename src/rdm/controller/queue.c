#include "rdm/controller/include/queue.h"

#include <assert.h>
#include <string.h>

#include "dmx/include/driver.h"
#include "dmx/include/service.h"
#include "rdm/controller/include/utils.h"
#include "rdm/include/driver.h"
#include "rdm/include/uid.h"

size_t rdm_get_queued_message(dmx_port_t dmx_num, const rdm_uid_t *dest_uid,
                              uint8_t status_type, rdm_queued_message_t *message,
                              rdm_ack_t *ack) {
  rdm_ack_t local_ack = {.err = DMX_ERR_TIMEOUT,
                         .type = RDM_RESPONSE_TYPE_NONE};
  if (ack == NULL) ack = &local_ack;
  else *ack = local_ack;
  if (message != NULL) memset(message, 0, sizeof(*message));
  DMX_DRIVER_GUARD_OR_RETURN(dmx_num, 0);
  DMX_CHECK(dmx_num < DMX_NUM_MAX, 0, "dmx_num error");
  DMX_CHECK(dest_uid != NULL && message != NULL, 0, "null argument");
  DMX_CHECK(!rdm_uid_is_broadcast(dest_uid), 0, "queued GET requires unicast");
  DMX_CHECK(status_type >= RDM_STATUS_GET_LAST_MESSAGE &&
                status_type <= RDM_STATUS_ERROR, 0, "status type error");
  DMX_CHECK(dmx_driver_is_installed(dmx_num), 0, "driver is not installed");

  const rdm_request_t request = {
      .dest_uid = dest_uid,
      .sub_device = RDM_SUB_DEVICE_ROOT,
      .cc = RDM_CC_GET_COMMAND,
      .pid = RDM_PID_QUEUED_MESSAGE,
      .format = "b",
      .pd = &status_type,
      .pdl = sizeof(status_type),
  };

  /* The response PID determines the data format. Copy the full wire PD
   * as bytes while its RX lease is valid; never decode it as a PID word. */
  const size_t result = rdm_send_request(dmx_num, &request, "b", message->pd,
                                         sizeof(message->pd), ack);
  const bool valid = ack->err == DMX_OK &&
      (ack->type == RDM_RESPONSE_TYPE_ACK ||
       ack->type == RDM_RESPONSE_TYPE_ACK_OVERFLOW) &&
      ack->pdl <= sizeof(message->pd) &&
      (ack->type == RDM_RESPONSE_TYPE_ACK
           ? result == (ack->pdl ? ack->pdl : 1)
           : result == 0 && ack->pdl > 0);
  if (!valid) {
    memset(message, 0, sizeof(*message));
    return 0;
  }
  message->pid = ack->pid;
  message->status_type = status_type;
  message->sub_device = ack->sub_device;
  message->cc = ack->cc;
  message->response_type = ack->type;
  message->pdl = ack->pdl;
  /* Like rdm_send_request(), distinguish a successful empty ACK from
   * failure. Unlike that API, return the data length of an overflow chunk;
   * the caller must inspect response_type and handle continuation. */
  return message->pdl ? message->pdl : 1;
}
