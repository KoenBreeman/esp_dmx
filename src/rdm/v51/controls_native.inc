#include "rdm/v51/rdm_v51_wire.h"
#include "rdm/v51/native_controls.h"
#include "rdm/include/uid.h"
#include "rdm/responder/include/queue_status.h"
#include "rdm/responder/include/queue_internal.h"

#define V51_FACTORY 0x0090u
#define V51_BLOCK 0x0140u
#define V51_IDENTIFY_TIMEOUT 0x1050u
static const rdm_parameter_definition_t v51_factory_def,v51_identify_timeout_def,v51_block_def;

static bool v51_control_current(dmx_port_t port,dmx_driver_t *d,const dmx_rx_lease_t *lease) {
  if (!lease) return false;
  taskENTER_CRITICAL(DMX_SPINLOCK(port));
  bool current=dmx_rdm_request_is_current_locked(d,lease);
  taskEXIT_CRITICAL(DMX_SPINLOCK(port));
  return current && dmx_rdm_request_is_recent(lease);
}
static const rdm_parameter_definition_t *v51_control_def(rdm_pid_t pid) {
  return pid==V51_FACTORY ? &v51_factory_def : pid==V51_IDENTIFY_TIMEOUT ? &v51_identify_timeout_def : NULL;
}
static const v51_control_ops_t *v51_control_entry(dmx_device_t *dev,rdm_pid_t pid) {
  const dmx_parameter_t *p=dmx_entry_locked(dev,pid);
  if (!p || !v51_control_def(pid) || p->definition!=v51_control_def(pid) || p->callback ||
      !p->data || p->type!=DMX_PARAMETER_TYPE_DYNAMIC || p->size!=sizeof(v51_control_ops_t))
    return NULL;
  return p->data;
}
static bool v51_control_same(const v51_control_ops_t *a,const v51_control_ops_t *b) {
  return a && b && a->ctx==b->ctx && a->read==b->read && a->apply==b->apply && a->all==b->all;
}
static bool v51_timeout_blocked(dmx_driver_t *d, uint16_t sd) {
  if (!d->rdm.identify) return false;
  const v51_identify_ops_t *ops = d->rdm.identify->operations;
  for (size_t i = 0; i < ops->capacity; ++i) {
    const v51_identify_op_t *op = &ops->slots[i];
    if (op->state != V51_IDENTIFY_OP_FREE &&
        (sd == RDM_SUB_DEVICE_ALL ? op->identity.sub_device != 0 : op->identity.sub_device == sd))
      return true;
  }
  return false;
}
static size_t v51_control_set(dmx_port_t port,dmx_driver_t *d,const rdm_header_t *h,
                             const dmx_rx_lease_t *lease,bool answerless,bool all) {
  if (d->device.preparing_set_all) return rdm_write_nack_reason(port,h,RDM_NR_HARDWARE_FAULT);
  uint8_t bytes[2];
  uint16_t value=0;
  if (h->cc!=RDM_CC_SET_COMMAND || h->pdl!=(h->pid==V51_FACTORY ? 0u : 2u) ||
      (h->pdl && rdm_read_pd_with_lease(port,lease,"b",bytes,2)!=2))
    return rdm_write_nack_reason(port,h,RDM_NR_FORMAT_ERROR);
  if (h->pdl) value=(uint16_t)((uint16_t)bytes[0]<<8|bytes[1]);
  dmx_device_t *dev=all ? d->device.root.next : dmx_device_find(d,h->sub_device);
  if (!dev) return rdm_write_nack_reason(port,h,RDM_NR_SUB_DEVICE_OUT_OF_RANGE);
  if (h->pid == V51_IDENTIFY_TIMEOUT) {
    if (d->rdm.identify_quiesced && (all ||
        rdm_v51_identify_owned_locked(dmx_entry_locked(dev,RDM_PID_IDENTIFY_DEVICE))))
      return rdm_write_nack_reason(port,h,all ? RDM_NR_ALL_CALL_SET_FAIL : RDM_NR_HARDWARE_FAULT);
    if (v51_timeout_blocked(d,h->sub_device))
      return rdm_write_nack_reason(port,h,all ? RDM_NR_ALL_CALL_SET_FAIL : RDM_NR_BUFFER_FULL);
  }
  const v51_control_ops_t *owner=v51_control_entry(dev,h->pid);
  if (!owner || (all && !owner->all))
    return rdm_write_nack_reason(port,h,all ? RDM_NR_ALL_CALL_SET_FAIL : RDM_NR_HARDWARE_FAULT);
  if (!answerless && !v51_control_current(port,d,lease)) return SIZE_MAX;
  uint64_t revision=0;
  bool first=true,ok=true;
  d->device.preparing_set_all=true;
  for (dmx_device_t *p=dev;p;p=all ? p->next : NULL) {
    const v51_control_ops_t *ops=v51_control_entry(p,h->pid);
    uint16_t observed;
    uint64_t rev;
    if (!v51_control_same(owner,ops) || !ops->read(ops->ctx,p->num,&observed,&rev) ||
        (h->pid==V51_FACTORY && observed>1) || (!first && rev!=revision)) {ok=false;break;}
    revision=rev;first=false;
  }
  d->device.preparing_set_all=false;
  if (!ok) return rdm_write_nack_reason(port,h,all ? RDM_NR_ALL_CALL_SET_FAIL : RDM_NR_HARDWARE_FAULT);
  if (!answerless && (rdm_write_ack(port,h,NULL,NULL,0)!=26 || !v51_control_current(port,d,lease)))
    return SIZE_MAX;
  d->device.preparing_set_all=true;
  ok=owner->apply(owner->ctx,h->sub_device,value,revision);
  d->device.preparing_set_all=false;
  if (!ok) return rdm_write_nack_reason(port,h,all ? RDM_NR_ALL_CALL_SET_FAIL : RDM_NR_HARDWARE_FAULT);
  ++d->device.value_generation;
  return answerless ? 0 : 26;
}
static size_t v51_control_handler(dmx_port_t port,const rdm_parameter_definition_t *def,
                                  const rdm_header_t *h,const dmx_rx_lease_t *lease) {
  dmx_driver_t *d=dmx_driver[port];
  if (h->cc==RDM_CC_SET_COMMAND)
    return v51_control_set(port,d,h,lease,rdm_uid_is_broadcast(&h->dest_uid),false);
  if (h->cc!=RDM_CC_GET_COMMAND || h->pdl)
    return rdm_write_nack_reason(port,h,RDM_NR_FORMAT_ERROR);
  const v51_control_ops_t *owner=v51_control_entry(dmx_device_find(d,h->sub_device),h->pid);
  if (!owner || def!=v51_control_def(h->pid) || d->device.preparing_set_all)
    return rdm_write_nack_reason(port,h,RDM_NR_HARDWARE_FAULT);
  uint16_t value;
  uint64_t revision;
  d->device.preparing_set_all=true;
  bool ok=owner->read(owner->ctx,h->sub_device,&value,&revision);
  d->device.preparing_set_all=false;
  if (!ok || (h->pid==V51_FACTORY && value>1))
    return rdm_write_nack_reason(port,h,RDM_NR_HARDWARE_FAULT);
  uint8_t pd[2]={(uint8_t)(value>>8),(uint8_t)value};
  return rdm_write_ack(port,h,"b",h->pid==V51_FACTORY ? pd+1 : pd,h->pid==V51_FACTORY ? 1 : 2);
}
static const rdm_parameter_definition_t v51_factory_def={
  .pid_cc=RDM_CC_GET_SET,.ds=RDM_DS_UNSIGNED_BYTE,.get={.handler=v51_control_handler,.response.format="b"},
  .set={.handler=v51_control_handler},.pdl_size=1,.max_value=1};
