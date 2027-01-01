#ifndef ESP_DMX_V51_NATIVE_SENSOR_H
#define ESP_DMX_V51_NATIVE_SENSOR_H
/* Internal opt-in module. No allocation or call in feature-off code. */
#ifdef ESP_DMX_V51_SENSOR_SUBSCRIBE
#include "dmx/include/types.h"
#include "rdm/include/types.h"
#include "rdm_v51_providers.h"
#define V51_NATIVE_SENSOR_PID ((rdm_pid_t)0x0034u)
#define V51_NATIVE_DROP SIZE_MAX
struct dmx_driver_t;
#ifdef __cplusplus
extern "C" {
#endif
bool rdm_v51_reserve_sub_pid_locked(struct dmx_driver_t *,rdm_pid_t);
bool rdm_v51_encode_sensor_pd(const rdm_sensor_value_t *,uint8_t[9]);
/* Register only when the application will publish via the opt-in owner.
 * Call during configuration before servicing bus. No public mask setter. */
bool rdm_v51_register_sensor_subscribe(dmx_port_t,rdm_sub_device_t);
/* Call after successful existing rdm_sensor_set (or actual sensor update).
 * changed must reflect real current-state change; retry on BACKPRESSURE
 * with the current snapshot and changed=true, outside the DMX hotpath.
 * No update operation is duplicated; no second event queue. */
v51_sensor_event_t rdm_v51_publish_sensor_value(dmx_port_t,rdm_sub_device_t,
    uint8_t sensor,bool changed,uint8_t priority);
#ifdef __cplusplus
}
#endif
#endif
#endif
