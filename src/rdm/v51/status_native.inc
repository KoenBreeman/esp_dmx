/* Included in queue_status.c after native queue_stage and before GET QUEUED.
 * All operations are task-context under the existing recursive driver mux. */
#include "rdm/v51/native_status.h"
#include "rdm/include/uid.h"
typedef struct {
  v51_status_t status;
  rdm_queue_reply_t direct_last;
  uint64_t upper;
  uint8_t requested;
  bool direct_valid,latest_direct,direct_pending,queued_replay;
  bool provider_configured;
  v51_label_lookup_t label;
  v51_status_snapshot_t snapshot;
  void *provider_context;
  v51_status_record_t records[];
} v51_native_status_t;
static const rdm_parameter_definition_t v51_status_def;
static v51_native_status_t *v51_status_owner(dmx_driver_t *d){
  if(!d->rdm.queue) return NULL;
  const dmx_parameter_t *p=dmx_entry_locked(dmx_device_find(d,0),RDM_PID_STATUS_MESSAGE);
  return p&&p->definition==&v51_status_def&&p->type==DMX_PARAMETER_TYPE_DYNAMIC&&
      p->size>=sizeof(v51_native_status_t)?p->data:NULL;
}
bool rdm_v51_status_enabled_locked(dmx_driver_t *d){return v51_status_owner(d)!=NULL;}
static bool v51_status_current(dmx_port_t port,dmx_driver_t *d,
                               const rdm_header_t *h,const dmx_rx_lease_t *lease){
  if(!lease||rdm_uid_is_broadcast(&h->dest_uid))return false;
  taskENTER_CRITICAL(DMX_SPINLOCK(port));
  const bool current=dmx_rdm_request_is_current_locked(d,lease);
  taskEXIT_CRITICAL(DMX_SPINLOCK(port));
  return current&&dmx_rdm_request_is_recent(lease);
}
static size_t v51_status_replay(dmx_port_t port,dmx_driver_t *d,
    const rdm_header_t *h,const rdm_queue_reply_t *r){
#ifdef ESP_DMX_V51_UNICODE
  if(!v51_queue_text_compatible(h,r))
    return rdm_write_nack_reason(port,h,RDM_NR_FORMAT_ERROR);
#endif
  const size_t n=rdm_queue_encode(port,d,h,r,false);
  return n==(size_t)26+r->pdl?n:SIZE_MAX;
}
static size_t v51_status_stage_page(dmx_port_t port,dmx_driver_t *d,
    const rdm_header_t *h,v51_native_status_t *s,uint8_t requested,bool direct){
  rdm_queue_reply_t reply={.pid=RDM_PID_STATUS_MESSAGE,.cc=RDM_CC_GET_COMMAND_RESPONSE,
      .type=RDM_RESPONSE_TYPE_ACK};
  size_t len;bool more;uint64_t token;
  if(!d->rdm.supported.next||s->requested!=requested){
    s->upper=s->status.sequence;s->requested=requested;d->rdm.supported.next=0;
  }
  if(!v51_status_page(&s->status,requested,s->upper,reply.pd,&len,&more,&token))
    return SIZE_MAX;
  reply.pdl=(uint8_t)len;
  if(more)reply.type=RDM_RESPONSE_TYPE_ACK_OVERFLOW;
  const size_t n=rdm_queue_stage(port,d,h,&reply,false);
  if(!n){v51_status_tx_done(&s->status,token,false);return SIZE_MAX;}
  s->direct_pending=direct;
  d->rdm.supported.staged_next=more?1:0;
  d->rdm.supported.staged_limit=0;
  d->rdm.supported.staged=true;
  return n;
}
static size_t v51_status_get(dmx_port_t port,const rdm_parameter_definition_t *def,
                            const rdm_header_t *h,const dmx_rx_lease_t *lease){
  if(h->sub_device!=0)return rdm_write_nack_reason(port,h,RDM_NR_SUB_DEVICE_OUT_OF_RANGE);
  uint8_t requested;
  if(h->pdl!=1||!rdm_read_pd_with_lease(port,lease,def->get.request.format,&requested,1))
    return rdm_write_nack_reason(port,h,RDM_NR_FORMAT_ERROR);
  if(!v51_status_requested(requested))return rdm_write_nack_reason(port,h,RDM_NR_DATA_OUT_OF_RANGE);
  dmx_driver_t *d=dmx_driver[port];
  v51_native_status_t *s=v51_status_owner(d);rdm_queue_t *q=d->rdm.queue;
  if(!s||q->busy)return rdm_write_nack_reason(port,h,RDM_NR_HARDWARE_FAULT);
  if(!v51_status_current(port,d,h,lease))return SIZE_MAX;
  q->busy=true;q->staged=q->staged_pop=false;
  if(requested==V51_STATUS_LAST){
    if(s->latest_direct&&s->direct_valid)return v51_status_replay(port,d,h,&s->direct_last);
    if(q->last_valid)return v51_status_replay(port,d,h,&q->last);
    const rdm_queue_reply_t empty={.pid=RDM_PID_STATUS_MESSAGE,
          .cc=RDM_CC_GET_COMMAND_RESPONSE,.type=RDM_RESPONSE_TYPE_ACK};
    const size_t n=rdm_queue_stage(port,d,h,&empty,false);
    s->direct_pending=n!=0;
    return n?n:SIZE_MAX;
  }
  if(!v51_status_confirm_previous(&s->status,requested))return SIZE_MAX;
  return v51_status_stage_page(port,d,h,s,requested,true);
}
static const rdm_parameter_definition_t v51_status_def={
  .pid_cc=RDM_CC_GET,.ds=RDM_DS_NOT_DEFINED,
  .get={.handler=v51_status_get,.request.format="b$",.response.format="b$"},
  .pdl_size=1,.max_value=4,.min_value=0,.units=RDM_UNITS_NONE,.prefix=RDM_PREFIX_NONE};
