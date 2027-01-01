/* Included in existing sensor_parameter.c, after the rdm_sensors_t type.
 * Registry, mux, lease, encoder and existing supported cursor are the owners.
 * All helpers invoked in task context; no timer, task, ISR or RX pool changes.
 */
#include <assert.h>
#include "rdm/v51/native_sensor.h"
#include "rdm/v51/rdm_v51_responder.h"
#include "rdm/include/uid.h"
#include "rdm/responder/include/queue_status.h"
#include "rdm/v51/sensor_queue_native.inc"

static const rdm_parameter_definition_t v51_sensor_subscribe_def;

static const rdm_sensors_t *v51_sensor_values_locked(dmx_driver_t *d,
                                                     rdm_sub_device_t sd) {
  const dmx_parameter_t *p=dmx_entry_locked(dmx_device_find(d,sd),RDM_PID_SENSOR_VALUE);
  if(!p||!p->definition||!p->data||p->size<sizeof(rdm_sensors_t)) return NULL;
  const rdm_sensors_t *s=p->data;
  if(!s->sensor_count||p->size!=sizeof(*s)+sizeof(rdm_sensor_value_t)*(size_t)s->sensor_count)
    return NULL;
  return s;
}
static uint8_t *v51_sensor_mask_locked(dmx_driver_t *d,rdm_sub_device_t sd) {
  const dmx_parameter_t *p=dmx_entry_locked(dmx_device_find(d,sd),V51_NATIVE_SENSOR_PID);
  return p&&p->type==DMX_PARAMETER_TYPE_DYNAMIC&&p->size==32&&
      p->definition==&v51_sensor_subscribe_def?p->data:NULL;
}
static rdm_nr_t v51_sensor_validate_all(dmx_port_t port,rdm_sub_device_t sd,
                                        const void *value,size_t n) {
  dmx_driver_t *d=dmx_driver[port];
  const rdm_sensors_t *s=v51_sensor_values_locked(d,sd);
  const uint8_t *mask=v51_sensor_mask_locked(d,sd);
  uint8_t staged[32];
  if(!s||!mask||!value||!n||n>229) return (rdm_nr_t)V51_NR_PACKED_ITEM;
  if(((const uint8_t *)value)[0]>1) return (rdm_nr_t)V51_NR_RANGE;
  return v51_sensor_mask_prepare(mask,s->sensor_count,value,n,staged)?
      0:(rdm_nr_t)V51_NR_PACKED_ITEM;
}
static void v51_sensor_apply_all(dmx_port_t port,rdm_sub_device_t sd,
                                 const void *value,size_t n) {
  /* Native rdm_set_all_locked has validated EVERY participant under the
   * same mux and blocked registry changes. No fallible operation remains.
   * Task-only mask; no need to block RX ISR with another spinlock. */
  dmx_driver_t *d=dmx_driver[port];
  const rdm_sensors_t *s=v51_sensor_values_locked(d,sd);
  uint8_t *mask=v51_sensor_mask_locked(d,sd);
  uint8_t staged[32];
  const bool valid=s&&mask&&v51_sensor_mask_prepare(mask,s->sensor_count,value,n,staged);
  assert(valid);
  if(valid) memcpy(mask,staged,32);
}
static size_t v51_sensor_subscribe_handler(dmx_port_t port,
    const rdm_parameter_definition_t *def,const rdm_header_t *h,const dmx_rx_lease_t *lease) {
  (void)def;
  dmx_driver_t *d=dmx_driver[port];
  const rdm_sensors_t *s=v51_sensor_values_locked(d,h->sub_device);
  uint8_t *mask=v51_sensor_mask_locked(d,h->sub_device);
  if(!s||!mask) return rdm_write_nack_reason(port,h,(rdm_nr_t)V51_NR_UNKNOWN_PID);
  if(h->cc==RDM_CC_GET_COMMAND){
    if(h->pdl) return rdm_write_nack_reason(port,h,(rdm_nr_t)V51_NR_FORMAT);
    uint8_t pd[228];size_t n,next;bool final;
    const size_t cursor=d->rdm.supported.next;
    /* Existing dispatcher aborts cursor on different directed logical request.
     * Mask mutation is only through SET (which aborts prior transfer). */
    if(!v51_sensor_mask_page(mask,s->sensor_count,cursor,pd,sizeof(pd),&n,&next,&final))
      return rdm_write_nack_reason(port,h,(rdm_nr_t)V51_NR_RANGE);
    const size_t written=final?rdm_write_ack(port,h,n?"b":NULL,n?pd:NULL,n):
        rdm_write_ack_overflow(port,h,"b",pd,n);
    if(written!=n+26) return V51_NATIVE_DROP;
    d->rdm.supported.staged_next=final?0:next;
    d->rdm.supported.staged_limit=s->sensor_count;
    d->rdm.supported.staged=true;
    return written;
  }
  if(h->cc!=RDM_CC_SET_COMMAND)
    return rdm_write_nack_reason(port,h,(rdm_nr_t)V51_NR_UNSUPPORTED_CC);
  uint8_t pd[229],staged[32];
  if(!h->pdl||h->pdl>sizeof(pd)||
     rdm_read_pd_with_lease(port,lease,"b",pd,sizeof(pd))!=h->pdl)
    return rdm_write_nack_reason(port,h,(rdm_nr_t)V51_NR_FORMAT);
  if(pd[0]>1) return rdm_write_nack_reason(port,h,(rdm_nr_t)V51_NR_RANGE);
  if(!v51_sensor_mask_prepare(mask,s->sensor_count,pd,h->pdl,staged))
    return rdm_write_nack_reason(port,h,(rdm_nr_t)V51_NR_PACKED_ITEM);
  const bool answerless=rdm_uid_is_broadcast(&h->dest_uid);
  size_t written=0;
  if(!answerless){
    written=rdm_write_ack(port,h,NULL,NULL,0);
    if(written!=26) return V51_NATIVE_DROP;
    taskENTER_CRITICAL(DMX_SPINLOCK(port));
    const bool current=dmx_rdm_request_is_current_locked(d,lease);
    taskEXIT_CRITICAL(DMX_SPINLOCK(port));
    if(!current||!dmx_rdm_request_is_recent(lease)) return V51_NATIVE_DROP;
  }
  memcpy(mask,staged,32);
  ++d->device.value_generation;
  return written;
}
static const rdm_parameter_definition_t v51_sensor_subscribe_def={
    .pid_cc=RDM_CC_GET_SET,.ds=RDM_DS_NOT_DEFINED,
    .get={.handler=v51_sensor_subscribe_handler,.request.format=NULL,.response.format="b"},
    .set={.handler=v51_sensor_subscribe_handler,.request.format="b",.response.format=NULL},
    .pdl_size=229,.max_value=0,.min_value=0,.units=RDM_UNITS_NONE,.prefix=RDM_PREFIX_NONE,
    .validate_all=v51_sensor_validate_all,.apply_all=v51_sensor_apply_all};

