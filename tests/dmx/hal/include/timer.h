
#pragma once

#include <stdint.h>
#include "dmx/include/types.h"

enum {
  RDM_TIMING_CONTROLLER_REQUEST_TO_REQUEST_MIN = 176,
  RDM_TIMING_CONTROLLER_REQUEST_TO_RESPONSE_MAX = 2800,
  RDM_TIMING_CONTROLLER_RESPONSE_LOST_MIN = 3000,
  RDM_TIMING_CONTROLLER_DISCOVERY_TO_REQUEST_MIN = 5800,
  RDM_TIMING_CONTROLLER_DISCOVERY_TRANSACTION_MIN = 5800,
  RDM_TIMING_RESPONDER_MIN = 176,
  RDM_TIMING_RESPONDER_MAX = 2000,
};

int64_t dmx_timer_get_micros_since_boot(void);
bool dmx_timer_set_counter(dmx_port_t port, uint64_t counter);
bool dmx_timer_set_alarm(dmx_port_t port, uint64_t alarm, bool auto_reload);
typedef enum {
  DMX_TIMER_IDLE = 0,
  DMX_TIMER_TURNAROUND,
  DMX_TIMER_TX_BREAK,
  DMX_TIMER_TX_MAB,
  DMX_TIMER_CONTROLLER_SOP,
} dmx_timer_phase_t;

bool dmx_timer_start(dmx_port_t dmx_num, dmx_timer_phase_t phase);
/* Cancel only the named owner; caller holds the port spinlock. */
bool dmx_timer_cancel(dmx_port_t dmx_num, dmx_timer_phase_t phase);
bool dmx_timer_stop(dmx_port_t port);
