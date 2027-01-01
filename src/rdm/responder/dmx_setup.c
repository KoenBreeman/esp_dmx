#include "rdm/responder/include/dmx_setup.h"

#include <string.h>
#ifdef ESP_DMX_V51_UNICODE
#include "rdm/v51/rdm_v51_wire.h"
#endif

#include "dmx/hal/include/nvs.h"
#include "dmx/include/device.h"
#include "dmx/include/driver.h"
#include "dmx/include/service.h"
#include "rdm/include/driver.h"
#include "rdm/responder/include/utils.h"

static rdm_nr_t personality_validate_all(dmx_port_t port, rdm_sub_device_t sd,
                                        const void *value, size_t size) {
  rdm_dmx_personality_t personality;
  if (size != 1) return RDM_NR_FORMAT_ERROR;
  if (dmx_parameter_copy(port, sd, RDM_PID_DMX_PERSONALITY, &personality,
                         sizeof(personality)) != sizeof(personality))
    return RDM_NR_ALL_CALL_SET_FAIL;
  const uint8_t target = *(const uint8_t *)value;
  return target && target <= personality.count ? 0 : RDM_NR_DATA_OUT_OF_RANGE;
}

static size_t rdm_rhd_set_dmx_personality(
    dmx_port_t dmx_num, const rdm_parameter_definition_t *definition,
    const rdm_header_t *header, const dmx_rx_lease_t *lease) {
  // Get the personality number from the packet
  uint8_t personality_num;
  if (header->pdl != 1 || !rdm_read_pd_with_lease(dmx_num, lease, definition->set.request.format, &personality_num,
                   sizeof(personality_num))) {
    return rdm_write_nack_reason(dmx_num, header, RDM_NR_FORMAT_ERROR);
  }

  // For subdevices, clone the parameter from root on first access
  if (header->sub_device != RDM_SUB_DEVICE_ROOT) {
    if (!rdm_subdevice_parameter_clone(dmx_num, header->sub_device, header->pid)) {
      return rdm_write_nack_reason(dmx_num, header, RDM_NR_HARDWARE_FAULT);
    }
  }

  // Write the new parameter value
  rdm_dmx_personality_t personality;
  if (!dmx_parameter_copy(dmx_num, header->sub_device, header->pid,
                          &personality, sizeof(personality))) {
    return rdm_write_nack_reason(dmx_num, header, RDM_NR_HARDWARE_FAULT);
  }
  if (personality_num == 0 || personality_num > personality.count) {
    return rdm_write_nack_reason(dmx_num, header, RDM_NR_DATA_OUT_OF_RANGE);
  }
  personality.current = personality_num;
  if (!dmx_parameter_set(dmx_num, header->sub_device, header->pid, &personality,
                         sizeof(personality))) {
    return rdm_write_nack_reason(dmx_num, header, RDM_NR_HARDWARE_FAULT);
  }

  return rdm_write_ack(dmx_num, header, NULL, NULL, 0);
}

static size_t rdm_rhd_get_dmx_personality_description(
    dmx_port_t dmx_num, const rdm_parameter_definition_t *definition,
    const rdm_header_t *header, const dmx_rx_lease_t *lease) {
  if (header->sub_device != RDM_SUB_DEVICE_ROOT) {
    return rdm_write_nack_reason(dmx_num, header, RDM_NR_DATA_OUT_OF_RANGE);
  }

  // Get the personality number from the packet
  uint8_t personality_num;
  if (header->pdl != 1 || !rdm_read_pd_with_lease(dmx_num, lease, definition->get.request.format, &personality_num,
                   sizeof(personality_num))) {
    return rdm_write_nack_reason(dmx_num, header, RDM_NR_FORMAT_ERROR);
  }

  // Ensure the requested personality number is within range
  if (personality_num == 0 ||
      personality_num > dmx_get_personality_count(dmx_num)) {
    return rdm_write_nack_reason(dmx_num, header, RDM_NR_DATA_OUT_OF_RANGE);
  }

  rdm_dmx_personality_description_t pd = {0};
  pd.personality_num = personality_num;
  pd.footprint = dmx_get_footprint(dmx_num, personality_num);
  const char *desc = dmx_get_personality_description(dmx_num, personality_num);
#ifdef ESP_DMX_V51_UNICODE
  if (desc && !rdm_v51_label_store(pd.description, desc, strnlen(desc, RDM_ASCII_SIZE_MAX)))
    return rdm_write_nack_reason(dmx_num, header, RDM_NR_FORMAT_ERROR);
#else
  size_t desc_len = 0;
  if (desc != NULL) {
    while (desc_len < RDM_ASCII_SIZE_MAX && desc[desc_len] != '\0') {
      ++desc_len;
    }
    memcpy(pd.description, desc, desc_len);
  }
#endif

  const size_t pdl = sizeof(pd);
  return rdm_write_ack(dmx_num, header, definition->get.response.format, &pd,
                       pdl);
}