bool rdm_v51_register_sensor_subscribe(dmx_port_t port,rdm_sub_device_t sd){
  DMX_DRIVER_GUARD_OR_RETURN(port,false);
  dmx_driver_t *d=dmx_driver[port];
  if(!xSemaphoreTakeRecursive(d->mux,portMAX_DELAY)) return false;
  bool ok=false;
  if(d->device.preparing_set_all||!d->rdm.queue||!v51_sensor_values_locked(d,sd)) goto done;
  dmx_parameter_t *p=dmx_entry_locked(dmx_device_find(d,sd),V51_NATIVE_SENSOR_PID);
  if(p){
    ok=v51_sensor_mask_locked(d,sd)!=NULL; /* idempotent, no overwrite/clone */
    goto done;
  }
  /* Pre-reserve native union index, as existing subdevice clone does.
   * Parameter add failure publishes no PID. If definition_set unexpectedly
   * fails after addition the installation MUST be torn down before serving. */
  if(sd!=0&&!rdm_v51_reserve_sub_pid_locked(d,V51_NATIVE_SENSOR_PID)) goto done;
  if(!dmx_parameter_add(port,sd,V51_NATIVE_SENSOR_PID,DMX_PARAMETER_TYPE_DYNAMIC,NULL,32)) goto done;
  ok=rdm_definition_set(port,sd,V51_NATIVE_SENSOR_PID,&v51_sensor_subscribe_def);
  if(!ok&&sd==0) dmx_parameter_discard_last_root_locked(d,V51_NATIVE_SENSOR_PID);
done:
  xSemaphoreGiveRecursive(d->mux);
  return ok;
}
v51_sensor_event_t rdm_v51_publish_sensor_value(dmx_port_t port,rdm_sub_device_t sd,
    uint8_t sensor,bool changed,uint8_t priority){
  DMX_DRIVER_GUARD_OR_RETURN(port,V51_SENSOR_INVALID);
  dmx_driver_t *d=dmx_driver[port];
  if(!xSemaphoreTakeRecursive(d->mux,portMAX_DELAY)) return V51_SENSOR_BACKPRESSURE;
  v51_sensor_event_t result=V51_SENSOR_INVALID;
  const rdm_sensors_t *s=v51_sensor_values_locked(d,sd);
  if(!s||sensor>=s->sensor_count||d->device.preparing_set_all) goto done;
  const uint8_t *mask=v51_sensor_mask_locked(d,sd);
  if(!mask||!changed||!v51_sensor_subscribed(mask,s->sensor_count,sensor)){
    result=V51_SENSOR_SKIPPED;goto done;
  }
  uint8_t pd[9];
  /* Under mux; the existing sensor read API performs the short native
     spinlock snapshot. Existing encoder never touches shared TX buffer. */
  rdm_sensor_value_t value;
  if(rdm_sensor_get(port,sd,sensor,&value)!=sizeof(value)||
      !rdm_v51_encode_sensor_pd(&value,pd)) goto done;
  result=v51_native_sensor_publish(port,sd,mask,s->sensor_count,pd,true,priority);
done:
  xSemaphoreGiveRecursive(d->mux);
  return result;
}
