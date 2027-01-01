#ifndef ESP_DMX_V51_NATIVE_PACKED_H
#define ESP_DMX_V51_NATIVE_PACKED_H
#ifdef ESP_DMX_V51_PACKED
#include "dmx/include/service.h"
#include "rdm_v51_responder.h"
#ifdef __cplusplus
extern "C" {
#endif
/* Configuration before bus service. Explicit actual profile, bounded capacity.
 * SUB capacity includes root; INDEX capacity <=255 for native sensors.
 * For SD-only INDEX profiles, configure SUB owner as well. A failed
 * registration requires fail-closed teardown before serving. */
bool rdm_v51_register_packed(dmx_port_t,size_t sub_capacity,size_t index_capacity);
/* Explicit sensor-indexed SUB mode; allocate 9 bytes per SUB slot (max),
 * reuse same workspace, before service. Cannot retrofit a live profile. */
bool rdm_v51_register_packed_indexed_sub(dmx_port_t,size_t sub_capacity,size_t index_capacity);
bool rdm_v51_register_packed_index_subdevice(dmx_port_t,rdm_sub_device_t);
uint16_t rdm_v51_packed_flags_locked(dmx_driver_t *,rdm_sub_device_t,rdm_pid_t);
bool rdm_v51_address_read_locked(dmx_port_t,rdm_sub_device_t,uint16_t *);
bool rdm_v51_address_supported_locked(dmx_driver_t *,rdm_sub_device_t,bool set);
uint8_t rdm_v51_packed_sensor_count_locked(dmx_driver_t *,rdm_sub_device_t);
bool rdm_v51_packed_sensor_read_locked(dmx_port_t,rdm_sub_device_t,uint8_t,uint8_t[9]);
bool rdm_v51_packed_sensor_write_supported_locked(dmx_driver_t *,rdm_sub_device_t,rdm_pid_t);
bool rdm_v51_reserve_sub_pid_locked(dmx_driver_t *,rdm_pid_t);
bool rdm_v51_encode_sensor_pd(const rdm_sensor_value_t *,uint8_t[9]);
#ifdef __cplusplus
}
#endif
#endif
#endif
