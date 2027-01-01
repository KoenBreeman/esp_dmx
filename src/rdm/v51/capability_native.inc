#include "rdm/v51/native_session.h"
#ifdef ESP_DMX_V51_HIRES
static const rdm_parameter_definition_t v51_hires_def;
#endif
#ifdef ESP_DMX_V51_UNICODE
static const rdm_parameter_definition_t v51_unicode_def;
#ifdef ESP_DMX_V51_HIRES
static const rdm_parameter_definition_t v51_unicode_hires_def;
#endif
#endif
#if defined(ESP_DMX_V51_HIRES) || defined(ESP_DMX_V51_UNICODE)
uint8_t rdm_v51_flags_locked(dmx_driver_t *d){
 const dmx_parameter_t *p=dmx_entry_locked(&d->device.root,0x0056u);
 if(!d->rdm.queue||!p||p->callback)return 0;
#ifdef ESP_DMX_V51_HIRES
 if(p->definition==&v51_hires_def)return 2u;
#endif
#ifdef ESP_DMX_V51_UNICODE
 if(p->definition==&v51_unicode_def)return 1u;
#ifdef ESP_DMX_V51_HIRES
 if(p->definition==&v51_unicode_hires_def)return 3u;
#endif
#endif
 return 0;
}
#endif
static size_t v51_flags_get(dmx_port_t port,const rdm_parameter_definition_t *def,
                            const rdm_header_t *h,const dmx_rx_lease_t *lease){
 (void)def;(void)lease;
 uint8_t flags=0;
#if defined(ESP_DMX_V51_HIRES) || defined(ESP_DMX_V51_UNICODE)
 const uint8_t supported=rdm_v51_flags_locked(dmx_driver[port]);
#else
 const uint8_t supported=0;
#endif
 const v51_r_result_t r=v51_caps_get(h->cc,h->sub_device,h->pdl,supported,&flags);
 return r.status==V51_R_ACK?rdm_write_ack(port,h,"b$",&flags,1):
     rdm_write_nack_reason(port,h,(rdm_nr_t)r.reason);
}
static const rdm_parameter_definition_t v51_flags_def={
 .pid_cc=RDM_CC_GET,.ds=RDM_DS_UNSIGNED_BYTE,
 .get={.handler=v51_flags_get,.response.format="b$"},.pdl_size=1,.max_value=0};
#ifdef ESP_DMX_V51_HIRES
static const rdm_parameter_definition_t v51_hires_def={
 .pid_cc=RDM_CC_GET,.ds=RDM_DS_UNSIGNED_BYTE,
 .get={.handler=v51_flags_get,.response.format="b$"},.pdl_size=1,.max_value=2};
#endif
#ifdef ESP_DMX_V51_UNICODE
static const rdm_parameter_definition_t v51_unicode_def={
 .pid_cc=RDM_CC_GET,.ds=RDM_DS_UNSIGNED_BYTE,
 .get={.handler=v51_flags_get,.response.format="b$"},.pdl_size=1,.max_value=1};
#ifdef ESP_DMX_V51_HIRES
static const rdm_parameter_definition_t v51_unicode_hires_def={
 .pid_cc=RDM_CC_GET,.ds=RDM_DS_UNSIGNED_BYTE,
 .get={.handler=v51_flags_get,.response.format="b$"},.pdl_size=1,.max_value=3};
#endif
#endif
static bool v51_register_flags(dmx_port_t port,const rdm_parameter_definition_t *definition){
 DMX_DRIVER_GUARD_OR_RETURN(port,false);
 dmx_driver_t *d=_dmx_driver_guard.driver;
 if(!xSemaphoreTakeRecursive(d->mux,portMAX_DELAY))return false;
 bool ok=false;
 if(!d->device.preparing_set_all
#if defined(ESP_DMX_V51_HIRES) || defined(ESP_DMX_V51_UNICODE)
    &&(definition==&v51_flags_def||d->rdm.queue)
#endif
    ){
  const rdm_pid_t pid=0x0056u;
  const dmx_parameter_t *p=dmx_entry_locked(&d->device.root,pid);
  if(p)ok=p->definition==definition&&!p->callback;
  else if(dmx_parameter_add(port,0,pid,DMX_PARAMETER_TYPE_NULL,NULL,0)){
   ok=rdm_definition_set(port,0,pid,definition);
   if(!ok)dmx_parameter_discard_last_root_locked(d,pid);
  }
 }
 xSemaphoreGiveRecursive(d->mux);return ok;
}
bool rdm_v51_register_flag_support(dmx_port_t port){
 return v51_register_flags(port,&v51_flags_def);
}
#ifdef ESP_DMX_V51_HIRES
bool rdm_v51_register_hires_support(dmx_port_t port){
 return v51_register_flags(port,&v51_hires_def);
}
#endif
#ifdef ESP_DMX_V51_UNICODE
bool rdm_v51_register_unicode_support(dmx_port_t port,bool hires){
#ifdef ESP_DMX_V51_HIRES
 if(hires)return v51_register_flags(port,&v51_unicode_hires_def);
#else
 if(hires)return false;
#endif
 return v51_register_flags(port,&v51_unicode_def);
}
#endif
