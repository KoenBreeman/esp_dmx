#ifdef ESP_DMX_V51_PACKED
#include "rdm/v51/native_packed.h"
#endif
#include "include/rdm_info.h"

#include <string.h>
#ifdef ESP_DMX_V51_UNICODE
#include "rdm/v51/rdm_v51_wire.h"
#endif

#include "dmx/include/driver.h"
#include "dmx/include/service.h"
#include "rdm/include/driver.h"
#include "rdm/responder/include/utils.h"

static bool rdm_pid_is_reported(rdm_pid_t pid, bool sub_device) {
  switch (pid) {
    case RDM_PID_DISC_UNIQUE_BRANCH:
    case RDM_PID_DISC_MUTE:
    case RDM_PID_DISC_UN_MUTE:
    case RDM_PID_SUPPORTED_PARAMETERS:
    case RDM_PID_SUPPORTED_PARAMETERS_ENHANCED:
    case RDM_PID_DEVICE_INFO:
      return false;
    case RDM_PID_SOFTWARE_VERSION_LABEL:
    case RDM_PID_IDENTIFY_DEVICE:
    case RDM_PID_QUEUED_MESSAGE:
      return sub_device;
    case RDM_PID_DMX_START_ADDRESS:
    case RDM_PID_PARAMETER_DESCRIPTION:
      return false;
    default:
      return true;
  }
}

bool rdm_set_shared_subdevice_pid_range(dmx_port_t dmx_num, rdm_pid_t first,
                                        rdm_pid_t last) {
  if ((unsigned)dmx_num >= DMX_NUM_MAX) return false;
  DMX_DRIVER_GUARD_OR_RETURN(dmx_num, false);
  if ((first || last) &&
      (first < RDM_PID_MANUFACTURER_SPECIFIC_BEGIN ||
       last > RDM_PID_MANUFACTURER_SPECIFIC_END || first > last)) return false;
  dmx_driver_t *driver = dmx_driver[dmx_num];
  if (!xSemaphoreTakeRecursive(driver->mux, 0)) return false;
  const bool allowed = driver->rx_responder_snapshot == NULL;
  if (allowed && (driver->rdm.supported.shared_first != first ||
                  driver->rdm.supported.shared_last != last)) {
    driver->rdm.supported.shared_first = first;
    driver->rdm.supported.shared_last = last;
    driver->rdm.supported.next = 0;
    driver->rdm.supported.staged = false;
  }
  xSemaphoreGiveRecursive(driver->mux);
  return allowed;
}

/* Caller holds the port mutex. Shared mode scans the append-only root
 * registry for both views, while the request keeps its original address. */
static bool supported_visible(const dmx_driver_t *driver, rdm_pid_t pid,
                              bool sub_device) {
  if (!rdm_pid_is_reported(pid, sub_device)) return false;
  if (!driver->rdm.supported.shared_first) return true;
  const bool shared = pid >= driver->rdm.supported.shared_first &&
                      pid <= driver->rdm.supported.shared_last;
  return sub_device ? shared : !shared;
}

