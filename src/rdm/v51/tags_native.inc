/* Included once in rdm_info.c; existing mux and registry own every operation. */
#include "rdm/v51/native_tags.h"
#include "rdm/v51/native_tags_internal.h"
#include "rdm/v51/rdm_v51_providers.h"
#include "rdm/v51/rdm_v51_wire.h"
#include "rdm/include/uid.h"
#define V51_TAG_LIST_PID 0x0651u
#define V51_TAG_CHECK_PID 0x0654u
typedef struct {
  uint64_t generation, snapshot, registration;
  size_t count;
  v51_tag_t items[];
} v51_native_tags_t;
static const rdm_parameter_definition_t v51_tag_defs[5];
static v51_native_tags_t *v51_tags_owner(dmx_driver_t *d,rdm_sub_device_t sd,v51_tags_t *view){
  dmx_device_t *dev=dmx_device_find(d,sd);
  if(!dev)return NULL;
  const dmx_parameter_t *p=dmx_entry_locked(dev,V51_TAG_LIST_PID);
  if(!p||p->definition!=&v51_tag_defs[0]||p->callback||p->type!=DMX_PARAMETER_TYPE_DYNAMIC||
      !p->data||p->size<sizeof(v51_native_tags_t))return NULL;
  size_t bytes=p->size-sizeof(v51_native_tags_t),cap=bytes/sizeof(v51_tag_t);
  if(!cap||cap>32||bytes%sizeof(v51_tag_t))return NULL;
  for(unsigned i=1;i<5;i++){
    const dmx_parameter_t *e=dmx_entry_locked(dev,V51_TAG_LIST_PID+i);
    if(!e||e->definition!=&v51_tag_defs[i]||e->callback||e->type!=DMX_PARAMETER_TYPE_NULL)return NULL;
  }
  v51_native_tags_t *s=p->data;
  if(s->count>cap)return NULL;
  *view=(v51_tags_t){s->items,s->count,cap};return s;
}
static bool v51_tags_current(dmx_port_t port,dmx_driver_t *d,const dmx_rx_lease_t *lease){
  if(!lease)return false;
  taskENTER_CRITICAL(DMX_SPINLOCK(port));
  bool current=dmx_rdm_request_is_current_locked(d,lease);
  taskEXIT_CRITICAL(DMX_SPINLOCK(port));
  return current&&dmx_rdm_request_is_recent(lease);
}
static bool v51_tag_set_pid(rdm_pid_t pid){
  return pid==0x0652u||pid==0x0653u||pid==0x0655u;
}
bool rdm_v51_tags_all_enabled_locked(dmx_driver_t *d,rdm_pid_t pid){
  if(!v51_tag_set_pid(pid))return false;
  for(dmx_device_t *dev=d->device.root.next;dev;dev=dev->next){
    const dmx_parameter_t *p=dmx_entry_locked(dev,pid);
    if(p&&p->definition==&v51_tag_defs[pid-V51_TAG_LIST_PID])return true;
  }
  return false;
}
static bool v51_tag_read(dmx_port_t port,const rdm_header_t *h,const dmx_rx_lease_t *lease,
                         uint8_t pd[32],bool add){
  size_t visible;
  return h->pdl<=32&&(!h->pdl||rdm_read_pd_with_lease(port,lease,"b",pd,h->pdl)==h->pdl)&&
      rdm_v51_text_valid(pd,h->pdl,
#ifdef ESP_DMX_V51_UNICODE
      (h->message_count&1u)!=0,
#else
      false,
#endif
      add,&visible);
}
static size_t v51_tag_get(dmx_port_t port,const rdm_parameter_definition_t *def,
                          const rdm_header_t *h,const dmx_rx_lease_t *lease){
  (void)def;
  dmx_driver_t *d=dmx_driver[port];
  v51_tags_t t;v51_native_tags_t *s=v51_tags_owner(d,h->sub_device,&t);
  if(!s)return rdm_write_nack_reason(port,h,RDM_NR_HARDWARE_FAULT);
  if(!v51_tags_current(port,d,lease))return SIZE_MAX;
  if(h->pid==V51_TAG_CHECK_PID){
    uint8_t pd[32];bool present;
    if(!v51_tag_read(port,h,lease,pd,false)||!v51_tag_check(&t,pd,h->pdl,&present))
      return rdm_write_nack_reason(port,h,RDM_NR_FORMAT_ERROR);
    uint8_t result=present;
    return rdm_write_ack(port,h,"b$",&result,1);
  }
  if(h->pdl)return rdm_write_nack_reason(port,h,RDM_NR_FORMAT_ERROR);
#ifdef ESP_DMX_V51_UNICODE
  if(!(h->message_count&1u)){
    for(size_t i=0;i<t.count;++i){
      size_t visible;
      if(!rdm_v51_text_valid(t.tags[i].data,t.tags[i].len,false,false,&visible)){
        d->rdm.supported.next=0;
        return rdm_write_nack_reason(port,h,RDM_NR_FORMAT_ERROR);
      }
    }
  }
#endif
  size_t cursor=d->rdm.supported.next;
  if(cursor&&(s->snapshot!=s->generation||s->registration!=d->device.registration_generation))return SIZE_MAX;
  uint8_t pd[231];size_t len,next;bool final;
  if(!v51_tag_page(&t,cursor,pd,&len,&next,&final))return SIZE_MAX;
  size_t n=final?rdm_write_ack(port,h,len?"b":NULL,len?pd:NULL,len):
      rdm_write_ack_overflow(port,h,"b",pd,len);
  if(n!=len+26)return SIZE_MAX;
  if(!cursor){s->snapshot=s->generation;s->registration=d->device.registration_generation;}
  d->rdm.supported.staged_next=final?0:next;
  d->rdm.supported.staged_limit=0;d->rdm.supported.staged=true;
  return n;
}
size_t rdm_v51_tags_set_locked(dmx_port_t port,dmx_driver_t *d,const rdm_header_t *h,
                              const dmx_rx_lease_t *lease,bool answerless){
  if(!v51_tag_set_pid(h->pid)||h->cc!=RDM_CC_SET_COMMAND)
    return rdm_write_nack_reason(port,h,RDM_NR_UNSUPPORTED_COMMAND_CLASS);
  if(d->device.preparing_set_all)return rdm_write_nack_reason(port,h,RDM_NR_HARDWARE_FAULT);
  v51_tag_op_t op=h->pid==0x0652u?V51_TAG_ADD:h->pid==0x0653u?V51_TAG_REMOVE:V51_TAG_CLEAR;
  uint8_t pd[32];
  if(!v51_tag_read(port,h,lease,pd,op==V51_TAG_ADD)||(op==V51_TAG_CLEAR&&h->pdl))
    return rdm_write_nack_reason(port,h,RDM_NR_FORMAT_ERROR);
  bool all=h->sub_device==RDM_SUB_DEVICE_ALL;
  dmx_device_t *first=all?d->device.root.next:dmx_device_find(d,h->sub_device);
  if(!first)return rdm_write_nack_reason(port,h,RDM_NR_SUB_DEVICE_OUT_OF_RANGE);
  /* Two passes: no mutation until all targets have successfully prepared.
   * No callbacks/allocations, same locked immutable storage for both passes. */
  for(dmx_device_t *dev=first;dev;dev=all?dev->next:NULL){
    v51_tags_t t;v51_tag_delta_t delta;
    v51_native_tags_t *s=v51_tags_owner(d,dev->num,&t);
    if(!s)return rdm_write_nack_reason(port,h,all?RDM_NR_ALL_CALL_SET_FAIL:RDM_NR_HARDWARE_FAULT);
    v51_r_result_t r=v51_tag_prepare(&t,op,pd,h->pdl,&delta);
    if(r.status!=V51_R_ACK)return rdm_write_nack_reason(port,h,all?RDM_NR_ALL_CALL_SET_FAIL:(rdm_nr_t)r.reason);
  }
  size_t n=0;
  if(!answerless){
    if(!v51_tags_current(port,d,lease))return SIZE_MAX;
    n=rdm_write_ack(port,h,NULL,NULL,0);
    if(n!=26||!v51_tags_current(port,d,lease))return SIZE_MAX;
  }
  bool changed=false;
  for(dmx_device_t *dev=first;dev;dev=all?dev->next:NULL){
    v51_tags_t t;v51_tag_delta_t delta;
    v51_native_tags_t *s=v51_tags_owner(d,dev->num,&t);
    v51_r_result_t r=v51_tag_prepare(&t,op,pd,h->pdl,&delta);
    if(r.status==V51_R_ACK&&delta.changed){
      v51_tag_commit(&t,&delta);s->count=t.count;++s->generation;changed=true;
    }
  }
  if(changed)++d->device.value_generation;
  return n;
}
static size_t v51_tag_set(dmx_port_t port,const rdm_parameter_definition_t *def,
                         const rdm_header_t *h,const dmx_rx_lease_t *lease){
  (void)def;return rdm_v51_tags_set_locked(port,dmx_driver[port],h,lease,rdm_uid_is_broadcast(&h->dest_uid));
}
static const rdm_parameter_definition_t v51_tag_defs[5]={
  {.pid_cc=RDM_CC_GET,.ds=RDM_DS_NOT_DEFINED,.get={.handler=v51_tag_get,.response.format="b"},.pdl_size=231},
  {.pid_cc=RDM_CC_SET,.ds=RDM_DS_NOT_DEFINED,.set={.handler=v51_tag_set,.request.format="b"},.pdl_size=32},
  {.pid_cc=RDM_CC_SET,.ds=RDM_DS_NOT_DEFINED,.set={.handler=v51_tag_set,.request.format="b"},.pdl_size=32},
  {.pid_cc=RDM_CC_GET,.ds=RDM_DS_NOT_DEFINED,.get={.handler=v51_tag_get,.request.format="b",.response.format="b$"},.pdl_size=32},
  {.pid_cc=RDM_CC_SET,.ds=RDM_DS_NOT_DEFINED,.set={.handler=v51_tag_set}}
};
bool rdm_v51_register_tags(dmx_port_t port,rdm_sub_device_t sd,size_t cap){
  DMX_DRIVER_GUARD_OR_RETURN(port,false);
  dmx_driver_t *d=_dmx_driver_guard.driver;
  if(!cap||cap>32||sd>=RDM_SUB_DEVICE_MAX||!xSemaphoreTakeRecursive(d->mux,portMAX_DELAY))return false;
  bool ok=false;dmx_device_t *dev=dmx_device_find(d,sd);
  if(!dev||d->device.preparing_set_all)goto done;
  v51_tags_t old;
  if(v51_tags_owner(d,sd,&old)){ok=old.capacity==cap;goto done;}
  for(unsigned i=0;i<5;i++)if(dmx_entry_locked(dev,V51_TAG_LIST_PID+i))goto done;
  unsigned added=0;
  for(;added<5;){
    unsigned i=added;size_t size=i?0:sizeof(v51_native_tags_t)+cap*sizeof(v51_tag_t);
    if(!dmx_parameter_add(port,sd,V51_TAG_LIST_PID+i,i?DMX_PARAMETER_TYPE_NULL:DMX_PARAMETER_TYPE_DYNAMIC,NULL,size))break;
    ++added;
    if(!rdm_definition_set(port,sd,V51_TAG_LIST_PID+i,&v51_tag_defs[i]))break;
    if(i==4)ok=true;
  }
  if(!ok)while(added)dmx_parameter_discard_provider_tail_locked(d,dev,V51_TAG_LIST_PID+ --added);
done:
  xSemaphoreGiveRecursive(d->mux);return ok;
}
