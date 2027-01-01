/**
 * @file rdm/responder/include/queue_status.h
 * @author Mitch Weisbrod
 * @brief This file contains RDM queue and status functions for the RDM
 * responder. The PIDs in RDM queue and status include RDM_PID_QUEUED_MESSAGE,
 * RDM_PID_STATUS_MESSAGES, RDM_PID_STATUS_ID_DESCRIPTION,
 * RDM_PID_CLEAR_STATUS_ID, and RDM_PID_SUB_DEVICE_STATUS_ID_THRESHOLD. This
 * file also includes getters and setters for these functions as appropriate.
 */
#pragma once

#include "dmx/include/types.h"
#include "rdm/include/types.h"
#include "rdm/responder.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Registers the default response to RDM_PID_QUEUED_MESSAGE requests.
 * This parameter is used to communicate changes in an RDM responder that were
 * not initiated by the RDM controller. This function is called when the DMX
 * driver is initially installed.
 *
 * @param dmx_num The DMX port number.
 * @param max_count The maximum number of elements that can be stored in the RDM
 * queue.
 * @param cb A callback which is called after receiving a request for this
 * parameter.
 * @param[inout] context A pointer to context which is used in the user
 * callback.
 * @return true if the parameter was registered.
 * @return false on failure.
 */
bool rdm_register_queued_message(dmx_port_t dmx_num, uint32_t max_count,
                                 rdm_callback_t cb, void *context);

/**
 * @brief Push a parameter ID to the RDM queue, if it has been instantiated.
 *
 * @param dmx_num The DMX port number.
 * @param pid The parameter ID to push to the RDM queue.
 * @return true if the PID was pushed to the queue.
 * @return false on failure.
 */
bool rdm_queue_push(dmx_port_t dmx_num, rdm_pid_t pid);

/** From a unicast GET/SET handler, return this result directly. Supply the
 * original header, an estimate of 1..6553500 ms (rounded up to 100 ms), and
 * storage for an opaque token. Zero return means no reservation, so send
 * an appropriate NACK instead. Check rdm_response_pending() after dispatch.
 * Capacity and maximum PD storage are reserved before encoding ACK_TIMER.
 * Only ready responses contribute to Message Count. No worker is started.
 */
size_t rdm_defer_response(dmx_port_t dmx_num, const rdm_header_t *header,
                          uint32_t delay_ms, uint64_t *token);

/** Snapshot after dispatch. Only confirmed ACK_TIMER tokens awaiting a
 * result are pending. A sent replacement NACK does not qualify. Disable
 * and delete invalidate tokens even after a successful check.
 */
bool rdm_response_pending(dmx_port_t dmx_num, uint64_t token);

/** Complete once after confirmed timer TX, in task context. Raw network
 * bytes, ACK or two-byte NACK_REASON. The estimate does not expire a token.
 * The application must finish each operation, including reporting failures,
 * or its slot remains reserved until disable/delete or target removal.
 * Removing a matching sub-device queues SUB_DEVICE_OUT_OF_RANGE and
 * invalidates its waiting tokens. Already published responses are immutable.
 */
bool rdm_complete_response(dmx_port_t dmx_num, uint64_t token,
                           rdm_response_type_t type, const void *pd, size_t pdl);

/** Queue an immutable, complete response (raw network-order parameter bytes).
 * ACK and NACK_REASON GET/SET responses only. Higher priority values are sent
 * first; equal priority is FIFO. Data is copied; false leaves the queue
 * unchanged. Pending ACK_TIMER reservations are a separate operation.
 */
bool rdm_queue_push_response(dmx_port_t dmx_num, rdm_pid_t pid,
    rdm_sub_device_t sub_device, rdm_cc_t cc, rdm_response_type_t type,
    uint8_t priority, const void *pd, size_t pdl);

/**
 * @brief Pops a parameter ID from the RDM queue, if it exists.
 *
 * @param dmx_num The DMX port number.
 * @return The legacy PID popped, or 0 if empty or a complete response is at the head.
 */
rdm_pid_t rdm_queue_pop(dmx_port_t dmx_num);

/**
 * @brief Gets the number of elements currently in the RDM queue.
 *
 * @param dmx_num The DMX port number.
 * @return The number of elements in the RDM queue or 0 on failure.
 */
uint8_t rdm_queue_size(dmx_port_t dmx_num);

/**
 * @brief Returns the last parameter ID that was successfully popped from the
 * RDM queue. If rdm_queue_pop() has not yet been called, this function returns
 * 0. If rdm_queue_pop() has been called and returned a non-zero value but the
 * most recent call to rdm_queue_pop() returned 0, this function will return the
 * non-zero value.
 *
 * @param dmx_num The DMX port number.
 * @return The last PID returned from rdm_queue_pop() or 0 on failure.
 */
rdm_pid_t rdm_queue_previous(dmx_port_t dmx_num);

#ifdef __cplusplus
}
#endif
