#include "include/utils.h"

#include <stdlib.h>
#include <string.h>

#include "dmx/include/driver.h"
#include "dmx/include/service.h"
#include "rdm/include/uid.h"
#include "rdm/v51/native_controls.h"
#ifdef ESP_DMX_V51_UNICODE
#include "rdm/v51/rdm_v51_wire.h"
bool rdm_v51_label_request_valid(dmx_port_t port,const rdm_header_t *h,const dmx_rx_lease_t *lease){
  uint8_t pd[32];size_t visible;
  if(h->pdl>sizeof(pd)|| (h->pdl&&rdm_read_pd_with_lease(port,lease,"b",pd,h->pdl)!=h->pdl))return false;
  return rdm_v51_text_valid(pd,h->pdl,(h->message_count&1u)!=0,true,&visible);
}
#endif
#ifdef ESP_DMX_V51_SENSOR_SUBSCRIBE
#include "rdm/v51/native_sensor.h"
#endif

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

#ifdef ESP_DMX_V51_UNICODE
  uint8_t encoded_label[231];
  size_t prefix,limit;
  if(header->cc==RDM_CC_GET_COMMAND&&rdm_v51_label_layout(header->pid,&prefix,&limit)){
    /* The legacy encoder's a token caps strings at 32 bytes. Reject
     * oversize or truncated Unicode before publishing any response. */
    size_t exact=SIZE_MAX;
    if(format&&strpbrk(format,"aA")&&pdl){
      if(pdl<prefix||!pd)return rdm_write_nack_reason(dmx_num,header,RDM_NR_FORMAT_ERROR);
      size_t visible=strnlen((const char *)pd+prefix,pdl-prefix);
      if(visible>limit)return rdm_write_nack_reason(dmx_num,header,RDM_NR_FORMAT_ERROR);
      exact=prefix+visible;
    }
    size_t n=rdm_v51_encode_label(encoded_label,format,pd,pdl);
    if(response_type!=RDM_RESPONSE_TYPE_ACK||n==SIZE_MAX||(exact!=SIZE_MAX&&n!=exact)||
        !rdm_v51_label_response(header->pid,encoded_label,n,(header->message_count&1u)!=0))
      return rdm_write_nack_reason(dmx_num,header,RDM_NR_FORMAT_ERROR);
    pdl=n;pd=n?encoded_label:NULL;format=n?"b":NULL;
  }
#endif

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
  if (header->sub_device == RDM_SUB_DEVICE_ALL) {
    return rdm_write_nack_reason(dmx_num, header,
        header->cc == RDM_CC_GET_COMMAND ? RDM_NR_SUB_DEVICE_OUT_OF_RANGE :
                                          RDM_NR_ALL_CALL_SET_FAIL);
  }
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

  if (header->cc == RDM_CC_GET_COMMAND) {
    // Pin borrowed data through encoding even for direct calls outside dispatch.
    dmx_driver_t *driver = dmx_driver[dmx_num];
    if (!xSemaphoreTakeRecursive(driver->mux, 0)) return 0;
    const dmx_parameter_t *entry =
        dmx_entry_locked(dmx_device_find(driver, header->sub_device), header->pid);
    const size_t written = entry
        ? rdm_write_ack(dmx_num, header, definition->get.response.format,
                        entry->data, entry->size)
        : rdm_write_nack_reason(dmx_num, header, RDM_NR_SUB_DEVICE_OUT_OF_RANGE);
    xSemaphoreGiveRecursive(driver->mux);
    return written;
  } else {
    if (!dmx_parameter_exists(dmx_num, header->sub_device, header->pid)) {
      return rdm_write_nack_reason(dmx_num, header, RDM_NR_SUB_DEVICE_OUT_OF_RANGE);
    }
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

}