static const rdm_parameter_definition_t v51_identify_timeout_def={
  .pid_cc=RDM_CC_GET_SET,.ds=RDM_DS_UNSIGNED_WORD,.get={.handler=v51_control_handler,.response.format="b"},
  .set={.handler=v51_control_handler,.request.format="b"},.pdl_size=2,.max_value=UINT16_MAX};
bool rdm_v51_control_all_enabled_locked(dmx_driver_t *d,rdm_pid_t pid) {
  if (!v51_control_def(pid)) return false;
  for (dmx_device_t *dev=d->device.root.next;dev;dev=dev->next)
    if (v51_control_entry(dev,pid)) return true;
  return false;
}
size_t rdm_v51_control_all_locked(dmx_port_t port,dmx_driver_t *d,const rdm_header_t *h,
                                 const dmx_rx_lease_t *lease,bool answerless) {
  if (h->sub_device!=RDM_SUB_DEVICE_ALL || !v51_control_def(h->pid))
    return rdm_write_nack_reason(port,h,RDM_NR_SUB_DEVICE_OUT_OF_RANGE);
  return v51_control_set(port,d,h,lease,answerless,true);
}
static bool v51_control_register(dmx_port_t port,rdm_sub_device_t sd,rdm_pid_t pid,const v51_control_ops_t *ops) {
  DMX_DRIVER_GUARD_OR_RETURN(port,false);
  dmx_driver_t *d=_dmx_driver_guard.driver;
  if (!ops || !ops->read || !ops->apply || sd>512 || sd>=RDM_SUB_DEVICE_MAX ||
      !xSemaphoreTakeRecursive(d->mux,portMAX_DELAY)) return false;
  bool ok=false;
  dmx_device_t *dev=dmx_device_find(d,sd);
  if (!dev || d->device.preparing_set_all || (pid==V51_IDENTIFY_TIMEOUT &&
      (!d->rdm.queue || !dmx_entry_locked(dev,RDM_PID_IDENTIFY_DEVICE)))) goto done;
  const dmx_parameter_t *p=dmx_entry_locked(dev,pid);
  if (p) {ok=v51_control_same(v51_control_entry(dev,pid),ops);goto done;}
  uint16_t value;
  uint64_t revision;
  d->device.preparing_set_all=true;
  bool valid=ops->read(ops->ctx,sd,&value,&revision) && (pid!=V51_FACTORY || value<=1);
  d->device.preparing_set_all=false;
  if (!valid) goto done;
  v51_control_ops_t copy=*ops;
  if (!dmx_parameter_add(port,sd,pid,DMX_PARAMETER_TYPE_DYNAMIC,&copy,sizeof(copy))) goto done;
  ok=rdm_definition_set(port,sd,pid,v51_control_def(pid));
  if (!ok) dmx_parameter_discard_provider_tail_locked(d,dev,pid);
done:
  xSemaphoreGiveRecursive(d->mux);
  return ok;
}
bool rdm_v51_register_factory_defaults(dmx_port_t port,rdm_sub_device_t sd,const v51_control_ops_t *ops) {
  return v51_control_register(port,sd,V51_FACTORY,ops);
}
bool rdm_v51_register_identify_timeout(dmx_port_t port,rdm_sub_device_t sd,const v51_control_ops_t *ops) {
  return v51_control_register(port,sd,V51_IDENTIFY_TIMEOUT,ops);
}

