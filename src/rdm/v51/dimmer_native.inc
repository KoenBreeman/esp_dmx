#include "rdm/v51/native_dimmer.h"
#include "rdm/include/uid.h"
typedef struct {
  const v51_dimmer_profile_t *profile;
  v51_dimmer_backend_t backend;
} v51_native_dimmer_t;
static const rdm_parameter_definition_t v51_dimmer_defs[9];
static bool v51_dimmer_current(dmx_port_t port,dmx_driver_t *d,const dmx_rx_lease_t *lease){
  if(!lease)return false;
  taskENTER_CRITICAL(DMX_SPINLOCK(port));
  bool current=dmx_rdm_request_is_current_locked(d,lease);
  taskEXIT_CRITICAL(DMX_SPINLOCK(port));
  return current&&dmx_rdm_request_is_recent(lease);
}
static size_t v51_dimmer_handler(dmx_port_t port,const rdm_parameter_definition_t *def,
                                 const rdm_header_t *h,const dmx_rx_lease_t *lease){
  if(h->sub_device)return rdm_write_nack_reason(port,h,RDM_NR_SUB_DEVICE_OUT_OF_RANGE);
  if(h->pid<0x0340u||h->pid>0x0348u||def!=&v51_dimmer_defs[h->pid-0x0340u])
    return rdm_write_nack_reason(port,h,RDM_NR_UNKNOWN_PID);
  dmx_driver_t *d=dmx_driver[port];
  const dmx_parameter_t *p=dmx_entry_locked(&d->device.root,h->pid);
  if(!p||p->definition!=def||p->callback||p->type!=DMX_PARAMETER_TYPE_DYNAMIC||
      !p->data||p->size!=sizeof(v51_native_dimmer_t)||d->device.preparing_set_all)
    return rdm_write_nack_reason(port,h,RDM_NR_HARDWARE_FAULT);
  const v51_native_dimmer_t *owner=p->data;
  uint8_t pd[5],out[231];size_t written=0;
  if(h->pdl>sizeof(pd)||(h->pdl&&rdm_read_pd_with_lease(port,lease,"b",pd,h->pdl)!=h->pdl))
    return rdm_write_nack_reason(port,h,RDM_NR_FORMAT_ERROR);
  bool answerless=rdm_uid_is_broadcast(&h->dest_uid);
  if(!answerless&&!v51_dimmer_current(port,d,lease))return SIZE_MAX;
  bool set=h->cc==RDM_CC_SET_COMMAND;
  if(set&&def->pid_cc!=RDM_CC_GET_SET)
    return rdm_write_nack_reason(port,h,RDM_NR_UNSUPPORTED_COMMAND_CLASS);
  /* Preflight response storage before real output application. The responder
   * owns mux and does not transmit until this function returns. */
  if(set&&!answerless){
    if(rdm_write_ack(port,h,NULL,NULL,0)!=26||!v51_dimmer_current(port,d,lease))return SIZE_MAX;
  }
  uint16_t reason=0;
  d->device.preparing_set_all=true;
  v51_dimmer_outcome_t result=set?
      v51_dimmer_backend_set(owner->profile,&owner->backend,h->pid,pd,h->pdl,&reason):
      v51_dimmer_backend_get(owner->profile,&owner->backend,h->pid,pd,h->pdl,out,&written,&reason);
  d->device.preparing_set_all=false;
  if(set&&(result==V51_DIM_OK||result==V51_DIM_AMBIGUOUS))++d->device.value_generation;
  if(!answerless&&!v51_dimmer_current(port,d,lease))return SIZE_MAX;
  if(result!=V51_DIM_OK)return rdm_write_nack_reason(port,h,
      result==V51_DIM_NACK?(rdm_nr_t)reason:RDM_NR_HARDWARE_FAULT);
  if(set)return answerless?0:26;
  return rdm_write_ack(port,h,"b",out,written);
}
#define V51_DIM_GET(n) {.pid_cc=RDM_CC_GET,.ds=RDM_DS_NOT_DEFINED,.get={.handler=v51_dimmer_handler,.response.format="b"},.pdl_size=(n)}
#define V51_DIM_DESC(n) {.pid_cc=RDM_CC_GET,.ds=RDM_DS_NOT_DEFINED,.get={.handler=v51_dimmer_handler,.request.format="b",.response.format="b"},.pdl_size=(n)}
#define V51_DIM_SET(n) {.pid_cc=RDM_CC_GET_SET,.ds=RDM_DS_NOT_DEFINED,.get={.handler=v51_dimmer_handler,.response.format="b"},.set={.handler=v51_dimmer_handler,.request.format="b"},.pdl_size=(n)}
static const rdm_parameter_definition_t v51_dimmer_defs[9]={
  V51_DIM_GET(11),V51_DIM_SET(5),V51_DIM_SET(2),V51_DIM_SET(2),V51_DIM_DESC(33),
  V51_DIM_SET(2),V51_DIM_DESC(33),V51_DIM_SET(2),V51_DIM_DESC(37)};
