/* Included in utils.c after common owned-entry commit. No live RDM handler
 * recursion; all registry operations under existing port lifetime and mux. */
#include "rdm/v51/native_packed.h"
#include "rdm/include/uid.h"
#include "rdm/lease_access.h"
#define V51_PACK_SUB_PID ((rdm_pid_t)0x0058)
#define V51_PACK_INDEX_PID ((rdm_pid_t)0x0059)
#define V51_MAX_STAGES 75u /* (228-2)/3, upper bound for any packed SET */
typedef struct {dmx_parameter_t *entry;uint16_t sd,value;bool indexed;} v51_packed_stage_t;
typedef struct {
  v51_pack_plan_t plan;
  size_t sub_cap,index_cap,capacity,snapshot_bytes;
  size_t captured,write_count;
  uint64_t registration_generation;
  uint8_t key[8],key_len;
  bool indexed_sub,address_sub;
  v51_packed_stage_t staged[V51_MAX_STAGES];
  v51_pack_entry_t entries[];
} v51_native_packed_t;
typedef struct {
  dmx_port_t port;
  dmx_driver_t *d;
  v51_native_packed_t *s;
  const rdm_header_t *h;
  const dmx_rx_lease_t *lease;
  uint16_t first;
  uint8_t sensor_count;
  bool capture,answerless,expired;
  size_t packet_size;
} v51_packed_ctx_t;
static const rdm_parameter_definition_t v51_pack_sub_def,v51_pack_index_def;
static bool v51_packed_registered(dmx_driver_t *d,rdm_sub_device_t sd,rdm_pid_t pid,
                                  const rdm_parameter_definition_t *def){
  const dmx_parameter_t *p=dmx_entry_locked(dmx_device_find(d,sd),pid);
  return p&&p->definition==def;
}
static v51_native_packed_t *v51_packed_owner(dmx_driver_t *d){
  const dmx_parameter_t *p=dmx_entry_locked(&d->device.root,V51_PACK_SUB_PID);
  if(!p||p->definition!=&v51_pack_sub_def||p->type!=DMX_PARAMETER_TYPE_DYNAMIC)
    p=dmx_entry_locked(&d->device.root,V51_PACK_INDEX_PID);
  return p&&(p->definition==&v51_pack_sub_def||p->definition==&v51_pack_index_def)&&
      p->type==DMX_PARAMETER_TYPE_DYNAMIC&&p->size>=sizeof(v51_native_packed_t)?p->data:NULL;
}
static uint8_t *v51_packed_snapshot(v51_native_packed_t *s){return (uint8_t *)(s->entries+s->capacity);}
static uint16_t v51_pack_word(const uint8_t *p){return (uint16_t)((uint16_t)p[0]<<8|p[1]);}
static bool v51_native_pack_supports(void *opaque,v51_op_t k,uint16_t pid,uint8_t cc){
  v51_packed_ctx_t *c=opaque;
  if(k==V51_OP_PACK_SUB){
    if(!c->s->sub_cap)return false;
    if(pid==RDM_PID_DMX_START_ADDRESS)return c->s->address_sub;
    return c->s->indexed_sub&&(pid==RDM_PID_SENSOR_VALUE||
        (cc==RDM_CC_SET_COMMAND&&pid==RDM_PID_RECORD_SENSORS));
  }
  if(k!=V51_OP_PACK_INDEX||!c->s->index_cap)return false;
  return cc==RDM_CC_GET_COMMAND?pid==RDM_PID_SENSOR_VALUE&&c->sensor_count:
      rdm_v51_packed_sensor_write_supported_locked(c->d,c->h->sub_device,pid);
}
static bool v51_native_pack_next(void *opaque,uint16_t sd,uint16_t pid,uint16_t first,size_t ordinal,uint16_t *out){
  v51_packed_ctx_t *c=opaque;(void)sd;(void)pid;
  if(first>=c->sensor_count||ordinal>=(size_t)c->sensor_count-first)return false;
  *out=(uint16_t)(first+ordinal);return true;
}
static bool v51_native_pack_read(void *opaque,uint16_t sd,uint16_t pid,uint16_t index,uint8_t out[231],size_t *len){
  v51_packed_ctx_t *c=opaque;v51_native_packed_t *s=c->s;
  const bool address=pid==RDM_PID_DMX_START_ADDRESS;
  const size_t width=address?2:9;
  const bool sub=c->h->pid==V51_PACK_SUB_PID;
  const uint16_t selector=sub?sd:index;
  const size_t limit=sub?s->sub_cap:s->index_cap;
  if(selector<c->first||(size_t)(selector-c->first)>=limit||(address&&index))return false;
  const size_t slot=selector-c->first;
  if((slot+1)*width>s->snapshot_bytes)return false;
  uint8_t *p=v51_packed_snapshot(s)+slot*width;
  if(c->capture){
    /* Long first-page preflight must not hold the mux indefinitely after
     * the existing response deadline expires. No new timer or ISR path. */
    if((slot&7u)==0&&!dmx_rdm_request_is_recent(c->lease)){
      c->expired=true;return false;
    }
    if(slot!=s->captured)return false;
    if(address){
      uint16_t v;if(!rdm_v51_address_read_locked(c->port,sd,&v))return false;
      p[0]=(uint8_t)(v>>8);p[1]=(uint8_t)v;
    }else if(index>254||!rdm_v51_packed_sensor_read_locked(c->port,sd,(uint8_t)index,p))return false;
    ++s->captured;
  }else if(slot>=s->captured)return false;
  memcpy(out,p,width);*len=width;return true;
}
static bool v51_native_pack_begin(void *opaque){
  v51_packed_ctx_t *c=opaque;
  if(c->d->device.preparing_set_all)return false;
  c->d->device.preparing_set_all=true;c->s->write_count=0;return true;
}
static bool v51_native_pack_stage(void *opaque,const v51_item_t *i){
  v51_packed_ctx_t *c=opaque;
  if(c->s->write_count==V51_MAX_STAGES)return false;
  if(!c->answerless&&(c->s->write_count&7u)==0&&!dmx_rdm_request_is_recent(c->lease)){
    c->expired=true;return false;
  }
  dmx_parameter_t *p=dmx_entry_locked(dmx_device_find(c->d,i->sd),i->pid);
  if(!p||!p->definition||!p->definition->validate_all)return false;
  uint16_t value;
  const bool indexed=i->kind==V51_OP_PACK_INDEX||
      (i->kind==V51_OP_PACK_SUB&&c->s->indexed_sub&&
       (i->pid==RDM_PID_SENSOR_VALUE||i->pid==RDM_PID_RECORD_SENSORS));
  if(indexed){
    /* Native embedded PD is full normal request, including selector. Reject
     * ALL/overlapping actions and mismatching outer/inner selectors. */
    if(i->index>254||i->pdl!=1||i->pd[0]!=i->index||
        !rdm_v51_packed_sensor_write_supported_locked(c->d,i->sd,i->pid))return false;
    uint8_t v=i->pd[0];
    if(p->definition->validate_all(c->port,i->sd,&v,1))return false;
    value=v;
  }else{
    if(i->index||i->pdl!=2||!rdm_v51_address_supported_locked(c->d,i->sd,true))return false;
    value=v51_pack_word(i->pd);
    if(!all_value_in_range(p->definition,(const uint8_t *)&value,sizeof(value))||
        p->definition->validate_all(c->port,i->sd,&value,sizeof(value)))return false;
  }
  c->s->staged[c->s->write_count++]=(v51_packed_stage_t){p,i->sd,value,indexed};return true;
}
static bool v51_native_pack_ready(void *opaque){
  v51_packed_ctx_t *c=opaque;
  if(c->answerless)return true;
  c->packet_size=rdm_write_ack(c->port,c->h,NULL,NULL,0);
  if(c->packet_size!=26)return false;
  taskENTER_CRITICAL(DMX_SPINLOCK(c->port));
  const bool fresh=dmx_rdm_request_is_current_locked(c->d,c->lease);
  taskEXIT_CRITICAL(DMX_SPINLOCK(c->port));
  return fresh&&dmx_rdm_request_is_recent(c->lease);
}
static void v51_native_pack_abort(void *opaque){
  v51_packed_ctx_t *c=opaque;c->s->write_count=0;c->d->device.preparing_set_all=false;
}
static void v51_native_pack_commit(void *opaque){
  v51_packed_ctx_t *c=opaque;
  for(size_t j=0;j<c->s->write_count;j++){
    const v51_packed_stage_t *p=&c->s->staged[j];
    if(p->indexed){uint8_t v=(uint8_t)p->value;p->entry->definition->apply_all(c->port,p->sd,&v,1);}
    else rdm_commit_owned_locked(c->port,c->d,p->entry,&p->value,sizeof(p->value));
  }
  ++c->d->device.value_generation;v51_native_pack_abort(c);
}
static size_t v51_native_packed_handler(dmx_port_t port,const rdm_parameter_definition_t *def,
                                      const rdm_header_t *h,const dmx_rx_lease_t *lease){
  dmx_driver_t *d=dmx_driver[port];v51_native_packed_t *s=v51_packed_owner(d);
  if(!s||d->device.preparing_set_all)return rdm_write_nack_reason(port,h,RDM_NR_HARDWARE_FAULT);
  if((h->pid==V51_PACK_SUB_PID&&h->sub_device)||
      !v51_packed_registered(d,h->sub_device,h->pid,def))
    return rdm_write_nack_reason(port,h,RDM_NR_SUB_DEVICE_OUT_OF_RANGE);
  if(h->pdl>228)return rdm_write_nack_reason(port,h,RDM_NR_FORMAT_ERROR);
  uint8_t raw[231]; /* reuse request buffer for encoded response */
  if(!h->pdl||rdm_read_pd_with_lease(port,lease,"b",raw,h->pdl)!=h->pdl)
    return rdm_write_nack_reason(port,h,RDM_NR_FORMAT_ERROR);
  v51_op_t kind=h->pid==V51_PACK_SUB_PID?V51_OP_PACK_SUB:V51_OP_PACK_INDEX;
  v51_packed_ctx_t c={.port=port,.d=d,.s=s,.h=h,.lease=lease,
      .sensor_count=kind==V51_OP_PACK_INDEX?rdm_v51_packed_sensor_count_locked(d,h->sub_device):0,
      .answerless=rdm_uid_is_broadcast(&h->dest_uid)};
  const uint16_t sub_count=d->device.tail?d->device.tail->num:0;
  if(h->cc==RDM_CC_SET_COMMAND){
    s->plan.valid=false;
    const v51_batch_ops_t ops={&c,v51_native_pack_supports,v51_native_pack_begin,
      v51_native_pack_stage,v51_native_pack_ready,v51_native_pack_commit,v51_native_pack_abort};
    const v51_r_result_t r=v51_packed_set(kind,h->sub_device,sub_count,raw,h->pdl,&ops);
    if(r.status==V51_R_ACK)return c.packet_size;
    if(r.status==V51_R_DROP||c.expired)return SIZE_MAX;
    return rdm_write_nack_reason(port,h,(rdm_nr_t)r.reason);
  }
  (void)def;
  const size_t expected=kind==V51_OP_PACK_SUB?8:6;
  if(h->pdl!=expected)return rdm_write_nack_reason(port,h,RDM_NR_FORMAT_ERROR);
  c.first=v51_pack_word(raw+(kind==V51_OP_PACK_SUB?4:2));
  size_t cursor=d->rdm.supported.next;
  if(cursor&&(s->key_len!=h->pdl||memcmp(s->key,raw,h->pdl)))cursor=d->rdm.supported.next=0;
  if(cursor&&(!s->plan.valid||s->registration_generation!=d->device.registration_generation))return SIZE_MAX;
  const v51_get_ops_t ops={&c,v51_native_pack_supports,v51_native_pack_next,v51_native_pack_read};
  if(!cursor){
    s->captured=0;c.capture=true;
    const size_t cap=kind==V51_OP_PACK_SUB?s->sub_cap:s->index_cap;
    const v51_r_result_t r=v51_packed_plan(kind,h->sub_device,sub_count,raw,h->pdl,
        d->device.registration_generation,s->entries,cap,&ops,&s->plan);
    c.capture=false;
    if(c.expired||!dmx_rdm_request_is_recent(lease)){s->plan.valid=false;return SIZE_MAX;}
    if(r.status!=V51_R_ACK)return rdm_write_nack_reason(port,h,(rdm_nr_t)r.reason);
    memcpy(s->key,raw,h->pdl);s->key_len=h->pdl;
    s->registration_generation=d->device.registration_generation;
  }
  size_t n,next;bool final;
  if(!dmx_rdm_request_is_recent(lease))return SIZE_MAX;
  if(!v51_packed_emit(&s->plan,s->registration_generation,cursor,&ops,raw,&n,&next,&final))return SIZE_MAX;
  const size_t written=final?rdm_write_ack(port,h,"b",raw,n):rdm_write_ack_overflow(port,h,"b",raw,n);
  if(written!=n+26)return SIZE_MAX;
  d->rdm.supported.staged_next=final?0:next;
  d->rdm.supported.staged_limit=0;d->rdm.supported.staged=true;return written;
}
static const rdm_parameter_definition_t v51_pack_sub_def={
  .pid_cc=RDM_CC_GET_SET,.ds=RDM_DS_NOT_DEFINED,
  .get={.handler=v51_native_packed_handler,.request.format="b",.response.format="b"},
  .set={.handler=v51_native_packed_handler,.request.format="b"},.pdl_size=228};