static bool v51_block_snapshot(dmx_driver_t *d,const v51_block_ops_t *owner,uint16_t *total,
                               uint16_t *base,uint64_t *revision) {
  const v51_block_member_t *members=NULL;
  size_t count=0;
  if (!owner->snapshot(owner->ctx,&members,&count,revision) || !v51_block_summary(members,count,total,base))
    return false;
  size_t i=0;
  for (dmx_device_t *dev=d->device.root.next;dev;dev=dev->next,++i)
    if (i>=count || members[i].sd!=dev->num) return false;
  return i==count;
}
static size_t v51_block_handler(dmx_port_t port,const rdm_parameter_definition_t *def,
                               const rdm_header_t *h,const dmx_rx_lease_t *lease) {
  dmx_driver_t *d=dmx_driver[port];
  if (h->sub_device) return rdm_write_nack_reason(port,h,RDM_NR_SUB_DEVICE_OUT_OF_RANGE);
  bool set=h->cc==RDM_CC_SET_COMMAND;
  if ((!set && h->cc!=RDM_CC_GET_COMMAND) || h->pdl!=(set ? 2 : 0))
    return rdm_write_nack_reason(port,h,RDM_NR_FORMAT_ERROR);
  const dmx_parameter_t *p=dmx_entry_locked(&d->device.root,V51_BLOCK);
  if (!p || p->definition!=def || def!=&v51_block_def || !p->data || p->callback ||
      p->size!=sizeof(v51_block_ops_t) || p->type!=DMX_PARAMETER_TYPE_DYNAMIC || d->device.preparing_set_all)
    return rdm_write_nack_reason(port,h,RDM_NR_HARDWARE_FAULT);
  const v51_block_ops_t *owner=p->data;
  bool answerless=rdm_uid_is_broadcast(&h->dest_uid);
  if (!answerless && !v51_control_current(port,d,lease)) return SIZE_MAX;
  uint16_t total,base;
  uint64_t revision;
  d->device.preparing_set_all=true;
  bool ok=v51_block_snapshot(d,owner,&total,&base,&revision);
  d->device.preparing_set_all=false;
  if (!ok) return rdm_write_nack_reason(port,h,RDM_NR_HARDWARE_FAULT);
  uint8_t pd[4]={(uint8_t)(total>>8),(uint8_t)total,(uint8_t)(base>>8),(uint8_t)base};
  if (!set) return rdm_write_ack(port,h,"b",pd,4);
  if (rdm_read_pd_with_lease(port,lease,"b",pd,2)!=2)
    return rdm_write_nack_reason(port,h,RDM_NR_FORMAT_ERROR);
  base=(uint16_t)((uint16_t)pd[0]<<8|pd[1]);
  if (!rdm_v51_block_fits(base, total))
    return rdm_write_nack_reason(port,h,RDM_NR_DATA_OUT_OF_RANGE);
  if (!answerless && (rdm_write_ack(port,h,NULL,NULL,0)!=26 || !v51_control_current(port,d,lease)))
    return SIZE_MAX;
  d->device.preparing_set_all=true;
  ok=owner->apply(owner->ctx,base,revision);
  d->device.preparing_set_all=false;
  if (!ok) return rdm_write_nack_reason(port,h,RDM_NR_HARDWARE_FAULT);
  ++d->device.value_generation;
  return answerless ? 0 : 26;
}
static const rdm_parameter_definition_t v51_block_def={
  .pid_cc=RDM_CC_GET_SET,.ds=RDM_DS_NOT_DEFINED,.get={.handler=v51_block_handler,.response.format="b"},
  .set={.handler=v51_block_handler,.request.format="b"},.pdl_size=4};
bool rdm_v51_register_block_address(dmx_port_t port,const v51_block_ops_t *ops) {
  DMX_DRIVER_GUARD_OR_RETURN(port,false);
  dmx_driver_t *d=_dmx_driver_guard.driver;
  if (!ops || !ops->snapshot || !ops->apply || !xSemaphoreTakeRecursive(d->mux,portMAX_DELAY)) return false;
  bool ok=false;
  if (d->device.preparing_set_all) goto done;
  const dmx_parameter_t *p=dmx_entry_locked(&d->device.root,V51_BLOCK);
  if (p) {
    if (p->definition==&v51_block_def && !p->callback && p->data &&
        p->type==DMX_PARAMETER_TYPE_DYNAMIC && p->size==sizeof(*ops)) {
      const v51_block_ops_t *old=p->data;
      ok=old->ctx==ops->ctx && old->snapshot==ops->snapshot && old->apply==ops->apply;
    }
    goto done;
  }
  uint16_t total,base;
  uint64_t revision;
  d->device.preparing_set_all=true;
  bool valid=v51_block_snapshot(d,ops,&total,&base,&revision);
  d->device.preparing_set_all=false;
  if (!valid) goto done;
  v51_block_ops_t copy=*ops;
  if (!dmx_parameter_add(port,0,V51_BLOCK,DMX_PARAMETER_TYPE_DYNAMIC,&copy,sizeof(copy))) goto done;
  ok=rdm_definition_set(port,0,V51_BLOCK,&v51_block_def);
  if (!ok) dmx_parameter_discard_provider_tail_locked(d,&d->device.root,V51_BLOCK);
done:
  xSemaphoreGiveRecursive(d->mux);
  return ok;
}

static bool v51_native_block_snapshot(void *ctx,const v51_block_member_t **out,size_t *count,uint64_t *revision) {
  v51_native_block_owner_t *owner=ctx;
  dmx_driver_t *d=dmx_driver[owner->port];
  size_t n=0;
  for (dmx_device_t *dev=d->device.root.next;dev;dev=dev->next) {
    if (n>=owner->capacity) return false;
    v51_block_member_t *m=&owner->members[n++];
    m->sd=dev->num;
    if (!rdm_v51_native_block_entry_locked(owner->port,dev->num,&m->footprint,&m->address)) return false;
  }
  if (!n) return false;
  *out=owner->members;*count=n;*revision=d->device.value_generation;
  owner->registration_epoch=d->device.registration_generation;
  return true;
}
static bool v51_native_block_apply(void *ctx,uint16_t base,uint64_t expected) {
  v51_native_block_owner_t *owner=ctx;
  dmx_driver_t *d=dmx_driver[owner->port];
  if (expected!=d->device.value_generation || owner->registration_epoch!=d->device.registration_generation)
    return false;
  size_t n;uint64_t revision;
  const v51_block_member_t *members;
  uint16_t total,old;
  if (!v51_native_block_snapshot(ctx,&members,&n,&revision) || revision!=expected ||
      !v51_block_summary(members,n,&total,&old) || !base || (uint32_t)base+total-1>512) return false;
  /* All entries and footprints checked under the existing mux. No allocation,
   * callbacks or flash during publication. Task readers take this same mux.
   * Each short spin section uses the existing NVS staging helper. */
  for (size_t i=0;i<n;++i) {
    dmx_parameter_t *p=dmx_entry_locked(dmx_device_find(d,members[i].sd),RDM_PID_DMX_START_ADDRESS);
    rdm_commit_owned_locked(owner->port,d,p,&base,sizeof(base));
    base=(uint16_t)(base+members[i].footprint);
  }
  return true;
}
bool rdm_v51_register_native_block_address(v51_native_block_owner_t *owner) {
  if (!owner || !owner->members || !owner->capacity || owner->capacity>512) return false;
  v51_block_ops_t ops={.ctx=owner,.snapshot=v51_native_block_snapshot,.apply=v51_native_block_apply};
  return rdm_v51_register_block_address(owner->port,&ops);
}

