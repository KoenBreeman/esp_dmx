/**
 * @file responder.h
 * @author Mitch Weisbrod
 * @brief This file contains functions used for registering RDM parameters. It
 * must be included by the user.
 */
#pragma once

#include <stdbool.h>

#include "dmx/include/types.h"
#include "dmx/rx_pool.h"
#include "rdm/include/types.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief The function type used for callbacks after receiving an RDM request
 * and sending a response.
 * 
 * @param dmx_num The DMX port number of the request.
 * @param[in] request_header The header of the RDM request.
 * @param[in] response_header The header of the RDM response.
 * @param[inout] context The user context provided to the function.
 */
typedef void (*rdm_callback_t)(dmx_port_t dmx_num, rdm_header_t *request_header,
                               rdm_header_t *response_header, void *context);

/**
 * @brief Sends an RDM response based on the most recently received RDM request
 * that was received. In order to send a response to an RDM request the RDM
 * request must still be in the DMX driver buffer and the request must be a
 * valid RDM packet that targets this device. This function also calls RDM
 * response callback functions. A response packet may not be sent if the request
 * was a broadcast packet or if the request was a discovery packet and this
 * device is muted. Regardless of whether a response is sent, if there is a
 * callback registered for the RDM request PID, the callback will be handled.
 *
 * This is a convenience wrapper that calls rdm_send_response_with_lease() with
 * NULL lease, maintaining source compatibility with code written for the
 * original API.
 *
 * @param dmx_num The DMX port number.
 * @return true if a response packet was sent.
 * @return false if a response packet was not sent.
 */
bool rdm_send_response(dmx_port_t dmx_num);

/**
 * @brief Sends an RDM response with explicit lease support for frame data access.
 *
 * Extended API that allows callers to provide an explicit RDM lease for safe,
 * consistent access to frame data. This prevents concurrent ISR overwrites and
 * ensures header and parameter data come from the same frame.
 *
 * @param dmx_num The DMX port number.
 * @param lease Optional RDM lease to use for reading frame data. If NULL,
 *              rdm_send_response_with_lease will acquire a lease from the pool
 *              if available and will release it after processing. Passing an
 *              explicit lease ensures that header and parameter data come from
 *              the same RDM frame, preventing concurrent ISR overwrites. When an
 *              explicit lease is passed, the caller retains ownership and must
 *              manage its lifecycle.
 * @return true if a response packet was sent.
 * @return false if a response packet was not sent.
 */
bool rdm_send_response_with_lease(dmx_port_t dmx_num, const dmx_rx_lease_t *lease);

#ifdef __cplusplus
}
#endif

#include "rdm/responder/include/device_control.h"
#include "rdm/responder/include/discovery.h"
#include "rdm/responder/include/dmx_setup.h"
#include "rdm/responder/include/product_info.h"
#include "rdm/responder/include/queue_status.h"
#include "rdm/responder/include/rdm_info.h"
#include "rdm/responder/include/sensor_parameter.h"
#include "rdm/responder/include/subdevice.h"
