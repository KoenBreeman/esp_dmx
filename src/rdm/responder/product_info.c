#include "include/product_info.h"

#include <string.h>
#ifdef ESP_DMX_V51_UNICODE
#include "rdm/v51/rdm_v51_wire.h"
#endif

#include "dmx/hal/include/nvs.h"
#include "dmx/include/device.h"
#include "dmx/include/driver.h"
#include "dmx/include/service.h"
#include "rdm/responder/include/utils.h"

/** @brief Product information used in the RDM_PID_DEVICE_INFO parameter. All
 * other fields in RDM_PID_DEVICE_INFO can be computed at call-time.
 */
struct rdm_product_info_t {
  uint16_t model_id;  // The model ID of the device. Unique per manufacturer.
  uint16_t product_category;     // Enumerated in rdm_product_category_t.
  uint32_t software_version_id;  // The unique software verion id of the device.
};

static size_t get_device_info_locked(dmx_port_t port, rdm_sub_device_t sd,
                                     rdm_device_info_t *info);

static size_t rdm_rhd_get_device_info(dmx_port_t dmx_num,
                                      const rdm_parameter_definition_t *def,
                                      const rdm_header_t *header,
                                      const dmx_rx_lease_t *lease) {
  (void)lease;  /* Not used for GET_COMMAND responses */
  if (header->pdl != 0) {
    return rdm_write_nack_reason(dmx_num, header, RDM_NR_FORMAT_ERROR);
  }
  rdm_device_info_t device_info;
  size_t pdl = get_device_info_locked(dmx_num, header->sub_device, &device_info);
  if (pdl != sizeof(device_info)) {
    return rdm_write_nack_reason(dmx_num, header, RDM_NR_HARDWARE_FAULT);
  }

  const char *format = def->get.response.format;
  return rdm_write_ack(dmx_num, header, format, &device_info, pdl);
}

static bool language_code_is_valid(const char *code) {
  return code != NULL && code[0] >= 'a' && code[0] <= 'z' &&
         code[1] >= 'a' && code[1] <= 'z';
}

static bool language_supported(dmx_port_t port, const char *value) {
  if (!language_code_is_valid(value)) return false;
  const dmx_parameter_t *entry = dmx_parameter_get_entry(
      port, RDM_SUB_DEVICE_ROOT, RDM_PID_LANGUAGE_CAPABILITIES);
  if (!entry || !entry->data) return false;
  const char *codes = entry->data;
  for (size_t i = 0; i + 1 < entry->size; i += 2)
    if (!memcmp(codes + i, value, 2)) return true;
  return false;
}

static size_t language_capabilities_handler(dmx_port_t port,
    const rdm_parameter_definition_t *def, const rdm_header_t *header,
    const dmx_rx_lease_t *lease) {
  (void)lease;
  if (header->pdl != 0)
    return rdm_write_nack_reason(port, header, RDM_NR_FORMAT_ERROR);
  const dmx_parameter_t *entry = dmx_parameter_get_entry(
      port, RDM_SUB_DEVICE_ROOT, RDM_PID_LANGUAGE_CAPABILITIES);
  if (!entry || !entry->data)
    return rdm_write_nack_reason(port, header, RDM_NR_HARDWARE_FAULT);
  return rdm_write_ack(port, header, def->get.response.format, entry->data,
                       entry->size);
}

static const rdm_parameter_definition_t language_capabilities_def = {
    .pid_cc = RDM_CC_GET, .ds = RDM_DS_ASCII,
    .get = {.handler = language_capabilities_handler, .response.format = "b"},
};

static rdm_nr_t language_validate_all(dmx_port_t port, rdm_sub_device_t sd,
                                       const void *value, size_t size) {
  (void)sd;
  return size == 3 && language_supported(port, value) ?
      0 : RDM_NR_DATA_OUT_OF_RANGE;
}

