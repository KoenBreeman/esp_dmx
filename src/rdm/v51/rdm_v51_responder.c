#include "rdm_v51_responder.h"
#include "rdm_v51_wire.h"
#include "rdm_v51_shapes.h"
#include <string.h>
#define GET 0x20u
#define SET 0x30u
#define PACK_SUB 0x0058u
#define PACK_INDEX 0x0059u
#define SUBSCRIBE 0x0034u
static v51_r_result_t ack(void){return (v51_r_result_t){V51_R_ACK,0};}
static v51_r_result_t nack(uint16_t n){return (v51_r_result_t){V51_R_NACK,n};}
static v51_r_result_t drop(void){return (v51_r_result_t){V51_R_DROP,0};}
static uint16_t be16(const uint8_t *p){return (uint16_t)((uint16_t)p[0]<<8|p[1]);}
static void put16(uint8_t *p,uint16_t x){p[0]=(uint8_t)(x>>8);p[1]=(uint8_t)x;}
v51_pack_policy_t v51_pack_policy(uint16_t pid){
    switch(pid){
#include "rdm_v51_pack_policy.inc"
    default:return pid>=0x8000 && pid<=0xffdf?V51_PACK_PROFILE:V51_PACK_FORBIDDEN;
    }
}
static bool uid_unicast(uint64_t u){return u<=UINT64_C(0xffffffffffff)&&(u&UINT32_MAX)!=UINT32_MAX;}
void v51_caps_reset(v51_caps_t *c,uint64_t uid,uint64_t generation){if(c)*c=(v51_caps_t){.uid=uid,.generation=generation};}
bool v51_caps_accept(v51_caps_t *c,uint64_t uid,uint64_t generation,uint16_t sd,
    uint16_t pid,uint8_t cc,uint8_t type,const uint8_t *pd,size_t pdl,bool verified){
    if(!c||!verified||!uid_unicast(uid)||c->uid!=uid||c->generation!=generation||sd||pid!=0x0056||cc!=0x21||type||!pd||pdl!=1)return false;
    c->flags=pd[0]&RDM_V51_FLAG_KNOWN;c->confirmed=true;return true;
}
uint8_t v51_caps_request(const v51_caps_t *c,uint64_t uid,uint64_t generation,uint8_t wanted,bool broadcast){
    return c&&c->confirmed&&uid_unicast(uid)&&c->uid==uid&&c->generation==generation&&!broadcast?
        rdm_v51_request_flags(wanted,c->flags):0;
}
v51_r_result_t v51_caps_responder(uint8_t requested,uint8_t implemented){
    return rdm_v51_flags_allowed(requested,implemented)?ack():nack(V51_NR_RANGE);
}
v51_r_result_t v51_caps_get(uint8_t cc,uint16_t sd,size_t pdl,uint8_t implemented,uint8_t *out){
    if(cc!=GET)return nack(V51_NR_UNSUPPORTED_CC);
    if(sd)return nack(V51_NR_SD);
    if(pdl||!out)return nack(V51_NR_FORMAT);
    *out=implemented&RDM_V51_FLAG_KNOWN;return ack();
}
static bool batch_ok(const v51_batch_ops_t *o){return o&&o->begin&&o->stage&&o->ready&&o->commit&&o->abort;}
static v51_r_result_t batch_finish(const v51_batch_ops_t *o){
    if(!o->ready(o->ctx)){o->abort(o->ctx);return drop();}
    o->commit(o->ctx);return ack();
}
static bool packed_kind(v51_op_t k){return k==V51_OP_PACK_SUB||k==V51_OP_PACK_INDEX;}
static v51_r_result_t outer(v51_op_t k,uint8_t cc,uint16_t sd,uint16_t count,const uint8_t *pd,size_t n){
    if(!packed_kind(k)||!pd||count>0xfff0)return nack(V51_NR_FORMAT);
    if((k==V51_OP_PACK_SUB&&sd)||(k==V51_OP_PACK_INDEX&&sd>count))return nack(V51_NR_SD);
    rdm_v51_shape_result_t s=rdm_v51_shape_check(k==V51_OP_PACK_SUB?PACK_SUB:PACK_INDEX,cc,sd,RDM_V51_PHASE_REQUEST,n);
    return s==RDM_V51_SHAPE_OK?ack():nack(s==RDM_V51_SHAPE_BAD_SD?V51_NR_SD:V51_NR_FORMAT);
}
v51_r_result_t v51_packed_set(v51_op_t k,uint16_t sd,uint16_t sc,const uint8_t *pd,size_t n,const v51_batch_ops_t *o){
    v51_r_result_t r=outer(k,SET,sd,sc,pd,n);if(r.status!=V51_R_ACK)return r;
    if(!batch_ok(o)||!o->supports)return nack(V51_NR_PACKING);
    uint16_t pid=be16(pd),index=k==V51_OP_PACK_SUB?be16(pd+2):0;
    size_t prefix=k==V51_OP_PACK_SUB?4:2;
    if(v51_pack_policy(pid)==V51_PACK_FORBIDDEN||!o->supports(o->ctx,k,pid,SET))return nack(V51_NR_PACKING);
    rdm_v51_pack_check_t check = rdm_v51_pack_check_set(pd, n, k == V51_OP_PACK_SUB, sc);
    if (check == RDM_V51_PACK_BAD_FRAME) return nack(V51_NR_FORMAT);
    if (check != RDM_V51_PACK_VALID) return nack(V51_NR_PACKED_ITEM);
    if(!o->begin(o->ctx))return nack(V51_NR_PACKED_ITEM);
    size_t offset = prefix;
    rdm_v51_pack_record_t rec;
    while(rdm_v51_pack_next(pd,n,&offset,&rec)==RDM_V51_PACK_RECORD){
        v51_item_t item={k,pid,k==V51_OP_PACK_SUB?rec.selector:sd,k==V51_OP_PACK_SUB?index:rec.selector,rec.pd,rec.pdl};
        if(!o->stage(o->ctx,&item)){o->abort(o->ctx);return nack(V51_NR_PACKED_ITEM);}
    }
    return batch_finish(o);
}
v51_r_result_t v51_subscribe_set(uint16_t sd,uint16_t sc,const uint8_t *pd,size_t n,const v51_batch_ops_t *o){
    if(sc>0xfff0||!pd||rdm_v51_shape_check(SUBSCRIBE,SET,sd,RDM_V51_PHASE_REQUEST,n)==RDM_V51_SHAPE_BAD_LENGTH)return nack(V51_NR_FORMAT);
    if(sd==0xffff?!sc:sd>sc)return nack(V51_NR_SD);
    if(n<1||n>229)return nack(V51_NR_FORMAT);
    if(pd[0]>1)return nack(V51_NR_RANGE);
    if(!batch_ok(o)||!o->supports||!o->supports(o->ctx,V51_OP_SUBSCRIBE,SUBSCRIBE,SET))return nack(V51_NR_UNKNOWN_PID);
    if(!o->begin(o->ctx))return nack(V51_NR_PACKED_ITEM);
    uint32_t first=sd==0xffff?1:sd,last=sd==0xffff?sc:sd;
    for(uint32_t s=first;s<=last;s++){
        v51_item_t item={V51_OP_SUBSCRIBE,SUBSCRIBE,(uint16_t)s,0,pd,n};
        if(!o->stage(o->ctx,&item)){o->abort(o->ctx);return nack(sd==0xffff?V51_NR_ALL:V51_NR_PACKED_ITEM);}
    }
    return batch_finish(o);
}
bool v51_sensor_mask_prepare(const uint8_t current[32],uint8_t count,const uint8_t *pd,size_t n,uint8_t staged[32]){
    if(!current||!staged||!pd||!n||n>229||pd[0]>1)return false;
    bool all=false;
    for(size_t i=1;i<n;i++){if(pd[i]==255)all=true;else if(pd[i]>=count)return false;}
    uint8_t tmp[32];memcpy(tmp,current,32);
    if(all)memset(tmp,pd[0]?0xff:0,32);
    else for(size_t i=1;i<n;i++){
        uint8_t bit=(uint8_t)(1u<<(pd[i]&7));
        if(pd[0])tmp[pd[i]>>3]|=bit;else tmp[pd[i]>>3]&=(uint8_t)~bit;
    }
    /* Canonicalize unused bits in <=32 byte operations (not per bit). */
    unsigned full=count/8,tail=count%8;
    if(tail){tmp[full]&=(uint8_t)((1u<<tail)-1u);full++;}
    memset(tmp+full,0,32-full);
    memcpy(staged,tmp,32);return true;
}
bool v51_sensor_subscribed(const uint8_t mask[32],uint8_t count,uint8_t sensor){
    return mask&&sensor<count&&(mask[sensor>>3]&(1u<<(sensor&7)))!=0;
}
bool v51_sensor_mask_page(const uint8_t mask[32],uint8_t count,size_t cur,uint8_t *out,size_t cap,size_t *written,size_t *next,bool *final){
    if(!mask||!out||!written||!next||!final||cur>count||!cap||cap>228)return false;
    size_t n=0,i=cur;
    while(i<count){
        if(v51_sensor_subscribed(mask,count,(uint8_t)i)){
            if(n==cap)break;
            out[n++]=(uint8_t)i;
        }
        i++;
    }
    *written=n;*next=i;*final=i==count;return true;
}
v51_r_result_t v51_packed_plan(v51_op_t k,uint16_t sd,uint16_t sc,const uint8_t *pd,size_t n,uint64_t gen,
    v51_pack_entry_t *ws,size_t cap,const v51_get_ops_t *o,v51_pack_plan_t *plan){
    if(!plan)return nack(V51_NR_FORMAT);
    *plan=(v51_pack_plan_t){0};
    v51_r_result_t r=outer(k,GET,sd,sc,pd,n);if(r.status!=V51_R_ACK)return r;
    if(!o||!o->supports||!o->read||(!ws&&cap))return nack(V51_NR_PACKING);
    uint16_t pid=be16(pd),index=k==V51_OP_PACK_SUB?be16(pd+2):0;
    uint16_t first=be16(pd+(k==V51_OP_PACK_SUB?4:2)),want=be16(pd+(k==V51_OP_PACK_SUB?6:4));
    if(v51_pack_policy(pid)==V51_PACK_FORBIDDEN||!o->supports(o->ctx,k,pid,GET))return nack(V51_NR_PACKING);
    if(!want)return nack(V51_NR_RANGE);
    if(want!=0xffff&&(uint32_t)first+want>0xffff)return nack(V51_NR_RANGE);
    size_t max=want;
    if(k==V51_OP_PACK_SUB){
        if(first>sc)return nack(V51_NR_PACKED_ITEM);
        if(want==0xffff){
            /* ALL with first >1 has conflicting readings; do not silently omit SDs. */
            if(first>1)return nack(V51_NR_RANGE);
            max=(size_t)sc+1-first;
        }else if(want>0xfff1 || (uint32_t)first+want>(uint32_t)sc+1)return nack(V51_NR_PACKED_ITEM);
        if(max>cap)return nack(V51_NR_BUFFER);
    }else if(!o->next_index)return nack(V51_NR_PACKING);
    uint8_t scratch[231];size_t count=0;
    while(count<max || (k==V51_OP_PACK_INDEX&&want==0xffff)){
        uint16_t selector;
        if(k==V51_OP_PACK_SUB)selector=(uint16_t)(first+count);
        else if(!o->next_index(o->ctx,sd,pid,first,count,&selector)){
            if(want==0xffff)break;
            return nack(V51_NR_PACKED_ITEM);
        }
        if(count>=cap)return nack(V51_NR_BUFFER);
        if(k==V51_OP_PACK_INDEX&&(selector<first||(count&&selector<=ws[count-1].selector)))return nack(V51_NR_PACKED_ITEM);
        size_t len=0;
        if(!o->read(o->ctx,k==V51_OP_PACK_SUB?selector:sd,pid,k==V51_OP_PACK_SUB?index:selector,scratch,&len)||len>228)
            return nack(V51_NR_PACKED_ITEM);
        ws[count++]=(v51_pack_entry_t){selector,(uint8_t)len,false};
    }
    /* Greedy from tail: no split records, avoid short terminal INDEX fragment.
     * Each suffix group <=231. The first can be prefix-only if header+group
     * cannot fit; min subsequent INDEX PDL=7. Reject impossible framing
     * BEFORE emitting first packet. */
    size_t i=count,first_group=0;
    while(i){
        size_t end=i,total=0;
        while(i){
            size_t bytes=3u+ws[i-1].pdl;
            if(bytes>231-total)break;
            total+=bytes;i--;
        }
        if(i==end)return nack(V51_NR_PACKED_ITEM);
        if(i && k==V51_OP_PACK_INDEX && total<7)return nack(V51_NR_PACKED_ITEM);
        ws[end-1].end=true;
        first_group=total;
    }
    size_t prefix=k==V51_OP_PACK_SUB?4:2;
    *plan=(v51_pack_plan_t){k,pid,sd,index,gen,ws,count,first_group>231-prefix,true};
    return ack();
}
bool v51_packed_emit(const v51_pack_plan_t *p,uint64_t gen,size_t cur,const v51_get_ops_t *o,
    uint8_t out[231],size_t *pdl,size_t *next,bool *final){
    if(!p||!p->valid||!o||!o->read||!out||!pdl||!next||!final||gen!=p->generation||!packed_kind(p->kind)||
       (p->count&&!p->entries)||cur>p->count||(cur==1&&!p->prefix_only))return false;
    bool first=cur==0;size_t i=first?0:cur-1,used=0;
    if(!first&&i&& !p->entries[i-1].end)return false;
    if(first){
        put16(out,p->pid);used=2;
        if(p->kind==V51_OP_PACK_SUB){put16(out+2,p->index);used=4;}
        if(p->prefix_only){*pdl=used;*next=1;*final=false;return true;}
    }
    uint8_t scratch[231];
    while(i<p->count){
        const v51_pack_entry_t *e=&p->entries[i];size_t len=0;
        if(!o->read(o->ctx,p->kind==V51_OP_PACK_SUB?e->selector:p->sd,p->pid,
                    p->kind==V51_OP_PACK_SUB?p->index:e->selector,scratch,&len)||len!=e->pdl||
           !rdm_v51_pack_append(out,231,&used,e->selector,scratch,len))return false;
        i++;if(e->end)break;
    }
    if(!first&&p->kind==V51_OP_PACK_INDEX&&used<7)return false;
    *pdl=used;*next=i+1;*final=i==p->count;return true;
}
