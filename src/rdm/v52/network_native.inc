#include "rdm/v52/native_network.h"
#include "rdm/lease_access.h"
#ifdef ESP_DMX_V52_NETWORK_SET
#include "rdm/responder/include/queue_status.h"
#include "rdm/responder/include/queue_internal.h"
#endif

static size_t v52_network_get(dmx_port_t port,const rdm_parameter_definition_t *def,
                              const rdm_header_t *h,const dmx_rx_lease_t *lease) {
  dmx_driver_t *d=dmx_driver[port];
  if(h->cc!=RDM_CC_GET_COMMAND)return rdm_write_nack_reason(port,h,RDM_NR_UNSUPPORTED_COMMAND_CLASS);
  if(h->sub_device)return rdm_write_nack_reason(port,h,RDM_NR_SUB_DEVICE_OUT_OF_RANGE);
  uint8_t req[4],out[231];
  if(h->pdl>sizeof(req)||(h->pdl&&rdm_read_pd_with_lease(port,lease,"b",req,h->pdl)!=h->pdl))
    return rdm_write_nack_reason(port,h,RDM_NR_FORMAT_ERROR);
  v52_check_t check=v52_ipv4_check(h->pid,h->cc,0,V52_REQUEST,req,h->pdl);
  if(check!=V52_OK)
    return rdm_write_nack_reason(port,h,
        check==V52_VALUE?RDM_NR_DATA_OUT_OF_RANGE:RDM_NR_FORMAT_ERROR);
  const dmx_parameter_t *p=dmx_entry_locked(dmx_device_find(d,0),h->pid);
  if(!p||p->definition!=def||p->callback||p->type!=DMX_PARAMETER_TYPE_DYNAMIC||
      p->size!=sizeof(v52_network_ops_t)||!p->data||d->device.preparing_set_all)
    return rdm_write_nack_reason(port,h,RDM_NR_HARDWARE_FAULT);
  const v52_network_ops_t *ops=p->data;
  v52_snapshot_t snap={0};
  size_t n=0;
  d->device.preparing_set_all=true;
  bool acquired=ops->acquire(ops->ctx,&snap);
  v52_owner_result_t result=V52_OWNER_BUSY;
  if(acquired){
    snap.get_mask &= ops->get_mask;
    result=v52_snapshot_get(&snap,h->pid,0,req,h->pdl,out,&n);
    ops->release(ops->ctx);
  }
  d->device.preparing_set_all=false;
  if(result==V52_OWNER_OK)return rdm_write_ack(port,h,n?"b":NULL,n?out:NULL,n);
  rdm_nr_t reason=result==V52_OWNER_BAD_SELECTOR||result==V52_OWNER_UNSUPPORTED?
      RDM_NR_DATA_OUT_OF_RANGE:RDM_NR_HARDWARE_FAULT;
  return rdm_write_nack_reason(port,h,reason);
}
#define V52_DEF(fmt,max) {.pid_cc=RDM_CC_GET,.ds=RDM_DS_NOT_DEFINED, \
  .get={.handler=v52_network_get,.request.format=fmt,.response.format="b"},.pdl_size=max}
