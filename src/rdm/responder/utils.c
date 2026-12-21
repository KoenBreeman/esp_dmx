#include "include/utils.h"

#include <string.h>

#include "dmx/include/driver.h"
#include "dmx/include/service.h"
#include "rdm/include/uid.h"

static size_t rdm_write_ack_chunk(dmx_port_t dmx_num, const rdm_header_t *header,
                                  const char *format, const void *pd, size_t pdl,
                                  rdm_response_type_t response_type) {
  // Caller holds the public API lifetime guard.
  assert(dmx_num < DMX_NUM_MAX);
  assert(header != NULL);
  assert(rdm_cc_is_request(header->cc));
  assert(rdm_format_is_valid(format));
  if (pdl > RDM_PD_SIZE_MAX || (pdl != 0 && (pd == NULL || format == NULL))) {
    return 0;
  }
  assert(format != NULL || pd == NULL);
  assert(pd != NULL || pdl == 0);
  assert(dmx_driver_is_installed(dmx_num));

  // Build the response header
  rdm_header_t response_header = {
      .message_len = 24 + pdl,
      .dest_uid = header->src_uid,
      .src_uid = *rdm_uid_get(dmx_num),
      .tn = header->tn,
      .response_type = response_type,
      .message_count = rdm_queue_size(dmx_num),
      .sub_device = header->sub_device,
      .cc = (header->cc | 0x1),  // Set to RDM_CC_x_COMMAND_RESPONSE
      .pid = header->pid,
      .pdl = pdl};

  return rdm_write(dmx_num, &response_header, format, pd);
}

size_t rdm_write_ack(dmx_port_t dmx_num, const rdm_header_t *header,
                     const char *format, const void *pd, size_t pdl) {
  DMX_DRIVER_GUARD_OR_RETURN(dmx_num, 0);
  return rdm_write_ack_chunk(dmx_num, header, format, pd, pdl,
                             RDM_RESPONSE_TYPE_ACK);
}

size_t rdm_write_nack_reason(dmx_port_t dmx_num, const rdm_header_t *header,
                             rdm_nr_t nack_reason) {
  DMX_DRIVER_GUARD_OR_RETURN(dmx_num, 0);
  assert(dmx_num < DMX_NUM_MAX);
  assert(header != NULL);
  assert(rdm_cc_is_request(header->cc));
  assert(dmx_driver_is_installed(dmx_num));

  // PDL is a single word
  const size_t pdl = sizeof(uint16_t);

  // Build the response header
  rdm_header_t response_header = {
      .message_len = 24 + pdl,
      .dest_uid = header->src_uid,
      .src_uid = *rdm_uid_get(dmx_num),
      .tn = header->tn,
      .response_type = RDM_RESPONSE_TYPE_NACK_REASON,
      .message_count = rdm_queue_size(dmx_num),
      .sub_device = header->sub_device,
      .cc = (header->cc | 0x1),  // Set to RDM_CC_x_COMMAND_RESPONSE
      .pid = header->pid,
      .pdl = pdl};

  return rdm_write(dmx_num, &response_header, "w", &nack_reason);
}

size_t rdm_write_ack_overflow(dmx_port_t dmx_num, const rdm_header_t *header,
                              const char *format, const void *pd, size_t pdl) {
  DMX_DRIVER_GUARD_OR_RETURN(dmx_num, 0);
  // Encode a single non-final chunk. The caller manages continuation.
  if (header == NULL || pdl == 0 ||
      (header->cc != RDM_CC_GET_COMMAND && header->cc != RDM_CC_SET_COMMAND)) {
    return 0;
  }
  return rdm_write_ack_chunk(dmx_num, header, format, pd, pdl,
                             RDM_RESPONSE_TYPE_ACK_OVERFLOW);
}

bool rdm_get_boot_loader(dmx_port_t dmx_num) {
  DMX_DRIVER_GUARD_OR_RETURN(dmx_num, false);
  assert(dmx_num < DMX_NUM_MAX);
  assert(dmx_driver_is_installed(dmx_num));

  bool boot_loader;
  taskENTER_CRITICAL(DMX_SPINLOCK(dmx_num));
  boot_loader = dmx_driver[dmx_num]->rdm.boot_loader;
  taskEXIT_CRITICAL(DMX_SPINLOCK(dmx_num));

  return boot_loader;
}

