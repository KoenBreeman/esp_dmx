#include "esp_dmx.h"
#include "esp_log.h"
#include "dmx/include/parameter.h"
#include "rdm/responder.h"
#include "rdm/responder/include/utils.h"

static bool configure_child(dmx_port_t port, rdm_sub_device_t child) {
  return rdm_register_sub_device(port, child) &&
         rdm_subdevice_parameter_clone(port, child, RDM_PID_DMX_PERSONALITY) &&
         rdm_subdevice_parameter_clone(port, child, RDM_PID_DMX_PERSONALITY_DESCRIPTION) &&
         rdm_subdevice_parameter_clone(port, child, RDM_PID_DMX_START_ADDRESS) &&
         rdm_subdevice_parameter_clone(port, child, RDM_PID_SUPPORTED_PARAMETERS);
}

void app_main(void) {
  const dmx_port_t port = DMX_NUM_1;
  dmx_config_t config = DMX_CONFIG_DEFAULT;
  config.sub_device_parameter_count = 8;
  const dmx_personality_t personalities[] = {{2, "Two slots"}};
  if (!dmx_driver_install(port, &config, personalities, 1)) {
    ESP_LOGE("r198", "Driver installation failed");
    return;
  }
#ifdef CONFIG_IDF_TARGET_ESP32S3
  const int rx = 18, rts = 16;
#else
  const int rx = 16, rts = 4;
#endif
  if (!dmx_set_pin(port, 17, rx, rts) || !configure_child(port, 1) || !configure_child(port, 2)) {
    ESP_LOGE("r198", "Could not configure both standard subdevices");
    if (!dmx_driver_delete(port)) ESP_LOGE("r198", "Driver cleanup failed");
    return;
  }
  dmx_packet_t packet;
  uint32_t last[3] = {UINT32_MAX, UINT32_MAX, UINT32_MAX};
  while (true) {
    if (!dmx_receive(port, &packet, DMX_TIMEOUT_TICK)) continue;
    if (packet.is_rdm) {
      rdm_send_response(port);
    } else if (packet.sc == DMX_SC && packet.err == DMX_OK) {
      for (rdm_sub_device_t sd = 0; sd <= 2; ++sd) {
        uint16_t address;
        uint8_t sample[2];
        if (dmx_parameter_copy(port, sd, RDM_PID_DMX_START_ADDRESS, &address, sizeof(address)) != sizeof(address) ||
            !address || address > 511 || dmx_read_offset(port, address, sample, sizeof(sample)) != sizeof(sample))
          continue;
        const uint16_t value = (uint16_t) ((uint16_t) sample[0] << 8) | sample[1];
        if (last[sd] != value) {
          last[sd] = value;
          ESP_LOGD("r198", "Subdevice %u slots @%u: %u", (unsigned) sd, (unsigned) address, (unsigned) value);
        }
      }
    }
  }
}
