/* Included after the actual address handler. Do not copy footprint rules. */
#include "rdm/v51/native_packed.h"
bool rdm_v51_address_supported_locked(dmx_driver_t *d,rdm_sub_device_t sd,bool set){
  const dmx_parameter_t *p=dmx_entry_locked(dmx_device_find(d,sd),RDM_PID_DMX_START_ADDRESS);
  if(!p||!p->data||p->size!=sizeof(uint16_t)||!p->definition)return false;
  const rdm_parameter_definition_t *def=p->definition;
  if(def->get.handler!=rdm_rhd_get_set_start_address||def->personalities||
      def->pid_cc!=RDM_CC_GET_SET||!def->get.response.format||
      strcmp(def->get.response.format,"w$"))return false;
  if(!set)return true;
  return !p->callback&&def->validate_all==start_address_validate_all&&!def->apply_all&&
      (p->type==DMX_PARAMETER_TYPE_DYNAMIC||p->type==DMX_PARAMETER_TYPE_NON_VOLATILE||
       p->type==DMX_PARAMETER_TYPE_NON_VOLATILE_STAGED);
}
bool rdm_v51_address_read_locked(dmx_port_t port,rdm_sub_device_t sd,uint16_t *value){
  dmx_driver_t *d=dmx_driver[port];
  if(!value||!rdm_v51_address_supported_locked(d,sd,false))return false;
  if(!start_address_footprint(port,sd)){*value=DMX_START_ADDRESS_NONE;return true;}
  const dmx_parameter_t *p=dmx_entry_locked(dmx_device_find(d,sd),RDM_PID_DMX_START_ADDRESS);
  taskENTER_CRITICAL(DMX_SPINLOCK(port));
  memcpy(value,p->data,sizeof(*value));
  taskEXIT_CRITICAL(DMX_SPINLOCK(port));
  return true;
}
