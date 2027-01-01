#pragma once
#include "dmx/include/service.h"
#include "rdm/lease_access.h"
bool rdm_v51_tags_all_enabled_locked(dmx_driver_t *,rdm_pid_t);
size_t rdm_v51_tags_set_locked(dmx_port_t,dmx_driver_t *,const rdm_header_t *,
                              const dmx_rx_lease_t *,bool);
