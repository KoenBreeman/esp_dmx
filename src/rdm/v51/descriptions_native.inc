#include "rdm/v51/native_descriptions.h"
#include "rdm/v51/rdm_v51_wire.h"
typedef struct {v51_label_lookup_t lookup;void *ctx;} v51_description_owner_t;
static const rdm_parameter_definition_t v51_nack_desc_def,v51_enum_desc_def;
static size_t v51_vendor_description(dmx_port_t port,const rdm_parameter_definition_t *def,
                                      const rdm_header_t *h,const dmx_rx_lease_t *lease){
  dmx_driver_t *d=dmx_driver[port];
  const dmx_parameter_t *p=dmx_entry_locked(dmx_device_find(d,h->sub_device),h->pid);
  if(!p||p->definition!=def||p->callback||p->type!=DMX_PARAMETER_TYPE_DYNAMIC||
      !p->data||p->size!=sizeof(v51_description_owner_t)||d->device.preparing_set_all)
    return rdm_write_nack_reason(port,h,RDM_NR_HARDWARE_FAULT);
  const v51_description_owner_t *owner=p->data;
  bool enumeration=h->pid==0x005au;
  uint8_t pd[6];size_t n=enumeration?6:2;
  if(h->pdl!=n||rdm_read_pd_with_lease(port,lease,"b",pd,n)!=n)
    return rdm_write_nack_reason(port,h,RDM_NR_FORMAT_ERROR);
  uint32_t max=0;
  if(enumeration){
    rdm_pid_t selector=(rdm_pid_t)((uint16_t)pd[0]<<8|pd[1]);
    dmx_device_t *dev=dmx_device_find(d,h->sub_device);
    const dmx_parameter_t *e=dmx_entry_locked(dev,selector);
    uint8_t personality=0;
    const dmx_parameter_t *mode=dmx_entry_locked(dev,RDM_PID_DMX_PERSONALITY);
    if(mode&&mode->data&&mode->size)personality=*(const uint8_t *)mode->data;
    if(selector<0x8000u||selector>0xffdfu||!e||!e->definition||
        e->definition->ds!=RDM_DS_ENUMERATION||!rdm_parameter_applies(e->definition,personality))
      return rdm_write_nack_reason(port,h,RDM_NR_DATA_OUT_OF_RANGE);
    max=e->definition->max_value;
  }
  uint8_t out[231];size_t written=0;
  d->device.preparing_set_all=true;
  v51_r_result_t r=v51_description_get(h->pid,h->sub_device,pd,n,owner->lookup,owner->ctx,out,&written);
  d->device.preparing_set_all=false;
  if(r.status!=V51_R_ACK)return rdm_write_nack_reason(port,h,(rdm_nr_t)r.reason);
  size_t prefix=enumeration?10:2,visible;
  if(enumeration&&max!=((uint32_t)out[6]<<24|(uint32_t)out[7]<<16|(uint32_t)out[8]<<8|out[9]))
    return rdm_write_nack_reason(port,h,RDM_NR_DATA_OUT_OF_RANGE);
  if(written<prefix||!rdm_v51_text_valid(out+prefix,written-prefix,
#ifdef ESP_DMX_V51_UNICODE
      (h->message_count&1u)!=0,
#else
      false,
#endif
      false,&visible))
    return rdm_write_nack_reason(port,h,RDM_NR_FORMAT_ERROR);
  return rdm_write_ack(port,h,"b",out,written);
}
static const rdm_parameter_definition_t v51_nack_desc_def={
  .pid_cc=RDM_CC_GET,.ds=RDM_DS_NOT_DEFINED,
  .get={.handler=v51_vendor_description,.request.format="b",.response.format="b"},.pdl_size=34};
static const rdm_parameter_definition_t v51_enum_desc_def={
  .pid_cc=RDM_CC_GET,.ds=RDM_DS_NOT_DEFINED,
  .get={.handler=v51_vendor_description,.request.format="b",.response.format="b"},.pdl_size=42};
bool rdm_v51_register_description(dmx_port_t port,rdm_sub_device_t sd,rdm_pid_t pid,
                                 v51_label_lookup_t lookup,void *ctx){
  DMX_DRIVER_GUARD_OR_RETURN(port,false);
  dmx_driver_t *d=_dmx_driver_guard.driver;
  if(!lookup||sd>=RDM_SUB_DEVICE_MAX||(pid!=0x005au&&(pid!=0x0057u||sd))||
      !xSemaphoreTakeRecursive(d->mux,portMAX_DELAY))return false;
  bool ok=false;
  dmx_device_t *dev=dmx_device_find(d,sd);
  if(!dev||d->device.preparing_set_all)goto done;
  const rdm_parameter_definition_t *def=pid==0x005au?&v51_enum_desc_def:&v51_nack_desc_def;
  const dmx_parameter_t *p=dmx_entry_locked(dev,pid);
  if(p){
    if(p->definition==def&&!p->callback&&p->type==DMX_PARAMETER_TYPE_DYNAMIC&&
        p->data&&p->size==sizeof(v51_description_owner_t)){
      const v51_description_owner_t *old=p->data;ok=old->lookup==lookup&&old->ctx==ctx;
    }
    goto done;
  }
  v51_description_owner_t copy={lookup,ctx};
  if(!dmx_parameter_add(port,sd,pid,DMX_PARAMETER_TYPE_DYNAMIC,&copy,sizeof(copy)))goto done;
  ok=rdm_definition_set(port,sd,pid,def);
  if(!ok)dmx_parameter_discard_provider_tail_locked(d,dev,pid);
done:
  xSemaphoreGiveRecursive(d->mux);return ok;
}
