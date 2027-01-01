#include "rdm/v54/native_properties.h"
#include "rdm/lease_access.h"

static const rdm_parameter_definition_t v54_property_defs[16];
static bool v54_root_property(rdm_pid_t pid){
  return pid>=0x0900u&&pid<=0x090fu&&(V54_PROPERTY_ROOT_MASK&V54_PROPERTY_BIT(pid));
}
static const v54_property_ops_t *v54_property_entry(dmx_driver_t *d,rdm_pid_t pid){
  if(!v54_root_property(pid))return NULL;
  const dmx_parameter_t *p=dmx_entry_locked(dmx_device_find(d,0),pid);
  if(!p||p->definition!=&v54_property_defs[pid-0x0900u]||p->callback||
      p->type!=DMX_PARAMETER_TYPE_DYNAMIC||!p->data||p->size!=sizeof(v54_property_ops_t))return NULL;
  return p->data;
}
bool rdm_v54_property_enabled_locked(dmx_driver_t *d,rdm_pid_t pid){
  return v54_property_entry(d,pid)!=NULL;
}
static size_t v54_property_nack(dmx_port_t port,const rdm_header_t *h,uint16_t reason){
  switch(reason){
    case V54_PROPERTY_UNKNOWN: case V54_PROPERTY_FORMAT: case V54_PROPERTY_FAULT:
    case V54_PROPERTY_WRITE_PROTECT: case V54_PROPERTY_CLASS: case V54_PROPERTY_RANGE:
    case V54_PROPERTY_BUSY: case V54_PROPERTY_SD: case V54_PROPERTY_ACTION:
    case V54_PROPERTY_ENDPOINT: case V54_PROPERTY_MODE: case V54_PROPERTY_UID:
    case V54_PROPERTY_ALL_FAIL: break;
    default: reason=V54_PROPERTY_FAULT;break;
  }
  return rdm_write_nack_reason(port,h,(rdm_nr_t)reason);
}
static bool v54_property_current(dmx_port_t port,dmx_driver_t *d,const dmx_rx_lease_t *lease){
  if(!lease)return false;
  taskENTER_CRITICAL(DMX_SPINLOCK(port));
  bool current=dmx_rdm_request_is_current_locked(d,lease);
  taskEXIT_CRITICAL(DMX_SPINLOCK(port));
  return current&&dmx_rdm_request_is_recent(lease);
}
static size_t v54_property_handler(dmx_port_t port,const rdm_parameter_definition_t *def,
                                   const rdm_header_t *h,const dmx_rx_lease_t *lease){
  dmx_driver_t *d=dmx_driver[port];
  const v54_property_ops_t *ops=v54_property_entry(d,h->pid);
  bool set=h->cc==RDM_CC_SET_COMMAND,answerless=rdm_uid_is_broadcast(&h->dest_uid);
  uint8_t req[V54_PROPERTY_PD_MAX]={0},out[V54_PROPERTY_PD_MAX]={0};
  size_t n=0,canonical=0;
  if(h->sub_device)return v54_property_nack(port,h,V54_PROPERTY_SD);
  if(!ops||def!=&v54_property_defs[h->pid-0x0900u]||d->device.preparing_set_all||
      !(ops->mask&V54_PROPERTY_BIT(h->pid)))return v54_property_nack(port,h,V54_PROPERTY_FAULT);
  if(answerless&&!set)return 0;
  if(h->pdl>sizeof(req)||(h->pdl&&rdm_read_pd_with_lease(port,lease,"b",req,h->pdl)!=h->pdl))
    return v54_property_nack(port,h,V54_PROPERTY_FORMAT);
  uint16_t status=v54_property_request(h->pid,h->cc,h->sub_device,req,h->pdl,&canonical);
  if(status!=V54_PROPERTY_OK)return v54_property_nack(port,h,status);
  if(!set){
    d->device.preparing_set_all=true;
    status=ops->read(ops->ctx,h->pid,req,canonical,out,sizeof(out),&n);
    d->device.preparing_set_all=false;
    if(status!=V54_PROPERTY_OK)return v54_property_nack(port,h,status);
    if(!v54_property_ack(h->pid,h->cc,0,req,canonical,out,n,false))
      return v54_property_nack(port,h,V54_PROPERTY_FAULT);
    return rdm_write_ack(port,h,"b",out,n);
  }
  if(!ops->apply)return v54_property_nack(port,h,V54_PROPERTY_FAULT);
  if(!answerless&&(!v54_property_current(port,d,lease)||
      rdm_write_ack(port,h,"b",req,2)!=28||!v54_property_current(port,d,lease)))return SIZE_MAX;
  d->device.preparing_set_all=true;
  status=ops->apply(ops->ctx,h->pid,req,canonical);
  d->device.preparing_set_all=false;
  if(status!=V54_PROPERTY_OK)return answerless?0:v54_property_nack(port,h,status);
  ++d->device.value_generation;
  return answerless?0:28;
}
#define V54_PROPERTY_GET(max) {.pid_cc=RDM_CC_GET,.ds=RDM_DS_NOT_DEFINED, \
  .get={.handler=v54_property_handler,.request.format="b",.response.format="b"},.pdl_size=max}
