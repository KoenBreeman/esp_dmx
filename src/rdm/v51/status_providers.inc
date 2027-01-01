/* Included once in native status owner. All providers run in task context.
 * Config before bus service; snapshot/label callbacks are bounded and
 * non-reentrant, never mutate registry or invoke transport. */
static const rdm_parameter_definition_t v51_threshold_def,v51_clear_def,v51_description_def;
static uint8_t *v51_threshold_locked(dmx_driver_t *d,rdm_sub_device_t sd){
  if(!sd)return NULL;
  const dmx_parameter_t *p=dmx_entry_locked(dmx_device_find(d,sd),RDM_PID_SUB_DEVICE_STATUS_REPORT_THRESHOLD);
  return p&&p->definition==&v51_threshold_def&&p->type==DMX_PARAMETER_TYPE_DYNAMIC&&
      p->size==1?p->data:NULL;
}
static bool v51_provider_defined(dmx_driver_t *d,rdm_sub_device_t sd,rdm_pid_t pid,
                                 const rdm_parameter_definition_t *def){
  const dmx_parameter_t *p=dmx_entry_locked(dmx_device_find(d,sd),pid);
  return p&&p->definition==def;
}
static bool v51_register_provider_locked(dmx_port_t port,dmx_driver_t *d,rdm_sub_device_t sd,
    rdm_pid_t pid,const rdm_parameter_definition_t *def,uint8_t *initial){
  if(!dmx_device_find(d,sd))return false;
  const dmx_parameter_t *entry=dmx_entry_locked(dmx_device_find(d,sd),pid);
  if(entry)return entry->definition==def;
  if(sd&&!rdm_v51_reserve_sub_pid_locked(d,pid))return false;
  if(!dmx_parameter_add(port,sd,pid,initial?DMX_PARAMETER_TYPE_DYNAMIC:DMX_PARAMETER_TYPE_NULL,
                        initial,initial?1:0))return false;
  const bool ok=rdm_definition_set(port,sd,pid,def);
  if(!ok&&!sd)dmx_parameter_discard_last_root_locked(d,pid);
  /* Unexpected subdevice definition failure: configuration must fail closed
   * and teardown before bus service. Union capacity was pre-reserved. */
  return ok;
}
static rdm_nr_t v51_threshold_validate(dmx_port_t port,rdm_sub_device_t sd,const void *pd,size_t n){
  return n==1&&pd&&v51_threshold_locked(dmx_driver[port],sd)&&
      v51_status_threshold_valid(*(const uint8_t *)pd)?0:RDM_NR_DATA_OUT_OF_RANGE;
}
static void v51_threshold_apply(dmx_port_t port,rdm_sub_device_t sd,const void *pd,size_t n){
  (void)n;*v51_threshold_locked(dmx_driver[port],sd)=*(const uint8_t *)pd;
}
static size_t v51_threshold_handler(dmx_port_t port,const rdm_parameter_definition_t *def,
                                   const rdm_header_t *h,const dmx_rx_lease_t *lease){
  dmx_driver_t *d=dmx_driver[port];uint8_t *value=v51_threshold_locked(d,h->sub_device);
  if(!value)return rdm_write_nack_reason(port,h,RDM_NR_SUB_DEVICE_OUT_OF_RANGE);
  if(h->cc==RDM_CC_GET_COMMAND){
    if(h->pdl)return rdm_write_nack_reason(port,h,RDM_NR_FORMAT_ERROR);
    return rdm_write_ack(port,h,"b$",value,1);
  }
  uint8_t requested;
  if(h->pdl!=1||rdm_read_pd_with_lease(port,lease,def->set.request.format,&requested,1)!=1)
    return rdm_write_nack_reason(port,h,RDM_NR_FORMAT_ERROR);
  if(!v51_status_threshold_valid(requested))return rdm_write_nack_reason(port,h,RDM_NR_DATA_OUT_OF_RANGE);
  const bool answerless=rdm_uid_is_broadcast(&h->dest_uid);
  size_t n=0;
  if(!answerless){
    n=rdm_write_ack(port,h,NULL,NULL,0);
    if(n!=26||!v51_status_current(port,d,h,lease))return SIZE_MAX;
  }
  *value=requested;++d->device.value_generation;return n;
}
static const rdm_parameter_definition_t v51_threshold_def={
  .pid_cc=RDM_CC_GET_SET,.ds=RDM_DS_NOT_DEFINED,
  .get={.handler=v51_threshold_handler,.response.format="b$"},
  .set={.handler=v51_threshold_handler,.request.format="b$"},
  .pdl_size=1,.max_value=4,.min_value=0,
  .validate_all=v51_threshold_validate,.apply_all=v51_threshold_apply};