static bool all_value_in_range(const rdm_parameter_definition_t *def,
                               const uint8_t *value, size_t size) {
  if (def->min_value == 0 && def->max_value == 0) return true;
  size_t width;
  bool signed_value;
  switch (def->ds) {
    case RDM_DS_UNSIGNED_BYTE:
    case RDM_DS_SIGNED_BYTE:
      width = 1;
      signed_value = def->ds == RDM_DS_SIGNED_BYTE;
      break;
    case RDM_DS_UNSIGNED_WORD:
    case RDM_DS_SIGNED_WORD:
      width = 2;
      signed_value = def->ds == RDM_DS_SIGNED_WORD;
      break;
    case RDM_DS_UNSIGNED_DWORD:
    case RDM_DS_SIGNED_DWORD:
      width = 4;
      signed_value = def->ds == RDM_DS_SIGNED_DWORD;
      break;
    default:
      return true;
  }
  if (size % width) return false;
  const int64_t minimum = signed_value ? (int64_t)(int32_t)def->min_value : def->min_value;
  const int64_t maximum = signed_value ? (int64_t)(int32_t)def->max_value : def->max_value;
  for (size_t i = 0; i < size; i += width) {
    uint32_t item;
    if (width == 1) {
      item = value[i];
    } else if (width == 2) {
      uint16_t word;
      memcpy(&word, &value[i], sizeof(word));
      item = word;
    } else {
      memcpy(&item, &value[i], sizeof(item));
    }
    const int64_t n = signed_value ?
        (width == 1 ? (int8_t)item : width == 2 ? (int16_t)item : (int32_t)item) :
        (int64_t)item;
    if (n < minimum || n > maximum) return false;
  }
  return true;
}

static dmx_parameter_t *find_participant(dmx_device_t *device, rdm_pid_t pid) {
  for (size_t i = 0; i < device->parameter_count; ++i) {
    if (device->parameters[i]->pid == pid) return device->parameters[i];
  }
  return NULL;
}

#if defined(ESP_DMX_V51_PACKED) || defined(ESP_DMX_V51_CHANNEL) || defined(ESP_DMX_V51_DIAGNOSTICS) || defined(ESP_DMX_V51_CONTROLS)
/* Common owned-entry commit; no callbacks or NVS I/O. */
static inline void rdm_commit_owned_under_spin(dmx_driver_t *driver,
    dmx_parameter_t *entry, const void *value, size_t size) {
  memcpy(entry->data, value, size);
  if (entry->type == DMX_PARAMETER_TYPE_NON_VOLATILE) {
    entry->type = DMX_PARAMETER_TYPE_NON_VOLATILE_STAGED;
    ++driver->device.parameter_count.staged;
  }
}
static inline void rdm_commit_owned_locked(dmx_port_t port, dmx_driver_t *driver,
    dmx_parameter_t *entry, const void *value, size_t size) {
  taskENTER_CRITICAL(DMX_SPINLOCK(port));
  rdm_commit_owned_under_spin(driver, entry, value, size);
  taskEXIT_CRITICAL(DMX_SPINLOCK(port));
}
#endif

