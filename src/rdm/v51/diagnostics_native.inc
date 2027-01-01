#include "rdm/v51/native_diagnostics.h"
#include "rdm/lease_access.h"
#include "dmx/hal/include/nvs.h"
#define V51_TEST_DATA 0x0016u
#define V51_UNIT_NUMBER 0x0656u
static const rdm_parameter_definition_t v51_test_data_def,v51_unit_number_def;

static size_t v51_test_echo(dmx_port_t port,const rdm_header_t *h,const dmx_rx_lease_t *lease,bool answerless){
  uint8_t pd[231];
  if(h->pdl>sizeof(pd)||(h->pdl&&rdm_read_pd_with_lease(port,lease,"b",pd,h->pdl)!=h->pdl))
    return rdm_write_nack_reason(port,h,RDM_NR_FORMAT_ERROR);
  if(answerless)return 0;
  size_t written=rdm_write_ack(port,h,h->pdl?"b":NULL,h->pdl?pd:NULL,h->pdl);
  return written==26u+h->pdl?written:SIZE_MAX;
}
static size_t v51_test_data(dmx_port_t port,const rdm_parameter_definition_t *def,const rdm_header_t *h,
                             const dmx_rx_lease_t *lease){
  (void)def;
  if(h->cc==RDM_CC_SET_COMMAND)
    return v51_test_echo(port,h,lease,rdm_uid_is_broadcast(&h->dest_uid));
  dmx_driver_t *d=dmx_driver[port];
  uint16_t length;
  if(h->pdl!=2||rdm_read_pd_with_lease(port,lease,"w",&length,2)!=2)
    return rdm_write_nack_reason(port,h,RDM_NR_FORMAT_ERROR);
  if(length>4096){d->rdm.supported.next=0;return rdm_write_nack_reason(port,h,RDM_NR_DATA_OUT_OF_RANGE);}
  size_t offset=d->rdm.supported.next;
  if(offset&&(d->rdm.supported.limit!=length||offset>=length))
    offset=d->rdm.supported.next=0;
  size_t n=length-offset;
  if(n>231)n=231;
  uint8_t pd[231];
  for(size_t i=0;i<n;++i)pd[i]=(uint8_t)(offset+i);
  bool more=offset+n<length;
  size_t written=more?rdm_write_ack_overflow(port,h,"b",pd,n):
      rdm_write_ack(port,h,n?"b":NULL,n?pd:NULL,n);
  if(written!=n+26)return SIZE_MAX;
  d->rdm.supported.staged_next=more?offset+n:0;
  d->rdm.supported.staged_limit=length;
  d->rdm.supported.staged=true;
  return written;
}
bool rdm_v51_test_data_all_enabled_locked(dmx_driver_t *d){
  dmx_device_t *first=d->device.root.next;
  const dmx_parameter_t *p=first?dmx_entry_locked(first,V51_TEST_DATA):NULL;
  return p&&p->definition==&v51_test_data_def;
}
size_t rdm_v51_test_data_all_locked(dmx_port_t port,dmx_driver_t *d,const rdm_header_t *h,
                                    const dmx_rx_lease_t *lease,bool answerless){
  if(h->cc!=RDM_CC_SET_COMMAND||!d->device.root.next)
    return rdm_write_nack_reason(port,h,RDM_NR_SUB_DEVICE_OUT_OF_RANGE);
  for(dmx_device_t *dev=d->device.root.next;dev;dev=dev->next){
    const dmx_parameter_t *p=dmx_entry_locked(dev,V51_TEST_DATA);
    if(!p||p->definition!=&v51_test_data_def||p->callback)
      return rdm_write_nack_reason(port,h,RDM_NR_ALL_CALL_SET_FAIL);
  }
  return v51_test_echo(port,h,lease,answerless);
}
static size_t v51_unit_number(dmx_port_t port,const rdm_parameter_definition_t *def,const rdm_header_t *h,
                              const dmx_rx_lease_t *lease){
  dmx_driver_t *d=dmx_driver[port];
  dmx_parameter_t *p=dmx_entry_locked(dmx_device_find(d,h->sub_device),V51_UNIT_NUMBER);
  if(!p||p->definition!=def||p->callback||p->size!=4||!p->data||
      (p->type!=DMX_PARAMETER_TYPE_NON_VOLATILE&&p->type!=DMX_PARAMETER_TYPE_NON_VOLATILE_STAGED))
    return rdm_write_nack_reason(port,h,RDM_NR_HARDWARE_FAULT);
  if(h->cc==RDM_CC_GET_COMMAND){
    if(h->pdl)return rdm_write_nack_reason(port,h,RDM_NR_FORMAT_ERROR);
    return rdm_write_ack(port,h,"d$",p->data,4);
  }
  uint32_t value;
  if(h->pdl!=4||rdm_read_pd_with_lease(port,lease,"d$",&value,4)!=4)
    return rdm_write_nack_reason(port,h,RDM_NR_FORMAT_ERROR);
  if(d->device.preparing_set_all)return SIZE_MAX;
  bool broadcast=rdm_uid_is_broadcast(&h->dest_uid);
  size_t written=0;
  if(!broadcast){
    written=rdm_write_ack(port,h,NULL,NULL,0);
    if(written!=26||!dmx_rdm_request_is_recent(lease))return SIZE_MAX;
  }
  taskENTER_CRITICAL(DMX_SPINLOCK(port));
  bool current=broadcast||dmx_rdm_request_is_current_locked(d,lease);
  if(current)rdm_commit_owned_under_spin(d,p,&value,4);
  taskEXIT_CRITICAL(DMX_SPINLOCK(port));
  if(!current)return SIZE_MAX;
  ++d->device.value_generation;
  return written;
}
static const rdm_parameter_definition_t v51_test_data_def={
  .pid_cc=RDM_CC_GET_SET,.ds=RDM_DS_NOT_DEFINED,
  .get={.handler=v51_test_data,.request.format="w",.response.format="b"},
  .set={.handler=v51_test_data,.request.format="b",.response.format="b"},.pdl_size=231};
