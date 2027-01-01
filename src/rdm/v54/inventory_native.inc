#include "rdm/v54/native_inventory.h"
#include "rdm/lease_access.h"
#include "rdm/responder/include/queue_status.h"
#include "dmx/hal/include/timer.h"

static const rdm_pid_t v54_pids[]={0x0900u,0x0901u,0x090bu,0x090cu};
static int v54_index(rdm_pid_t pid){
  for(int i=0;i<4;i++)if(v54_pids[i]==pid)return i;
  return -1;
}
static size_t v54_get(dmx_port_t port,const rdm_parameter_definition_t *def,
                      const rdm_header_t *h,const dmx_rx_lease_t *lease){
  dmx_driver_t *d=dmx_driver[port];
  int index=v54_index(h->pid);
  if(index<0||h->cc!=RDM_CC_GET_COMMAND)
    return rdm_write_nack_reason(port,h,RDM_NR_UNSUPPORTED_COMMAND_CLASS);
  if(h->sub_device||rdm_uid_is_broadcast(&h->dest_uid))
    return rdm_write_nack_reason(port,h,RDM_NR_SUB_DEVICE_OUT_OF_RANGE);
  bool responders=index>=2, list=(index%2)==0;
  uint8_t req[2],out[231];
  if(h->pdl!=(responders?2:0)||(responders&&
      rdm_read_pd_with_lease(port,lease,"b",req,2)!=2))
    goto format;
  uint16_t endpoint=responders?((uint16_t)req[0]<<8|req[1]):0;
  if(responders&&!v54_endpoint_valid(endpoint)){
    d->rdm.supported.next=0;
    return rdm_write_nack_reason(port,h,RDM_NR_ENDPOINT_NUMBER_INVALID);
  }
  const dmx_parameter_t *p=dmx_entry_locked(dmx_device_find(d,0),h->pid);
  if(!p||p->definition!=def||p->callback||p->type!=DMX_PARAMETER_TYPE_DYNAMIC||
      p->size!=sizeof(v54_inventory_ops_t)||!p->data||d->device.preparing_set_all)
    goto fault;
  const v54_inventory_ops_t *ops=p->data;
  v54_view_t view={0};
  size_t next=0,n=0,start=d->rdm.supported.next;
  v54_view_kind_t kind=responders?V54_VIEW_RESPONDERS:V54_VIEW_ENDPOINTS;
  if(start&&endpoint!=d->rdm.supported.inventory_endpoint)start=0;
  int64_t stamp=dmx_timer_get_micros_since_boot();
  if(stamp<0)goto fault;
  uint64_t now=(uint64_t)stamp;
  if(start&&now>=d->rdm.supported.inventory_deadline_us)goto fault;
  d->device.preparing_set_all=true;
  v54_source_t acquired=ops->acquire(ops->ctx,kind,endpoint,&view);
  v54_page_t page=V54_INVALID;
  uint64_t generation=0;
  if(acquired==V54_SOURCE_OK){
    generation=view.generation;
    bool valid=generation&&view.kind==kind&&
        (!responders||view.responders.endpoint==endpoint)&&
        (!start||generation==d->rdm.supported.inventory_generation);
    if(valid&&list)
      page=v54_view_page(&view,generation,start,out,sizeof(out),&n,&next);
    else if(valid){
      uint32_t change=responders?view.responders.change:view.endpoints.change;
      if(responders){out[0]=(uint8_t)(endpoint>>8);out[1]=(uint8_t)endpoint;n=2;}
      for(unsigned i=0;i<4;i++)out[n++]=(uint8_t)(change>>(24-8*i));
      page=V54_FINAL;
    }
    ops->release(ops->ctx);
  }
  d->device.preparing_set_all=false;
  if(acquired==V54_SOURCE_UNKNOWN){
    d->rdm.supported.next=0;
    return rdm_write_nack_reason(port,h,RDM_NR_ENDPOINT_NUMBER_INVALID);
  }
  if(page==V54_INVALID)goto fault;
  size_t written=page==V54_MORE?rdm_write_ack_overflow(port,h,"b",out,n):
      rdm_write_ack(port,h,"b",out,n);
  if(written!=26+n)goto fault;
  if(list){
    if(!start){
      d->rdm.supported.inventory_generation=generation;
      d->rdm.supported.inventory_endpoint=endpoint;
      d->rdm.supported.inventory_deadline_us=UINT64_MAX-now<ops->timeout_us?
          UINT64_MAX:now+ops->timeout_us;
    }
    d->rdm.supported.staged=true;
    d->rdm.supported.staged_next=page==V54_MORE?next:0;
    d->rdm.supported.staged_limit=0;
  }
  return written;
format:
  d->rdm.supported.next=0;
  return rdm_write_nack_reason(port,h,RDM_NR_FORMAT_ERROR);
fault:
  d->rdm.supported.next=0;
  d->rdm.supported.staged=false;
  return rdm_write_nack_reason(port,h,RDM_NR_HARDWARE_FAULT);
}
#define V54_DEF(fmt,max) {.pid_cc=RDM_CC_GET,.ds=RDM_DS_NOT_DEFINED, \
  .get={.handler=v54_get,.request.format=fmt,.response.format="b"},.pdl_size=max}