static const rdm_parameter_definition_t v51_pack_index_def={
  .pid_cc=RDM_CC_GET_SET,.ds=RDM_DS_NOT_DEFINED,
  .get={.handler=v51_native_packed_handler,.request.format="b",.response.format="b"},
  .set={.handler=v51_native_packed_handler,.request.format="b"},.pdl_size=228};
static bool v51_packed_add(dmx_port_t port,dmx_driver_t *d,rdm_sub_device_t sd,
    rdm_pid_t pid,const rdm_parameter_definition_t *def,size_t bytes){
  if(!dmx_device_find(d,sd))return false;
  const dmx_parameter_t *p=dmx_entry_locked(dmx_device_find(d,sd),pid);
  if(p)return p->definition==def&&p->size==bytes;
  if(sd&&!rdm_v51_reserve_sub_pid_locked(d,pid))return false;
  if(!dmx_parameter_add(port,sd,pid,bytes?DMX_PARAMETER_TYPE_DYNAMIC:DMX_PARAMETER_TYPE_NULL,NULL,bytes))return false;
  bool ok=rdm_definition_set(port,sd,pid,def);
  if(!ok&&!sd)dmx_parameter_discard_last_root_locked(d,pid);
  return ok;
}
static bool v51_register_packed_mode(dmx_port_t port,size_t sub,size_t index,bool indexed_sub){
  DMX_DRIVER_GUARD_OR_RETURN(port,false);dmx_driver_t *d=_dmx_driver_guard.driver;
  if((!sub&&!index)||(indexed_sub&&!sub)||sub>RDM_SUB_DEVICE_MAX||index>255||!xSemaphoreTakeRecursive(d->mux,portMAX_DELAY))return false;
  bool ok=false;
  if(d->device.preparing_set_all)goto done;
  const bool root_index=index&&rdm_v51_packed_sensor_count_locked(d,0);
  v51_native_packed_t *existing=v51_packed_owner(d);
  if(existing){
    ok=existing->sub_cap==sub&&existing->index_cap==index&&existing->indexed_sub==indexed_sub&&
       (!sub||!root_index||v51_packed_add(port,d,0,V51_PACK_INDEX_PID,&v51_pack_index_def,0));
    goto done;
  }
  bool sub_sensor=false;
  bool sub_address=sub&&rdm_v51_address_supported_locked(d,0,false);
  if(indexed_sub){
    /* Configuration only, no scan on the request hot path. */
    const uint16_t last=d->device.tail?d->device.tail->num:0;
    for(uint32_t sd=0;sd<=last;sd++){
      if(!sub_sensor&&rdm_v51_packed_sensor_count_locked(d,(uint16_t)sd))sub_sensor=true;
      if(!sub_address&&rdm_v51_address_supported_locked(d,(uint16_t)sd,false))sub_address=true;
      if(sub_sensor&&sub_address)break;
    }
    if(!sub_sensor)goto done;
  }
  if((sub&&!sub_sensor&&!sub_address)||(!sub&&!root_index))goto done;
  const size_t cap=sub>index?sub:index;
  const size_t sub_bytes=sub*(indexed_sub?9u:2u);
  const size_t snap=sub_bytes>index*9?sub_bytes:index*9;
  const size_t bytes=sizeof(v51_native_packed_t)+cap*sizeof(v51_pack_entry_t)+snap;
  const rdm_pid_t owner_pid=sub?V51_PACK_SUB_PID:V51_PACK_INDEX_PID;
  if(!v51_packed_add(port,d,0,owner_pid,sub?&v51_pack_sub_def:&v51_pack_index_def,bytes))goto done;
  v51_native_packed_t *s=v51_packed_owner(d);
  if(!s)goto done;
  s->sub_cap=sub;s->index_cap=index;s->capacity=cap;s->snapshot_bytes=snap;s->indexed_sub=indexed_sub;s->address_sub=sub_address;
  ok=!sub||!root_index||v51_packed_add(port,d,0,V51_PACK_INDEX_PID,&v51_pack_index_def,0);
done:
  xSemaphoreGiveRecursive(d->mux);return ok;
}
bool rdm_v51_register_packed(dmx_port_t port,size_t sub,size_t index){
  return v51_register_packed_mode(port,sub,index,false);
}
bool rdm_v51_register_packed_indexed_sub(dmx_port_t port,size_t sub,size_t index){
  return v51_register_packed_mode(port,sub,index,true);
}
bool rdm_v51_register_packed_index_subdevice(dmx_port_t port,rdm_sub_device_t sd){
  DMX_DRIVER_GUARD_OR_RETURN(port,false);dmx_driver_t *d=_dmx_driver_guard.driver;
  if(!sd||sd>=RDM_SUB_DEVICE_MAX||!xSemaphoreTakeRecursive(d->mux,portMAX_DELAY))return false;
  v51_native_packed_t *s=v51_packed_owner(d);
  bool ok=s&&s->index_cap&&!d->device.preparing_set_all&&rdm_v51_packed_sensor_count_locked(d,sd)&&
      v51_packed_add(port,d,sd,V51_PACK_INDEX_PID,&v51_pack_index_def,0);
  xSemaphoreGiveRecursive(d->mux);return ok;
}
uint16_t rdm_v51_packed_flags_locked(dmx_driver_t *d,rdm_sub_device_t sd,rdm_pid_t pid){
  if(pid!=RDM_PID_DMX_START_ADDRESS&&pid!=RDM_PID_SENSOR_VALUE&&pid!=RDM_PID_RECORD_SENSORS)return 0;
  const v51_native_packed_t *s=v51_packed_owner(d);if(!s)return 0;
  uint16_t bits=0;
  if(s->sub_cap&&s->address_sub&&pid==RDM_PID_DMX_START_ADDRESS&&
      v51_packed_registered(d,0,V51_PACK_SUB_PID,&v51_pack_sub_def)){
    if(rdm_v51_address_supported_locked(d,sd,false))bits|=4;
    if(rdm_v51_address_supported_locked(d,sd,true))bits|=8;
  }
  if(s->indexed_sub&&s->sub_cap&&v51_packed_registered(d,0,V51_PACK_SUB_PID,&v51_pack_sub_def)){
    if(pid==RDM_PID_SENSOR_VALUE&&rdm_v51_packed_sensor_count_locked(d,sd))bits|=4;
    if(rdm_v51_packed_sensor_write_supported_locked(d,sd,pid))bits|=8;
  }
  if(s->index_cap&&v51_packed_registered(d,sd,V51_PACK_INDEX_PID,&v51_pack_index_def)){
    if(pid==RDM_PID_SENSOR_VALUE&&rdm_v51_packed_sensor_count_locked(d,sd))bits|=16;
    if(rdm_v51_packed_sensor_write_supported_locked(d,sd,pid))bits|=32;
  }
  return bits;
}