static size_t rdm_rhd_get_supported_parameters(
    dmx_port_t dmx_num, const rdm_parameter_definition_t *definition,
    const rdm_header_t *header, const dmx_rx_lease_t *lease) {
  (void)lease;
  // Dispatcher holds mux through handler, encoding and TX completion.
  dmx_driver_t *driver = dmx_driver[dmx_num];
  if (header->pdl != 0) {
    return rdm_write_nack_reason(dmx_num, header, RDM_NR_FORMAT_ERROR);
  }
  if (header->sub_device >= RDM_SUB_DEVICE_MAX) {
    return rdm_write_nack_reason(dmx_num, header, RDM_NR_SUB_DEVICE_OUT_OF_RANGE);
  }
  dmx_device_t *device = dmx_device_get(dmx_num, header->sub_device);
  if (device == NULL) {
    return rdm_write_nack_reason(dmx_num, header, RDM_NR_SUB_DEVICE_OUT_OF_RANGE);
  }

  const bool sub_device = header->sub_device != RDM_SUB_DEVICE_ROOT;
  const bool enhanced = header->pid == RDM_PID_SUPPORTED_PARAMETERS_ENHANCED;
  const dmx_device_t *root = &driver->device.root;
  uint8_t personality = 0;
  if (enhanced)
    dmx_parameter_copy(dmx_num, device->num, RDM_PID_DMX_PERSONALITY,
                       &personality, sizeof(personality));
  uint16_t pids[RDM_PD_SIZE_MAX / sizeof(uint16_t)];
  const size_t words = enhanced ? 2 : 1;
  size_t count = 0;
  size_t i = driver->rdm.supported.next;
  const size_t root_count = root->parameter_count;
  /* Retain the append-only root order and explicit shared prototype range.
   * Subdevice definitions contribute to a compact per-port union. */
  const bool append_union = sub_device || enhanced;
  const size_t limit = i != 0 ? driver->rdm.supported.limit :
      root_count + (append_union ? driver->rdm.supported.sub_count : 0);
  for (; i < limit; ++i) {
    rdm_pid_t pid;
    const dmx_parameter_t *root_entry = NULL;
    if (i < root_count) {
      root_entry = root->parameters[i];
      pid = root_entry->pid;
      const bool shared = driver->rdm.supported.shared_first &&
                          pid >= driver->rdm.supported.shared_first &&
                          pid <= driver->rdm.supported.shared_last;
      if (sub_device && !shared &&
          (!enhanced || (pid != RDM_PID_SUPPORTED_PARAMETERS &&
                         pid != RDM_PID_SUPPORTED_PARAMETERS_ENHANCED &&
                         pid != RDM_PID_DEVICE_INFO))) continue;
      if (!sub_device && shared && !enhanced) continue;
    } else {
      const rdm_sub_pid_t *item = &driver->rdm.supported.sub_pids[i - root_count];
      pid = item->pid;
      const bool shared = driver->rdm.supported.shared_first &&
                          pid >= driver->rdm.supported.shared_first &&
                          pid <= driver->rdm.supported.shared_last;
      const bool already_in_root = item->in_root;
      if ((shared && already_in_root) ||
          (!sub_device && enhanced && already_in_root)) continue;
    }
    if (enhanced) {
      if (pid == RDM_PID_DISC_UNIQUE_BRANCH || pid == RDM_PID_DISC_MUTE ||
          pid == RDM_PID_DISC_UN_MUTE) continue;
    } else if (!rdm_pid_is_reported(pid, sub_device)) continue;
    if (count + words > sizeof(pids) / sizeof(pids[0])) break;
    pids[count++] = pid;
    if (enhanced) {
      const dmx_parameter_t *entry =
          sub_device ? dmx_entry_locked(device, pid) : root_entry;
      const rdm_parameter_definition_t *def = entry ? entry->definition : NULL;
      if (!def && sub_device && root_entry &&
          (pid == RDM_PID_SUPPORTED_PARAMETERS ||
           pid == RDM_PID_SUPPORTED_PARAMETERS_ENHANCED ||
           pid == RDM_PID_DEVICE_INFO)) def = root_entry->definition;
      uint16_t flags = 0;
      if (!sub_device && driver->rdm.supported.shared_first &&
          pid >= driver->rdm.supported.shared_first &&
          pid <= driver->rdm.supported.shared_last) def = NULL;
      if (rdm_parameter_applies(def, personality)) {
        if (def->pid_cc == RDM_CC_GET || def->pid_cc == RDM_CC_GET_SET) flags |= 1;
        if (def->pid_cc == RDM_CC_SET || def->pid_cc == RDM_CC_GET_SET) flags |= 2;
#ifdef ESP_DMX_V51_PACKED
        flags |= rdm_v51_packed_flags_locked(driver, sub_device, pid);
#endif
      }
      if (!sub_device && root->next) {
        const size_t j = rdm_sub_pid_lower_bound(driver, pid);
        if ((j < driver->rdm.supported.sub_count &&
             driver->rdm.supported.sub_pids[j].pid == pid) ||
            pid == RDM_PID_DEVICE_INFO) flags |= 0x40;
      }
      pids[count++] = flags;
    }
  }

  const bool more = i < limit;
  const size_t pdl = count * sizeof(pids[0]);
  if (enhanced && !pdl) return 0;
  const size_t written = more
      ? rdm_write_ack_overflow(dmx_num, header, definition->get.response.format,
                               pids, pdl)
      : rdm_write_ack(dmx_num, header, definition->get.response.format, pids, pdl);
  if (written == pdl + 26) {
    driver->rdm.supported.staged_next = more ? i : 0;
    driver->rdm.supported.staged_limit = limit;
    driver->rdm.supported.staged = true;
  }
  return written == pdl + 26 ? written : 0;
}