static const rdm_parameter_definition_t v51_unit_number_def={
  .pid_cc=RDM_CC_GET_SET,.ds=RDM_DS_UNSIGNED_DWORD,
  .get={.handler=v51_unit_number,.response.format="d$"},
  .set={.handler=v51_unit_number,.request.format="d$"},.pdl_size=4,.max_value=UINT32_MAX};
static bool v51_diag_register(dmx_port_t port,rdm_sub_device_t sd,rdm_pid_t pid,
    const rdm_parameter_definition_t *def,void *data,size_t size){
  DMX_DRIVER_GUARD_OR_RETURN(port,false);
  dmx_driver_t *d=_dmx_driver_guard.driver;
  if(sd>512||sd>=RDM_SUB_DEVICE_MAX||!xSemaphoreTakeRecursive(d->mux,portMAX_DELAY))return false;
  bool ok=false;
  dmx_device_t *dev=dmx_device_find(d,sd);
  if(!dev||d->device.preparing_set_all)goto done;
  const dmx_parameter_t *p=dmx_entry_locked(dev,pid);
  if(p){
    ok=p->definition==def&&!p->callback&&p->size==size&&
      (size?(p->data&&(p->type==DMX_PARAMETER_TYPE_NON_VOLATILE||p->type==DMX_PARAMETER_TYPE_NON_VOLATILE_STAGED)):
        (p->type==DMX_PARAMETER_TYPE_NULL&&!p->data));
    goto done;
  }
  if(!dmx_parameter_add(port,sd,pid,size?DMX_PARAMETER_TYPE_NON_VOLATILE:DMX_PARAMETER_TYPE_NULL,data,size))goto done;
  ok=rdm_definition_set(port,sd,pid,def);
  if(!ok)dmx_parameter_discard_provider_tail_locked(d,dev,pid);
done:
  xSemaphoreGiveRecursive(d->mux);return ok;
}
bool rdm_v51_register_test_data(dmx_port_t port,rdm_sub_device_t sd){
  return v51_diag_register(port,sd,V51_TEST_DATA,&v51_test_data_def,NULL,0);
}
bool rdm_v51_register_unit_number(dmx_port_t port,rdm_sub_device_t sd,uint32_t initial){
  DMX_DRIVER_GUARD_OR_RETURN(port,false);
  if(sd>512||sd>=RDM_SUB_DEVICE_MAX)return false;
  dmx_driver_t *d=_dmx_driver_guard.driver;
  if(!xSemaphoreTakeRecursive(d->mux,portMAX_DELAY))return false;
  const dmx_device_t *dev=dmx_device_find(d,sd);
  const bool exists=dev!=NULL;
  const bool registered=exists&&dmx_entry_locked(dev,V51_UNIT_NUMBER)!=NULL;
  xSemaphoreGiveRecursive(d->mux);
  if(!exists)return false;
  uint32_t saved;
  if(!registered&&dmx_nvs_get(port,sd,V51_UNIT_NUMBER,&saved,sizeof(saved))==sizeof(saved))
    initial=saved;
  return v51_diag_register(port,sd,V51_UNIT_NUMBER,&v51_unit_number_def,&initial,sizeof(initial));
}