size_t rdm_get_dmx_personality_description(
    dmx_port_t dmx_num, uint8_t personality_num,
    rdm_dmx_personality_description_t *personality_description) {
  DMX_DRIVER_GUARD_OR_RETURN(dmx_num, 0);
  DMX_CHECK(dmx_num < DMX_NUM_MAX, 0, "dmx_num error");
  DMX_CHECK(personality_description != NULL, 0,
            "personality_description is null");
  DMX_CHECK(dmx_driver_is_installed(dmx_num), 0, "driver is not installed");

  dmx_driver_t *driver = dmx_driver[dmx_num];
  if (!xSemaphoreTakeRecursive(driver->mux, portMAX_DELAY)) return 0;
  size_t result = 0;

  const rdm_pid_t pid = RDM_PID_DMX_PERSONALITY_DESCRIPTION;

  // Guard against an out-of-bounds error
  const uint32_t personality_num_max =
      dmx_parameter_size(dmx_num, RDM_SUB_DEVICE_ROOT, pid) /
      sizeof(*personality_description);

  if (personality_num == 0 || personality_num > personality_num_max) {
    goto done;
  }

  // Get a pointer to the stored personalities
  const rdm_dmx_personality_description_t *personalities =
      dmx_parameter_get_data(dmx_num, RDM_SUB_DEVICE_ROOT, pid);

  if (personalities == NULL) {
    goto done;
  }

  // Copy the parameter
  --personality_num;  // Personalities begin at 1
  memcpy(personality_description, &personalities[personality_num],
         sizeof(*personality_description));

  result = sizeof(*personality_description);

done:
  xSemaphoreGiveRecursive(driver->mux);
  return result;
}

bool rdm_register_dmx_personality(dmx_port_t dmx_num, uint8_t personality_count,
                                  rdm_callback_t cb, void *context) {
  DMX_DRIVER_GUARD_OR_RETURN(dmx_num, false);
  DMX_CHECK(dmx_num < DMX_NUM_MAX, false, "dmx_num error");
  DMX_CHECK(dmx_driver_is_accessible(dmx_num), false, "driver is not installed");

  const rdm_pid_t pid = RDM_PID_DMX_PERSONALITY;

  // Attempt to load the value from NVS
  rdm_dmx_personality_t personality;
  if (!dmx_nvs_get(dmx_num, RDM_SUB_DEVICE_ROOT, pid, &personality,
                   sizeof(personality)) ||
      personality.count != personality_count) {
    personality.current = 1;
    personality.count = personality_count;
  }

  // Allocate parameter data
  if (!dmx_parameter_add(dmx_num, RDM_SUB_DEVICE_ROOT, pid,
                         DMX_PARAMETER_TYPE_NON_VOLATILE, &personality,
                         sizeof(personality))) {
    return false;
  }

  // Define the parameter
  static const rdm_parameter_definition_t definition = {
      .pid_cc = RDM_CC_GET_SET,
      .ds = RDM_DS_NOT_DEFINED,
      .get = {.handler = rdm_simple_response_handler,
              .request.format = NULL,
              .response.format = "bb$"},
      .set = {.handler = rdm_rhd_set_dmx_personality,
              .request.format = "b$",
              .response.format = NULL},
      .pdl_size = sizeof(rdm_dmx_personality_t),
      .max_value = 0,
      .min_value = 0,
      .units = RDM_UNITS_NONE,
      .prefix = RDM_PREFIX_NONE,
      .description = NULL,
      .validate_all = personality_validate_all};
  rdm_definition_set(dmx_num, RDM_SUB_DEVICE_ROOT, pid, &definition);

  return rdm_callback_set(dmx_num, RDM_SUB_DEVICE_ROOT, pid, cb, context);
}

