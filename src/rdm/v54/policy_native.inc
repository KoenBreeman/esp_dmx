#include "rdm/v54/native_policy.h"
#include "rdm/lease_access.h"

#define V54_POLICY 0x090eu
#define V54_POLICY_DESC 0x090fu
static const rdm_parameter_definition_t v54_policy_def,v54_policy_desc_def;
static const rdm_parameter_definition_t *v54_policy_definition(rdm_pid_t pid){
  return pid==V54_POLICY?&v54_policy_def:pid==V54_POLICY_DESC?&v54_policy_desc_def:NULL;
}
static const v54_policy_ops_t *v54_policy_entry(dmx_device_t *dev,rdm_pid_t pid){
  const rdm_parameter_definition_t *def=v54_policy_definition(pid);
  if(!def||!dev)return NULL;
  const dmx_parameter_t *p=dmx_entry_locked(dev,pid);
  if(!p||p->definition!=def||p->callback||p->type!=DMX_PARAMETER_TYPE_DYNAMIC||
      p->size!=sizeof(v54_policy_ops_t)||!p->data)return NULL;
  return p->data;
}
static bool v54_policy_same(const v54_policy_ops_t *a,const v54_policy_ops_t *b){
  return a&&b&&a->ctx==b->ctx&&a->read==b->read&&a->apply==b->apply&&
      a->describe==b->describe&&a->all==b->all;
}
static const v54_policy_ops_t *v54_policy_pair(dmx_device_t *dev){
  const v54_policy_ops_t *ops=v54_policy_entry(dev,V54_POLICY);
  return v54_policy_same(ops,v54_policy_entry(dev,V54_POLICY_DESC))?ops:NULL;
}
static bool v54_policy_read(const v54_policy_ops_t *ops,uint16_t sd,
                            uint8_t *value,uint8_t *count,uint64_t *revision){
  return ops&&ops->read(ops->ctx,sd,value,count,revision)&&*count>=4&&
      *value<*count&&(*count==4||ops->describe);
}
static size_t v54_policy_nack(dmx_port_t port,const rdm_header_t *h,rdm_nr_t nr){
  return rdm_uid_is_broadcast(&h->dest_uid)?0:rdm_write_nack_reason(port,h,nr);
}
static bool v54_policy_current(dmx_port_t port,dmx_driver_t *d,const dmx_rx_lease_t *lease){
  if(!lease)return false;
  taskENTER_CRITICAL(DMX_SPINLOCK(port));
  bool current=dmx_rdm_request_is_current_locked(d,lease);
  taskEXIT_CRITICAL(DMX_SPINLOCK(port));
  return current&&dmx_rdm_request_is_recent(lease);
}
bool rdm_v54_policy_enabled_locked(dmx_driver_t *d,rdm_sub_device_t sd,rdm_pid_t pid){
  return v54_policy_definition(pid)&&v54_policy_entry(dmx_device_find(d,sd),pid);
}
bool rdm_v54_policy_all_enabled_locked(dmx_driver_t *d,rdm_pid_t pid){
  if(pid!=V54_POLICY)return false;
  for(dmx_device_t *dev=d->device.root.next;dev;dev=dev->next)
    if(v54_policy_entry(dev,pid))return true;
  return false;
}
static size_t v54_policy_set(dmx_port_t port,dmx_driver_t *d,const rdm_header_t *h,
                             const dmx_rx_lease_t *lease,bool answerless){
  bool all=h->sub_device==RDM_SUB_DEVICE_ALL;
  if(h->cc!=RDM_CC_SET_COMMAND||h->pid!=V54_POLICY)
    return v54_policy_nack(port,h,RDM_NR_UNSUPPORTED_COMMAND_CLASS);
  if(!all&&h->sub_device>512)return v54_policy_nack(port,h,RDM_NR_SUB_DEVICE_OUT_OF_RANGE);
  if(d->device.preparing_set_all)return v54_policy_nack(port,h,RDM_NR_HARDWARE_FAULT);
  uint8_t value;
  if(h->pdl!=1||rdm_read_pd_with_lease(port,lease,"b",&value,1)!=1)
    return v54_policy_nack(port,h,RDM_NR_FORMAT_ERROR);
  dmx_device_t *dev=all?d->device.root.next:dmx_device_find(d,h->sub_device);
  if(!dev)return v54_policy_nack(port,h,RDM_NR_SUB_DEVICE_OUT_OF_RANGE);
  const v54_policy_ops_t *owner=v54_policy_pair(dev);
  rdm_nr_t failure=all?RDM_NR_ALL_CALL_SET_FAIL:RDM_NR_HARDWARE_FAULT;
  if(!owner||(all&&!owner->all))return v54_policy_nack(port,h,failure);
  if(!answerless&&!v54_policy_current(port,d,lease))return SIZE_MAX;
  uint64_t expected=0;
  bool first=true,ok=true;
  d->device.preparing_set_all=true;
  for(dmx_device_t *p=dev;p;p=all?p->next:NULL){
    uint8_t observed,count;
    uint64_t revision;
    if(p->num>512||!v54_policy_same(owner,v54_policy_pair(p))||
       !v54_policy_read(owner,p->num,&observed,&count,&revision)||
       (!first&&revision!=expected)){ok=false;break;}
    if(value>=count){ok=false;if(!all)failure=RDM_NR_DATA_OUT_OF_RANGE;break;}
    first=false;expected=revision;
  }
  d->device.preparing_set_all=false;
  if(!ok)return v54_policy_nack(port,h,failure);
  if(!answerless&&(rdm_write_ack(port,h,NULL,NULL,0)!=26||
      !v54_policy_current(port,d,lease)))return SIZE_MAX;
  d->device.preparing_set_all=true;
  ok=owner->apply(owner->ctx,h->sub_device,value,expected);
  d->device.preparing_set_all=false;
  if(!ok)return v54_policy_nack(port,h,failure);
  ++d->device.value_generation;
  return answerless?0:26;
}
size_t rdm_v54_policy_all_locked(dmx_port_t port,dmx_driver_t *d,const rdm_header_t *h,
                                 const dmx_rx_lease_t *lease,bool answerless){
  if(h->sub_device!=RDM_SUB_DEVICE_ALL)return v54_policy_nack(port,h,RDM_NR_SUB_DEVICE_OUT_OF_RANGE);
  return v54_policy_set(port,d,h,lease,answerless);
}
static size_t v54_policy_handler(dmx_port_t port,const rdm_parameter_definition_t *def,
                                 const rdm_header_t *h,const dmx_rx_lease_t *lease){
  dmx_driver_t *d=dmx_driver[port];
  if(h->sub_device>512)return v54_policy_nack(port,h,RDM_NR_SUB_DEVICE_OUT_OF_RANGE);
  const v54_policy_ops_t *ops=v54_policy_pair(dmx_device_find(d,h->sub_device));
  if(!ops||def!=v54_policy_definition(h->pid)||d->device.preparing_set_all)
    return v54_policy_nack(port,h,RDM_NR_HARDWARE_FAULT);
  bool answerless=rdm_uid_is_broadcast(&h->dest_uid);
  if(h->cc==RDM_CC_SET_COMMAND)return v54_policy_set(port,d,h,lease,answerless);
  if(answerless)return 0;
  if(h->cc!=RDM_CC_GET_COMMAND)return v54_policy_nack(port,h,RDM_NR_UNSUPPORTED_COMMAND_CLASS);
  uint8_t selector=0;
  bool desc=h->pid==V54_POLICY_DESC;
  if(h->pdl!=(desc?1u:0u)||(desc&&rdm_read_pd_with_lease(port,lease,"b",&selector,1)!=1))
    return v54_policy_nack(port,h,RDM_NR_FORMAT_ERROR);
  uint8_t out[33]={0},value,count;
  uint64_t revision;
  size_t n=0;
  rdm_nr_t failure=RDM_NR_HARDWARE_FAULT;
  d->device.preparing_set_all=true;
  bool ok=v54_policy_read(ops,h->sub_device,&value,&count,&revision);
  if(ok&&desc){
    if(selector>=count){ok=false;failure=RDM_NR_DATA_OUT_OF_RANGE;}
    else{
      out[0]=selector;
      ok=selector<4?v54_policy_standard_description(selector,out+1,32,&n):
           ops->describe(ops->ctx,h->sub_device,selector,out+1,32,&n);
      if(ok&&n<=32)++n;else ok=false;
    }
  }else if(ok){out[0]=value;out[1]=count;n=2;}
  d->device.preparing_set_all=false;
  if(!ok)return v54_policy_nack(port,h,failure);
  if(!v54_property_ack(h->pid,h->cc,h->sub_device,&selector,h->pdl,out,n,false))
    return v54_policy_nack(port,h,RDM_NR_HARDWARE_FAULT);
  return rdm_write_ack(port,h,"b",out,n);
}
static const rdm_parameter_definition_t v54_policy_def={
  .pid_cc=RDM_CC_GET_SET,.ds=RDM_DS_NOT_DEFINED,.pdl_size=2,
  .get={.handler=v54_policy_handler,.response.format="b"},
  .set={.handler=v54_policy_handler,.request.format="b"}};
