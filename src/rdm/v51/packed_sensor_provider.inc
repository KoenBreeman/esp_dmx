/* Included after actual sensor handlers. Native codec reused from P07. */
#include "rdm/v51/native_packed.h"
static const rdm_sensors_t *v51_packed_sensors(dmx_driver_t *d,rdm_sub_device_t sd){
  const dmx_parameter_t *p=dmx_entry_locked(dmx_device_find(d,sd),RDM_PID_SENSOR_VALUE);
  if(!p||!p->data||!p->definition||p->size<sizeof(rdm_sensors_t)||
      p->definition->get.handler!=rdm_rhd_get_set_sensor_value||p->definition->personalities)
    return NULL;
  const rdm_sensors_t *s=p->data;
  return p->size==sizeof(*s)+(size_t)s->sensor_count*sizeof(rdm_sensor_value_t)?s:NULL;
}
uint8_t rdm_v51_packed_sensor_count_locked(dmx_driver_t *d,rdm_sub_device_t sd){
  const rdm_sensors_t *s=v51_packed_sensors(d,sd);return s?s->sensor_count:0;
}
bool rdm_v51_packed_sensor_read_locked(dmx_port_t port,rdm_sub_device_t sd,uint8_t index,uint8_t out[9]){
  const rdm_sensors_t *s=v51_packed_sensors(dmx_driver[port],sd);
  if(!s||index>=s->sensor_count)return false;
  rdm_sensor_value_t v;
  taskENTER_CRITICAL(DMX_SPINLOCK(port));
  v=s->sensor_value[index];
  taskEXIT_CRITICAL(DMX_SPINLOCK(port));
  return rdm_v51_encode_sensor_pd(&v,out);
}
bool rdm_v51_packed_sensor_write_supported_locked(dmx_driver_t *d,rdm_sub_device_t sd,rdm_pid_t pid){
  if(pid!=RDM_PID_SENSOR_VALUE&&pid!=RDM_PID_RECORD_SENSORS)return false;
  if(!rdm_v51_packed_sensor_count_locked(d,sd))return false;
  const dmx_parameter_t *p=dmx_entry_locked(dmx_device_find(d,sd),pid);
  if(!p||p->callback||!p->definition||p->definition->personalities||
      p->definition->validate_all!=sensor_validate_all)return false;
  return pid==RDM_PID_SENSOR_VALUE?p->definition->apply_all==sensor_reset_all:
      pid==RDM_PID_RECORD_SENSORS&&p->definition->apply_all==sensor_record_all;
}
