/**
 * @file rdm_subdevice_example.c
 * @brief Example showing how to register and use RDM sub-devices
 *
 * This example demonstrates:
 * 1. Creating a DMX responder with multiple sub-devices
 * 2. Registering parameters on each sub-device
 * 3. Handling RDM requests to individual sub-devices
 * 4. Handling RDM_SUB_DEVICE_ALL (broadcast to all sub-devices)
 */

#include "esp_dmx.h"

// Example: Create a DMX dimmer with 4 sub-devices (one per channel)

// Sub-device configuration
#define NUM_SUBDEVICES 4

// Example of registering sub-devices with the RDM responder
// (This would typically be called during device initialization)
bool rdm_setup_subdevices(dmx_port_t dmx_num) {
  // Register each sub-device
  // The actual device creation happens automatically when you add the first
  // parameter to that sub-device.

  for (int sub_device = 1; sub_device <= NUM_SUBDEVICES; ++sub_device) {
    // Add DMX_START_ADDRESS parameter for this sub-device
    // This would be done in your application setup code using:
    // rdm_set_dmx_start_address(dmx_num, sub_device_address);

    // Add other per-subdevice parameters as needed
  }

  return true;
}

/**
 * Example: How RDM parameter handlers work with sub-devices
 *
 * When an RDM request comes in:
 *
 * 1. For requests to a specific sub-device (sub_device in 1..RDM_SUB_DEVICE_MAX-1):
 *    - The responder validates that the sub-device exists
 *    - If not, it returns RDM_NR_SUB_DEVICE_OUT_OF_RANGE
 *    - If it does, the handler is called with header.sub_device set to the sub-device number
 *    - The handler can read/write parameters specific to that sub-device
 *
 * 2. For requests to RDM_SUB_DEVICE_ROOT (0):
 *    - The handler processes the root device request
 *    - For set operations, only the root device is modified
 *
 * 3. For requests to RDM_SUB_DEVICE_ALL (0xffff):
 *    - GET commands return RDM_NR_SUB_DEVICE_OUT_OF_RANGE (can't GET from multiple devices)
 *    - SET commands iterate through ALL registered sub-devices (including root)
 *    - Each sub-device receives the same parameter value
 *
 * Example parameter handler pattern:
 */

// This is typically done by using rdm_simple_response_handler which already
// implements proper ALL_SUBDEVICES handling, or by manually checking:

static size_t example_parameter_handler(
    dmx_port_t dmx_num, const rdm_parameter_definition_t *definition,
    const rdm_header_t *header) {
  
  // Handler should check if sub-device exists (unless it's ALL)
  if (header->sub_device != RDM_SUB_DEVICE_ALL &&
      header->sub_device != RDM_SUB_DEVICE_ROOT &&
      !dmx_sub_device_exists(dmx_num, header->sub_device)) {
    return rdm_write_nack_reason(dmx_num, header,
                                 RDM_NR_SUB_DEVICE_OUT_OF_RANGE);
  }

  if (header->cc == RDM_CC_GET_COMMAND) {
    // GET from a specific device
    if (header->sub_device == RDM_SUB_DEVICE_ALL) {
      // Cannot GET from ALL - return error
      return rdm_write_nack_reason(dmx_num, header,
                                   RDM_NR_SUB_DEVICE_OUT_OF_RANGE);
    }

    // Handle GET for single device (root or specific sub-device)
    // ... implementation ...
  } else {
    // SET command
    if (header->sub_device == RDM_SUB_DEVICE_ALL) {
      // Update all devices - handled by rdm_simple_response_handler
    } else {
      // Update single device (root or specific sub-device)
      // ... implementation ...
    }
  }

  return 0;  // Return packet size
}

/**
 * Key points for sub-device support:
 *
 * 1. DEVICE_INFO should report the number of sub-devices via
 *    rdm_device_info_t.sub_device_count
 *
 * 2. Discovery (DISC_UNIQUE_BRANCH, DISC_MUTE, DISC_UN_MUTE) only targets ROOT
 *    but the MUTE flag applies to the entire port (all sub-devices are muted together)
 *
 * 3. Each sub-device has its own:
 *    - DMX_START_ADDRESS
 *    - DMX_PERSONALITY (if supporting multiple personalities)
 *    - Other parameters you register per-sub-device
 *
 * 4. These are shared across all sub-devices:
 *    - DISC_MUTE flag (muting the port mutes all sub-devices)
 *    - Device identification
 *    - Firmware version
 *    - Manufacturer ID and UID
 *    - Parameter descriptions
 *
 * 5. Sub-devices are created implicitly when you add the first parameter
 *    to that sub-device number
 *
 * 6. Use rdm_simple_response_handler (or implement the same pattern)
 *    to get automatic ALL_SUBDEVICES support
 */

// Example of checking how many sub-devices exist:
int get_subdevice_count(dmx_port_t dmx_num) {
  return dmx_sub_device_get_count(dmx_num);
}

// Example of checking if a specific sub-device exists:
bool check_subdevice(dmx_port_t dmx_num, int sub_device_num) {
  return dmx_sub_device_exists(dmx_num, sub_device_num);
}