static bool v51_native_bank_read(void *ctx,uint16_t sd,uint16_t *value,uint64_t *revision) {
  v51_identify_bank_owner_t *owner=ctx;
  return v51_identify_bank_read(owner->bank,sd,value,revision);
}
static bool v51_native_bank_apply(void *ctx,uint16_t sd,uint16_t value,uint64_t expected) {
  v51_identify_bank_owner_t *owner=ctx;
  uint64_t now;
  return owner->clock(owner->clock_ctx,&now) &&
      v51_identify_bank_timeout(owner->bank,sd,value,expected,now);
}
bool rdm_v51_register_identify_bank(dmx_port_t port,rdm_sub_device_t sd,v51_identify_bank_owner_t *owner) {
  DMX_DRIVER_GUARD_OR_RETURN(port,false);
  dmx_driver_t *d=_dmx_driver_guard.driver;
  if (!owner || !owner->bank || !owner->bank->members || !owner->clock ||
      !xSemaphoreTakeRecursive(d->mux,portMAX_DELAY)) return false;
  bool ok=false,all=true;
  if (d->device.preparing_set_all) goto done;
  for (size_t i=0;i<owner->bank->count;++i) {
    dmx_device_t *dev=dmx_device_find(d,owner->bank->members[i].sd);
    if (!dev || !dmx_entry_locked(dev,RDM_PID_IDENTIFY_DEVICE)) goto done;
  }
  for (dmx_device_t *dev=d->device.root.next;dev;dev=dev->next) {
    uint16_t value;uint64_t revision;
    if (!v51_identify_bank_read(owner->bank,dev->num,&value,&revision)) {all=false;break;}
  }
  v51_control_ops_t ops={.ctx=owner,.read=v51_native_bank_read,.apply=v51_native_bank_apply,.all=all};
  ok=rdm_v51_register_identify_timeout(port,sd,&ops);
done:
  xSemaphoreGiveRecursive(d->mux);
  return ok;
}

typedef struct {
  dmx_port_t port;
  v51_identify_member_action_t off;
  void *ctx;
} v51_native_identify_context_t;
static bool v51_native_identify_off(void *ctx,uint16_t sd) {
  v51_native_identify_context_t *c=ctx;
  return c->off(c->ctx,sd);
}
static bool v51_push_identify_off(dmx_port_t port,uint16_t sd) {
  const uint8_t state=0;
  return rdm_queue_push_response(port,RDM_PID_IDENTIFY_DEVICE,sd,RDM_CC_GET_COMMAND_RESPONSE,
                                 RDM_RESPONSE_TYPE_ACK,0,&state,1);
}
static bool v51_native_identify_event(void *ctx,uint16_t sd) {
  v51_native_identify_context_t *c=ctx;
  return v51_push_identify_off(c->port,sd);
}
bool rdm_v51_identify_retry_off(dmx_port_t port,uint16_t sd,v51_identify_t *timer) {
  if (!timer || timer->active) return false;
  if (!timer->off_event_pending) return true;
  if (!v51_push_identify_off(port,sd)) return false;
  timer->off_event_pending=false;
  return true;
}
bool rdm_v51_identify_service_task(dmx_port_t port,v51_identify_bank_t *bank,uint64_t now,
                                  v51_identify_member_action_t off,void *ctx) {
  DMX_DRIVER_GUARD_OR_RETURN(port,false);
  dmx_driver_t *d=_dmx_driver_guard.driver;
  if (!bank || !bank->members || !off || !xSemaphoreTakeRecursive(d->mux,portMAX_DELAY)) return false;
  bool ok=false;
  if (!d->device.preparing_set_all && d->rdm.queue &&
      (!d->rdm.identify || d->rdm.identify->bank != bank)) {
    /* Validate live entries before any physical action. Application must not
     * reconfigure/delete the port or bank during its serialized owner tick. */
    ok=true;
    for (size_t i=0;i<bank->count;++i) {
      dmx_device_t *dev=dmx_device_find(d,bank->members[i].sd);
      const v51_control_ops_t *ops=v51_control_entry(dev,V51_IDENTIFY_TIMEOUT);
      if (!dev || !ops || ops->read!=v51_native_bank_read || ops->apply!=v51_native_bank_apply ||
          !ops->ctx || ((v51_identify_bank_owner_t *)ops->ctx)->bank!=bank ||
          !dmx_entry_locked(dev,RDM_PID_IDENTIFY_DEVICE)) {ok=false;break;}
    }
    if (ok) {
      v51_native_identify_context_t context={port,off,ctx};
      ok=v51_identify_bank_service(bank,now,v51_native_identify_off,v51_native_identify_event,&context);
    }
  }
  xSemaphoreGiveRecursive(d->mux);
  return ok;
}

static const rdm_parameter_definition_t v51_bound_identify_def;
// Port generation survives driver deletion, like deferred response tokens.
static uint64_t v51_identify_generation[DMX_NUM_MAX];

bool rdm_v51_identify_owned_locked(const dmx_parameter_t *entry) {
  return entry && entry->definition == &v51_bound_identify_def;
}

static dmx_parameter_t *v51_identify_entry(dmx_driver_t *d, uint16_t sd) {
  return dmx_entry_locked(dmx_device_find(d, sd), RDM_PID_IDENTIFY_DEVICE);
}

static v51_identify_member_t *v51_identify_member(v51_identify_bank_t *bank, uint16_t sd) {
  for (size_t i = 0; i < bank->count; ++i)
    if (bank->members[i].sd == sd) return &bank->members[i];
  return NULL;
}

static bool v51_identify_storage(const dmx_parameter_t *entry) {
  return entry && entry->data && entry->size == 1 &&
      (entry->type == DMX_PARAMETER_TYPE_DYNAMIC ||
       entry->type == DMX_PARAMETER_TYPE_NON_VOLATILE ||
       entry->type == DMX_PARAMETER_TYPE_NON_VOLATILE_STAGED);
}