#define V51_COMMS_STATUS 0x0015u
static const rdm_parameter_definition_t v51_comms_def;
static bool v51_comms_current(dmx_port_t port,dmx_driver_t *d,const dmx_rx_lease_t *lease){
  if(!lease)return false;
  taskENTER_CRITICAL(DMX_SPINLOCK(port));
  bool current=dmx_rdm_request_is_current_locked(d,lease);
  taskEXIT_CRITICAL(DMX_SPINLOCK(port));
  return current&&dmx_rdm_request_is_recent(lease);
}
static size_t v51_comms_status(dmx_port_t port,const rdm_parameter_definition_t *def,const rdm_header_t *h,
                               const dmx_rx_lease_t *lease){
  if(h->sub_device)return rdm_write_nack_reason(port,h,RDM_NR_SUB_DEVICE_OUT_OF_RANGE);
  if(h->pdl)return rdm_write_nack_reason(port,h,RDM_NR_FORMAT_ERROR);
  dmx_driver_t *d=dmx_driver[port];
  const dmx_parameter_t *p=dmx_entry_locked(&d->device.root,V51_COMMS_STATUS);
  if(!p||p->definition!=def||p->callback||p->type!=DMX_PARAMETER_TYPE_DYNAMIC||
      !p->data||p->size!=sizeof(v51_comms_ops_t)||d->device.preparing_set_all)
    return rdm_write_nack_reason(port,h,RDM_NR_HARDWARE_FAULT);
  const v51_comms_ops_t *ops=p->data;
  bool answerless=rdm_uid_is_broadcast(&h->dest_uid);
  if(!answerless&&!v51_comms_current(port,d,lease))return SIZE_MAX;
  if(h->cc==RDM_CC_GET_COMMAND){
    v51_comms_status_t snapshot={0};
    d->device.preparing_set_all=true;
    bool ok=ops->snapshot(ops->ctx,&snapshot);
    d->device.preparing_set_all=false;
    if(!ok)return rdm_write_nack_reason(port,h,RDM_NR_HARDWARE_FAULT);
    uint8_t pd[6]={
      (uint8_t)(snapshot.short_message>>8),(uint8_t)snapshot.short_message,
      (uint8_t)(snapshot.length_mismatch>>8),(uint8_t)snapshot.length_mismatch,
      (uint8_t)(snapshot.checksum_fail>>8),(uint8_t)snapshot.checksum_fail};
    return rdm_write_ack(port,h,"b",pd,sizeof(pd));
  }
  size_t written=0;
  if(!answerless){
    written=rdm_write_ack(port,h,NULL,NULL,0);
    if(written!=26||!v51_comms_current(port,d,lease))return SIZE_MAX;
  }
  d->device.preparing_set_all=true;
  bool ok=ops->reset(ops->ctx);
  d->device.preparing_set_all=false;
  if(!ok)return rdm_write_nack_reason(port,h,RDM_NR_HARDWARE_FAULT);
  ++d->device.value_generation;
  return written;
}
static const rdm_parameter_definition_t v51_comms_def={
  .pid_cc=RDM_CC_GET_SET,.ds=RDM_DS_NOT_DEFINED,
  .get={.handler=v51_comms_status,.response.format="b"},
  .set={.handler=v51_comms_status},.pdl_size=6};
