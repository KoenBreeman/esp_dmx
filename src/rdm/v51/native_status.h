#ifndef ESP_DMX_V51_NATIVE_STATUS_H
#define ESP_DMX_V51_NATIVE_STATUS_H
#ifdef ESP_DMX_V51_STATUS
#include "dmx/include/types.h"
#include "dmx/rx_pool.h"
#include "rdm/include/types.h"
#include "rdm_v51_status.h"
#include "rdm_v51_optional.h"
struct dmx_driver_t;
#ifdef __cplusplus
extern "C" {
#endif
/* Configuration only. Existing QUEUED_MESSAGE queue must be registered.
 * A false result must not be followed by advertisement of this feature. */
bool rdm_v51_register_status(dmx_port_t port,size_t capacity);
/* Task context: application supplies effective threshold until native
 * SUB_DEVICE_STATUS_REPORT_THRESHOLD provider is installed. */
bool rdm_v51_report_status(dmx_port_t port,uint8_t threshold,rdm_sub_device_t sd,
                           uint8_t type,uint16_t id,int16_t data1,int16_t data2);
/* Same existing store and lifetime guard, zero semaphore wait. Task only.
 * False means no record was appended; retry/coalesce outside the driver. */
bool rdm_v51_try_report_status(dmx_port_t port,uint8_t threshold,rdm_sub_device_t sd,
                              uint8_t type,uint16_t id,int16_t data1,int16_t data2);
/* The immutable snapshot stays valid until the handler returns. No alias
 * with the reporting store, transport, allocation or reentrant mutation.
 * Provider returns actual reportable persistent conditions for target scope. */
typedef bool (*v51_status_snapshot_t)(void *,rdm_sub_device_t,const v51_status_record_t **,size_t *);
bool rdm_v51_config_status_providers(dmx_port_t,v51_label_lookup_t,v51_status_snapshot_t,void *);
bool rdm_v51_register_status_provider(dmx_port_t,rdm_sub_device_t,rdm_pid_t,uint8_t initial);
bool rdm_v51_reserve_sub_pid_locked(struct dmx_driver_t *,rdm_pid_t);
bool rdm_v51_status_can_remove_locked(struct dmx_driver_t *);
void rdm_v51_status_removed_locked(struct dmx_driver_t *,rdm_sub_device_t);
bool rdm_v51_clear_enabled_locked(struct dmx_driver_t *);
size_t rdm_v51_clear_status_locked(dmx_port_t,struct dmx_driver_t *,const rdm_header_t *,const dmx_rx_lease_t *,bool);
bool rdm_v51_status_enabled_locked(struct dmx_driver_t *);
void rdm_v51_status_finish_locked(struct dmx_driver_t *,bool sent);
void rdm_v51_status_reset_locked(struct dmx_driver_t *);
#ifdef __cplusplus
}
#endif
#endif
#endif
