/**
 * @file rdm/controller/include/queue.h
 * @brief RDM controller functions for retrieving queued messages from responders.
 *
 * This file provides controller-side functions for handling RDM queued messages
 * according to ANSI-ESTA E1.20 RDM specification. Controllers can retrieve
 * queued message PIDs from responders when the message_count field indicates
 * messages are available.
 *
 * The workflow is:
 * 1. Controller sends GET RDM_PID_QUEUED_MESSAGE with status_type parameter
 * 2. Responder responds with the PID of the next queued message (or STATUS_MESSAGE if queue is empty)
 * 3. Controller then sends GET for the returned PID to get actual message data
 * 4. Repeat until message_count reaches 0
 */

#ifndef RDM_CONTROLLER_QUEUE_H_
#define RDM_CONTROLLER_QUEUE_H_

#include <stddef.h>
#include <stdint.h>

#include "dmx/include/types.h"
#include "rdm/include/driver.h"
#include "rdm/include/types.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Structure containing a retrieved queued message reference from a responder.
 *
 * The responder returns the PID of a queued message; the controller must then
 * send a separate GET request to that PID to retrieve the actual message data.
 */
typedef struct rdm_queued_message_t {
  rdm_pid_t pid;         ///< The PID of the queued message (from responder response)
  uint8_t status_type;   ///< The status type parameter used in the request
} rdm_queued_message_t;

/**
 * @brief Retrieves a single queued message reference from a responder's message queue.
 *
 * This function sends a GET RDM_PID_QUEUED_MESSAGE request to a responder
 * and retrieves the PID of the next message in the responder's queue.
 *
 * The responder response contains:
 * - A single word (uint16_t) containing the PID of the queued message
 * - Or RDM_PID_STATUS_MESSAGE if the queue is empty
 *
 * After receiving a queued message PID, the controller should:
 * 1. Check if it's RDM_PID_STATUS_MESSAGE (queue empty)
 * 2. If not, send a separate GET request for that PID to get the actual message
 * 3. Poll again while responder's message_count field is > 0
 *
 * @param[in] dmx_num The DMX port on which to retrieve the queued message.
 * @param[in] dest_uid The UID of the responder to query.
 * @param[in] status_type The status type to query (typically RDM_STATUS_GET_LAST_MESSAGE).
 * @param[out] message A pointer to a queued_message structure to store the response PID.
 * @param[out] ack Optional pointer to an ack structure with response metadata.
 *
 * @return The size of the response data on success, 0 on failure.
 */
size_t rdm_get_queued_message(dmx_port_t dmx_num, const rdm_uid_t *dest_uid,
                              uint8_t status_type, rdm_queued_message_t *message,
                              rdm_ack_t *ack);

#ifdef __cplusplus
}
#endif

#endif  // RDM_CONTROLLER_QUEUE_H_
