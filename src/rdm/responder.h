/**
 * @file responder.h
 * @author Mitch Weisbrod
 * @brief This file contains functions used for registering RDM parameters. It
 * must be included by the user.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "dmx/include/types.h"
#include "rdm/include/types.h"

#ifdef __cplusplus
extern "C" {
#endif

#ifndef CONFIG_DMX_RDM_TRACE_DEPTH
#define CONFIG_DMX_RDM_TRACE_DEPTH 0
#endif
#if CONFIG_DMX_RDM_TRACE_DEPTH < 0 || CONFIG_DMX_RDM_TRACE_DEPTH > 64
#error "CONFIG_DMX_RDM_TRACE_DEPTH must be between 0 and 64"
#endif
#if CONFIG_DMX_RDM_TRACE_DEPTH > 0
/** Task-side observations in microseconds since boot. Zero means absent.
 * outcome points to a static string. No payload or lease pointers are kept.
 * tx_commit_us precedes BREAK/FIFO setup. tx_done_us is the UART ISR sample.
 * Neither is a physical wire timestamp. */
bool rdm_receive_identified(dmx_port_t port, TickType_t ticks, uint64_t *identity);

typedef struct {
  uint64_t sequence;
  int64_t request_us, pending_us, dispatch_us;
  int64_t handler_begin_us, handler_end_us;
  int64_t attempt_us, tx_commit_us, tx_done_us, result_us;
  int64_t previous_tx_begin_us, previous_tx_end_us;
  int64_t timer_entry_us, driver_try_us, driver_taken_us;
  uint32_t valid;
  bool waited;
  bool evaluated;
  bool started;
  /* Valid bit order follows the timestamp list in trace_publish. */
  int64_t rx_try_us, rx_taken_us, ready_us, publication_us, started_us;
  int64_t timer_arm_us, timer_isr_us, timer_resume_us, gate_us;
  uint8_t deadline_gate; /* 1: pre-dispatch, 2: post-wait, 3: final commit */
  const char *outcome;
  uint16_t pid, sub_device;
  uint8_t cc, tn;
} rdm_response_trace_t;

/** Pop the oldest completed record in task context. No bus mutex or wait.
 * Optional overwritten receives the cumulative saturating loss count since
 * install, including on an empty read. False on empty, NULL out or bad port.
 * One consumer per port. Records survive disable/enable until driver deletion. */
bool rdm_response_trace_pop(dmx_port_t dmx_num, rdm_response_trace_t *out,
                            uint32_t *overwritten);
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