#undef V51_DIM_GET
#undef V51_DIM_DESC
#undef V51_DIM_SET
bool rdm_v51_register_dimmer(dmx_port_t port,const v51_dimmer_profile_t *profile,
                             const v51_dimmer_backend_t *backend){
  DMX_DRIVER_GUARD_OR_RETURN(port,false);
  dmx_driver_t *d=_dmx_driver_guard.driver;
  if(!profile||!backend||!backend->read||!backend->apply||
      !xSemaphoreTakeRecursive(d->mux,portMAX_DELAY))return false;
  bool ok=false,any=false,all=true;
  if(d->device.preparing_set_all||!v51_dimmer_profile_valid(profile))goto done;
  uint8_t out[231];size_t written;uint16_t reason;
  d->device.preparing_set_all=true;
  v51_dimmer_outcome_t probe=v51_dimmer_backend_get(profile,backend,0x0340,NULL,0,out,&written,&reason);
  d->device.preparing_set_all=false;
  if(probe!=V51_DIM_OK)goto done;
  bool selected[9]={true,profile->min_supported,profile->max_supported,
      profile->count[0]!=0,profile->count[0]!=0,profile->count[1]!=0,profile->count[1]!=0,
      profile->count[2]!=0,profile->count[2]!=0};
  for(unsigned i=0;i<9;++i){
    const dmx_parameter_t *p=dmx_entry_locked(&d->device.root,0x0340u+i);
    if(!selected[i]){if(p)goto done;continue;}
    if(!p){all=false;continue;}
    any=true;
    if(p->definition!=&v51_dimmer_defs[i]||p->callback||p->type!=DMX_PARAMETER_TYPE_DYNAMIC||
        !p->data||p->size!=sizeof(v51_native_dimmer_t))goto done;
    const v51_native_dimmer_t *old=p->data;
    if(old->profile!=profile||old->backend.ctx!=backend->ctx||
        old->backend.read!=backend->read||old->backend.apply!=backend->apply)goto done;
  }
  if(any){ok=all;goto done;}
  unsigned added[9],count=0;
  v51_native_dimmer_t copy={profile,*backend};
  for(unsigned i=0;i<9;++i)if(selected[i]){
    if(!dmx_parameter_add(port,0,0x0340u+i,DMX_PARAMETER_TYPE_DYNAMIC,&copy,sizeof(copy)))goto rollback;
    added[count++]=i;
    if(!rdm_definition_set(port,0,0x0340u+i,&v51_dimmer_defs[i]))goto rollback;
  }
  ok=true;goto done;
rollback:
  while(count)dmx_parameter_discard_last_root_locked(d,0x0340u+added[--count]);
done:
  xSemaphoreGiveRecursive(d->mux);return ok;
}
