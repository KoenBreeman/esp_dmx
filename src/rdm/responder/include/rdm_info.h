/**
 * @file rdm/responder/include/rdm_info.h
 * @author Mitch Weisbrod
 * @brief This file contains RDM information functions for the RDM responder.
 * The PIDs in RDM information include RDM_PID_SUPPORTED_PARAMETERS and
 * RDM_PID_PARAMTER_DESCRIPTION. This file also includes getters and setters for
 * these functions as appropriate.
 */
#pragma once

#include "dmx/include/types.h"
#include "rdm/include/types.h"
#include "rdm/responder.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Registers the RDM_PID_SUPPORTED_PARAMETERS parameter. This parameter
 * is required when supported parameters beyond the minimum required parameters.
 * Registers both classic and enhanced discovery. Called during installation.
 *
 * @param dmx_num The DMX port number.
 * @param cb A callback which is called upon receiving a request for this PID.
 * @param[inout] context A pointer to context which is used in the user
 * callback.
 * @return true if the PID response was registered.
 * @return false if there is not enough memory to register additional
 * parameters.
 */
bool rdm_register_supported_parameters(dmx_port_t dmx_num, rdm_callback_t cb,
                                       void *context);

/**
 * @brief Select a common SUPPORTED_PARAMETERS list for homogeneous sub-devices.
 *
 * The built-in handler advertises registered root PIDs in [first, last] on
 * sub-device lists alongside explicitly implemented sub-device PIDs.
 * The classic root list and local root getter omit those prototypes.
 * This only changes reporting. Register the actual implementation on each
 * addressed sub-device before accepting requests for its PID.
 *
 * Set both bounds to zero for the default per-device behavior. Otherwise
 * both must be manufacturer-specific PIDs in ascending or equal order.
 * Call during setup outside dispatch. Changing the range resets pagination.
 * Settings survive disable/enable and are cleared on driver reinstall.
 * @return false for invalid bounds, unavailable driver, busy port or dispatch.
 */
bool rdm_set_shared_subdevice_pid_range(dmx_port_t dmx_num, rdm_pid_t first,
                                        rdm_pid_t last);

/** Return the total byte count of reportable root PIDs, in registry order.
 * Copy at most size / sizeof(uint16_t) whole entries into pids.
 * NULL or zero capacity queries the required size without writing.
 */
size_t rdm_get_supported_parameters(dmx_port_t dmx_num, uint16_t *pids,
                                    size_t size);

/**
 * @brief Registers the RDM_PID_PARAMETER_DESCRIPTION parameter. This parameter
 * provides RDM controllers with a description of the specified parameter. It is
 * designed to provide RDM controllers with information on non-standard RDM
 * parameters.
 *
 * @param dmx_num The DMX port number.
 * @param cb A callback which is called upon receiving a request for this PID.
 * @param[inout] context A pointer to context which is used in the user
 * callback.
 * @return true if the PID response was registered.
 * @return false if there is not enough memory to register additional
 * parameters.
 */
bool rdm_register_parameter_description(dmx_port_t dmx_num, rdm_callback_t cb,
                                        void *context);

#ifdef __cplusplus
}
#endif