size_t rdm_set_all_locked(dmx_port_t port, dmx_driver_t *driver,
                          const rdm_header_t *header,
                          const dmx_rx_lease_t *lease, bool answerless) {
  dmx_device_t *first = driver->device.root.next;
  if (first == NULL || header->cc != RDM_CC_SET_COMMAND) {
    return rdm_write_nack_reason(port, header, RDM_NR_SUB_DEVICE_OUT_OF_RANGE);
  }

  const bool sensor = header->pid == RDM_PID_SENSOR_VALUE ||
                      header->pid == RDM_PID_RECORD_SENSORS;
  dmx_parameter_t *initial = find_participant(first, header->pid);
  if (sensor && !initial) {
    for (dmx_device_t *device = first->next; device && !initial; device = device->next)
      initial = find_participant(device, header->pid);
  }
  const rdm_parameter_definition_t *def = initial ? initial->definition : NULL;
  if (def == NULL || (def->pid_cc != RDM_CC_GET_SET && def->pid_cc != RDM_CC_SET) ||
      (def->set.handler != rdm_simple_response_handler && !def->validate_all) ||
      (def->set.response.format != NULL && header->pid != RDM_PID_SENSOR_VALUE) ||
      def->set.request.format == NULL || (def->apply_all && !def->validate_all)) {
    return rdm_write_nack_reason(port, header, RDM_NR_ALL_CALL_SET_FAIL);
  }

  const bool language = header->pid == RDM_PID_LANGUAGE;
  const char *format = language ? "bb" : def->set.request.format;
  uint8_t value[RDM_PD_SIZE_MAX];
  const size_t size = read_simple_set(port, lease, format, value, header->pdl);
  if (!size || header->pdl > def->pdl_size ||
      (strcmp(format, "b$") == 0 && header->pdl != 1) ||
      (strcmp(format, "w$") == 0 && header->pdl != 2) ||
      (strcmp(format, "d$") == 0 && header->pdl != 4) ||
      (language && header->pdl != 2)) {
    return rdm_write_nack_reason(port, header, RDM_NR_FORMAT_ERROR);
  }

  /* LANGUAGE is stored as a terminated pair. Resolve the reset sentinel
   * once, and keep embedded zeros invalid. */
  size_t write_size = size;
  if (language) {
    if (!value[0] && !value[1]) {
      memcpy(value, driver->device.default_language, 2);
    }
    value[2] = 0;
    write_size = 3;
  }

  if (!all_value_in_range(def, value, write_size))
    return rdm_write_nack_reason(port, header, RDM_NR_ALL_CALL_SET_FAIL);

  driver->device.preparing_set_all = true;
  rdm_nr_t failure = 0;
  for (dmx_device_t *device = first; device; device = device->next) {
    const dmx_parameter_t *entry = find_participant(device, header->pid);
    /* E1.20 sensor ALL applies to implementing sub-devices. */
    if (sensor && !entry) continue;
    const dmx_parameter_t *mode = def->personalities ?
        find_participant(device, RDM_PID_DMX_PERSONALITY) : NULL;
    const uint8_t personality = mode && mode->data && mode->size ?
        *(const uint8_t *)mode->data : 0;
    if (!entry || entry->definition != def ||
        !rdm_parameter_applies(def, personality) ||
        (!def->apply_all &&
         (!entry->data || entry->size < write_size ||
          (entry->type != DMX_PARAMETER_TYPE_DYNAMIC &&
           entry->type != DMX_PARAMETER_TYPE_NON_VOLATILE &&
           entry->type != DMX_PARAMETER_TYPE_NON_VOLATILE_STAGED)))) {
      failure = RDM_NR_ALL_CALL_SET_FAIL;
      break;
    }
    if (def->validate_all) {
      const rdm_nr_t result = def->validate_all(port, device->num, value, write_size);
      if (result != 0) {
        failure = sensor ? result : RDM_NR_ALL_CALL_SET_FAIL;
#ifdef ESP_DMX_V51_SENSOR_SUBSCRIBE
        if (header->pid == 0x0034u) failure = result;
#endif
        break;
      }
    }
  }

  size_t packet_size = 0;
  if (!failure && !answerless) {
    if (header->pid == RDM_PID_SENSOR_VALUE) {
      const rdm_sensor_value_t reply = {.sensor_num = value[0]};
      packet_size = rdm_write_ack(port, header, "bwwww$", &reply, sizeof(reply));
      if (packet_size != 26 + sizeof(reply)) failure = RDM_NR_ALL_CALL_SET_FAIL;
    } else {
      packet_size = rdm_write_ack(port, header, NULL, NULL, 0);
      if (packet_size != 26) failure = RDM_NR_ALL_CALL_SET_FAIL;
    }
  }

  bool current = answerless;
  if (!answerless && !failure) {
    taskENTER_CRITICAL(DMX_SPINLOCK(port));
    current = dmx_rdm_request_is_current_locked(driver, lease);
    taskEXIT_CRITICAL(DMX_SPINLOCK(port));
    current = current && dmx_rdm_request_is_recent(lease);
  }

  if (!failure && current) {
    /* Only these prevalidated owned entries can participate. No handler,
     * allocation, queue operation or flash write can fail mid-commit. */
    for (dmx_device_t *device = first; device; device = device->next) {
      dmx_parameter_t *entry = find_participant(device, header->pid);
      if (sensor && !entry) continue;
      if (def->apply_all) {
        def->apply_all(port, device->num, value, write_size);
        continue;
      }
#if defined(ESP_DMX_V51_PACKED) || defined(ESP_DMX_V51_CHANNEL)
      rdm_commit_owned_locked(port, driver, entry, value, write_size);
#else
      taskENTER_CRITICAL(DMX_SPINLOCK(port));
      memcpy(entry->data, value, write_size);
      if (entry->type == DMX_PARAMETER_TYPE_NON_VOLATILE) {
        entry->type = DMX_PARAMETER_TYPE_NON_VOLATILE_STAGED;
        ++driver->device.parameter_count.staged;
      }
      taskEXIT_CRITICAL(DMX_SPINLOCK(port));
#endif
    }
    ++driver->device.value_generation;
    if (header->pid == RDM_PID_DMX_PERSONALITY) {
      driver->rdm.supported.next = 0;
      driver->rdm.supported.staged = false;
    }
  }
  driver->device.preparing_set_all = false;
  if (failure) return rdm_write_nack_reason(port, header, failure);
  return current ? packet_size : 0;
}