static const rdm_parameter_definition_t v52_network_defs[14]={
  [0]=V52_DEF(NULL,228),[1]=V52_DEF("b",36),[2]=V52_DEF("b",10),
  [3]=V52_DEF("b",5),[4]=V52_DEF("b",5),[5]=V52_DEF("b",10),
  [6]=V52_DEF("b",9),[10]=V52_DEF(NULL,8),[11]=V52_DEF("b",5),
  [12]=V52_DEF(NULL,63),[13]=V52_DEF(NULL,231)
};
#undef V52_DEF
#ifdef ESP_DMX_V52_NETWORK_SET
#define V52_SET_MASK UINT16_C(0x3fd8)
static size_t v52_network_set(dmx_port_t port,const rdm_parameter_definition_t *def,
                              const rdm_header_t *h,const dmx_rx_lease_t *lease){
  dmx_driver_t *d=dmx_driver[port];
  if(h->cc!=RDM_CC_SET_COMMAND)return rdm_write_nack_reason(port,h,RDM_NR_UNSUPPORTED_COMMAND_CLASS);
  if(h->sub_device||rdm_uid_is_broadcast(&h->dest_uid))return rdm_write_nack_reason(port,h,RDM_NR_SUB_DEVICE_OUT_OF_RANGE);
  uint8_t req[231];
  if(h->pdl>sizeof(req)||(h->pdl&&rdm_read_pd_with_lease(port,lease,"b",req,h->pdl)!=h->pdl))
    return rdm_write_nack_reason(port,h,RDM_NR_FORMAT_ERROR);
  v52_check_t check=v52_ipv4_check(h->pid,h->cc,0,V52_REQUEST,req,h->pdl);
  if(check!=V52_OK)return rdm_write_nack_reason(port,h,
      check==V52_VALUE?RDM_NR_DATA_OUT_OF_RANGE:RDM_NR_FORMAT_ERROR);
  const dmx_parameter_t *p=dmx_entry_locked(dmx_device_find(d,0),h->pid);
  if(!p||p->definition!=def||p->callback||p->type!=DMX_PARAMETER_TYPE_DYNAMIC||
      p->size!=sizeof(v52_network_ops_t)||!p->data||d->device.preparing_set_all)
    return rdm_write_nack_reason(port,h,RDM_NR_HARDWARE_FAULT);
  const v52_network_ops_t *ops=p->data;
  if(!(ops->set_mask&V52_PID_BIT(h->pid)))return rdm_write_nack_reason(port,h,RDM_NR_UNSUPPORTED_COMMAND_CLASS);
  // Verify selector against actual owner inventory before reserving a SET.
  // Cache acquisition is bounded; never call network stack from this handler.
  d->device.preparing_set_all=true;
  v52_snapshot_t snap={0};
  bool got=ops->acquire(ops->ctx,&snap),selector_ok=false;
  if(got){
    if(snap.count<=V52_MAX_INTERFACES&&(!snap.count||snap.interfaces)){
      if(h->pid<=0x70a){
        uint32_t id=(uint32_t)req[0]<<24|(uint32_t)req[1]<<16|(uint32_t)req[2]<<8|req[3];
        selector_ok=h->pid==0x70a&&!id;
        for(size_t i=0;i<snap.count;i++)if(snap.interfaces[i].id==id)selector_ok=true;
      }else if(h->pid==0x70b)selector_ok=(snap.dns_available&(1u<<req[0]))!=0;
      else selector_ok=true;
    }
    ops->release(ops->ctx);
  }
  bool reserved=got&&selector_ok&&ops->reserve(ops->set_ctx,h->pid,req,h->pdl);
  d->device.preparing_set_all=false;
  if(!got)return rdm_write_nack_reason(port,h,RDM_NR_HARDWARE_FAULT);
  if(!selector_ok)return rdm_write_nack_reason(port,h,RDM_NR_DATA_OUT_OF_RANGE);
  if(!reserved)return rdm_write_nack_reason(port,h,RDM_NR_BUFFER_FULL);
  uint64_t token=0;
  size_t written=rdm_defer_response(port,h,ops->delay_ms,&token);
  d->device.preparing_set_all=true;
  if(written&&token)ops->arm(ops->set_ctx,token);
  else ops->abort(ops->set_ctx);
  d->device.preparing_set_all=false;
  return written&&token?written:rdm_write_nack_reason(port,h,RDM_NR_BUFFER_FULL);
}
#define V52_RW(fmt,max) {.pid_cc=RDM_CC_GET_SET,.ds=RDM_DS_NOT_DEFINED, \
  .get={.handler=v52_network_get,.request.format=fmt,.response.format="b"}, \
  .set={.handler=v52_network_set,.request.format="b"},.pdl_size=max}
#define V52_W {.pid_cc=RDM_CC_SET,.ds=RDM_DS_NOT_DEFINED, \
  .set={.handler=v52_network_set,.request.format="b"},.pdl_size=4}
static const rdm_parameter_definition_t v52_network_rw_defs[14]={
  [3]=V52_RW("b",5),[4]=V52_RW("b",5),[6]=V52_RW("b",9),
  [7]=V52_W,[8]=V52_W,[9]=V52_W,[10]=V52_RW(NULL,8),[11]=V52_RW("b",5),
  [12]=V52_RW(NULL,63),[13]=V52_RW(NULL,231)
};
#undef V52_RW
#undef V52_W
#endif
static uint16_t v52_network_mask(const v52_network_ops_t *ops){
#ifdef ESP_DMX_V52_NETWORK_SET
  return ops->get_mask|ops->set_mask;
#else
  return ops->get_mask;
#endif
}
static const rdm_parameter_definition_t *v52_network_definition(const v52_network_ops_t *ops,unsigned i){
#ifdef ESP_DMX_V52_NETWORK_SET
  if(ops->set_mask&(1u<<i))return &v52_network_rw_defs[i];
#else
  (void)ops;
#endif
  return &v52_network_defs[i];
}
static bool v52_network_ops_valid(const v52_network_ops_t *ops) {
  if(!ops||!ops->acquire||!ops->release||!(ops->get_mask&1u)||
      (ops->get_mask&~V52_GET_MASK))return false;
#ifdef ESP_DMX_V52_NETWORK_SET
  if((ops->set_mask&~V52_SET_MASK)||
     ((ops->set_mask&V52_GET_MASK)&~ops->get_mask)||
     ((ops->set_mask&0x0058u)&&!(ops->set_mask&V52_PID_BIT(0x709)))||
     (ops->set_mask&&(!ops->reserve||!ops->arm||!ops->abort||!ops->delay_ms||ops->delay_ms>6553500u)))return false;
#endif
  return true;
}