static const rdm_parameter_definition_t v54_policy_desc_def={
  .pid_cc=RDM_CC_GET,.ds=RDM_DS_NOT_DEFINED,.pdl_size=33,
  .get={.handler=v54_policy_handler,.request.format="b",.response.format="b"}};
bool rdm_v54_register_policy(dmx_port_t port,rdm_sub_device_t sd,const v54_policy_ops_t *ops){
  if(!ops||!ops->read||!ops->apply||sd>512||sd>=RDM_SUB_DEVICE_MAX)return false;
  DMX_DRIVER_GUARD_OR_RETURN(port,false);
  dmx_driver_t *d=_dmx_driver_guard.driver;
  if(!xSemaphoreTakeRecursive(d->mux,portMAX_DELAY))return false;
  bool ok=false;
  dmx_device_t *dev=dmx_device_find(d,sd);
  if(!dev||d->device.preparing_set_all)goto done;
  if(dmx_entry_locked(dev,V54_POLICY)||dmx_entry_locked(dev,V54_POLICY_DESC)){
    ok=v54_policy_same(ops,v54_policy_pair(dev));goto done;
  }
  uint8_t value,count;
  uint64_t revision;
  d->device.preparing_set_all=true;
  bool valid=v54_policy_read(ops,sd,&value,&count,&revision);
  d->device.preparing_set_all=false;
  if(!valid)goto done;
  v54_policy_ops_t copy=*ops;
  if(!dmx_parameter_add(port,sd,V54_POLICY,DMX_PARAMETER_TYPE_DYNAMIC,&copy,sizeof(copy)))goto done;
  if(!rdm_definition_set(port,sd,V54_POLICY,&v54_policy_def))goto rollback_first;
  if(!dmx_parameter_add(port,sd,V54_POLICY_DESC,DMX_PARAMETER_TYPE_DYNAMIC,&copy,sizeof(copy)))goto rollback_first;
  if(!rdm_definition_set(port,sd,V54_POLICY_DESC,&v54_policy_desc_def)){
    dmx_parameter_discard_provider_tail_locked(d,dev,V54_POLICY_DESC);goto rollback_first;
  }
  ok=true;goto done;
rollback_first:
  dmx_parameter_discard_provider_tail_locked(d,dev,V54_POLICY);
done:
  xSemaphoreGiveRecursive(d->mux);
  return ok;
}
#undef V54_POLICY
#undef V54_POLICY_DESC