// Caller holds the driver mutex.
static bool rdm_sub_pid_reserve_locked(dmx_driver_t *driver,
                                       rdm_pid_t pid) {
  const size_t count = driver->rdm.supported.sub_count;
  const size_t i = rdm_sub_pid_lower_bound(driver, pid);
  if (i < count && driver->rdm.supported.sub_pids[i].pid == pid)
    return true;
  if (count < driver->rdm.supported.sub_capacity)
    return true;

  const size_t capacity = count ? count * 2 : 8;
  rdm_sub_pid_t *pids = realloc(driver->rdm.supported.sub_pids,
                                capacity * sizeof(*pids));
  if (!pids) return false;

  driver->rdm.supported.sub_pids = pids;
  driver->rdm.supported.sub_capacity = capacity;
  return true;
}

#if defined(ESP_DMX_V51_SENSOR_SUBSCRIBE) || defined(ESP_DMX_V51_STATUS) || defined(ESP_DMX_V51_PML) || defined(ESP_DMX_V51_PACKED)
/* Explicit opt-in; caller already owns mux and driver lifetime. */
bool rdm_v51_reserve_sub_pid_locked(dmx_driver_t *driver,rdm_pid_t pid) {
  return rdm_sub_pid_reserve_locked(driver,pid);
}
#endif