bool rdm_v51_identify_bind(dmx_port_t port, v51_identify_binding_t *binding) {
  DMX_DRIVER_GUARD_OR_RETURN(port, false);
  dmx_driver_t *d = _dmx_driver_guard.driver;
  if (!binding || !binding->operations || !binding->bank ||
      !binding->bank->members || !binding->bank->count ||
      !binding->response_delay_ms || binding->response_delay_ms > 6553500u ||
      !xSemaphoreTakeRecursive(d->mux, portMAX_DELAY)) return false;
  bool ok = false;
  v51_identify_ops_t *ops = binding->operations;
  if (d->rdm.identify || !d->rdm.queue || d->device.preparing_set_all ||
      !ops->slots || !ops->accepting || !ops->generation || ops->last_id ||
      v51_identify_generation[port] == UINT64_MAX || d->rdm.queue->busy ||
      d->rdm.queue->active_request || d->rdm.queue->provisional) goto done;
  for (size_t i = 0; i < ops->capacity; ++i)
    if (ops->slots[i].state != V51_IDENTIFY_OP_FREE) goto done;
  for (size_t i = 0; i < binding->bank->count; ++i) {
    const v51_identify_member_t *member = &binding->bank->members[i];
    if (member->sd > V51_CONTROL_MAX_SD ||
        (i && binding->bank->members[i - 1].sd >= member->sd)) goto done;
    const dmx_parameter_t *entry = v51_identify_entry(d, member->sd);
    if (!v51_identify_storage(entry) || !entry->definition ||
        entry->definition->get.handler != rdm_simple_response_handler ||
        entry->definition->set.handler != rdm_simple_response_handler ||
        dmx_entry_locked(dmx_device_find(d, member->sd), V51_IDENTIFY_TIMEOUT) ||
        *(const uint8_t *)entry->data != (uint8_t)member->timer.active) goto done;
  }
  for (size_t i = 0; i < binding->bank->count; ++i) {
    dmx_parameter_t *entry = v51_identify_entry(d, binding->bank->members[i].sd);
    entry->definition = &v51_bound_identify_def;
    entry->callback = NULL;
    entry->context = NULL;
  }
  ops->generation = ++v51_identify_generation[port];
  d->rdm.identify = binding;
  d->rdm.supported.next = 0;
  d->rdm.supported.staged = false;
  ok = true;
done:
  xSemaphoreGiveRecursive(d->mux);
  return ok;
}

static bool v51_identify_reopen(dmx_port_t port, v51_identify_ops_t *ops) {
  if (ops->accepting) return true;
  if (!v51_identify_ops_reopen(ops)) return false;
  v51_identify_generation[port] = ops->generation;
  return true;
}

static void v51_identify_cancel_unstarted(v51_identify_ops_t *ops, v51_identify_op_t *op) {
  const v51_identify_op_id_t id = op->identity;
  if (v51_identify_op_cancel(ops, id)) (void)v51_identify_op_release(ops, id);
}

void rdm_v51_identify_timer_finished_locked(dmx_driver_t *d, uint64_t token, bool sent) {
  if (!d->rdm.identify || !token || sent) return;
  v51_identify_ops_t *ops = d->rdm.identify->operations;
  for (size_t i = 0; i < ops->capacity; ++i) {
    v51_identify_op_t *op = &ops->slots[i];
    if (op->state == V51_IDENTIFY_OP_RESERVED && op->response_token == token)
      v51_identify_cancel_unstarted(ops, op);
  }
}

void rdm_v51_identify_reset_locked(dmx_driver_t *d) {
  if (!d->rdm.identify) return;
  v51_identify_ops_t *ops = d->rdm.identify->operations;
  v51_identify_ops_close(ops);
  for (size_t i = 0; i < ops->capacity; ++i)
    if (ops->slots[i].state == V51_IDENTIFY_OP_CANCELLED ||
        (ops->slots[i].kind == V51_IDENTIFY_OP_EXPIRY &&
         ops->slots[i].state == V51_IDENTIFY_OP_REJECTED))
      (void)v51_identify_op_release(ops, ops->slots[i].identity);
}

void rdm_v51_identify_removed_locked(dmx_driver_t *d, uint16_t sd) {
  if (!d->rdm.identify) return;
  v51_identify_ops_t *ops = d->rdm.identify->operations;
  for (size_t i = 0; i < ops->capacity; ++i) {
    v51_identify_op_t *op = &ops->slots[i];
    if (op->state == V51_IDENTIFY_OP_FREE || op->identity.sub_device != sd) continue;
    if (op->state == V51_IDENTIFY_OP_RUNNING)
      (void)v51_identify_op_cancel(ops, op->identity);
    else if (op->state == V51_IDENTIFY_OP_RESERVED || op->state == V51_IDENTIFY_OP_READY)
      v51_identify_cancel_unstarted(ops, op);
    else if (op->kind == V51_IDENTIFY_OP_EXPIRY && op->state == V51_IDENTIFY_OP_REJECTED)
      (void)v51_identify_op_release(ops, op->identity);
  }
}

