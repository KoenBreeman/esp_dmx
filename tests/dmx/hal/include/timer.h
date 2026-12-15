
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
void dmx_timer_set_counter(dmx_port_t port, uint64_t counter);
void dmx_timer_set_alarm(dmx_port_t port, uint64_t alarm, bool auto_reload);
void dmx_timer_start(dmx_port_t port);
void dmx_timer_stop(dmx_port_t port);