static const rdm_parameter_definition_t v54_defs[4]={
  V54_DEF(NULL,231),V54_DEF(NULL,4),V54_DEF("b",231),V54_DEF("b",6)
};
#undef V54_DEF
bool rdm_v54_inventory_enabled_locked(dmx_driver_t *d,rdm_pid_t pid){
  int i=v54_index(pid);
  if(i<0)return false;
  const dmx_parameter_t *p=dmx_entry_locked(dmx_device_find(d,0),pid);
  return p&&p->definition==&v54_defs[i]&&p->type==DMX_PARAMETER_TYPE_DYNAMIC&&
      p->data&&p->size==sizeof(v54_inventory_ops_t)&&!p->callback;
}
bool rdm_v54_register_inventory(dmx_port_t port,const v54_inventory_ops_t *ops){
  if(!ops||!ops->acquire||!ops->release||!ops->timeout_us)return false;
  DMX_DRIVER_GUARD_OR_RETURN(port,false);
  dmx_driver_t *d=_dmx_driver_guard.driver;
  if(!xSemaphoreTakeRecursive(d->mux,portMAX_DELAY))return false;
  bool ok=false;
  unsigned existing=0,added=0;
  dmx_device_t *dev=dmx_device_find(d,0);
  if(!dev||d->device.preparing_set_all)goto done;
  for(unsigned i=0;i<4;i++){
    const dmx_parameter_t *p=dmx_entry_locked(dev,v54_pids[i]);
    if(!p)continue;
    if(!rdm_v54_inventory_enabled_locked(d,v54_pids[i]))goto done;
    const v54_inventory_ops_t *old=p->data;
    if(old->ctx!=ops->ctx||old->acquire!=ops->acquire||old->release!=ops->release||
        old->timeout_us!=ops->timeout_us)goto done;
    existing++;
  }
  if(existing){ok=existing==4;goto done;}
  for(unsigned i=0;i<4;i++){
    if(!dmx_parameter_add(port,0,v54_pids[i],DMX_PARAMETER_TYPE_DYNAMIC,(void *)ops,sizeof(*ops)))
      goto rollback;
    added++;
    if(!rdm_definition_set(port,0,v54_pids[i],&v54_defs[i]))goto rollback;
  }
  ok=true;goto done;
rollback:
  while(added)dmx_parameter_discard_last_root_locked(d,v54_pids[--added]);
done:
  xSemaphoreGiveRecursive(d->mux);
  return ok;
}

bool rdm_v54_publish_inventory_change(dmx_port_t port,const v54_view_t *view,uint8_t priority){
  if(!view||!view->generation)return false;
  uint8_t pd[6];
  size_t n=0;
  uint32_t change;
  rdm_pid_t pid;
  if(view->kind==V54_VIEW_ENDPOINTS){
    pid=0x0901u;
    change=view->endpoints.change;
  }else if(view->kind==V54_VIEW_RESPONDERS){
    uint16_t endpoint=view->responders.endpoint;
    if(!v54_endpoint_valid(endpoint))return false;
    pid=0x090cu;
    pd[n++]=(uint8_t)(endpoint>>8);
    pd[n++]=(uint8_t)endpoint;
    change=view->responders.change;
  }else return false;
  for(unsigned i=0;i<4;i++)pd[n++]=(uint8_t)(change>>(24-8*i));
  DMX_DRIVER_GUARD_OR_RETURN(port,false);
  dmx_driver_t *d=_dmx_driver_guard.driver;
  if(!xSemaphoreTakeRecursive(d->mux,portMAX_DELAY))return false;
  bool ok=!d->device.preparing_set_all&&rdm_v54_inventory_enabled_locked(d,pid)&&
      rdm_queue_push_response(port,pid,0,RDM_CC_GET_COMMAND_RESPONSE,
          RDM_RESPONSE_TYPE_ACK,priority,pd,n);
  xSemaphoreGiveRecursive(d->mux);
  return ok;
}