static size_t rdm_rhd_get_parameter_description(
    dmx_port_t dmx_num, const rdm_parameter_definition_t *definition,
    const rdm_header_t *header, const dmx_rx_lease_t *lease) {
  // This request may only be sent to the root device
  if (header->sub_device != RDM_SUB_DEVICE_ROOT) {
    return rdm_write_nack_reason(dmx_num, header,
                                 RDM_NR_SUB_DEVICE_OUT_OF_RANGE);
  }

  // Read the request data
  uint16_t pid;
  if (header->pdl != sizeof(pid) ||
      !rdm_read_pd_with_lease(dmx_num, lease, definition->get.request.format, &pid,
                   sizeof(pid))) {
    return rdm_write_nack_reason(dmx_num, header, RDM_NR_FORMAT_ERROR);
  }

  // Ensure the request PID is within bounds
  if (pid < definition->min_value || pid > definition->max_value) {
    return rdm_write_nack_reason(dmx_num, header, RDM_NR_DATA_OUT_OF_RANGE);
  }

  // Ensure the request PID is known
  const rdm_parameter_definition_t *requested_definition =
      rdm_definition_get(dmx_num, header->sub_device, pid);
  if (requested_definition == NULL) {
    /* Subdevice-only manufacturer parameters are visible in the union. */
    dmx_driver_t *driver = dmx_driver[dmx_num];
    for (dmx_device_t *device = driver->device.root.next;
         device && !requested_definition; device = device->next) {
      for (size_t i = 0; i < device->parameter_count; ++i) {
        if (device->parameters[i]->pid == pid) {
          requested_definition = device->parameters[i]->definition;
          break;
        }
      }
    }
  }
  if (requested_definition == NULL) {
    // Don't return RDM_NR_UNKNOWN_PID because it has a different meaning
    return rdm_write_nack_reason(dmx_num, header, RDM_NR_DATA_OUT_OF_RANGE);
  }

  rdm_parameter_description_t pd = {0};
  pd.pid = pid;
  pd.pdl_size = requested_definition->pdl_size;
  pd.data_type = requested_definition->ds;
  pd.cc = requested_definition->pid_cc;
  pd.unit = requested_definition->units;
  pd.prefix = requested_definition->prefix;
  pd.min_value = requested_definition->min_value;
  pd.max_value = requested_definition->max_value;
  pd.default_value = requested_definition->default_value;
#ifdef ESP_DMX_V51_UNICODE
  if (requested_definition->description &&
      strnlen(requested_definition->description,RDM_ASCII_SIZE_MAX)>32)
    return rdm_write_nack_reason(dmx_num,header,RDM_NR_FORMAT_ERROR);
#endif
#ifdef ESP_DMX_V51_UNICODE
  if (requested_definition->description &&
      !rdm_v51_label_store(pd.description, requested_definition->description,
                          strnlen(requested_definition->description, RDM_ASCII_SIZE_MAX)))
    return rdm_write_nack_reason(dmx_num, header, RDM_NR_FORMAT_ERROR);
#else
  if (requested_definition->description)
    strncpy(pd.description, requested_definition->description, RDM_ASCII_SIZE_MAX - 1);
#endif

  return rdm_write_ack(dmx_num, header, definition->get.response.format, &pd,
                       sizeof(pd));
}

