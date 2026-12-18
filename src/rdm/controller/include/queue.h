/**
 * @file rdm/controller/include/queue.h
 * @brief Retrieve actual RDM queued responses, including their raw data.
 *
 * GET QUEUED_MESSAGE can return a different PID, command class or sub-device.
 * The response itself contains the queued parameter data. No second GET is
 * needed to obtain that data. Use message_count to decide when to poll again.
 */

#ifndef RDM_CONTROLLER_QUEUE_H_
#define RDM_CONTROLLER_QUEUE_H_

#include <stddef.h>
#include <stdint.h>

#include "dmx/include/types.h"
#include "rdm/controller.h"
#include "rdm/include/types.h"

#ifdef __cplusplus
extern "C" {
#endif

/** @brief One queued ACK or ACK_OVERFLOW response. */
typedef struct rdm_queued_message_t {
  rdm_pid_t pid;         ///< Actual response PID, not a word from PD
  uint8_t status_type;   ///< Status type used in the request
  rdm_sub_device_t sub_device;
  rdm_cc_t cc;
  rdm_response_type_t response_type;
  size_t pdl;
  uint8_t pd[RDM_PD_SIZE_MAX];  ///< Wire byte order; decode according to PID
} rdm_queued_message_t;

/**
 * @brief Retrieve one queued response into caller-owned storage.
 *
 * Use ADVISORY, WARNING or ERROR to request the next message. Use
 * GET_LAST_MESSAGE to request retransmission of the previous queued response.
 * An empty STATUS_MESSAGE ACK is a valid response; its PDL is zero.
 * The caller is responsible for interpreting status, message_count and any
 * ACK_OVERFLOW continuation; this function does not assemble multiple packets.
 *
 * @param dmx_num DMX port.
 * @param[in] dest_uid Unicast responder UID.
 * @param status_type Requested status type.
 * @param[out] message Actual response metadata and raw PD; cleared on failure.
 * @param[out] ack Optional response metadata, including NACK/ACK_TIMER details.
 * @return ACK/ACK_OVERFLOW PDL (1 for an empty ACK), or 0 otherwise.
 */
size_t rdm_get_queued_message(dmx_port_t dmx_num, const rdm_uid_t *dest_uid,
                              uint8_t status_type, rdm_queued_message_t *message,
                              rdm_ack_t *ack);

#ifdef __cplusplus
}
#endif

#endif  // RDM_CONTROLLER_QUEUE_H_