static size_t v51_identify_admit_locked(dmx_port_t port, dmx_driver_t *d,
    const rdm_header_t *h, const dmx_rx_lease_t *lease, bool answerless, bool all) {
  uint8_t value;
  if (h->cc != RDM_CC_SET_COMMAND || h->pdl != 1 ||
      rdm_read_pd_with_lease(port, lease, "b", &value, 1) != 1)
    return rdm_write_nack_reason(port, h, RDM_NR_FORMAT_ERROR);
  if (value > 1) return rdm_write_nack_reason(port, h, RDM_NR_DATA_OUT_OF_RANGE);
  v51_identify_binding_t *binding = d->rdm.identify;
  /* E1.20 9.2.2 prohibits acting on a subset even for broadcast.
   * Independent application actions have no atomic multi-target commit. */
  if (all && (!d->device.root.next || d->device.root.next->next))
    return rdm_write_nack_reason(port, h, RDM_NR_ALL_CALL_SET_FAIL);
  if (!binding || !d->is_enabled || d->rdm.identify_quiesced || d->device.preparing_set_all)
    return rdm_write_nack_reason(port, h, RDM_NR_HARDWARE_FAULT);
  if (!answerless && !v51_control_current(port, d, lease)) return SIZE_MAX;
  v51_identify_ops_t *ops = binding->operations;
  if (!v51_identify_reopen(port,ops))
    return rdm_write_nack_reason(port, h, RDM_NR_HARDWARE_FAULT);
  const uint64_t before = ops->last_id;
  dmx_device_t *dev = all ? d->device.root.next : dmx_device_find(d, h->sub_device);
  v51_identify_op_id_t id;
  const rdm_nr_t reason = all ? RDM_NR_ALL_CALL_SET_FAIL : RDM_NR_BUFFER_FULL;
  if (!dev) goto failed;
  for (; dev; dev = all ? dev->next : NULL) {
    const dmx_parameter_t *entry = dmx_entry_locked(dev,RDM_PID_IDENTIFY_DEVICE);
    const v51_identify_member_t *member = v51_identify_member(binding->bank,dev->num);
    if (!member || !rdm_v51_identify_owned_locked(entry) || !v51_identify_storage(entry) ||
        *(const uint8_t *)entry->data != (uint8_t)member->timer.active ||
        !v51_identify_bank_can_transition(binding->bank,dev->num,value!=0,member->timer.last_us) ||
        !v51_identify_op_reserve(ops,dev->num,value!=0,
            answerless ? V51_IDENTIFY_OP_BROADCAST : V51_IDENTIFY_OP_UNICAST,&id))
      goto failed;
  }
  if (answerless) {
    // Nothing is visible to the application until the responder unlocks.
    for (size_t i = 0; i < ops->capacity; ++i)
      if (ops->slots[i].identity.id > before &&
          !v51_identify_op_arm(ops, ops->slots[i].identity, 0)) goto failed;
    return 0;
  }
  uint64_t token;
  const size_t size = rdm_defer_response(port, h, binding->response_delay_ms, &token);
  if (size) {
    d->rdm.queue->provisional->owner_sub_device = id.sub_device;
    for (size_t i = 0; i < ops->capacity; ++i)
      if (ops->slots[i].identity.id == id.id) {
        ops->slots[i].response_token = token;
        return size;
      }
  }
failed:
  for (size_t i = 0; i < ops->capacity; ++i)
    if (ops->slots[i].identity.id > before) v51_identify_cancel_unstarted(ops, &ops->slots[i]);
  return rdm_write_nack_reason(port, h, reason);
}

static size_t v51_bound_identify_set(dmx_port_t port, const rdm_parameter_definition_t *def,
    const rdm_header_t *h, const dmx_rx_lease_t *lease) {
  (void)def;
  return v51_identify_admit_locked(port, dmx_driver[port], h, lease,
                                   rdm_uid_is_broadcast(&h->dest_uid), false);
}

static const rdm_parameter_definition_t v51_bound_identify_def = {
  .pid_cc = RDM_CC_GET_SET, .ds = RDM_DS_UNSIGNED_BYTE,
  .get = {.handler = rdm_simple_response_handler, .response.format = "b$"},
  .set = {.handler = v51_bound_identify_set, .request.format = "b$"},
  .pdl_size = 1, .max_value = 1,
};

bool rdm_v51_identify_all_owned_locked(dmx_driver_t *d) {
  if (d->rdm.identify)
    for (dmx_device_t *dev = d->device.root.next; dev; dev = dev->next)
      if (rdm_v51_identify_owned_locked(dmx_entry_locked(dev, RDM_PID_IDENTIFY_DEVICE)))
        return true;
  return false;
}

size_t rdm_v51_identify_all_locked(dmx_port_t port, dmx_driver_t *d, const rdm_header_t *h,
                                   const dmx_rx_lease_t *lease, bool answerless) {
  return v51_identify_admit_locked(port, d, h, lease, answerless, true);
}

static rdm_deferred_t **v51_identify_waiting_locked(dmx_driver_t *d,
                                                      v51_identify_op_id_t id,
                                                      uint64_t token) {
  rdm_queue_t *q=d->rdm.queue;
  rdm_deferred_t **link=q ? &q->waiting : NULL;
  while (link && *link && (*link)->token!=token) link=&(*link)->next;
  if (!d->is_enabled || !link || !*link ||
      (*link)->entry.pid!=RDM_PID_IDENTIFY_DEVICE ||
      rdm_deferred_owner(*link)!=id.sub_device ||
      (*link)->entry.cc!=RDM_CC_SET_COMMAND_RESPONSE) return NULL;
  return link;
}

bool rdm_v51_identify_start(dmx_port_t port, v51_identify_ops_t *ops,
                            v51_identify_op_id_t id, uint64_t token) {
  DMX_DRIVER_GUARD_OR_RETURN(port,false);
  dmx_driver_t *d=_dmx_driver_guard.driver;
  if (!ops || !token || !xSemaphoreTakeRecursive(d->mux,portMAX_DELAY)) return false;
  bool ok=false;
  const v51_identify_op_t *op=v51_identify_op_find(ops,id);
  if (op && op->kind==V51_IDENTIFY_OP_UNICAST &&
      op->state==V51_IDENTIFY_OP_RESERVED && ops->accepting &&
      (!d->rdm.identify || (d->rdm.identify->operations==ops && op->response_token==token)) &&
      id.generation==ops->generation && v51_identify_waiting_locked(d,id,token) &&
      v51_identify_op_arm(ops,id,token)) {
    ok=v51_identify_op_start(ops,id);
    if (!ok) (void)v51_identify_op_cancel(ops,id);
  }
  xSemaphoreGiveRecursive(d->mux);
  return ok;
}