void rdm_v51_status_finish_locked(dmx_driver_t *d,bool sent){
  v51_native_status_t *s=v51_status_owner(d);if(!s)return;
  rdm_queue_t *q=d->rdm.queue;
  if(s->status.pending)v51_status_tx_done(&s->status,s->status.token,sent&&q->staged);
  if(s->direct_pending){
    if(sent&&q->staged){s->direct_last=q->pending;s->direct_valid=s->latest_direct=true;}
    /* Keep queue.last exclusively for responses to GET QUEUED_MESSAGE. */
    q->staged=q->staged_pop=false;
  }else if(sent&&(q->staged||s->queued_replay)){
    s->latest_direct=false;
  }
  s->direct_pending=s->queued_replay=false;
  if(!sent)d->rdm.supported.next=0;
}
void rdm_v51_status_reset_locked(dmx_driver_t *d){
  v51_native_status_t *s=v51_status_owner(d);if(!s)return;
  v51_status_reset_delivery(&s->status);
  s->direct_pending=s->queued_replay=s->direct_valid=s->latest_direct=false;
  d->rdm.supported.next=0;d->rdm.supported.staged=false;
}
bool rdm_v51_register_status(dmx_port_t port,size_t cap){
  DMX_DRIVER_GUARD_OR_RETURN(port,false);
  dmx_driver_t *d=_dmx_driver_guard.driver;
  if(!cap||cap>(SIZE_MAX-sizeof(v51_native_status_t))/sizeof(v51_status_record_t)||
      !xSemaphoreTakeRecursive(d->mux,portMAX_DELAY))return false;
  bool ok=false;
  if(!d->rdm.queue||d->rdm.queue->busy||d->device.preparing_set_all)goto done;
  if(dmx_entry_locked(dmx_device_find(d,0),RDM_PID_STATUS_MESSAGE)){
    v51_native_status_t *s=v51_status_owner(d);ok=s&&s->status.capacity==cap;goto done;
  }
  if(!dmx_parameter_add(port,0,RDM_PID_STATUS_MESSAGE,DMX_PARAMETER_TYPE_DYNAMIC,NULL,
      sizeof(v51_native_status_t)+cap*sizeof(v51_status_record_t)))goto done;
  v51_native_status_t *s=dmx_parameter_get_data(port,0,RDM_PID_STATUS_MESSAGE);
  if(s){
    memset(s,0,sizeof(*s));
    ok=v51_status_init(&s->status,s->records,cap)&&
       rdm_definition_set(port,0,RDM_PID_STATUS_MESSAGE,&v51_status_def);
  }
  if(!ok)dmx_parameter_discard_last_root_locked(d,RDM_PID_STATUS_MESSAGE);
done:
  xSemaphoreGiveRecursive(d->mux);return ok;
}
#include "rdm/v51/status_providers.inc"
static bool v51_report_status_wait(dmx_port_t port,uint8_t threshold,rdm_sub_device_t sd,
                           uint8_t type,uint16_t id,int16_t data1,int16_t data2,TickType_t wait){
  DMX_DRIVER_GUARD_OR_RETURN(port,false);
  dmx_driver_t *d=_dmx_driver_guard.driver;
  if(!xSemaphoreTakeRecursive(d->mux,wait))return false;
  v51_native_status_t *s=v51_status_owner(d);
  const uint8_t *registered=v51_threshold_locked(d,sd);
  if(registered)threshold=*registered;
  bool ok=s&&!d->device.preparing_set_all&&!d->rdm.queue->busy&&dmx_device_find(d,sd)&&
      v51_status_report(&s->status,threshold,sd,type,id,data1,data2);
  xSemaphoreGiveRecursive(d->mux);return ok;
}
bool rdm_v51_report_status(dmx_port_t port,uint8_t threshold,rdm_sub_device_t sd,
                           uint8_t type,uint16_t id,int16_t data1,int16_t data2){
  return v51_report_status_wait(port,threshold,sd,type,id,data1,data2,portMAX_DELAY);
}
bool rdm_v51_try_report_status(dmx_port_t port,uint8_t threshold,rdm_sub_device_t sd,
                               uint8_t type,uint16_t id,int16_t data1,int16_t data2){
  return v51_report_status_wait(port,threshold,sd,type,id,data1,data2,0);
}