size_t rdm_get_dmx_personality(dmx_port_t dmx_num,
                               rdm_dmx_personality_t *personality) {
  DMX_DRIVER_GUARD_OR_RETURN(dmx_num, 0);
  DMX_CHECK(dmx_num < DMX_NUM_MAX, 0, "dmx_num error");
  DMX_CHECK(personality != NULL, 0, "personality is null");
  DMX_CHECK(dmx_driver_is_installed(dmx_num), 0, "driver is not installed");

  return dmx_parameter_copy(dmx_num, RDM_SUB_DEVICE_ROOT,
                            RDM_PID_DMX_PERSONALITY, personality,
                            sizeof(*personality));
}

bool rdm_set_dmx_personality(dmx_port_t dmx_num, uint8_t personality_num) {
  DMX_DRIVER_GUARD_OR_RETURN(dmx_num, false);
  DMX_CHECK(dmx_num < DMX_NUM_MAX, 0, "dmx_num error");
  DMX_CHECK(dmx_driver_is_installed(dmx_num), 0, "driver is not installed");
  DMX_CHECK((personality_num > 0 &&
             personality_num <= dmx_get_personality_count(dmx_num)),
            false, "personality_num error");

  const rdm_sub_device_t sub_device = RDM_SUB_DEVICE_ROOT;
  const rdm_pid_t pid = RDM_PID_DMX_PERSONALITY;

  rdm_dmx_personality_t personality;
  if (!dmx_parameter_copy(dmx_num, sub_device, pid, &personality,
                          sizeof(personality))) {
    return false;
  }
  personality.current = personality_num;
  if (!dmx_parameter_set(dmx_num, RDM_SUB_DEVICE_ROOT, pid, &personality,
                         sizeof(personality))) {
    return false;
  }
  rdm_queue_push(dmx_num, pid);

  return true;
}