v51_identify_complete_t rdm_v51_identify_complete(
    dmx_port_t port, v51_identify_ops_t *ops, v51_identify_bank_t *bank,
    v51_identify_op_id_t id, v51_identify_result_t result, uint64_t now) {
  DMX_DRIVER_GUARD_OR_RETURN(port,V51_IDENTIFY_COMPLETE_INVALID);
  dmx_driver_t *d=_dmx_driver_guard.driver;
  if (!ops || !bank || !bank->members ||
      result<V51_IDENTIFY_RESULT_SUCCESS || result>V51_IDENTIFY_RESULT_UNCERTAIN ||
      !xSemaphoreTakeRecursive(d->mux,portMAX_DELAY))
    return V51_IDENTIFY_COMPLETE_INVALID;
  v51_identify_complete_t status=V51_IDENTIFY_COMPLETE_INVALID;
  if (d->rdm.identify && (d->rdm.identify->operations!=ops || d->rdm.identify->bank!=bank))
    goto done;
  const v51_identify_op_t *op=v51_identify_op_find(ops,id);
  if (!op || op->state!=V51_IDENTIFY_OP_RUNNING ||
      !ops->accepting || id.generation!=ops->generation ||
      ((op->kind==V51_IDENTIFY_OP_UNICAST) != (op->response_token!=0)))
    goto done;
  rdm_queue_t *q=d->rdm.queue;
  const bool unicast=op->kind==V51_IDENTIFY_OP_UNICAST;
  const bool expiry=op->kind==V51_IDENTIFY_OP_EXPIRY;
  rdm_deferred_t **link=unicast ? v51_identify_waiting_locked(d,id,op->response_token) : NULL;
  if (!d->is_enabled || (unicast && !link)) {
    if (v51_identify_op_confirm(ops,id,result)) {
      if (result==V51_IDENTIFY_RESULT_SUCCESS) {
        (void)v51_identify_op_cancel(ops,id);
        status=V51_IDENTIFY_COMPLETE_UNCERTAIN;
      } else {
        status=result==V51_IDENTIFY_RESULT_UNCERTAIN ?
            V51_IDENTIFY_COMPLETE_UNCERTAIN : V51_IDENTIFY_COMPLETE_REVOKED;
      }
    }
    goto done;
  }
  if (link && q->busy) {status=V51_IDENTIFY_COMPLETE_RETRY;goto done;}

  v51_identify_member_t *member=NULL;
  dmx_parameter_t *entry=NULL;
  v51_identify_t next={0};
  bool commit=false;
  if (result==V51_IDENTIFY_RESULT_SUCCESS) {
    member=v51_identify_member(bank,id.sub_device);
    entry=v51_identify_entry(d,id.sub_device);
    if (member && v51_identify_storage(entry) &&
        *(const uint8_t *)entry->data==(uint8_t)member->timer.active &&
        v51_identify_bank_can_transition(bank,id.sub_device,op->active,now)) {
      next=member->timer;
      commit=expiry ? v51_identify_confirm_off(&next,now,true) : v51_identify_set(&next,op->active,now);
    }
  }
  const uint8_t value=op->active ? 1 : 0;
  const uint8_t fault[]={0, link && (*link)->entry.sub_device == RDM_SUB_DEVICE_ALL ?
                            RDM_NR_ALL_CALL_SET_FAIL : RDM_NR_HARDWARE_FAULT};
  if (link && !rdm_publish_locked(q,link,
      commit ? RDM_RESPONSE_TYPE_ACK : RDM_RESPONSE_TYPE_NACK_REASON,
      commit ? NULL : fault, commit ? 0 : sizeof(fault))) {
    status=V51_IDENTIFY_COMPLETE_RETRY;
    goto done;
  }
  if (!v51_identify_op_confirm(ops,id,result)) goto done;
  if (commit) {
    member->timer=next;
    ++bank->revision;
    rdm_commit_owned_locked(port,d,entry,&value,sizeof(value));
    ++d->device.value_generation;
    if (expiry) (void)rdm_v51_identify_retry_off(port,id.sub_device,&member->timer);
  } else if (result != V51_IDENTIFY_RESULT_REJECTED) {
    if (result == V51_IDENTIFY_RESULT_SUCCESS) (void)v51_identify_op_cancel(ops,id);
    status=V51_IDENTIFY_COMPLETE_UNCERTAIN;
    goto done;
  }
  if ((expiry && result==V51_IDENTIFY_RESULT_REJECTED) || v51_identify_op_release(ops,id))
    status=V51_IDENTIFY_COMPLETE_OK;
done:
  xSemaphoreGiveRecursive(d->mux);
  return status;
}

bool rdm_v51_identify_take(dmx_port_t port, v51_identify_binding_t *binding, uint64_t now,
                           v51_identify_op_t *work) {
  DMX_DRIVER_GUARD_OR_RETURN(port, false);
  dmx_driver_t *d = _dmx_driver_guard.driver;
  if (!binding || !work || !xSemaphoreTakeRecursive(d->mux, portMAX_DELAY)) return false;
  bool ok = false;
  if (d->rdm.identify != binding || !d->is_enabled || d->rdm.identify_quiesced) goto done;
  v51_identify_ops_t *ops = binding->operations;
  for (;;) {
    v51_identify_op_t *op = NULL;
    for (size_t i = 0; i < ops->capacity; ++i) {
      v51_identify_op_t *candidate = &ops->slots[i];
      if ((candidate->state == V51_IDENTIFY_OP_RESERVED ||
           candidate->state == V51_IDENTIFY_OP_READY) &&
          (!op || candidate->identity.id < op->identity.id)) op = candidate;
    }
    if (!op) break;
    const v51_identify_op_id_t id = op->identity;
    const bool unicast = op->kind == V51_IDENTIFY_OP_UNICAST;
    if (unicast && d->rdm.queue && d->rdm.queue->busy) break;
    const bool started = unicast ?
        rdm_v51_identify_start(port, ops, id, op->response_token) :
        v51_identify_op_start(ops, id);
    if (!started) {
      v51_identify_cancel_unstarted(ops, op);
      continue;
    }
    const dmx_parameter_t *entry = v51_identify_entry(d, id.sub_device);
    const v51_identify_member_t *member = v51_identify_member(binding->bank, id.sub_device);
    if (!member || !rdm_v51_identify_owned_locked(entry) || !v51_identify_storage(entry) ||
        *(const uint8_t *)entry->data != (uint8_t)member->timer.active ||
        !v51_identify_bank_can_transition(binding->bank, id.sub_device, op->active, now)) {
      if (rdm_v51_identify_finish(port,binding,id,V51_IDENTIFY_RESULT_REJECTED,now) ==
          V51_IDENTIFY_COMPLETE_OK) continue;
      break;
    }
    *work = *op;
    ok = true;
    break;
  }
done:
  xSemaphoreGiveRecursive(d->mux);
  return ok;
}

