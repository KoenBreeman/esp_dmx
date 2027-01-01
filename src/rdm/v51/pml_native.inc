#include "rdm/v51/native_pml.h"
#include "rdm/lease_access.h"
#include "rdm/include/uid.h"
#define V51_PML_VERSION ((rdm_pid_t)0x0052)
#define V51_PML_JSON ((rdm_pid_t)0x0053)
typedef struct {
  v51_pml_lookup_t lookup;
  void *context;
  uint64_t generation;
  rdm_pid_t selector;
  v51_pml_channel_t snapshot;
} v51_native_pml_t;
static const rdm_parameter_definition_t v51_pml_version_def,v51_pml_json_def;
static v51_native_pml_t *v51_pml_owner(dmx_driver_t *d){
  const dmx_parameter_t *p=dmx_entry_locked(&d->device.root,V51_PML_VERSION);
  return p&&p->definition==&v51_pml_version_def&&p->type==DMX_PARAMETER_TYPE_DYNAMIC&&
      p->size==sizeof(v51_native_pml_t)?p->data:NULL;
}
static bool v51_pml_equal(const v51_pml_channel_t *a,const v51_pml_channel_t *b){
  return a->manufacturer==b->manufacturer&&a->owner==b->owner&&a->version==b->version&&
      a->dynamic==b->dynamic&&a->all_call==b->all_call&&a->word==b->word;
}
static size_t v51_pml_handler(dmx_port_t port,const rdm_parameter_definition_t *def,
                              const rdm_header_t *h,const dmx_rx_lease_t *lease){
  uint16_t selector;
  if(h->pdl!=2||rdm_read_pd_with_lease(port,lease,def->get.request.format,&selector,2)!=2)
    return rdm_write_nack_reason(port,h,RDM_NR_FORMAT_ERROR);
  dmx_driver_t *d=dmx_driver[port];
  v51_native_pml_t *s=v51_pml_owner(d);
  if(!s||!s->lookup||d->device.preparing_set_all)return rdm_write_nack_reason(port,h,RDM_NR_HARDWARE_FAULT);
  v51_pml_channel_t descriptor={0};uint64_t generation=0;
  d->device.preparing_set_all=true;
  const bool supported=s->lookup(s->context,h->sub_device,selector,&descriptor,&generation);
  d->device.preparing_set_all=false;
  if(!supported)return rdm_write_nack_reason(port,h,RDM_NR_DATA_OUT_OF_RANGE);
  if(h->pid==V51_PML_VERSION){
    uint8_t pd[4];
    if(!v51_pml_version(&descriptor,selector,pd))return rdm_write_nack_reason(port,h,RDM_NR_DATA_OUT_OF_RANGE);
    return rdm_write_ack(port,h,"b",pd,sizeof(pd));
  }
  size_t cursor=d->rdm.supported.next;
  if(cursor&&s->selector!=selector)cursor=d->rdm.supported.next=0;
  if(cursor&&(s->generation!=generation||!v51_pml_equal(&s->snapshot,&descriptor)))return SIZE_MAX;
  uint8_t pd[231];size_t n,next;bool final;
  if(!v51_pml_emit(&descriptor,selector,cursor,pd,&n,&next,&final))
    return cursor?SIZE_MAX:rdm_write_nack_reason(port,h,RDM_NR_DATA_OUT_OF_RANGE);
  size_t written=final?rdm_write_ack(port,h,"b",pd,n):rdm_write_ack_overflow(port,h,"b",pd,n);
  if(written!=n+26)return SIZE_MAX;
  if(!cursor){s->selector=selector;s->generation=generation;s->snapshot=descriptor;}
  d->rdm.supported.staged_next=final?0:next;
  d->rdm.supported.staged_limit=0;d->rdm.supported.staged=true;
  return written;
}
static const rdm_parameter_definition_t v51_pml_version_def={
  .pid_cc=RDM_CC_GET,.ds=RDM_DS_NOT_DEFINED,
  .get={.handler=v51_pml_handler,.request.format="w$",.response.format="b"},.pdl_size=4};
static const rdm_parameter_definition_t v51_pml_json_def={
  .pid_cc=RDM_CC_GET,.ds=RDM_DS_NOT_DEFINED,
  .get={.handler=v51_pml_handler,.request.format="w$",.response.format="b"},.pdl_size=231};
static bool v51_pml_register_entry(dmx_port_t port,dmx_driver_t *d,rdm_sub_device_t sd,
    rdm_pid_t pid,const rdm_parameter_definition_t *def,void *data,size_t size){
  dmx_device_t *dev=dmx_device_find(d,sd);if(!dev)return false;
  const dmx_parameter_t *p=dmx_entry_locked(dev,pid);
  if(p)return p->definition==def;
  if(sd&&!rdm_v51_reserve_sub_pid_locked(d,pid))return false;
  if(!dmx_parameter_add(port,sd,pid,size?DMX_PARAMETER_TYPE_DYNAMIC:DMX_PARAMETER_TYPE_NULL,data,size))return false;
  const bool ok=rdm_definition_set(port,sd,pid,def);
  if(!ok&&!sd)dmx_parameter_discard_last_root_locked(d,pid);
  return ok;
}
bool rdm_v51_register_pml(dmx_port_t port,v51_pml_lookup_t lookup,void *ctx){
  DMX_DRIVER_GUARD_OR_RETURN(port,false);
  dmx_driver_t *d=_dmx_driver_guard.driver;
  if(!lookup||!xSemaphoreTakeRecursive(d->mux,portMAX_DELAY))return false;
  bool ok=false;
  if(d->device.preparing_set_all)goto done;
  v51_native_pml_t *old=v51_pml_owner(d);
  if(old&&(old->lookup!=lookup||old->context!=ctx))goto done;
  v51_native_pml_t initial={.lookup=lookup,.context=ctx};
  ok=v51_pml_register_entry(port,d,0,V51_PML_VERSION,&v51_pml_version_def,&initial,sizeof(initial))&&
      v51_pml_register_entry(port,d,0,V51_PML_JSON,&v51_pml_json_def,NULL,0);
  /* Configuration error is fatal to the opt-in profile; teardown before
   * bus service, since partial paired registration must never be advertised. */
done:
  xSemaphoreGiveRecursive(d->mux);return ok;
}
bool rdm_v51_register_pml_subdevice(dmx_port_t port,rdm_sub_device_t sd){
  DMX_DRIVER_GUARD_OR_RETURN(port,false);
  dmx_driver_t *d=_dmx_driver_guard.driver;
  if(!sd||!xSemaphoreTakeRecursive(d->mux,portMAX_DELAY))return false;
  bool ok=!d->device.preparing_set_all&&v51_pml_owner(d)&&
      v51_pml_register_entry(port,d,sd,V51_PML_VERSION,&v51_pml_version_def,NULL,0)&&
      v51_pml_register_entry(port,d,sd,V51_PML_JSON,&v51_pml_json_def,NULL,0);
  xSemaphoreGiveRecursive(d->mux);return ok;
}