static size_t v51_description_handler(dmx_port_t port,const rdm_parameter_definition_t *def,
                                     const rdm_header_t *h,const dmx_rx_lease_t *lease){
  uint16_t code;
  if(h->sub_device)return rdm_write_nack_reason(port,h,RDM_NR_SUB_DEVICE_OUT_OF_RANGE);
  if(h->pdl!=2||rdm_read_pd_with_lease(port,lease,def->get.request.format,&code,2)!=2)
    return rdm_write_nack_reason(port,h,RDM_NR_FORMAT_ERROR);
  dmx_driver_t *d=dmx_driver[port];v51_native_status_t *s=v51_status_owner(d);
  if(!s||!s->label||d->device.preparing_set_all)return rdm_write_nack_reason(port,h,RDM_NR_HARDWARE_FAULT);
  uint8_t text[32];size_t len=0;uint32_t ignored=0;
  d->device.preparing_set_all=true;
  const bool ok=s->label(s->provider_context,h->pid,0,code,0,&ignored,text,&len);
  d->device.preparing_set_all=false;
  if(!ok||len>sizeof(text))return rdm_write_nack_reason(port,h,RDM_NR_DATA_OUT_OF_RANGE);
#ifdef ESP_DMX_V51_UNICODE
  if(!rdm_v51_label_response(h->pid,text,len,(h->message_count&1u)!=0))
    return rdm_write_nack_reason(port,h,RDM_NR_FORMAT_ERROR);
#else
  for(size_t i=0;i<len;i++)if(!text[i]||text[i]>127)
    return rdm_write_nack_reason(port,h,RDM_NR_DATA_OUT_OF_RANGE);
#endif
  return rdm_write_ack(port,h,len?"b":NULL,len?text:NULL,len);
}
static const rdm_parameter_definition_t v51_description_def={
  .pid_cc=RDM_CC_GET,.ds=RDM_DS_NOT_DEFINED,
  .get={.handler=v51_description_handler,.request.format="w$",.response.format="b"},
  .pdl_size=32};
size_t rdm_v51_clear_status_locked(dmx_port_t port,dmx_driver_t *d,const rdm_header_t *h,
                                 const dmx_rx_lease_t *lease,bool answerless){
  v51_native_status_t *s=v51_status_owner(d);
  if(!s||!s->snapshot||d->device.preparing_set_all||d->rdm.queue->busy)
    return rdm_write_nack_reason(port,h,RDM_NR_HARDWARE_FAULT);
  if(h->cc!=RDM_CC_SET_COMMAND)return rdm_write_nack_reason(port,h,RDM_NR_UNSUPPORTED_COMMAND_CLASS);
  if(h->pdl)return rdm_write_nack_reason(port,h,RDM_NR_FORMAT_ERROR);
  const bool all=h->sub_device==RDM_SUB_DEVICE_ALL;
  if(all){
    if(!d->device.root.next)return rdm_write_nack_reason(port,h,RDM_NR_SUB_DEVICE_OUT_OF_RANGE);
    for(dmx_device_t *p=d->device.root.next;p;p=p->next)
      if(!v51_provider_defined(d,p->num,h->pid,&v51_clear_def))
        return rdm_write_nack_reason(port,h,RDM_NR_ALL_CALL_SET_FAIL);
  }else if(!v51_provider_defined(d,h->sub_device,h->pid,&v51_clear_def))
    return rdm_write_nack_reason(port,h,RDM_NR_UNKNOWN_PID);
  if(!answerless&&!v51_status_current(port,d,h,lease))return SIZE_MAX;
  d->device.preparing_set_all=true;
  const v51_status_record_t *persisting=NULL;size_t count=0,n=0;
  rdm_nr_t failure=0;bool drop=false;
  if(!s->snapshot(s->provider_context,h->sub_device,&persisting,&count)||
      !v51_status_clear_can_apply(&s->status,h->sub_device,persisting,count))
    failure=RDM_NR_BUFFER_FULL;
  for(size_t i=0;!failure&&i<count;i++)
    if(!v51_provider_defined(d,persisting[i].sd,h->pid,&v51_clear_def))failure=RDM_NR_DATA_OUT_OF_RANGE;
  if(!failure&&!answerless){
    n=rdm_write_ack(port,h,NULL,NULL,0);
    if(n!=26||!v51_status_current(port,d,h,lease))drop=true;
  }
  if(!failure&&!drop){
    if(!v51_status_clear(&s->status,h->sub_device,persisting,count))failure=RDM_NR_HARDWARE_FAULT;
    else ++d->device.value_generation;
  }
  d->device.preparing_set_all=false;
  if(failure)return rdm_write_nack_reason(port,h,failure);
  return drop?SIZE_MAX:n;
}
static size_t v51_clear_handler(dmx_port_t port,const rdm_parameter_definition_t *def,
                                const rdm_header_t *h,const dmx_rx_lease_t *lease){
  (void)def;return rdm_v51_clear_status_locked(port,dmx_driver[port],h,lease,rdm_uid_is_broadcast(&h->dest_uid));
}
static const rdm_parameter_definition_t v51_clear_def={
  .pid_cc=RDM_CC_SET,.ds=RDM_DS_NOT_DEFINED,.set={.handler=v51_clear_handler}};