void rdm_set_boot_loader(dmx_port_t dmx_num) {
  DMX_DRIVER_GUARD_OR_RETURN_VOID(dmx_num);
  assert(dmx_num < DMX_NUM_MAX);
  assert(dmx_driver_is_installed(dmx_num));

  taskENTER_CRITICAL(DMX_SPINLOCK(dmx_num));
  dmx_driver[dmx_num]->rdm.boot_loader = true;
  taskEXIT_CRITICAL(DMX_SPINLOCK(dmx_num));
}

static size_t read_simple_set(dmx_port_t port, const dmx_rx_lease_t *lease,
                              const char *format, uint8_t *pd, size_t pdl) {
  const bool ascii = format != NULL &&
      (strcmp(format, "a") == 0 || strcmp(format, "a$") == 0);
  if (pdl > RDM_PD_SIZE_MAX || (ascii && pdl >= RDM_ASCII_SIZE_MAX)) return 0;
  pd[0] = 0;
  if (rdm_read_pd_with_lease(port, lease, format, pd, pdl + ascii) != pdl)
    return 0;
  if (ascii) {
    pd[pdl] = 0;
    return strlen((const char *)pd) + 1;
  }
  return pdl;
}

size_t rdm_simple_response_handler(dmx_port_t dmx_num,
                                   const rdm_parameter_definition_t *definition,
                                   const rdm_header_t *header,
                                   const dmx_rx_lease_t *lease) {
  DMX_DRIVER_GUARD_OR_RETURN(dmx_num, 0);
  const char *format = definition->set.request.format;
  if (header->cc == RDM_CC_SET_COMMAND && format != NULL &&
      ((strcmp(format, "b$") == 0 && header->pdl != 1) ||
       (strcmp(format, "w$") == 0 && header->pdl != 2) ||
       (strcmp(format, "d$") == 0 && header->pdl != 4))) {
    return rdm_write_nack_reason(dmx_num, header, RDM_NR_FORMAT_ERROR);
  }
  if (header->sub_device != RDM_SUB_DEVICE_ALL) {
    // Ensure the sub-device exists
    if (!dmx_sub_device_exists(dmx_num, header->sub_device)) {
      return rdm_write_nack_reason(dmx_num, header,
                                   RDM_NR_SUB_DEVICE_OUT_OF_RANGE);
    }

    if (header->cc == RDM_CC_GET_COMMAND &&
        definition->get.request.format == NULL && header->pdl != 0) {
      return rdm_write_nack_reason(dmx_num, header, RDM_NR_FORMAT_ERROR);
    }

    // For subdevices, clone the parameter from root on first access
    if (header->sub_device != RDM_SUB_DEVICE_ROOT) {
      if (!rdm_subdevice_parameter_clone(dmx_num, header->sub_device, header->pid)) {
        return rdm_write_nack_reason(dmx_num, header,
                                     RDM_NR_SUB_DEVICE_OUT_OF_RANGE);
      }
    }

    // Ensure the sub-device has the requested parameter
    if (!dmx_parameter_exists(dmx_num, header->sub_device, header->pid)) {
      return rdm_write_nack_reason(dmx_num, header,
                                   RDM_NR_SUB_DEVICE_OUT_OF_RANGE);
    }

    // Handle the GET or SET command
    if (header->cc == RDM_CC_GET_COMMAND) {
      // Get the parameter and write it to the RDM bus
      size_t pdl = dmx_parameter_size(dmx_num, header->sub_device, header->pid);
      const void *pd =
          dmx_parameter_get_data(dmx_num, header->sub_device, header->pid);
      format = definition->get.response.format;
      return rdm_write_ack(dmx_num, header, format, pd, pdl);
    } else {
      // Get the parameter from the request and write it to the RDM driver
      uint8_t pd[231];
      format = definition->set.request.format;
      size_t size = read_simple_set(dmx_num, lease, format, pd, header->pdl);
      if (size == 0 ||
          size > dmx_parameter_size(dmx_num, header->sub_device, header->pid)) {
        return rdm_write_nack_reason(dmx_num, header, RDM_NR_FORMAT_ERROR);
      }
      if (dmx_parameter_set(dmx_num, header->sub_device, header->pid, pd, size) != size) {
        return rdm_write_nack_reason(dmx_num, header, RDM_NR_HARDWARE_FAULT);
      }
      return rdm_write_ack(dmx_num, header, NULL, NULL, 0);
    }

  } else {
    // Return early if a GET command is received with RDM_SUB_DEVICE_ALL
    if (header->cc == RDM_CC_GET_COMMAND) {
      // Must return NACK with RDM_NR_SUB_DEVICE_OUT_OF_RANGE
      return rdm_write_nack_reason(dmx_num, header,
                                   RDM_NR_SUB_DEVICE_OUT_OF_RANGE);
    }

    // Iterate through all sub-devices and update the parameter
    // Only update devices that actually have the parameter defined
    uint8_t pd[231];
    format = definition->set.request.format;
    size_t size = read_simple_set(dmx_num, lease, format, pd, header->pdl);
    if (size == 0) {
      return rdm_write_nack_reason(dmx_num, header, RDM_NR_FORMAT_ERROR);
    }

    // Preflight every target before changing any parameter.
    dmx_parameter_t *root_entry =
        dmx_parameter_get_entry(dmx_num, RDM_SUB_DEVICE_ROOT, header->pid);

    if (root_entry == NULL || root_entry->data == NULL || size > root_entry->size) {
      return rdm_write_nack_reason(dmx_num, header, RDM_NR_HARDWARE_FAULT);
    }

    for (int i = RDM_SUB_DEVICE_ROOT + 1; i < RDM_SUB_DEVICE_MAX; ++i) {
      if (!dmx_sub_device_exists(dmx_num, i)) {
        continue;
      }

      dmx_parameter_t *entry =
          dmx_parameter_get_entry(dmx_num, i, header->pid);

      if (entry == NULL || entry->definition != definition) {
        continue;
      }

      if (entry->data == NULL || size > entry->size ||
          entry->data == root_entry->data) {
        return rdm_write_nack_reason(dmx_num, header,
                                    RDM_NR_HARDWARE_FAULT);
      }
    }

    // Always update root device.
    if (dmx_parameter_set(dmx_num, RDM_SUB_DEVICE_ROOT, header->pid, pd, size) !=
        size) {
      return rdm_write_nack_reason(dmx_num, header, RDM_NR_HARDWARE_FAULT);
    }
    // Clone missing parameters and update all existing sub-devices.
    for (int i = RDM_SUB_DEVICE_ROOT + 1; i < RDM_SUB_DEVICE_MAX; ++i) {
      if (!dmx_sub_device_exists(dmx_num, i)) {
        continue;
      }

      dmx_parameter_t *entry =
          dmx_parameter_get_entry(dmx_num, i, header->pid);

      if (entry == NULL) {
        if (!rdm_subdevice_parameter_clone(dmx_num, i, header->pid)) {
          return rdm_write_nack_reason(dmx_num, header,
                                      RDM_NR_HARDWARE_FAULT);
        }

        entry = dmx_parameter_get_entry(dmx_num, i, header->pid);
      }

      if (entry == NULL || entry->definition != definition) {
        continue;
      }

      if (dmx_parameter_set(dmx_num, i, header->pid, pd, size) != size) {
        return rdm_write_nack_reason(dmx_num, header, RDM_NR_HARDWARE_FAULT);
      }
    }
    return rdm_write_ack(dmx_num, header, NULL, NULL, 0);
  }
}


