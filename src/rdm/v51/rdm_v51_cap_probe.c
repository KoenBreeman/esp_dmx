#include "rdm_v51_cap_probe.h"
#define CAP_PID UINT16_C(0x0056)
bool v51_cap_probe_start(v51_cap_probe_t *p,v51_tx_engine_t *e,v51_caps_t *entry,
 uint32_t port_key,uint64_t uid,uint64_t generation,uint64_t now,uint64_t deadline,uint32_t cost){
 if(!p||p->id||!e||!entry)return false;
 /* Invalidates previous negotiation even if refresh cannot be queued. */
 v51_caps_reset(entry,uid,generation);
 v51_tx_request_t r={.uid=uid,.pid=CAP_PID,.cc=0x20,.protocol_2025=true,
   .deadline_us=deadline,.poll_interval_us=1,.max_requests=1,.wire_cost_us=cost,
   .result=&p->result,.result_capacity=1};
 uint64_t id=0;
 if(!v51_tx_submit(e,&r,now,&id))return false;
 p->engine=e;p->id=id;p->uid=uid;p->generation=generation;p->port_key=port_key;
 return true;
}
v51_cap_outcome_t v51_cap_probe_finish(v51_cap_probe_t *p,v51_tx_engine_t *e,v51_caps_t *entry,
 uint32_t port_key,uint64_t uid,uint64_t generation,bool reconciled){
 if(!p||!p->id||!e||!entry||p->engine!=e||p->port_key!=port_key)return V51_CAP_STALE;
 const v51_tx_slot_t *s=v51_tx_find(e,p->id);
 if(!s||s->request.result!=&p->result||s->request.uid!=p->uid||
    s->request.pid!=CAP_PID||s->request.sd||s->request.cc!=0x20)return V51_CAP_STALE;
 bool current=uid==p->uid&&generation==p->generation&&entry->uid==uid&&entry->generation==generation;
 if(s->state<V51_OK){
  if(!current)v51_tx_cancel(e,p->id);
  return current?V51_CAP_WAIT:V51_CAP_STALE;
 }
 if(s->quarantine&&!reconciled)return V51_CAP_QUARANTINE;
 const bool verified=s->state==V51_OK&&s->length==1&&s->sent==1;
 /* Copy before release. No ACK_TIMER/queue correlation used for capabilities. */
 const uint8_t b=p->result;
 if(!v51_tx_release(e,p->id,reconciled))return V51_CAP_QUARANTINE;
 *p=(v51_cap_probe_t){0};
 if(!current)return V51_CAP_STALE;
 if(!verified)return V51_CAP_FAILED;
 return v51_caps_accept(entry,uid,generation,0,CAP_PID,0x21,0,&b,1,true)?
    V51_CAP_CONFIRMED:V51_CAP_FAILED;
}
bool v51_cap_authorize(v51_tx_request_t *r,const v51_caps_t *entry,uint64_t generation,uint8_t wanted){
 if(!r)return false;
 r->flags=r->confirmed_flags=0;
 if(!wanted)return true;
 if(!r->protocol_2025)return false;
 const uint8_t flags=v51_caps_request(entry,r->uid,generation,wanted,false);
 if(flags!=wanted)return false; /* explicit downgrade only by caller */
 r->flags=flags;r->confirmed_flags=entry->flags;return true;
}