v51_identify_complete_t rdm_v51_identify_finish(
    dmx_port_t port, v51_identify_binding_t *binding, v51_identify_op_id_t id,
    v51_identify_result_t result, uint64_t now) {
  DMX_DRIVER_GUARD_OR_RETURN(port, V51_IDENTIFY_COMPLETE_INVALID);
  dmx_driver_t *d = _dmx_driver_guard.driver;
  if (!binding || !xSemaphoreTakeRecursive(d->mux, portMAX_DELAY))
    return V51_IDENTIFY_COMPLETE_INVALID;
  v51_identify_complete_t status = V51_IDENTIFY_COMPLETE_INVALID;
  if (d->rdm.identify == binding) {
    status = rdm_v51_identify_complete(port, binding->operations, binding->bank, id, result, now);
    if (status == V51_IDENTIFY_COMPLETE_REVOKED &&
        !v51_identify_op_release(binding->operations, id)) status = V51_IDENTIFY_COMPLETE_INVALID;
  }
  xSemaphoreGiveRecursive(d->mux);
  return status;
}

bool rdm_v51_identify_rolled_back(dmx_port_t port, v51_identify_binding_t *binding,
                                  v51_identify_op_id_t id) {
  DMX_DRIVER_GUARD_OR_RETURN(port, false);
  dmx_driver_t *d = _dmx_driver_guard.driver;
  if (!binding || !xSemaphoreTakeRecursive(d->mux, portMAX_DELAY)) return false;
  bool ok = false;
  if (d->rdm.identify == binding) {
    v51_identify_ops_t *ops = binding->operations;
    const v51_identify_op_t *op = v51_identify_op_find(ops,id);
    if (op && ((op->kind == V51_IDENTIFY_OP_EXPIRY && op->state == V51_IDENTIFY_OP_REJECTED) ||
               v51_identify_op_reconcile(ops,id,false))) ok = v51_identify_op_release(ops,id);
  }
  xSemaphoreGiveRecursive(d->mux);
  return ok;
}

bool rdm_v51_identify_expiry_take(dmx_port_t port, v51_identify_binding_t *binding,
                                  uint64_t now, v51_identify_op_t *work, uint64_t *delay_us) {
  if (!work || !delay_us) return false;
  *delay_us = UINT64_MAX;
  DMX_DRIVER_GUARD_OR_RETURN(port, false);
  dmx_driver_t *d = _dmx_driver_guard.driver;
  if (!binding || !xSemaphoreTakeRecursive(d->mux, portMAX_DELAY)) return false;
  bool ok = false;
  if (d->rdm.identify != binding || !d->is_enabled || d->rdm.identify_quiesced) goto done;
  v51_identify_ops_t *ops = binding->operations;
  if (!v51_identify_reopen(port,ops)) goto done;
  for (size_t i = 0; i < binding->bank->count; ++i) {
    v51_identify_member_t *member = &binding->bank->members[i];
    const uint16_t sd = member->sd;
    dmx_device_t *dev = dmx_device_find(d,sd);
    const v51_control_ops_t *timeout = v51_control_entry(dev,V51_IDENTIFY_TIMEOUT);
    if (!timeout || !timeout->ctx || timeout->read != v51_native_bank_read ||
        ((const v51_identify_bank_owner_t *)timeout->ctx)->bank != binding->bank ||
        !rdm_v51_identify_owned_locked(dmx_entry_locked(dev,RDM_PID_IDENTIFY_DEVICE))) continue;
    v51_identify_t *timer = &member->timer;
    if (timer->off_event_pending) (void)rdm_v51_identify_retry_off(port,sd,timer);
    if (!timer->active || !timer->seconds || v51_timeout_blocked(d,sd)) continue;
    if (!v51_identify_bank_can_transition(binding->bank,sd,false,now) || now < timer->started_us) continue;
    if (v51_identify_due(timer,now)) {
      v51_identify_op_id_t id;
      if (!v51_identify_op_reserve(ops,sd,false,V51_IDENTIFY_OP_EXPIRY,&id)) continue;
      if (!v51_identify_op_arm(ops,id,0) || !v51_identify_op_start(ops,id)) {
        (void)v51_identify_op_cancel(ops,id);
        (void)v51_identify_op_release(ops,id);
        continue;
      }
      *work = *v51_identify_op_find(ops,id);
      ok = true;
      break;
    }
    const uint64_t remaining = (uint64_t)timer->seconds * 1000000u - (now - timer->started_us);
    if (remaining < *delay_us) *delay_us = remaining;
  }
done:
  xSemaphoreGiveRecursive(d->mux);
  return ok;
}

bool rdm_v51_identify_quiesce(dmx_port_t port, v51_identify_binding_t *binding) {
  DMX_DRIVER_GUARD_OR_RETURN(port, false);
  dmx_driver_t *d = _dmx_driver_guard.driver;
  if (!binding || !xSemaphoreTakeRecursive(d->mux, portMAX_DELAY)) return false;
  bool ok = d->rdm.identify == binding;
  if (ok) {
    const uint8_t fault[] = {0, RDM_NR_HARDWARE_FAULT};
    rdm_queue_t *queue = d->rdm.queue;
    v51_identify_ops_t *ops = binding->operations;
    for (size_t i = 0; i < ops->capacity; ++i) {
      const v51_identify_op_t *op = &ops->slots[i];
      if (!op->response_token) continue;
      rdm_deferred_t **link = v51_identify_waiting_locked(d,op->identity,op->response_token);
      if (link && !rdm_publish_locked(queue,link,RDM_RESPONSE_TYPE_NACK_REASON,fault,sizeof(fault)))
        ok = false;
    }
    d->rdm.identify_quiesced = true;
    rdm_v51_identify_reset_locked(d);
  }
  xSemaphoreGiveRecursive(d->mux);
  return ok;
}