#define V54_PROPERTY_RW(max) {.pid_cc=RDM_CC_GET_SET,.ds=RDM_DS_NOT_DEFINED, \
  .get={.handler=v54_property_handler,.request.format="b",.response.format="b"}, \
  .set={.handler=v54_property_handler,.request.format="b",.response.format="b"},.pdl_size=max}
static const rdm_parameter_definition_t v54_property_defs[16]={
  [2]=V54_PROPERTY_RW(3),[3]=V54_PROPERTY_RW(4),[4]=V54_PROPERTY_RW(3),
  [5]=V54_PROPERTY_RW(34),[6]=V54_PROPERTY_RW(3),[7]=V54_PROPERTY_RW(5),
  [8]=V54_PROPERTY_RW(3),[9]=V54_PROPERTY_RW(4),
  [10]=V54_PROPERTY_GET(33),[13]=V54_PROPERTY_GET(16)
};
#undef V54_PROPERTY_GET
#undef V54_PROPERTY_RW
bool rdm_v54_register_properties(dmx_port_t port,const v54_property_ops_t *ops){
  if(!ops||!ops->read||!ops->mask||(ops->mask&~V54_PROPERTY_ROOT_MASK)||
      ((ops->mask&V54_PROPERTY_SET_MASK)&&!ops->apply)||
      ((ops->mask&V54_PROPERTY_BIT(0x0909u))&&!(ops->mask&V54_PROPERTY_BIT(0x090au))))return false;
  DMX_DRIVER_GUARD_OR_RETURN(port,false);
  dmx_driver_t *d=_dmx_driver_guard.driver;
  if(!xSemaphoreTakeRecursive(d->mux,portMAX_DELAY))return false;
  bool ok=false;
  uint16_t existing=0,added=0;
  dmx_device_t *dev=dmx_device_find(d,0);
  if(!dev||d->device.preparing_set_all||
      !rdm_v54_inventory_enabled_locked(d,0x0900u))goto done;
  for(unsigned i=0;i<16;i++){
    uint16_t bit=(uint16_t)(1u<<i);
    if(!(ops->mask&bit))continue;
    const dmx_parameter_t *p=dmx_entry_locked(dev,0x0900u+i);
    if(!p)continue;
    const v54_property_ops_t *old=v54_property_entry(d,0x0900u+i);
    if(!old||old->ctx!=ops->ctx||old->mask!=ops->mask||old->read!=ops->read||old->apply!=ops->apply)goto done;
    existing|=bit;
  }
  if(existing){ok=existing==ops->mask;goto done;}
  for(unsigned i=0;i<16;i++){
    uint16_t bit=(uint16_t)(1u<<i);
    if(!(ops->mask&bit))continue;
    v54_property_ops_t copy=*ops;
    if(!dmx_parameter_add(port,0,0x0900u+i,DMX_PARAMETER_TYPE_DYNAMIC,&copy,sizeof(copy)))goto rollback;
    added|=bit;
    if(!rdm_definition_set(port,0,0x0900u+i,&v54_property_defs[i]))goto rollback;
  }
  ok=true;goto done;
rollback:
  for(unsigned i=16;i>0;i--)
    if(added&(1u<<(i-1)))dmx_parameter_discard_last_root_locked(d,0x0900u+i-1);
done:
  xSemaphoreGiveRecursive(d->mux);
  return ok;
}
