#include "include/product_info.h"

#include "dmx/include/driver.h"
#include "dmx/include/service.h"
#include "rdm/controller/include/utils.h"
#include "rdm/include/driver.h"
#include "rdm/include/uid.h"

size_t rdm_send_get_device_info(dmx_port_t dmx_num, const rdm_uid_t *dest_uid,
                                rdm_sub_device_t sub_device,
                                rdm_device_info_t *device_info,
                                rdm_ack_t *ack) {
  DMX_DRIVER_GUARD_OR_RETURN(dmx_num, 0);
  DMX_CHECK(dmx_num < DMX_NUM_MAX, 0, "dmx_num error");
  DMX_CHECK(dest_uid != NULL, 0, "dest_uid is null");
  DMX_CHECK(!rdm_uid_is_broadcast(dest_uid), 0, "dest_uid error");
  DMX_CHECK(sub_device <= RDM_SUB_DEVICE_WIRE_MAX, 0, "sub_device error");
  DMX_CHECK(device_info != NULL, 0, "device_info is null");
  DMX_CHECK(dmx_driver_is_installed(dmx_num), 0, "driver is not installed");

  const rdm_request_t request = {
    .dest_uid = dest_uid,
    .sub_device = sub_device,
    .cc = RDM_CC_GET_COMMAND,
    .pid = RDM_PID_DEVICE_INFO
  };

  const char *format = "bbwwdwbbwwb$";
  return rdm_send_request(dmx_num, &request, format, device_info,
                          sizeof(*device_info), ack);
}

size_t rdm_send_get_software_version_label(dmx_port_t dmx_num,
                                           const rdm_uid_t *dest_uid,
                                           rdm_sub_device_t sub_device,
                                           char *software_version_label,
                                           size_t size, rdm_ack_t *ack) {
  DMX_DRIVER_GUARD_OR_RETURN(dmx_num, 0);
  DMX_CHECK(dmx_num < DMX_NUM_MAX, 0, "dmx_num error");
  DMX_CHECK(dest_uid != NULL, 0, "dest_uid is null");
  DMX_CHECK(sub_device <= RDM_SUB_DEVICE_WIRE_MAX,
            0, "sub_device error");
  DMX_CHECK(software_version_label != NULL, 0,
            "software_version_label is null");
  DMX_CHECK(dmx_driver_is_installed(dmx_num), 0, "driver is not installed");

  const rdm_request_t request = {.dest_uid = dest_uid,
                                 .sub_device = sub_device,
                                 .cc = RDM_CC_GET_COMMAND,
                                 .pid = RDM_PID_SOFTWARE_VERSION_LABEL};

  const char *format = "a$";
  return rdm_send_request(dmx_num, &request, format, software_version_label,
                          size, ack);
}

bool rdm_send_get_supported_parameters(dmx_port_t port, const rdm_uid_t *uid,
    rdm_sub_device_t sd, rdm_supported_parameter_t *entries, size_t capacity,
    size_t *count, bool *enhanced, rdm_ack_t *ack) {
  if (count) *count = 0;
  if (enhanced) *enhanced = false;
  if (!uid || rdm_uid_is_broadcast(uid) || !entries || !capacity || !count ||
      sd > RDM_SUB_DEVICE_WIRE_MAX) return false;
  DMX_DRIVER_GUARD_OR_RETURN(port, false);

  dmx_driver_t *driver = dmx_driver[port];
  if (!xSemaphoreTakeRecursive(driver->mux, portMAX_DELAY)) return false;
  taskENTER_CRITICAL(DMX_SPINLOCK(port));
  const bool claimed = driver->is_enabled && !driver->discovery_owner &&
                       !driver->controller_owner;
  if (claimed) driver->discovery_owner = xTaskGetCurrentTaskHandle();
  taskEXIT_CRITICAL(DMX_SPINLOCK(port));
  xSemaphoreGiveRecursive(driver->mux);
  if (!claimed) return false;

  rdm_request_t request = {.dest_uid = uid, .sub_device = sd,
      .cc = RDM_CC_GET_COMMAND, .pid = RDM_PID_SUPPORTED_PARAMETERS_ENHANCED};
  size_t used = 0;
  bool success = false;
  bool use_enhanced = true;
  rdm_ack_t response = {0};
  for (;;) {
    uint16_t words[RDM_PD_SIZE_MAX / sizeof(uint16_t)];
    rdm_send_request(port, &request, "w", words, sizeof(words), &response);
    if (response.err != DMX_OK) break;
    if (use_enhanced && used == 0 &&
        response.type == RDM_RESPONSE_TYPE_NACK_REASON &&
        response.nack_reason == RDM_NR_UNKNOWN_PID) {
      use_enhanced = false;
      request.pid = RDM_PID_SUPPORTED_PARAMETERS;
      continue;
    }
    const size_t stride = use_enhanced ? 2 : 1;
    const size_t bytes = stride * sizeof(uint16_t);
    if ((response.type != RDM_RESPONSE_TYPE_ACK &&
         response.type != RDM_RESPONSE_TYPE_ACK_OVERFLOW) ||
        response.pdl > sizeof(words) || response.pdl % bytes ||
        (!response.pdl && (use_enhanced ||
                          response.type == RDM_RESPONSE_TYPE_ACK_OVERFLOW))) break;

    const size_t records = response.pdl / bytes;
    if (records > capacity - used) break;
    bool duplicate = false;
    for (size_t j = 0; j < records; ++j) {
      const rdm_pid_t pid = words[j * stride];
      if (!pid) duplicate = true;
      for (size_t i = 0; i < used && !duplicate; ++i)
        if (entries[i].pid == pid) duplicate = true;
      if (duplicate) break;
      uint16_t support = use_enhanced ? words[j * stride + 1] & 0xffu : 0;
      if (sd != RDM_SUB_DEVICE_ROOT) support &= ~0x40u;
      entries[used++] = (rdm_supported_parameter_t){pid, support};
    }
    if (duplicate) break;
    if (response.type == RDM_RESPONSE_TYPE_ACK) {
      success = true;
      break;
    }
  }

  taskENTER_CRITICAL(DMX_SPINLOCK(port));
  driver->discovery_owner = NULL;
  taskEXIT_CRITICAL(DMX_SPINLOCK(port));
  xSemaphoreGive(driver->rx_mixed_ready);
  xSemaphoreGive(driver->rx_request_ready);
  if (ack) *ack = response;
  if (success) {
    *count = used;
    if (enhanced) *enhanced = use_enhanced;
  }
  return success;
}