static bool register_supported(dmx_port_t dmx_num, rdm_pid_t pid,
                               rdm_callback_t cb, void *context) {
  DMX_DRIVER_GUARD_OR_RETURN(dmx_num, false);
  DMX_CHECK(dmx_num < DMX_NUM_MAX, false, "dmx_num error");
  DMX_CHECK(dmx_driver_is_accessible(dmx_num), false, "driver is not installed");


  // Add the parameter as NULL static
  if (!dmx_parameter_add(dmx_num, RDM_SUB_DEVICE_ROOT, pid,
                         DMX_PARAMETER_TYPE_STATIC, NULL, 0)) {
    return false;
  }

  // Define the parameter
  static const rdm_parameter_definition_t definition = {
      .pid_cc = RDM_CC_GET,
      .ds = RDM_DS_UNSIGNED_WORD,
      .get = {.handler = rdm_rhd_get_supported_parameters,
              .request.format = NULL,
              .response.format = "w"},
      .set = {.handler = NULL, .request.format = NULL, .response.format = NULL},
      .pdl_size = 0,
      .max_value = 0,
      .min_value = 0,
      .units = RDM_UNITS_NONE,
      .prefix = RDM_PREFIX_NONE,
      .description = NULL};
  rdm_definition_set(dmx_num, RDM_SUB_DEVICE_ROOT, pid, &definition);

  return rdm_callback_set(dmx_num, RDM_SUB_DEVICE_ROOT, pid, cb, context);
}

bool rdm_register_supported_parameters(dmx_port_t dmx_num, rdm_callback_t cb,
                                       void *context) {
  DMX_DRIVER_GUARD_OR_RETURN(dmx_num, false);
  dmx_driver_t *driver = dmx_driver[dmx_num];
  if (!xSemaphoreTakeRecursive(driver->mux, portMAX_DELAY)) return false;
  const bool had_classic =
      dmx_parameter_exists(dmx_num, RDM_SUB_DEVICE_ROOT, RDM_PID_SUPPORTED_PARAMETERS);
  bool ok = register_supported(dmx_num, RDM_PID_SUPPORTED_PARAMETERS, cb, context);
  if (ok && !register_supported(dmx_num, RDM_PID_SUPPORTED_PARAMETERS_ENHANCED,
                                 NULL, NULL)) {
    if (!had_classic)
      dmx_parameter_discard_last_root_locked(driver, RDM_PID_SUPPORTED_PARAMETERS);
    ok = false;
  }
  xSemaphoreGiveRecursive(driver->mux);
  return ok;
}

size_t rdm_get_supported_parameters(dmx_port_t dmx_num, uint16_t *pids,
                                    size_t size) {
  DMX_DRIVER_GUARD_OR_RETURN(dmx_num, 0);
  DMX_CHECK(dmx_num < DMX_NUM_MAX, false, "dmx_num error");
  DMX_CHECK(dmx_driver_is_installed(dmx_num), false, "driver is not installed");

  dmx_driver_t *driver = dmx_driver[dmx_num];
  if (!xSemaphoreTakeRecursive(driver->mux, portMAX_DELAY)) return 0;
  const dmx_device_t *device = &driver->device.root;
  size_t count = 0;
  const size_t capacity = pids == NULL ? 0 : size / sizeof(*pids);
  for (size_t i = 0; i < device->parameter_count; ++i) {
    const rdm_pid_t pid = device->parameters[i]->pid;
    if (!supported_visible(driver, pid, false)) continue;
    if (count < capacity) pids[count] = pid;
    ++count;
  }
  xSemaphoreGiveRecursive(driver->mux);
  // Return required bytes, even if the caller supplied a smaller buffer.
  return count * sizeof(uint16_t);
}