bool rdm_v51_register_comms_status(dmx_port_t port,const v51_comms_ops_t *ops){
  DMX_DRIVER_GUARD_OR_RETURN(port,false);
  dmx_driver_t *d=_dmx_driver_guard.driver;
  if(!ops||!ops->snapshot||!ops->reset||!xSemaphoreTakeRecursive(d->mux,portMAX_DELAY))return false;
  bool ok=false;
  if(d->device.preparing_set_all)goto done;
  const dmx_parameter_t *p=dmx_entry_locked(&d->device.root,V51_COMMS_STATUS);
  if(p){
    if(p->definition==&v51_comms_def&&!p->callback&&p->type==DMX_PARAMETER_TYPE_DYNAMIC&&p->data&&p->size==sizeof(*ops)){
      const v51_comms_ops_t *old=p->data;
      ok=old->ctx==ops->ctx&&old->snapshot==ops->snapshot&&old->reset==ops->reset;
    }
    goto done;
  }
  v51_comms_status_t probe={0};
  d->device.preparing_set_all=true;
  bool ready=ops->snapshot(ops->ctx,&probe);
  d->device.preparing_set_all=false;
  if(!ready)goto done;
  v51_comms_ops_t copy=*ops;
  if(!dmx_parameter_add(port,0,V51_COMMS_STATUS,DMX_PARAMETER_TYPE_DYNAMIC,&copy,sizeof(copy)))goto done;
  ok=rdm_definition_set(port,0,V51_COMMS_STATUS,&v51_comms_def);
  if(!ok)dmx_parameter_discard_last_root_locked(d,V51_COMMS_STATUS);
done:
  xSemaphoreGiveRecursive(d->mux);return ok;
}

// Registration and dispatch hold the driver lifetime guard. The UART ISR
// updates the same port's counters under this spinlock.
static bool uart_comms_snapshot(void *ctx, v51_comms_status_t *out) {
  dmx_driver_t *d = ctx;
  taskENTER_CRITICAL(DMX_SPINLOCK(d->dmx_num));
  *out = (v51_comms_status_t){d->comms_short, d->comms_length, d->comms_checksum};
  taskEXIT_CRITICAL(DMX_SPINLOCK(d->dmx_num));
  return true;
}
static bool uart_comms_reset(void *ctx) {
  dmx_driver_t *d = ctx;
  taskENTER_CRITICAL(DMX_SPINLOCK(d->dmx_num));
  d->comms_short = d->comms_length = d->comms_checksum = 0;
  taskEXIT_CRITICAL(DMX_SPINLOCK(d->dmx_num));
  return true;
}
bool rdm_v51_register_uart_comms(dmx_port_t port) {
  DMX_DRIVER_GUARD_OR_RETURN(port, false);
  dmx_driver_t *d = _dmx_driver_guard.driver;
  const v51_comms_ops_t ops = {d, uart_comms_snapshot, uart_comms_reset};
  if (d->is_controller || !rdm_v51_register_comms_status(port, &ops)) return false;
  taskENTER_CRITICAL(DMX_SPINLOCK(port));
  d->comms_enabled = true;
  taskEXIT_CRITICAL(DMX_SPINLOCK(port));
  return true;
}