bool rdm_v51_config_status_providers(dmx_port_t port,v51_label_lookup_t label,
                                    v51_status_snapshot_t snapshot,void *context){
  DMX_DRIVER_GUARD_OR_RETURN(port,false);
  dmx_driver_t *d=_dmx_driver_guard.driver;
  if(!xSemaphoreTakeRecursive(d->mux,portMAX_DELAY))return false;
  v51_native_status_t *s=v51_status_owner(d);
  bool ok=s&&!d->device.preparing_set_all&&!d->rdm.queue->busy&&
      (!s->provider_configured||(s->label==label&&s->snapshot==snapshot&&s->provider_context==context));
  if(ok){s->provider_configured=true;s->label=label;s->snapshot=snapshot;s->provider_context=context;}
  xSemaphoreGiveRecursive(d->mux);return ok;
}
bool rdm_v51_register_status_provider(dmx_port_t port,rdm_sub_device_t sd,rdm_pid_t pid,uint8_t initial){
  DMX_DRIVER_GUARD_OR_RETURN(port,false);
  dmx_driver_t *d=_dmx_driver_guard.driver;
  if(!xSemaphoreTakeRecursive(d->mux,portMAX_DELAY))return false;
  v51_native_status_t *s=v51_status_owner(d);bool ok=false;
  if(!s||d->device.preparing_set_all||d->rdm.queue->busy)goto done;
  if(pid==RDM_PID_STATUS_ID_DESCRIPTION&&sd==0&&s->label)
    ok=v51_register_provider_locked(port,d,sd,pid,&v51_description_def,NULL);
  else if(pid==RDM_PID_CLEAR_STATUS_ID&&s->snapshot)
    ok=v51_register_provider_locked(port,d,sd,pid,&v51_clear_def,NULL);
  else if(pid==RDM_PID_SUB_DEVICE_STATUS_REPORT_THRESHOLD&&sd&&v51_status_threshold_valid(initial))
    ok=v51_register_provider_locked(port,d,sd,pid,&v51_threshold_def,&initial);
done:
  xSemaphoreGiveRecursive(d->mux);return ok;
}
bool rdm_v51_status_can_remove_locked(dmx_driver_t *d){
  v51_native_status_t *s=v51_status_owner(d);
  return !s||(!s->status.pending&&!d->rdm.queue->busy);
}
void rdm_v51_status_removed_locked(dmx_driver_t *d,rdm_sub_device_t sd){
  v51_native_status_t *s=v51_status_owner(d);
  if(s)(void)v51_status_clear(&s->status,sd,NULL,0);
}
bool rdm_v51_clear_enabled_locked(dmx_driver_t *d){
  if(!v51_status_owner(d))return false;
  for(dmx_device_t *p=d->device.root.next;p;p=p->next)
    if(v51_provider_defined(d,p->num,RDM_PID_CLEAR_STATUS_ID,&v51_clear_def))return true;
  return false;
}