bool rdm_register_parameter_description(dmx_port_t dmx_num, rdm_callback_t cb,
                                        void *context) {
  DMX_DRIVER_GUARD_OR_RETURN(dmx_num, false);
  DMX_CHECK(dmx_num < DMX_NUM_MAX, false, "dmx_num error");
  DMX_CHECK(dmx_driver_is_accessible(dmx_num), false, "driver is not installed");

  const rdm_pid_t pid = RDM_PID_PARAMETER_DESCRIPTION;

  // Add the parameter as NULL static
  if (!dmx_parameter_add(dmx_num, RDM_SUB_DEVICE_ROOT, pid,
                         DMX_PARAMETER_TYPE_STATIC, NULL, 0)) {
    return false;
  }

  // Define the parameter
  static const rdm_parameter_definition_t definition = {
      .pid_cc = RDM_CC_GET,
      .ds = RDM_DS_ASCII,
      .get = {.handler = rdm_rhd_get_parameter_description,
              .request.format = "w$",
              .response.format = "wbbbx00bbddda"},
      .set = {.handler = NULL, .request.format = NULL, .response.format = NULL},
      .pdl_size = sizeof(uint16_t),
      .max_value = RDM_PID_MANUFACTURER_SPECIFIC_END,
      .min_value = RDM_PID_MANUFACTURER_SPECIFIC_BEGIN,
      .units = RDM_UNITS_NONE,
      .prefix = RDM_PREFIX_NONE,
      .description = NULL};
  rdm_definition_set(dmx_num, RDM_SUB_DEVICE_ROOT, pid, &definition);

  return rdm_callback_set(dmx_num, RDM_SUB_DEVICE_ROOT, pid, cb, context);
}

size_t rdm_get_parameter_description(dmx_port_t dmx_num, rdm_pid_t pid,
                                     rdm_parameter_description_t *parameter) {
  DMX_DRIVER_GUARD_OR_RETURN(dmx_num, 0);
  DMX_CHECK(dmx_num < DMX_NUM_MAX, false, "dmx_num error");
  DMX_CHECK(!(pid < RDM_PID_MANUFACTURER_SPECIFIC_BEGIN ||
              pid > RDM_PID_MANUFACTURER_SPECIFIC_END),
            false, "pid error");
  DMX_CHECK(parameter != NULL, false, "parameter is null");
  DMX_CHECK(dmx_driver_is_installed(dmx_num), false, "driver is not installed");

  dmx_driver_t *driver = dmx_driver[dmx_num];
  if (!xSemaphoreTakeRecursive(driver->mux, portMAX_DELAY)) return 0;
  size_t result = 0;

  // Ensure the request PID is known
  const rdm_parameter_definition_t *requested_definition =
      rdm_definition_get(dmx_num, RDM_SUB_DEVICE_ROOT, pid);
  if (requested_definition == NULL) {
    goto done;
  }

  // Copy the parameter
  parameter->pid = pid;
  parameter->pdl_size = requested_definition->pdl_size;
  parameter->data_type = requested_definition->ds;
  parameter->cc = requested_definition->pid_cc;
  parameter->unit = requested_definition->units;
  parameter->prefix = requested_definition->prefix;
  parameter->min_value = requested_definition->min_value;
  parameter->max_value = requested_definition->max_value;
  parameter->default_value = requested_definition->default_value;
  memset(parameter->description, 0,
         sizeof(parameter->description));
  if (requested_definition->description != NULL) {
    strncpy(parameter->description, requested_definition->description,
            RDM_ASCII_SIZE_MAX);
  }

  result = sizeof(rdm_parameter_description_t);

done:
  xSemaphoreGiveRecursive(driver->mux);
  return result;
}

#ifdef ESP_DMX_V51_PML
#include "rdm/v51/pml_native.inc"
#endif

#ifdef ESP_DMX_V51_SESSION
#include "rdm/v51/capability_native.inc"
#endif

#ifdef ESP_DMX_V51_TAGS
#include "rdm/v51/tags_native.inc"
#endif

#ifdef ESP_DMX_V51_NSC
#include "rdm/v51/nsc_native.inc"
#endif

#ifdef ESP_DMX_V51_DESCRIPTIONS
#include "rdm/v51/descriptions_native.inc"
#endif

#ifdef ESP_DMX_V51_DIMMER_BACKEND
#include "rdm/v51/dimmer_native.inc"
#endif