bool rdm_definition_set(dmx_port_t dmx_num, rdm_sub_device_t sub_device,
                        rdm_pid_t pid,
                        const rdm_parameter_definition_t *definition) {
  DMX_DRIVER_GUARD_OR_RETURN(dmx_num, false);
  assert(definition != NULL);
  assert(definition->pid_cc >= RDM_CC_DISC &&
         definition->pid_cc <= RDM_CC_GET_SET);
  assert((definition->ds >= RDM_DS_NOT_DEFINED &&
          definition->ds <= RDM_DS_SIGNED_DWORD) ||
         (definition->ds >= 0x80 && definition->ds <= 0xdf));
  assert(rdm_format_is_valid(definition->get.request.format) &&
         rdm_format_is_valid(definition->get.response.format));
  assert(rdm_format_is_valid(definition->set.request.format) &&
         rdm_format_is_valid(definition->set.response.format));
  assert(
      (definition->get.handler != NULL && (definition->pid_cc == RDM_CC_DISC ||
                                           definition->pid_cc == RDM_CC_GET)) ||
      (definition->set.handler != NULL && definition->pid_cc == RDM_CC_SET) ||
      (definition->get.handler != NULL && definition->set.handler != NULL &&
       definition->pid_cc == RDM_CC_GET_SET));
  if (definition->pdl_size > RDM_PD_SIZE_MAX) {
    return false;
  }
  assert(definition->units <= RDM_UNITS_BYTE ||
         (definition->units >= 0x80 && definition->units <= 0xff));
  assert(definition->prefix <= RDM_PREFIX_YOCTO ||
         (definition->prefix >= RDM_PREFIX_DECA &&
          definition->prefix <= RDM_PREFIX_YOTTA));

  dmx_parameter_t *entry = dmx_parameter_get_entry(dmx_num, sub_device, pid);
  if (entry == NULL) {
    return false;
  }

  entry->definition = definition;

  return true;
}

