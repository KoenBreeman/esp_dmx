/**
 * @file responder.h
 * @author Mitch Weisbrod
 * @brief This file contains functions used for registering RDM parameters. It
 * must be included by the user.
 */
#pragma once

#include <stdbool.h>

#include "dmx/include/types.h"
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
 * @brief Process the same task's previously received RDM request.
 *
 * The driver retains a private request snapshot for dispatch; the DMX read
 * snapshot is independent. Use rdm_receive_request() or mixed receive, then
 * call this function from the receiving task. A new receive abandons an
 * unprocessed request. Unicast responses require current request identity and
 * timing. Eligible answerless broadcasts may still execute without sending a
 * response. A false result does not necessarily mean no handler executed.
 * A busy mutex, invalid/stale request or muted discovery may also return false.
 *
 * @param dmx_num The DMX port number.
 * @return true if a response packet was sent.
 * @return false if a response packet was not sent.
 */
bool rdm_send_response(dmx_port_t dmx_num);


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
