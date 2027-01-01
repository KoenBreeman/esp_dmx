#include "rdm_v51_owner.h"
#include <string.h>
v51_owner_entry_t *v51_owner_lookup(v51_owner_t *o,uint64_t uid){
    if(!o)return NULL;
    for(size_t i=0;i<o->capacity;i++)if(o->entries[i].present&&o->entries[i].uid==uid)return &o->entries[i];
    return NULL;
}
static bool seen(void *ctx,uint64_t uid){
    v51_owner_t *o=ctx;v51_owner_entry_t *e=v51_owner_lookup(o,uid);
    return e&&e->seen_generation==o->generation;
}
static bool found(void *ctx,uint64_t uid,const uint8_t *mute,size_t n){
    v51_owner_t *o=ctx;
    if(!o->scanning||!mute||(n!=2&&n!=8))return false;
    v51_owner_entry_t *e=v51_owner_lookup(o,uid);
    if(!e)for(size_t i=0;i<o->capacity;i++)if(!o->entries[i].present){e=&o->entries[i];break;}
    if(!e)return false;
    *e=(v51_owner_entry_t){.uid=uid,.seen_generation=o->generation,.mute_length=(uint8_t)n,.present=true};
    memcpy(e->mute,mute,n);v51_caps_reset(&e->capabilities,uid,o->generation);
    return true;
}
bool v51_owner_init(v51_owner_t *o,v51_tx_slot_t *slots,size_t count,v51_owner_entry_t *entries,size_t cap){
    if(!o||!entries||!cap||cap>SIZE_MAX/sizeof(*entries))return false;
    v51_tx_engine_t tx;if(!v51_tx_init(&tx,slots,count))return false;
    *o=(v51_owner_t){.tx=tx,.entries=entries,.capacity=cap};
    memset(entries,0,cap*sizeof(*entries));return true;
}
bool v51_owner_scan_begin(v51_owner_t *o,v51_range_t *stack,size_t cap,bool full,
                          uint64_t now,uint64_t deadline,size_t budget){
    if(!o||o->scanning||o->generation==UINT64_MAX||now<o->tx.last_now)return false;
    /* No discovery during outstanding transactions, including quarantined SET. */
    for(size_t i=0;i<o->tx.count;i++)if(o->tx.slots[i].state!=V51_FREE)return false;
    v51_disc_inventory_t inv={o,seen,found};
    if(!v51_disc_init(&o->scan,stack,cap,inv,full,now,deadline,budget))return false;
    o->generation++;o->scanning=true;o->full=full;
    for(size_t i=0;i<o->capacity;i++)if(o->entries[i].present)
        v51_caps_reset(&o->entries[i].capabilities,o->entries[i].uid,o->generation);
    return true;
}
bool v51_owner_scan_finish(v51_owner_t *o){
    if(!o||!o->scanning||o->scan.flight||o->scan.state==V51_DISC_RUNNING)return false;
    if(o->tx.last_now<o->scan.last_now)o->tx.last_now=o->scan.last_now;
    o->scanning=false;return true;
}
bool v51_owner_submit(v51_owner_t *o,const v51_tx_request_t *r,uint8_t wanted,uint64_t now,uint64_t *id){
    if(!o||!r||o->scanning)return false;
    v51_owner_entry_t *e=v51_owner_lookup(o,r->uid);
    if(!e||e->seen_generation!=o->generation)return false;
    v51_tx_request_t checked=*r;
    checked.flags=checked.confirmed_flags=0;
    if(wanted&&!v51_cap_authorize(&checked,&e->capabilities,o->generation,wanted))return false;
    return v51_tx_submit(&o->tx,&checked,now,id);
}
bool v51_owner_forget(v51_owner_t *o,uint64_t uid,bool verified_absent){
    if(!o||o->scanning||!verified_absent)return false;
    for(size_t i=0;i<o->tx.count;i++)
        if(o->tx.slots[i].state!=V51_FREE&&o->tx.slots[i].request.uid==uid)return false;
    v51_owner_entry_t *e=v51_owner_lookup(o,uid);
    if(!e)return false;
    *e=(v51_owner_entry_t){0};return true;
}