bool rdm_register_dmx_personality_description(
    dmx_port_t dmx_num, rdm_dmx_personality_description_t *personalities,
    uint32_t count, rdm_callback_t cb, void *context) {
  DMX_DRIVER_GUARD_OR_RETURN(dmx_num, false);
  DMX_CHECK(dmx_num < DMX_NUM_MAX, false, "dmx_num error");
  DMX_CHECK(dmx_driver_is_accessible(dmx_num), false, "driver is not installed");

  const rdm_pid_t pid = RDM_PID_DMX_PERSONALITY_DESCRIPTION;

  // Validate personalities is valid
  if (!dmx_parameter_exists(dmx_num, RDM_SUB_DEVICE_ROOT, pid)) {
    for (uint32_t i = 0; i < count; ++i) {
      DMX_CHECK(personalities[i].personality_num == i + 1, false,
                "personality_num error");
      DMX_CHECK((personalities[i].footprint > 0 &&
                 personalities[i].footprint < DMX_PACKET_SIZE_MAX),
                false, "footprint error");
      // The personality description field is not validated
    }
  }

  // Allocate parameter data
  const size_t size = count * sizeof(*personalities);
  if (!dmx_parameter_add(dmx_num, RDM_SUB_DEVICE_ROOT, pid,
                         DMX_PARAMETER_TYPE_DYNAMIC, personalities, size)) {
    return false;
  }

  // Define the parameter
  static const rdm_parameter_definition_t definition = {
      .pid_cc = RDM_CC_GET,
      .ds = RDM_DS_NOT_DEFINED,
      .get = {.handler = rdm_rhd_get_dmx_personality_description,
              .request.format = "b$",
              .response.format = "bwa"},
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

static size_t start_address_footprint(dmx_port_t port, rdm_sub_device_t sd) {
  rdm_dmx_personality_t personality;
  if (sd != RDM_SUB_DEVICE_ROOT) {
    if (dmx_parameter_copy(port, sd, RDM_PID_DMX_PERSONALITY, &personality,
                           sizeof(personality)) != sizeof(personality)) return 0;
    return personality.current ? dmx_get_footprint(port, personality.current) : 0;
  }
  const uint8_t current = dmx_get_current_personality(port);
  return current ? dmx_get_footprint(port, current) : 0;
}

static bool start_address_fits(uint16_t address, size_t footprint) {
  return address > 0 && address < DMX_PACKET_SIZE_MAX && footprint > 0 &&
         footprint <= (size_t)(DMX_PACKET_SIZE_MAX - address);
}

static rdm_nr_t start_address_validate_all(dmx_port_t port,
                                          rdm_sub_device_t sd,
                                          const void *value, size_t size) {
  uint16_t address;
  if (size != sizeof(address)) return RDM_NR_FORMAT_ERROR;
  memcpy(&address, value, sizeof(address));
  return start_address_fits(address, start_address_footprint(port, sd)) ?
      0 : RDM_NR_DATA_OUT_OF_RANGE;
}

static size_t rdm_rhd_get_set_start_address(
    dmx_port_t port, const rdm_parameter_definition_t *definition,
    const rdm_header_t *header, const dmx_rx_lease_t *lease) {
  const rdm_sub_device_t sd = header->sub_device;
  if (header->cc == RDM_CC_GET_COMMAND) {
    if (header->pdl == 0 && sd < RDM_SUB_DEVICE_MAX &&
        dmx_sub_device_exists(port, sd) && !start_address_footprint(port, sd)) {
      const uint16_t address = DMX_START_ADDRESS_NONE;
      return rdm_write_ack(port, header, definition->get.response.format,
                           &address, sizeof(address));
    }
  } else {
    uint16_t address;
    if (header->pdl != sizeof(address) ||
        rdm_read_pd_with_lease(port, lease, definition->set.request.format,
                               &address, sizeof(address)) != sizeof(address)) {
      return rdm_write_nack_reason(port, header, RDM_NR_FORMAT_ERROR);
    }
    if (dmx_sub_device_exists(port, sd) &&
               !start_address_fits(address, start_address_footprint(port, sd))) {
      return rdm_write_nack_reason(port, header, RDM_NR_DATA_OUT_OF_RANGE);
    }
  }
  return rdm_simple_response_handler(port, definition, header, lease);
}

bool rdm_register_dmx_start_address(dmx_port_t dmx_num, rdm_callback_t cb,
                                    void *context) {
  DMX_DRIVER_GUARD_OR_RETURN(dmx_num, false);
  DMX_CHECK(dmx_num < DMX_NUM_MAX, false, "dmx_num error");
  DMX_CHECK(dmx_driver_is_accessible(dmx_num), false, "driver is not installed");

  const rdm_pid_t pid = RDM_PID_DMX_START_ADDRESS;

  // Attempt to load the value from NVS
  uint16_t dmx_start_address;
  if (!dmx_nvs_get(dmx_num, RDM_SUB_DEVICE_ROOT, pid, &dmx_start_address,
                   sizeof(dmx_start_address))) {
    dmx_start_address = 1;
  }

  // Reset the DMX start address if the current footprint is too large
  const size_t footprint = start_address_footprint(dmx_num, RDM_SUB_DEVICE_ROOT);
  if (dmx_start_address == 0 || dmx_start_address >= DMX_PACKET_SIZE_MAX ||
      (footprint > 0 && !start_address_fits(dmx_start_address, footprint))) {
    dmx_start_address = 1;
  }

  // Allocate parameter data
  if (!dmx_parameter_add(dmx_num, RDM_SUB_DEVICE_ROOT, pid,
                         DMX_PARAMETER_TYPE_NON_VOLATILE, &dmx_start_address,
                         sizeof(dmx_start_address))) {
    return false;
  }

  // Define the parameter
  static const rdm_parameter_definition_t definition = {
      .pid_cc = RDM_CC_GET_SET,
      .ds = RDM_DS_UNSIGNED_WORD,
      .get = {.handler = rdm_rhd_get_set_start_address,
              .request.format = NULL,
              .response.format = "w$"},
      .set = {.handler = rdm_rhd_get_set_start_address,
              .request.format = "w$",
              .response.format = NULL},
      .pdl_size = sizeof(uint16_t),
      .max_value = 512,
      .min_value = 1,
      .units = RDM_UNITS_NONE,
      .prefix = RDM_PREFIX_NONE,
      .description = NULL,
      .validate_all = start_address_validate_all};
  rdm_definition_set(dmx_num, RDM_SUB_DEVICE_ROOT, pid, &definition);

  return rdm_callback_set(dmx_num, RDM_SUB_DEVICE_ROOT, pid, cb, context);
}

size_t rdm_get_dmx_start_address(dmx_port_t dmx_num,
                                 uint16_t *dmx_start_address) {
  DMX_DRIVER_GUARD_OR_RETURN(dmx_num, 0);
  DMX_CHECK(dmx_num < DMX_NUM_MAX, 0, "dmx_num error");
  DMX_CHECK(dmx_start_address != NULL, 0, "dmx_start_address is null");
  DMX_CHECK(dmx_driver_is_installed(dmx_num), 0, "driver is not installed");

  const size_t size = dmx_parameter_copy(dmx_num, RDM_SUB_DEVICE_ROOT,
                                         RDM_PID_DMX_START_ADDRESS, dmx_start_address,
                                         sizeof(*dmx_start_address));
  if (size == sizeof(*dmx_start_address) &&
      !start_address_footprint(dmx_num, RDM_SUB_DEVICE_ROOT)) {
    *dmx_start_address = DMX_START_ADDRESS_NONE;
  }
  return size;
}

bool rdm_set_dmx_start_address(dmx_port_t dmx_num, uint16_t dmx_start_address) {
  DMX_DRIVER_GUARD_OR_RETURN(dmx_num, false);
  DMX_CHECK(dmx_num < DMX_NUM_MAX, 0, "dmx_num error");
  DMX_CHECK(dmx_start_address > 0 && dmx_start_address < DMX_PACKET_SIZE_MAX, 0,
            "dmx_start_address error");
  DMX_CHECK(dmx_driver_is_installed(dmx_num), 0, "driver is not installed");

  const rdm_pid_t pid = RDM_PID_DMX_START_ADDRESS;
  SemaphoreHandle_t mux = _dmx_driver_guard.driver->mux;
  if (!xSemaphoreTakeRecursive(mux, portMAX_DELAY)) return false;
  const bool valid = start_address_fits(
      dmx_start_address, start_address_footprint(dmx_num, RDM_SUB_DEVICE_ROOT));
  const bool stored = valid &&
      dmx_parameter_set(dmx_num, RDM_SUB_DEVICE_ROOT, pid, &dmx_start_address,
                         sizeof(dmx_start_address)) == sizeof(dmx_start_address);
  if (stored) {
    rdm_queue_push(dmx_num, pid);
  }
  xSemaphoreGiveRecursive(mux);
  return stored;
}

#ifdef ESP_DMX_V51_PACKED
#include "rdm/v51/packed_address_provider.inc"
#endif

#ifdef ESP_DMX_V51_CONTROLS
#include "rdm/v51/native_controls.h"
dmx_parameter_t *rdm_v51_native_block_entry_locked(dmx_port_t port,rdm_sub_device_t sd,
                                                  uint16_t *footprint,uint16_t *address) {
  dmx_driver_t *d=dmx_driver[port];
  if (!sd || !footprint || !address) return NULL;
  dmx_parameter_t *p=dmx_entry_locked(dmx_device_find(d,sd),RDM_PID_DMX_START_ADDRESS);
  if (!p || !p->data || p->callback || p->size!=sizeof(uint16_t) || !p->definition ||
      p->definition->get.handler!=rdm_rhd_get_set_start_address ||
      p->definition->set.handler!=rdm_rhd_get_set_start_address ||
      p->definition->validate_all!=start_address_validate_all || p->definition->apply_all ||
      p->definition->personalities ||
      (p->type!=DMX_PARAMETER_TYPE_DYNAMIC && p->type!=DMX_PARAMETER_TYPE_NON_VOLATILE &&
       p->type!=DMX_PARAMETER_TYPE_NON_VOLATILE_STAGED)) return NULL;
  size_t n=start_address_footprint(port,sd);
  if (!n || n>512) return NULL;
  *footprint=(uint16_t)n;
  taskENTER_CRITICAL(DMX_SPINLOCK(port));
  memcpy(address,p->data,sizeof(*address));
  taskEXIT_CRITICAL(DMX_SPINLOCK(port));
  return p;
}
#endif