static bool v52_network_matches(const dmx_parameter_t *p,const v52_network_ops_t *ops,unsigned i) {
  if(!p||p->definition!=v52_network_definition(ops,i)||p->callback||
      p->type!=DMX_PARAMETER_TYPE_DYNAMIC||!p->data||p->size!=sizeof(*ops))return false;
  const v52_network_ops_t *old=p->data;
  if(old->ctx!=ops->ctx||old->acquire!=ops->acquire||old->release!=ops->release||
     old->get_mask!=ops->get_mask)return false;
#ifdef ESP_DMX_V52_NETWORK_SET
  if(old->set_ctx!=ops->set_ctx||old->set_mask!=ops->set_mask||old->delay_ms!=ops->delay_ms||
     old->reserve!=ops->reserve||old->arm!=ops->arm||old->abort!=ops->abort)return false;
#endif
  return true;
}

bool rdm_v52_register_network(dmx_port_t port,const v52_network_ops_t *ops){
  if(!v52_network_ops_valid(ops))return false;
  uint16_t mask=v52_network_mask(ops);
  DMX_DRIVER_GUARD_OR_RETURN(port,false);
  dmx_driver_t *d=_dmx_driver_guard.driver;
  if(!xSemaphoreTakeRecursive(d->mux,portMAX_DELAY))return false;
  bool ok=false;
  dmx_device_t *dev=dmx_device_find(d,0);
  uint16_t added=0,existing=0;
  if(!dev||d->device.preparing_set_all)goto done;
  for(unsigned i=0;i<14;i++){
    const dmx_parameter_t *p=dmx_entry_locked(dev,0x700+i);
    if(!p)continue;
    if(!(mask&(1u<<i))||!v52_network_matches(p,ops,i))goto done;
    existing|=(uint16_t)(1u<<i);
  }
  if(existing){ok=existing==mask;goto done;}
  for(unsigned i=0;i<14;i++){
    if(!(mask&(1u<<i)))continue;
    if(!dmx_parameter_add(port,0,0x700+i,DMX_PARAMETER_TYPE_DYNAMIC,(void *)ops,sizeof(*ops)))goto rollback;
    added|=(uint16_t)(1u<<i);
    if(!rdm_definition_set(port,0,0x700+i,v52_network_definition(ops,i)))goto rollback;
  }
  ok=true;goto done;
rollback:
  for(int i=13;i>=0;i--)if(added&(1u<<i))dmx_parameter_discard_provider_tail_locked(d,dev,0x700+i);
done:
  xSemaphoreGiveRecursive(d->mux);
  return ok;
}

bool rdm_v52_unregister_network(dmx_port_t port,const v52_network_ops_t *ops) {
  if(!v52_network_ops_valid(ops))return false;
  DMX_DRIVER_GUARD_OR_RETURN(port,false);
  dmx_driver_t *d=_dmx_driver_guard.driver;
  if(!xSemaphoreTakeRecursive(d->mux,portMAX_DELAY))return false;
  const uint16_t mask=v52_network_mask(ops);
  bool ok=false;
  if(d->device.preparing_set_all)goto done;
  for(unsigned i=0;i<14;i++){
    if((mask&(1u<<i))&&!v52_network_matches(dmx_entry_locked(&d->device.root,0x700+i),ops,i))goto done;
  }
#ifdef ESP_DMX_V52_NETWORK_SET
  const rdm_queue_t *q=d->rdm.queue;
  if(q&&ops->set_mask){
    const rdm_deferred_t *item=q->provisional;
    if(item&&item->entry.pid>=0x700&&item->entry.pid<=0x70d&&
       (ops->set_mask&V52_PID_BIT(item->entry.pid)))goto done;
    for(item=q->waiting;item;item=item->next){
      if(item->entry.pid>=0x700&&item->entry.pid<=0x70d&&
         (ops->set_mask&V52_PID_BIT(item->entry.pid)))goto done;
    }
  }
#endif
  dmx_parameter_discard_network_locked(d,mask);
  ok=true;
done:
  xSemaphoreGiveRecursive(d->mux);
  return ok;
}
