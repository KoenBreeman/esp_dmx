#include "rdm/v51/native_session.h"

/* Native physical transport is unchanged. The P05 state machine is sole
 * owner of search order, retries, direct MUTE, budget and uncertainty. */
static uint64_t v51_uid_word(rdm_uid_t u){
 return ((uint64_t)u.man_id<<32)|u.dev_id;
}
static rdm_uid_t v51_uid_native(uint64_t u){
 return (rdm_uid_t){.man_id=(uint16_t)(u>>32),.dev_id=(uint32_t)u};
}
static v51_disc_reply_t v51_native_disc_action(dmx_port_t port,
    const v51_disc_action_t *a,uint64_t *uid,uint8_t pd[8],size_t *pdl){
 rdm_ack_t ack={0};
 *uid=0;*pdl=0;
 if(a->kind==V51_DISC_UNMUTE){
  rdm_send_disc_un_mute(port,&RDM_UID_BROADCAST_ALL,NULL,&ack);
  return ack.err==DMX_OK&&ack.type==RDM_RESPONSE_TYPE_NONE?V51_DISC_ACK:V51_DISC_ERROR;
 }
 if(a->kind==V51_DISC_DUB){
  const rdm_disc_unique_branch_t b={.lower_bound=v51_uid_native(a->lo),
    .upper_bound=v51_uid_native(a->hi)};
  const bool ok=rdm_send_disc_unique_branch(port,&b,&ack);
  if(ok&&ack.err==DMX_OK&&ack.type==RDM_RESPONSE_TYPE_ACK){
   *uid=v51_uid_word(ack.src_uid);return V51_DISC_UID;
  }
  /* NONE may also mean local transport failure. A completed scan is never
   * authority to evict absent inventory entries. INVALID is ambiguous. */
  return ack.type==RDM_RESPONSE_TYPE_NONE?V51_DISC_SILENT:V51_DISC_ERROR;
 }
 if(a->kind!=V51_DISC_MUTE)return V51_DISC_ERROR;
 const rdm_uid_t dest=v51_uid_native(a->uid);
 rdm_disc_mute_t mute={0};
 if(!rdm_send_disc_mute(port,&dest,&mute,&ack)||ack.err!=DMX_OK||
    ack.type!=RDM_RESPONSE_TYPE_ACK||v51_uid_word(ack.src_uid)!=a->uid||
    (ack.pdl!=2&&ack.pdl!=8))return V51_DISC_ERROR;
 /* Existing transport decoded native fields. Convert only this fixed typed
  * inventory record into the P05 callback's canonical network-order PD. */
 const uint16_t cf=mute.control_field;
 pd[0]=(uint8_t)(cf>>8);pd[1]=(uint8_t)cf;
 if(ack.pdl==8){
  const uint64_t binding=v51_uid_word(mute.binding_uid);
  for(unsigned i=0;i<6;i++)pd[2+i]=(uint8_t)(binding>>(40-8*i));
 }
 *uid=a->uid;*pdl=ack.pdl;return V51_DISC_ACK;
}

v51_native_disc_report_t rdm_v51_discover(dmx_port_t port,v51_range_t *stack,
    size_t cap,v51_disc_inventory_t inv,bool full,uint64_t deadline,size_t budget,
    const v51_native_disc_ops_t *ops){
 v51_native_disc_report_t report={.state=V51_DISC_PARTIAL};
 if(!ops||!ops->clock_us||!ops->wait_window)return report;
 v51_discovery_t d;
 if(!v51_disc_init(&d,stack,cap,inv,full,ops->clock_us(ops->ctx),deadline,budget))return report;
 DMX_DRIVER_GUARD_OR_RETURN(port,report);
 dmx_driver_t *driver=_dmx_driver_guard.driver;
 if(!v51_discovery_claim(port,driver))return report;
 while(d.state==V51_DISC_RUNNING){
  if(!d.remaining||ops->clock_us(ops->ctx)>=deadline){d.state=V51_DISC_PARTIAL;break;}
  uint64_t slack=0,cost=0;
  if(!ops->wait_window(ops->ctx,deadline,&slack,&cost)){
   v51_disc_cancel(&d);break;
  }
  v51_disc_action_t a;
  const uint64_t now=ops->clock_us(ops->ctx);
  /* No busy wait. Gate either provides a window or scan becomes partial. */
  if(!v51_disc_take(&d,now,slack,cost,&a)){
   if(d.state==V51_DISC_RUNNING)d.state=V51_DISC_PARTIAL;
   break;
  }
  uint64_t uid;uint8_t pd[8];size_t pdl;
  const v51_disc_reply_t r=v51_native_disc_action(port,&a,&uid,pd,&pdl);
  if(!v51_disc_complete(&d,a.ticket,ops->clock_us(ops->ctx),r,uid,pd,pdl)){
   d.state=V51_DISC_PARTIAL;break;
  }
 }
 v51_discovery_release(port,driver);
 report=(v51_native_disc_report_t){d.state,d.found,budget-d.remaining};
 return report;
}

bool rdm_v51_discover_step(dmx_port_t port,v51_discovery_t *scan,uint64_t slack,uint64_t cost,
                           uint64_t (*clock_us)(void *),void *ctx){
 if(!scan||!clock_us||scan->state!=V51_DISC_RUNNING||scan->flight)return false;
 uint64_t now=clock_us(ctx);
 if(now<scan->last_now)return false;
 if(now>=scan->deadline||!scan->remaining){scan->state=V51_DISC_PARTIAL;return false;}
 if(!cost||slack<cost||scan->deadline-now<cost)return false;
 DMX_DRIVER_GUARD_OR_RETURN(port,false);
 dmx_driver_t *driver=_dmx_driver_guard.driver;
 if(!v51_discovery_claim(port,driver))return false;
 v51_disc_action_t action;
 if(!v51_disc_take(scan,clock_us(ctx),slack,cost,&action)){
  v51_discovery_release(port,driver);return false;
 }
 uint64_t uid;uint8_t pd[8];size_t pdl;
 v51_disc_reply_t reply=v51_native_disc_action(port,&action,&uid,pd,&pdl);
 bool ok=v51_disc_complete(scan,action.ticket,clock_us(ctx),reply,uid,pd,pdl);
 if(!ok){scan->flight=false;scan->state=V51_DISC_PARTIAL;}
 v51_discovery_release(port,driver);
 return ok;
}