bool rdm_definition_set(dmx_port_t dmx_num, rdm_sub_device_t sub_device,
                        rdm_pid_t pid,
                        const rdm_parameter_definition_t *definition) {
  DMX_DRIVER_GUARD_OR_RETURN(dmx_num, false);
  assert(definition != NULL);
  assert(definition->pid_cc >= RDM_CC_DISC &&
         definition->pid_cc <= RDM_CC_GET_SET);
  assert((definition->ds >= RDM_DS_NOT_DEFINED &&
          definition->ds <= RDM_DS_SIGNED_DWORD) ||
#ifdef ESP_DMX_V51_DESCRIPTIONS
         definition->ds == RDM_DS_ENUMERATION ||
#endif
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

  dmx_driver_t *driver = dmx_driver[dmx_num];
  if (!xSemaphoreTakeRecursive(driver->mux, portMAX_DELAY)) return false;
  if (driver->device.preparing_set_all) {
    xSemaphoreGiveRecursive(driver->mux);
    return false;
  }
  dmx_parameter_t *entry = dmx_parameter_get_entry(dmx_num, sub_device, pid);
  if (entry == NULL
#ifdef ESP_DMX_V51_CONTROLS
      || (pid == RDM_PID_IDENTIFY_DEVICE && rdm_v51_identify_owned_locked(entry))
#endif
  ) {
    xSemaphoreGiveRecursive(driver->mux);
    return false;
  }

  if (sub_device != RDM_SUB_DEVICE_ROOT && entry->definition == NULL) {
    const size_t i = rdm_sub_pid_lower_bound(driver, pid);
    const size_t count = driver->rdm.supported.sub_count;
    if (i == count || driver->rdm.supported.sub_pids[i].pid != pid) {
      if (!rdm_sub_pid_reserve_locked(driver, pid)) {
        xSemaphoreGiveRecursive(driver->mux);
        return false;
      }
      rdm_sub_pid_t *pids = driver->rdm.supported.sub_pids;
      memmove(&pids[i + 1], &pids[i], (count - i) * sizeof(*pids));
      pids[i] = (rdm_sub_pid_t){
          .pid = pid, .in_root = dmx_entry_locked(&driver->device.root, pid) != NULL};
      ++driver->rdm.supported.sub_count;
    }
    ++driver->rdm.supported.sub_pids[i].devices;
  }
  if (entry->definition != definition &&
      (sub_device != RDM_SUB_DEVICE_ROOT ||
       driver->rdm.supported.pid == RDM_PID_SUPPORTED_PARAMETERS_ENHANCED)) {
    driver->rdm.supported.next = 0;
    driver->rdm.supported.staged = false;
  }
  entry->definition = definition;

  xSemaphoreGiveRecursive(driver->mux);
  return true;
}

const rdm_parameter_definition_t *rdm_definition_get(
    dmx_port_t dmx_num, rdm_sub_device_t sub_device, rdm_pid_t pid) {
  DMX_DRIVER_GUARD_OR_RETURN(dmx_num, NULL);
  assert(dmx_num < DMX_NUM_MAX);
  assert(sub_device < RDM_SUB_DEVICE_MAX);
  assert(pid > 0);
  assert(dmx_driver_is_accessible(dmx_num));

  dmx_driver_t *driver = dmx_driver[dmx_num];
  if (!xSemaphoreTakeRecursive(driver->mux, portMAX_DELAY)) return NULL;

  dmx_parameter_t *entry = dmx_entry_locked(dmx_device_find(driver, sub_device), pid);
  const rdm_parameter_definition_t *definition =
      entry != NULL ? entry->definition : NULL;

  xSemaphoreGiveRecursive(driver->mux);
  return definition;
}

bool rdm_callback_set(dmx_port_t dmx_num, rdm_sub_device_t sub_device,
                      rdm_pid_t pid, rdm_callback_t callback, void *context) {
  DMX_DRIVER_GUARD_OR_RETURN(dmx_num, false);
  assert(dmx_num < DMX_NUM_MAX);
  assert(sub_device < RDM_SUB_DEVICE_MAX);
  assert(pid > 0);
  assert(dmx_driver_is_accessible(dmx_num));

  dmx_driver_t *driver = dmx_driver[dmx_num];
  if (!xSemaphoreTakeRecursive(driver->mux, portMAX_DELAY)) return false;
  if (driver->device.preparing_set_all) {
    xSemaphoreGiveRecursive(driver->mux);
    return false;
  }
  dmx_parameter_t *entry = dmx_entry_locked(dmx_device_find(driver, sub_device), pid);
  if (entry == NULL
#ifdef ESP_DMX_V51_CONTROLS
      || (pid == RDM_PID_IDENTIFY_DEVICE && rdm_v51_identify_owned_locked(entry))
#endif
  ) {
    xSemaphoreGiveRecursive(driver->mux);
    return false;
  }

  entry->callback = callback;
  entry->context = context;

  xSemaphoreGiveRecursive(driver->mux);
  return true;
}

bool rdm_subdevice_parameter_clone(dmx_port_t dmx_num, rdm_sub_device_t sub_device,
                                   rdm_pid_t pid) {
  DMX_DRIVER_GUARD_OR_RETURN(dmx_num, false);
  assert(dmx_num < DMX_NUM_MAX);
  assert(sub_device > RDM_SUB_DEVICE_ROOT && sub_device < RDM_SUB_DEVICE_MAX);
  assert(pid > 0);
  assert(dmx_driver_is_installed(dmx_num));

  dmx_driver_t *driver = dmx_driver[dmx_num];
  if (!xSemaphoreTakeRecursive(driver->mux, portMAX_DELAY)) return false;
  bool success = false;

  // An explicitly implemented subdevice PID does not require a root prototype.
  dmx_parameter_t *sub_entry = dmx_entry_locked(dmx_device_find(driver, sub_device), pid);
  if (sub_entry != NULL) {
    success = true;
    goto done;
  }
  dmx_parameter_t *root_entry = dmx_entry_locked(&driver->device.root, pid);
  if (root_entry == NULL
#ifdef ESP_DMX_V51_CONTROLS
      || (pid == RDM_PID_IDENTIFY_DEVICE && rdm_v51_identify_owned_locked(root_entry))
#endif
  ) {
    goto done;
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
    goto done;
  }

  // Reserve index storage before publishing the cloned parameter.
  if (driver->device.preparing_set_all ||
      (root_entry->definition != NULL &&
       (root_entry->definition->pdl_size > RDM_PD_SIZE_MAX ||
        !rdm_sub_pid_reserve_locked(driver, pid)))) {
    goto done;
  }

  if (!dmx_parameter_add(dmx_num, sub_device, pid, clone_type,
                         root_entry->data, root_entry->size)) {
    goto done;  // Failed to add parameter to subdevice
  }

  // Preserve staged NV state after creating the independent NV copy.
  dmx_parameter_t *created_entry =
      dmx_entry_locked(dmx_device_find(driver, sub_device), pid);
  if (created_entry == NULL) {
    goto done;
  }
  if (root_entry->type == DMX_PARAMETER_TYPE_NON_VOLATILE_STAGED) {
    created_entry->type = DMX_PARAMETER_TYPE_NON_VOLATILE_STAGED;
    ++dmx_driver[dmx_num]->device.parameter_count.staged;
  }

  // Clone the definition and callback
  if (root_entry->definition != NULL) {
    if (!rdm_definition_set(dmx_num, sub_device, pid, root_entry->definition)) {
      goto done;
    }
  }
  created_entry->callback = root_entry->callback;
  created_entry->context = root_entry->context;

  success = true;
done:
  xSemaphoreGiveRecursive(driver->mux);
  return success;
}

#ifdef ESP_DMX_V51_PACKED
#include "rdm/v51/packed_native.inc"
#endif

#ifdef ESP_DMX_V51_CHANNEL
#include "rdm/v51/channel_native.inc"
#endif

#ifdef ESP_DMX_V51_DIAGNOSTICS
#include "rdm/v51/diagnostics_native.inc"
#endif

#ifdef ESP_DMX_V51_CONTROLS
#include "rdm/v51/controls_native.inc"
#endif

#ifdef ESP_DMX_V52_NETWORK
#include "rdm/v52/network_native.inc"
#endif

#ifdef ESP_DMX_V54_NATIVE_INVENTORY
#include "rdm/v54/inventory_native.inc"
#endif

#ifdef ESP_DMX_V54_NATIVE_PROPERTIES
#include "rdm/v54/properties_native.inc"
#endif

#ifdef ESP_DMX_V54_NATIVE_POLICY
#include "rdm/v54/policy_native.inc"
#endif