static size_t rdm_rhd_get_set_language(
    dmx_port_t dmx_num, const rdm_parameter_definition_t *definition,
    const rdm_header_t *header, const dmx_rx_lease_t *lease) {
  if (header->cc == RDM_CC_GET_COMMAND) {
    if (header->pdl != 0) {
      return rdm_write_nack_reason(dmx_num, header, RDM_NR_FORMAT_ERROR);
    }
    // For subdevices, clone the parameter from root on first access
    if (header->sub_device != RDM_SUB_DEVICE_ROOT) {
      if (!rdm_subdevice_parameter_clone(dmx_num, header->sub_device, header->pid)) {
        return rdm_write_nack_reason(dmx_num, header, RDM_NR_HARDWARE_FAULT);
      }
    }
    // Get the parameter and write it to the RDM bus
    size_t pdl = dmx_parameter_size(dmx_num, header->sub_device, header->pid);
    const void *pd =
        dmx_parameter_get_data(dmx_num, header->sub_device, header->pid);
    if (pd == NULL || pdl != 3) {
      return rdm_write_nack_reason(dmx_num, header, RDM_NR_HARDWARE_FAULT);
    }
    return rdm_write_ack(dmx_num, header, definition->get.response.format, pd, 2);
  } else {
    char language[3] = {0};
    if (header->pdl != 2 ||
        rdm_read_pd_with_lease(dmx_num, lease, definition->set.request.format,
                               language, sizeof(language)) != 2) {
      return rdm_write_nack_reason(dmx_num, header, RDM_NR_FORMAT_ERROR);
    }
    if (!language[0] && !language[1]) {
      memcpy(language, dmx_driver[dmx_num]->device.default_language, 2);
    }
    if (!language_supported(dmx_num, language)) {
      return rdm_write_nack_reason(dmx_num, header, RDM_NR_DATA_OUT_OF_RANGE);
    }
    if (header->sub_device != RDM_SUB_DEVICE_ROOT &&
        !rdm_subdevice_parameter_clone(dmx_num, header->sub_device, header->pid)) {
      return rdm_write_nack_reason(dmx_num, header, RDM_NR_HARDWARE_FAULT);
    }
    if (dmx_parameter_size(dmx_num, header->sub_device, header->pid) != sizeof(language) ||
        dmx_parameter_set(dmx_num, header->sub_device, header->pid, language,
                          sizeof(language)) != sizeof(language)) {
      return rdm_write_nack_reason(dmx_num, header, RDM_NR_HARDWARE_FAULT);
    }
    return rdm_write_ack(dmx_num, header, NULL, NULL, 0);
  }
}