const rdm_parameter_definition_t *rdm_definition_get(
    dmx_port_t dmx_num, rdm_sub_device_t sub_device, rdm_pid_t pid) {
  assert(pid > 0);

  dmx_parameter_t *entry = dmx_parameter_get_entry(dmx_num, sub_device, pid);
  if (entry == NULL) {
    return NULL;
  }

  return entry->definition;
}

bool rdm_callback_set(dmx_port_t dmx_num, rdm_sub_device_t sub_device,
                      rdm_pid_t pid, rdm_callback_t callback, void *context) {
  DMX_DRIVER_GUARD_OR_RETURN(dmx_num, false);
  assert(pid > 0);

  dmx_parameter_t *entry = dmx_parameter_get_entry(dmx_num, sub_device, pid);
  if (entry == NULL) {
    return false;
  }

  entry->callback = callback;
  entry->context = context;

  return true;
}

bool rdm_subdevice_parameter_clone(dmx_port_t dmx_num, rdm_sub_device_t sub_device,
                                   rdm_pid_t pid) {
  DMX_DRIVER_GUARD_OR_RETURN(dmx_num, false);
  assert(dmx_num < DMX_NUM_MAX);
  assert(sub_device > RDM_SUB_DEVICE_ROOT && sub_device < RDM_SUB_DEVICE_MAX);
  assert(pid > 0);
  assert(dmx_driver_is_installed(dmx_num));

  // Get the root parameter
  dmx_parameter_t *root_entry = dmx_parameter_get_entry(dmx_num, RDM_SUB_DEVICE_ROOT, pid);
  if (root_entry == NULL) {
    return false;  // Parameter doesn't exist on root
  }

  // Check if the subdevice parameter already exists
  dmx_parameter_t *sub_entry = dmx_parameter_get_entry(dmx_num, sub_device, pid);
  if (sub_entry != NULL) {
    return true;  // Already exists, nothing to do
  }

  // dmx_parameter_add owns copies for dynamic and non-volatile values, while
  // STATIC data is borrowed. Convert STATIC to DYNAMIC so the clone is mutable
  // without aliasing the root. NULL has no data to copy. A staged NV source is
  // first copied as NV and restored to staged state below.
  int clone_type = root_entry->type;
  if (clone_type == DMX_PARAMETER_TYPE_STATIC) {
    clone_type = DMX_PARAMETER_TYPE_DYNAMIC;
  } else if (clone_type == DMX_PARAMETER_TYPE_NON_VOLATILE_STAGED) {
    clone_type = DMX_PARAMETER_TYPE_NON_VOLATILE;
  } else if (clone_type != DMX_PARAMETER_TYPE_NULL &&
             clone_type != DMX_PARAMETER_TYPE_DYNAMIC &&
             clone_type != DMX_PARAMETER_TYPE_NON_VOLATILE) {
    return false;
  }

  if (!dmx_parameter_add(dmx_num, sub_device, pid, clone_type,
                         root_entry->data, root_entry->size)) {
    return false;  // Failed to add parameter to subdevice
  }

  // Preserve staged NV state after creating the independent NV copy.
  dmx_parameter_t *created_entry =
      dmx_parameter_get_entry(dmx_num, sub_device, pid);
  if (created_entry == NULL) {
    return false;
  }
  if (root_entry->type == DMX_PARAMETER_TYPE_NON_VOLATILE_STAGED) {
    created_entry->type = DMX_PARAMETER_TYPE_NON_VOLATILE_STAGED;
    ++dmx_driver[dmx_num]->device.parameter_count.staged;
  }

  // Clone the definition and callback
  if (root_entry->definition != NULL) {
    if (!rdm_definition_set(dmx_num, sub_device, pid, root_entry->definition)) {
      return false;
    }
  }
  if (root_entry->callback != NULL) {
    if (!rdm_callback_set(dmx_num, sub_device, pid, root_entry->callback,
                          root_entry->context)) {
      return false;
    }
  }

  return true;
}

