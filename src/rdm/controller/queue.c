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
  DMX_DRIVER_GUARD_OR_RETURN(dmx_num, 0);
  assert(dmx_num < DMX_NUM_MAX);
  assert(dest_uid != NULL);
  assert(message != NULL);
  assert(dmx_driver_is_installed(dmx_num));

  // Construct GET RDM_PID_QUEUED_MESSAGE request
  // The response contains a single word (uint16_t) with the queued message PID
  rdm_request_t request = {
      .dest_uid = dest_uid,
      .sub_device = RDM_SUB_DEVICE_ROOT,
      .cc = RDM_CC_GET_COMMAND,
      .pid = RDM_PID_QUEUED_MESSAGE,
      .format = "b",
      .pd = &status_type,
      .pdl = sizeof(status_type),
  };

  // Response contains a single PID (word/uint16_t)
  const char *response_format = "w";  // PID as word (uint16_t)
  uint8_t response_buffer[2];  // 2 bytes for uint16_t PID
  
  size_t response_size = rdm_send_request(dmx_num, &request, response_format,
                                          response_buffer, sizeof(response_buffer),
                                          ack);

  if (response_size == 0 || response_size < 2) {
    return 0;  // No valid response
  }

  // Extract PID from response (big-endian uint16_t)
  memcpy(&message->pid, response_buffer, sizeof(message->pid));
  message->status_type = status_type;

  if (ack != NULL) {
    ack->pdl = response_size;
  }

  return response_size;
}