bool rdm_register_device_info(dmx_port_t dmx_num, uint16_t model_id,
                              uint16_t product_category,
                              uint32_t software_version_id, rdm_callback_t cb,
                              void *context) {
  DMX_DRIVER_GUARD_OR_RETURN(dmx_num, false);
  DMX_CHECK(dmx_num < DMX_NUM_MAX, false, "dmx_num error");
  DMX_CHECK(dmx_driver_is_accessible(dmx_num), false, "driver is not installed");

  const rdm_pid_t pid = RDM_PID_DEVICE_INFO;

  // Add the parameter dynamically - only the product info is stored
  struct rdm_product_info_t product_info = {
      .model_id = model_id,
      .product_category = product_category,
      .software_version_id = software_version_id};
  if (!dmx_parameter_add(dmx_num, RDM_SUB_DEVICE_ROOT, pid,
                         DMX_PARAMETER_TYPE_DYNAMIC, &product_info,
                         sizeof(product_info))) {
    return false;
  }

  // Define the parameter
  static const rdm_parameter_definition_t definition = {
      .pid_cc = RDM_CC_GET,
      .ds = RDM_DS_NOT_DEFINED,
      .get = {.handler = rdm_rhd_get_device_info,
              .request.format = NULL,
              .response.format = "bbwwdwbbwwb$"},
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

size_t rdm_get_device_info(dmx_port_t dmx_num, rdm_device_info_t *device_info) {
  DMX_DRIVER_GUARD_OR_RETURN(dmx_num, 0);
  DMX_CHECK(dmx_num < DMX_NUM_MAX, 0, "dmx_num error");
  DMX_CHECK(device_info != NULL, 0, "device_info is null");
  DMX_CHECK(dmx_driver_is_installed(dmx_num), 0, "driver is not installed");

  dmx_driver_t *driver = dmx_driver[dmx_num];
  if (!xSemaphoreTakeRecursive(driver->mux, portMAX_DELAY)) return 0;
  size_t size = get_device_info_locked(dmx_num, RDM_SUB_DEVICE_ROOT, device_info);
  xSemaphoreGiveRecursive(driver->mux);
  return size;
}

static size_t get_device_info_locked(dmx_port_t port, rdm_sub_device_t sd,
                                     rdm_device_info_t *info) {
  /* Report the compatibility profile until all product-specific E1.20-2025
   * requirements have been met. Controllers still decode the real version. */
  *info = (rdm_device_info_t){.protocol_major = 1, .protocol_minor = 0,
      .dmx_start_address = DMX_START_ADDRESS_NONE};
  const struct rdm_product_info_t *product_info =
      dmx_parameter_get_data(port, sd, RDM_PID_DEVICE_INFO);
  if (!product_info && sd != RDM_SUB_DEVICE_ROOT) {
    product_info = dmx_parameter_get_data(port, RDM_SUB_DEVICE_ROOT,
                                          RDM_PID_DEVICE_INFO);
  }
  if (product_info != NULL) {
    info->model_id = product_info->model_id;
    info->product_category = product_info->product_category;
    info->software_version_id = product_info->software_version_id;
  } else {
    info->model_id = UINT16_MAX;
    info->product_category = UINT16_MAX;
    info->software_version_id = UINT32_MAX;
  }
  rdm_dmx_personality_t personality = {0};
  dmx_parameter_copy(port, sd, RDM_PID_DMX_PERSONALITY, &personality,
                     sizeof(personality));
  info->personality = personality;
  if (personality.current) {
    info->footprint = dmx_get_footprint(port, personality.current);
  }
  if (info->footprint) {
    uint16_t address = DMX_START_ADDRESS_NONE;
    dmx_parameter_copy(port, sd, RDM_PID_DMX_START_ADDRESS, &address,
                       sizeof(address));
    info->dmx_start_address = address;
  }
  info->sub_device_count = dmx_sub_device_get_count(port);
  info->sensor_count = rdm_sensor_get_count(port, sd);
  return sizeof(*info);
}

bool rdm_register_device_label(dmx_port_t dmx_num, const char *device_label,
                               rdm_callback_t cb, void *context) {
  DMX_DRIVER_GUARD_OR_RETURN(dmx_num, false);
  DMX_CHECK(dmx_num < DMX_NUM_MAX, false, "dmx_num error");
  DMX_CHECK(dmx_driver_is_accessible(dmx_num), false, "driver is not installed");



  const rdm_pid_t pid = RDM_PID_DEVICE_LABEL;

  dmx_driver_t *driver = dmx_driver[dmx_num];
  if (!xSemaphoreTakeRecursive(driver->mux, portMAX_DELAY)) return false;
  bool success = false;

  if (!dmx_parameter_exists(dmx_num, RDM_SUB_DEVICE_ROOT, pid)) {
    if (device_label == NULL ||
        strnlen(device_label, RDM_ASCII_SIZE_MAX) >=
            RDM_ASCII_SIZE_MAX) {
      goto done;
    }

    // Allocate parameter data
#ifdef ESP_DMX_V51_UNICODE
    char init_value[RDM_ASCII_SIZE_MAX];
    if (!rdm_v51_label_store(init_value, device_label, strnlen(device_label, RDM_ASCII_SIZE_MAX)))
      goto done;
#else
    char init_value[RDM_ASCII_SIZE_MAX];
    strncpy(init_value, device_label, 32);
#endif
    if (!dmx_parameter_add(dmx_num, RDM_SUB_DEVICE_ROOT, pid,
                           DMX_PARAMETER_TYPE_NON_VOLATILE, init_value,
                           sizeof(init_value))) {
      goto done;
    }
  }

  // Define the parameter
  static const rdm_parameter_definition_t definition = {
      .pid_cc = RDM_CC_GET_SET,
      .ds = RDM_DS_ASCII,
      .get = {.handler = rdm_simple_response_handler,
              .request.format = NULL,
              .response.format = "a"},
      .set = {.handler = rdm_simple_response_handler,
              .request.format = "a",
              .response.format = NULL},
      .pdl_size = 32,
      .max_value = 0,
      .min_value = 0,
      .units = RDM_UNITS_NONE,
      .prefix = RDM_PREFIX_NONE,
      .description = NULL};
  success = rdm_definition_set(
      dmx_num, RDM_SUB_DEVICE_ROOT, pid, &definition) &&
      rdm_callback_set(dmx_num, RDM_SUB_DEVICE_ROOT, pid, cb, context);

done:
  xSemaphoreGiveRecursive(driver->mux);
  return success;
}

size_t rdm_get_device_label(dmx_port_t dmx_num, char *device_label,
                            size_t size) {
  DMX_DRIVER_GUARD_OR_RETURN(dmx_num, 0);
  DMX_CHECK(dmx_num < DMX_NUM_MAX, 0, "dmx_num error");
  DMX_CHECK(device_label != NULL, false, "device_label is null");
  DMX_CHECK(dmx_driver_is_installed(dmx_num), 0, "driver is not installed");

  return dmx_parameter_copy(dmx_num, RDM_SUB_DEVICE_ROOT, RDM_PID_DEVICE_LABEL,
                            device_label, size);
}

bool rdm_set_device_label(dmx_port_t dmx_num, const char *device_label,
                          size_t size) {
  DMX_DRIVER_GUARD_OR_RETURN(dmx_num, false);
  DMX_CHECK(dmx_num < DMX_NUM_MAX, 0, "dmx_num error");
  DMX_CHECK(dmx_driver_is_installed(dmx_num), 0, "driver is not installed");

  const rdm_pid_t pid = RDM_PID_DEVICE_LABEL;
#ifdef ESP_DMX_V51_UNICODE
  char label[RDM_ASCII_SIZE_MAX];
  if (!size || !rdm_v51_label_store(label, device_label, size)) return false;
  dmx_driver_t *driver = dmx_driver[dmx_num];
  if (!xSemaphoreTakeRecursive(driver->mux, portMAX_DELAY)) return false;
  const bool ok = dmx_parameter_size(dmx_num, RDM_SUB_DEVICE_ROOT, pid) == sizeof(label) &&
      dmx_parameter_set(dmx_num, RDM_SUB_DEVICE_ROOT, pid, label, sizeof(label)) == sizeof(label);
  xSemaphoreGiveRecursive(driver->mux);
  if (!ok) return false;
#else
  if (!dmx_parameter_set(dmx_num, RDM_SUB_DEVICE_ROOT, pid, device_label,
                         size)) {
    return false;
  }
#endif
  rdm_queue_push(dmx_num, pid);

  return true;
}

bool rdm_register_software_version_label(dmx_port_t dmx_num,
                                         const char *software_version_label,
                                         rdm_callback_t cb, void *context) {
  DMX_DRIVER_GUARD_OR_RETURN(dmx_num, false);
  DMX_CHECK(dmx_num < DMX_NUM_MAX, false, "dmx_num error");
  DMX_CHECK(dmx_driver_is_accessible(dmx_num), false, "driver is not installed");
  const rdm_pid_t pid = RDM_PID_SOFTWARE_VERSION_LABEL;

  dmx_driver_t *driver = dmx_driver[dmx_num];
  if (!xSemaphoreTakeRecursive(driver->mux, portMAX_DELAY)) return false;
  bool success = false;

  if (!dmx_parameter_exists(dmx_num, RDM_SUB_DEVICE_ROOT, pid)) {
    if (software_version_label == NULL ||
        strnlen(software_version_label, RDM_ASCII_SIZE_MAX) >=
            RDM_ASCII_SIZE_MAX) {
      goto done;
    }
#ifdef ESP_DMX_V51_UNICODE
    size_t visible;
    if (!rdm_v51_text_valid((const uint8_t *)software_version_label,
                            strnlen(software_version_label, RDM_ASCII_SIZE_MAX), true, false, &visible))
      goto done;
#endif

    // Add the parameter as a non-const, dynamic variable
    char pd[RDM_ASCII_SIZE_MAX];
    strncpy(pd, software_version_label, RDM_ASCII_SIZE_MAX);
    const size_t size = strnlen(software_version_label, RDM_ASCII_SIZE_MAX);
    if (!dmx_parameter_add(dmx_num, RDM_SUB_DEVICE_ROOT, pid,
                           DMX_PARAMETER_TYPE_DYNAMIC, pd, size)) {
      goto done;
    }
  }

  // Define the parameter
  static const rdm_parameter_definition_t definition = {
      .pid_cc = RDM_CC_GET,
      .ds = RDM_DS_ASCII,
      .get = {.handler = rdm_simple_response_handler,
              .request.format = NULL,
              .response.format = "a$"},
      .set = {.handler = NULL, .request.format = NULL, .response.format = NULL},
      .pdl_size = RDM_ASCII_SIZE_MAX,
      .max_value = 0,
      .min_value = 0,
      .units = RDM_UNITS_NONE,
      .prefix = RDM_PREFIX_NONE,
      .description = NULL};
  success = rdm_definition_set(
      dmx_num, RDM_SUB_DEVICE_ROOT, pid, &definition) &&
      rdm_callback_set(dmx_num, RDM_SUB_DEVICE_ROOT, pid, cb, context);

done:
  xSemaphoreGiveRecursive(driver->mux);
  return success;
}

size_t rdm_get_software_version_label(dmx_port_t dmx_num,
                                      char *software_version_label,
                                      size_t size) {
  DMX_DRIVER_GUARD_OR_RETURN(dmx_num, 0);
  DMX_CHECK(dmx_num < DMX_NUM_MAX, 0, "dmx_num error");
  DMX_CHECK(software_version_label != NULL, 0,
            "software_version_label is null");
  DMX_CHECK(size > 0, 0, "size error");
  DMX_CHECK(dmx_driver_is_installed(dmx_num), 0, "driver is not installed");

  return dmx_parameter_copy(dmx_num, RDM_SUB_DEVICE_ROOT,
                            RDM_PID_SOFTWARE_VERSION_LABEL,
                            software_version_label, size);
}

bool rdm_register_manufacturer_label(dmx_port_t dmx_num,
                                     char *manufacturer_label,
                                     rdm_callback_t cb, void *context) {
  DMX_DRIVER_GUARD_OR_RETURN(dmx_num, false);
  DMX_CHECK(dmx_num < DMX_NUM_MAX, false, "dmx_num error");
  DMX_CHECK(dmx_driver_is_accessible(dmx_num), false, "driver is not installed");
  const rdm_pid_t pid = RDM_PID_MANUFACTURER_LABEL;

  dmx_driver_t *driver = dmx_driver[dmx_num];
  if (!xSemaphoreTakeRecursive(driver->mux, portMAX_DELAY)) return false;
  bool success = false;

  if (!dmx_parameter_exists(dmx_num, RDM_SUB_DEVICE_ROOT, pid)) {
    if (manufacturer_label == NULL ||
        strnlen(manufacturer_label, RDM_ASCII_SIZE_MAX) >=
            RDM_ASCII_SIZE_MAX) {
      goto done;
    }
#ifdef ESP_DMX_V51_UNICODE
    size_t visible;
    if (!rdm_v51_text_valid((const uint8_t *)manufacturer_label,
                            strnlen(manufacturer_label, RDM_ASCII_SIZE_MAX), true, false, &visible))
      goto done;
#endif

    // Add the parameter as a static variable
    const size_t size = strnlen(manufacturer_label, RDM_ASCII_SIZE_MAX);
    if (!dmx_parameter_add(dmx_num, RDM_SUB_DEVICE_ROOT, pid,
                           DMX_PARAMETER_TYPE_STATIC, manufacturer_label, size)) {
      goto done;
    }
  }

  // Define the parameter
  static const rdm_parameter_definition_t definition = {
      .pid_cc = RDM_CC_GET,
      .ds = RDM_DS_ASCII,
      .get = {.handler = rdm_simple_response_handler,
              .request.format = NULL,
              .response.format = "a$"},
      .set = {.handler = NULL, .request.format = NULL, .response.format = NULL},
      .pdl_size = RDM_ASCII_SIZE_MAX,
      .max_value = 0,
      .min_value = 0,
      .units = RDM_UNITS_NONE,
      .prefix = RDM_PREFIX_NONE,
      .description = NULL};
  success = rdm_definition_set(
      dmx_num, RDM_SUB_DEVICE_ROOT, pid, &definition) &&
      rdm_callback_set(dmx_num, RDM_SUB_DEVICE_ROOT, pid, cb, context);

done:
  xSemaphoreGiveRecursive(driver->mux);
  return success;
}

size_t rdm_get_manufacturer_label(dmx_port_t dmx_num, char *manufacturer_label,
                                  size_t size) {
  DMX_DRIVER_GUARD_OR_RETURN(dmx_num, 0);
  DMX_CHECK(dmx_num < DMX_NUM_MAX, 0, "dmx_num error");
  DMX_CHECK(manufacturer_label != NULL, 0, "manufacturer_label is null");
  DMX_CHECK(size > 0, 0, "size error");
  DMX_CHECK(dmx_driver_is_installed(dmx_num), 0, "driver is not installed");

  return dmx_parameter_copy(dmx_num, RDM_SUB_DEVICE_ROOT,
                            RDM_PID_MANUFACTURER_LABEL, manufacturer_label,
                            size);
}

bool rdm_register_device_model_description(dmx_port_t dmx_num,
                                           const char *device_model_description,
                                           rdm_callback_t cb, void *context) {
  DMX_DRIVER_GUARD_OR_RETURN(dmx_num, false);
  DMX_CHECK(dmx_num < DMX_NUM_MAX, false, "dmx_num error");
  DMX_CHECK(dmx_driver_is_accessible(dmx_num), false, "driver is not installed");
  const rdm_pid_t pid = RDM_PID_DEVICE_MODEL_DESCRIPTION;

  dmx_driver_t *driver = dmx_driver[dmx_num];
  if (!xSemaphoreTakeRecursive(driver->mux, portMAX_DELAY)) return false;
  bool success = false;

  if (!dmx_parameter_exists(dmx_num, RDM_SUB_DEVICE_ROOT, pid)) {
    if (device_model_description == NULL ||
        strnlen(device_model_description, RDM_ASCII_SIZE_MAX) >=
            RDM_ASCII_SIZE_MAX) {
      goto done;
    }
#ifdef ESP_DMX_V51_UNICODE
    size_t visible;
    if (!rdm_v51_text_valid((const uint8_t *)device_model_description,
                            strnlen(device_model_description, RDM_ASCII_SIZE_MAX), true, false, &visible))
      goto done;
#endif

    // Add the parameter as a non-const, dynamic variable
    char pd[RDM_ASCII_SIZE_MAX];
    strncpy(pd, device_model_description, RDM_ASCII_SIZE_MAX);
    const size_t size = strnlen(device_model_description, RDM_ASCII_SIZE_MAX);
    if (!dmx_parameter_add(dmx_num, RDM_SUB_DEVICE_ROOT, pid,
                           DMX_PARAMETER_TYPE_DYNAMIC, pd, size)) {
      goto done;
    }
  }

  // Define the parameter
  static const rdm_parameter_definition_t definition = {
      .pid_cc = RDM_CC_GET,
      .ds = RDM_DS_ASCII,
      .get = {.handler = rdm_simple_response_handler,
              .request.format = NULL,
              .response.format = "a$"},
      .set = {.handler = NULL, .request.format = NULL, .response.format = NULL},
      .pdl_size = RDM_ASCII_SIZE_MAX,
      .max_value = 0,
      .min_value = 0,
      .units = RDM_UNITS_NONE,
      .prefix = RDM_PREFIX_NONE,
      .description = NULL};
  success = rdm_definition_set(
      dmx_num, RDM_SUB_DEVICE_ROOT, pid, &definition) &&
      rdm_callback_set(dmx_num, RDM_SUB_DEVICE_ROOT, pid, cb, context);

done:
  xSemaphoreGiveRecursive(driver->mux);
  return success;
}

size_t rdm_get_device_model_description(dmx_port_t dmx_num,
                                        char *device_model_description,
                                        size_t size) {
  DMX_DRIVER_GUARD_OR_RETURN(dmx_num, 0);
  DMX_CHECK(dmx_num < DMX_NUM_MAX, 0, "dmx_num error");
  DMX_CHECK(device_model_description != NULL, 0,
            "device_model_description is null");
  DMX_CHECK(size > 0, 0, "size error");
  DMX_CHECK(dmx_driver_is_installed(dmx_num), 0, "driver is not installed");

  return dmx_parameter_copy(dmx_num, RDM_SUB_DEVICE_ROOT,
                            RDM_PID_DEVICE_MODEL_DESCRIPTION,
                            device_model_description, size);
}

bool rdm_register_language_with_capabilities(dmx_port_t dmx_num,
    const char *language, const char (*codes)[2], size_t count,
    rdm_callback_t cb, void *context) {
  DMX_DRIVER_GUARD_OR_RETURN(dmx_num, false);
  DMX_CHECK(dmx_num < DMX_NUM_MAX, false, "dmx_num error");
  DMX_CHECK(dmx_driver_is_accessible(dmx_num), false, "driver is not installed");
  const rdm_pid_t pid = RDM_PID_LANGUAGE;

  dmx_driver_t *driver = dmx_driver[dmx_num];
  if (!xSemaphoreTakeRecursive(driver->mux, portMAX_DELAY)) return false;
  bool success = false;

  // The documented default argument is ignored on subsequent registrations.
  if (!dmx_parameter_exists(dmx_num, RDM_SUB_DEVICE_ROOT, pid)) {
    if (!language_code_is_valid(language) || language[2] != '\0')
      goto done;
    if (!codes || count == 0 || count > RDM_PD_SIZE_MAX / 2) goto done;
    bool found_default = false;
    for (size_t i = 0; i < count; ++i) {
      if (!language_code_is_valid(codes[i])) goto done;
      if (!memcmp(codes[i], language, 2)) found_default = true;
      for (size_t j = 0; j < i; ++j)
        if (!memcmp(codes[i], codes[j], 2)) goto done;
    }
    if (!found_default ||
        dmx_parameter_exists(dmx_num, RDM_SUB_DEVICE_ROOT,
                             RDM_PID_LANGUAGE_CAPABILITIES)) goto done;
    if (!dmx_parameter_add(dmx_num, RDM_SUB_DEVICE_ROOT,
                           RDM_PID_LANGUAGE_CAPABILITIES,
                           DMX_PARAMETER_TYPE_DYNAMIC, (void *)codes, count * 2))
      goto done;
    if (!rdm_definition_set(dmx_num, RDM_SUB_DEVICE_ROOT,
                            RDM_PID_LANGUAGE_CAPABILITIES,
                            &language_capabilities_def)) {
      dmx_parameter_discard_last_root_locked(driver, RDM_PID_LANGUAGE_CAPABILITIES);
      goto done;
    }

    char pd[3] = {language[0], language[1], '\0'};
    if (!dmx_parameter_add(dmx_num, RDM_SUB_DEVICE_ROOT, pid,
                           DMX_PARAMETER_TYPE_DYNAMIC, pd, sizeof(pd))) {
      dmx_parameter_discard_last_root_locked(driver, RDM_PID_LANGUAGE_CAPABILITIES);
      goto done;
    }
    memcpy(driver->device.default_language, language, 2);
  }

  // Define the parameter
  static const rdm_parameter_definition_t definition = {
      .pid_cc = RDM_CC_GET_SET,
      .ds = RDM_DS_ASCII,
      .get = {.handler = rdm_rhd_get_set_language,
              .request.format = NULL,
              .response.format = "a$"},
      .set = {.handler = rdm_rhd_get_set_language,
              .request.format = "a$",
              .response.format = NULL},
      .pdl_size = 2,
      .max_value = 0,
      .min_value = 0,
      .units = RDM_UNITS_NONE,
      .prefix = RDM_PREFIX_NONE,
      .description = NULL,
      .validate_all = language_validate_all};
  success = rdm_definition_set(dmx_num, RDM_SUB_DEVICE_ROOT, pid, &definition) &&
      rdm_callback_set(dmx_num, RDM_SUB_DEVICE_ROOT, pid, cb, context);
done:
  xSemaphoreGiveRecursive(driver->mux);
  return success;
}

bool rdm_register_language(dmx_port_t port, const char *language,
                           rdm_callback_t cb, void *context) {
  if (language == NULL || !language_code_is_valid(language)) {
    return rdm_register_language_with_capabilities(port, language, NULL, 0,
                                                    cb, context);
  }
  const char codes[][2] = {{language[0], language[1]}};
  return rdm_register_language_with_capabilities(port, language, codes, 1,
                                                  cb, context);
}

size_t rdm_get_language(dmx_port_t dmx_num, char *language) {
  DMX_DRIVER_GUARD_OR_RETURN(dmx_num, 0);
  DMX_CHECK(dmx_num < DMX_NUM_MAX, 0, "dmx_num error");
  DMX_CHECK(language != NULL, 0, "language is null");
  DMX_CHECK(dmx_driver_is_installed(dmx_num), 0, "driver is not installed");

  return dmx_parameter_copy(dmx_num, RDM_SUB_DEVICE_ROOT, RDM_PID_LANGUAGE,
                            language, 3);
}

bool rdm_set_language(dmx_port_t dmx_num, const char *language) {
  DMX_DRIVER_GUARD_OR_RETURN(dmx_num, false);
  DMX_CHECK(dmx_num < DMX_NUM_MAX, 0, "dmx_num error");
  DMX_CHECK(language_code_is_valid(language), false, "language error");
  DMX_CHECK(dmx_driver_is_installed(dmx_num), 0, "driver is not installed");

  // The API accepts a two-byte buffer without a terminator.
  dmx_driver_t *driver = dmx_driver[dmx_num];
  if (!xSemaphoreTakeRecursive(driver->mux, portMAX_DELAY)) return false;
  if (!language_supported(dmx_num, language)) {
    xSemaphoreGiveRecursive(driver->mux);
    return false;
  }
  const char pd[3] = {language[0], language[1], '\0'};
  const rdm_pid_t pid = RDM_PID_LANGUAGE;
  if (dmx_parameter_size(dmx_num, RDM_SUB_DEVICE_ROOT, pid) != sizeof(pd) ||
      dmx_parameter_set(dmx_num, RDM_SUB_DEVICE_ROOT, pid, pd, sizeof(pd)) !=
      sizeof(pd)) {
    xSemaphoreGiveRecursive(driver->mux);
    return false;
  }
  rdm_queue_push(dmx_num, pid);
  xSemaphoreGiveRecursive(driver->mux);

  return true;
}

#ifdef ESP_DMX_V51_METADATA
#include "rdm/v51/metadata_native.inc"
#endif
