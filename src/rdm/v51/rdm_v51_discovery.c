#include "rdm_v51_discovery.h"
#define UID_MAX UINT64_C(0xffffffffffff)
static bool uid_valid(uint64_t u){return u<=UID_MAX&&(u&UINT32_MAX)!=UINT32_MAX;}
static void stop(v51_discovery_t *d,v51_disc_state_t s){d->state=s;d->flight=false;}
static void advance(v51_discovery_t *d){
    d->depth--; d->attempts=0; d->next=V51_DISC_DUB;
    if(!d->depth)stop(d,d->uncertain?V51_DISC_PARTIAL:V51_DISC_DONE);
}
static void split(v51_discovery_t *d){
    v51_range_t r=d->stack[d->depth-1];
    d->attempts=0;d->next=V51_DISC_DUB;
    if(r.lo==r.hi){d->uncertain=true;advance(d);return;}
    if(d->depth==d->capacity){stop(d,V51_DISC_PARTIAL);return;}
    uint64_t mid=r.lo+(r.hi-r.lo)/2;
    d->stack[d->depth-1]=(v51_range_t){mid+1,r.hi};
    d->stack[d->depth++]=(v51_range_t){r.lo,mid};
}
bool v51_disc_init(v51_discovery_t *d,v51_range_t *stack,size_t cap,v51_disc_inventory_t inv,
    bool full,uint64_t now,uint64_t deadline,size_t budget){
    if(!d||!stack||cap<49||!inv.seen||!inv.found||!budget||deadline<=now)return false;
    *d=(v51_discovery_t){.stack=stack,.depth=1,.capacity=cap,.inventory=inv,.deadline=deadline,
       .last_now=now,.remaining=budget,.next=full?V51_DISC_UNMUTE:V51_DISC_DUB,.state=V51_DISC_RUNNING};
    stack[0]=(v51_range_t){0,UID_MAX};return true;
}
bool v51_disc_take(v51_discovery_t *d,uint64_t now,uint64_t slack,uint64_t cost,v51_disc_action_t *a){
    if(!d||!a||d->state!=V51_DISC_RUNNING||d->flight||now<d->last_now||!cost)return false;
    d->last_now=now;
    if(now>=d->deadline||!d->remaining||d->ticket==UINT64_MAX){stop(d,V51_DISC_PARTIAL);return false;}
    if(slack<cost||d->deadline-now<cost)return false;
    v51_range_t r=d->stack[d->depth-1];
    *a=(v51_disc_action_t){.kind=d->next,.ticket=++d->ticket,.lo=r.lo,.hi=r.hi,.uid=d->uid};
    d->remaining--;d->flight=true;return true;
}
bool v51_disc_complete(v51_discovery_t *d,uint64_t ticket,uint64_t now,v51_disc_reply_t reply,
    uint64_t uid,const uint8_t *mute,size_t pdl){
    if(!d||!d->flight||ticket!=d->ticket||now<d->last_now)return false;
    d->last_now=now;d->flight=false;
    if(d->cancel){stop(d,V51_DISC_CANCELLED);return true;}
    if(now>=d->deadline){stop(d,V51_DISC_PARTIAL);return true;}
    v51_range_t r=d->stack[d->depth-1];
    if(d->next==V51_DISC_UNMUTE){
        /* Broadcast completion: ACK denotes confirmed TX, not a received response. */
        if(reply!=V51_DISC_ACK){stop(d,V51_DISC_PARTIAL);return true;}
        d->next=V51_DISC_DUB;return true;
    }
    if(d->next==V51_DISC_DUB){
        if(reply==V51_DISC_SILENT){if(++d->attempts>=3)advance(d);return true;}
        d->attempts=0;
        if(reply==V51_DISC_UID&&uid_valid(uid)&&uid>=r.lo&&uid<=r.hi&&
           !d->inventory.seen(d->inventory.ctx,uid)){
            d->uid=uid;d->next=V51_DISC_MUTE;return true;
        }
        if(reply==V51_DISC_ERROR||reply==V51_DISC_UID)d->uncertain=true;
        split(d);return true;
    }
    if(reply==V51_DISC_ACK&&uid==d->uid&&mute&&(pdl==2||pdl==8)){
        if(d->inventory.seen(d->inventory.ctx,uid)||
           !d->inventory.found(d->inventory.ctx,uid,mute,pdl)){stop(d,V51_DISC_PARTIAL);return true;}
        d->found++;d->attempts=0;d->next=V51_DISC_DUB; /* probe SAME range, hidden UID */
    }else if(++d->attempts>=3){d->uncertain=true;split(d);}
    return true;
}
void v51_disc_cancel(v51_discovery_t *d){
    if(!d||d->state!=V51_DISC_RUNNING)return;
    if(d->flight)d->cancel=true;else stop(d,V51_DISC_CANCELLED);
}
