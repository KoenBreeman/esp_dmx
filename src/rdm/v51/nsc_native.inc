#include "rdm/v51/native_nsc.h"
#include "rdm/include/uid.h"
#define V51_NSC_PID 0x0017u
static const rdm_parameter_definition_t v51_nsc_def;
static bool v51_nsc_snapshot_valid(const v51_nsc_t *s,uint8_t mask){
  if(s->supported!=mask)return false;
  if((mask&2)&&s->count==UINT32_MAX)return false;
  if((mask&32)&&s->errors==UINT32_MAX)return false;
  if(((mask&4)&&s->last==UINT16_MAX)||((mask&8)&&s->min==UINT16_MAX)||
      ((mask&16)&&s->max==UINT16_MAX))return false;
  if((mask&24)==24&&s->min>s->max)return false;
  if((mask&12)==12&&s->last<s->min)return false;
  if((mask&20)==20&&s->last>s->max)return false;
  return true;
}
static bool v51_nsc_current(dmx_port_t port,dmx_driver_t *d,const dmx_rx_lease_t *lease){
  if(!lease)return false;
  taskENTER_CRITICAL(DMX_SPINLOCK(port));
  bool current=dmx_rdm_request_is_current_locked(d,lease);
  taskEXIT_CRITICAL(DMX_SPINLOCK(port));
  return current&&dmx_rdm_request_is_recent(lease);
}
static size_t v51_nsc_handler(dmx_port_t port,const rdm_parameter_definition_t *def,
                             const rdm_header_t *h,const dmx_rx_lease_t *lease){
  (void)def;
  if(h->sub_device)return rdm_write_nack_reason(port,h,RDM_NR_SUB_DEVICE_OUT_OF_RANGE);
  if(h->pdl)return rdm_write_nack_reason(port,h,RDM_NR_FORMAT_ERROR);
  dmx_driver_t *d=dmx_driver[port];
  const dmx_parameter_t *p=dmx_entry_locked(&d->device.root,V51_NSC_PID);
  if(!p||p->definition!=&v51_nsc_def||p->callback||p->type!=DMX_PARAMETER_TYPE_DYNAMIC||!p->data||p->size!=sizeof(v51_native_nsc_ops_t)||
      d->device.preparing_set_all)return rdm_write_nack_reason(port,h,RDM_NR_HARDWARE_FAULT);
  const v51_native_nsc_ops_t *ops=p->data;
  bool answerless=rdm_uid_is_broadcast(&h->dest_uid);
  if(!answerless&&!v51_nsc_current(port,d,lease))return SIZE_MAX;
  if(h->cc==RDM_CC_GET_COMMAND){
    v51_nsc_t s={0};
    d->device.preparing_set_all=true;
    bool ok=ops->snapshot(ops->ctx,&s);
    d->device.preparing_set_all=false;
    if(!ok||!v51_nsc_snapshot_valid(&s,ops->supported))
      return rdm_write_nack_reason(port,h,RDM_NR_HARDWARE_FAULT);
    uint8_t pd[19];v51_nsc_encode(&s,pd);
    return rdm_write_ack(port,h,"b",pd,sizeof(pd));
  }
  size_t n=0;
  if(!answerless){
    n=rdm_write_ack(port,h,NULL,NULL,0);
    if(n!=26||!v51_nsc_current(port,d,lease))return SIZE_MAX;
  }
  d->device.preparing_set_all=true;
  bool ok=ops->reset(ops->ctx);
  d->device.preparing_set_all=false;
  if(!ok)return rdm_write_nack_reason(port,h,RDM_NR_HARDWARE_FAULT);
  ++d->device.value_generation;
  return n;
}
static const rdm_parameter_definition_t v51_nsc_def={
  .pid_cc=RDM_CC_GET_SET,.ds=RDM_DS_NOT_DEFINED,
  .get={.handler=v51_nsc_handler,.response.format="b"},
  .set={.handler=v51_nsc_handler},.pdl_size=19
};
bool rdm_v51_register_nsc(dmx_port_t port,const v51_native_nsc_ops_t *ops){
  DMX_DRIVER_GUARD_OR_RETURN(port,false);
  dmx_driver_t *d=_dmx_driver_guard.driver;
  if(!ops||!ops->supported||(ops->supported&0xc0)||!ops->snapshot||!ops->reset||
      !xSemaphoreTakeRecursive(d->mux,portMAX_DELAY))return false;
  bool ok=false;
  if(d->device.preparing_set_all)goto done;
  const dmx_parameter_t *p=dmx_entry_locked(&d->device.root,V51_NSC_PID);
  if(p){
    if(p->definition==&v51_nsc_def&&!p->callback&&p->type==DMX_PARAMETER_TYPE_DYNAMIC&&p->data&&p->size==sizeof(*ops)){
      const v51_native_nsc_ops_t *old=p->data;
      ok=old->ctx==ops->ctx&&old->supported==ops->supported&&
         old->snapshot==ops->snapshot&&old->reset==ops->reset;
    }
    goto done;
  }
  v51_nsc_t probe={0};
  d->device.preparing_set_all=true;
  ok=ops->snapshot(ops->ctx,&probe)&&v51_nsc_snapshot_valid(&probe,ops->supported);
  d->device.preparing_set_all=false;
  if(!ok)goto done;
  ok=false;
  v51_native_nsc_ops_t copy=*ops;
  if(!dmx_parameter_add(port,0,V51_NSC_PID,DMX_PARAMETER_TYPE_DYNAMIC,&copy,sizeof(copy)))goto done;
  ok=rdm_definition_set(port,0,V51_NSC_PID,&v51_nsc_def);
  if(!ok)dmx_parameter_discard_last_root_locked(d,V51_NSC_PID);
done:
  xSemaphoreGiveRecursive(d->mux);return ok;
}
