#include "rdm_v51_optional.h"
#include <string.h>
#include "rdm_v51_wire.h"
static v51_r_result_t ack(void){return(v51_r_result_t){V51_R_ACK,0};}
static v51_r_result_t nack(uint16_t r){return(v51_r_result_t){V51_R_NACK,r};}
static uint16_t r16(const uint8_t *p){return(uint16_t)((uint16_t)p[0]<<8|p[1]);}
static uint32_t r32(const uint8_t *p){return((uint32_t)r16(p)<<16)|r16(p+2);}
static void w16(uint8_t *p,uint16_t n){p[0]=(uint8_t)(n>>8);p[1]=(uint8_t)n;}
static void w32(uint8_t *p,uint32_t n){w16(p,(uint16_t)(n>>16));w16(p+2,(uint16_t)n);}
v51_r_result_t v51_description_get(uint16_t pid,uint16_t sd,const uint8_t *pd,size_t n,
    v51_label_lookup_t lookup,void *ctx,uint8_t out[231],size_t *written){
    if(!out||!written||!lookup||!pd)return nack(V51_NR_FORMAT);
    bool enumeration=pid==0x005a;size_t prefix=enumeration?10:pid==0x0057?2:0;
    if(pid!=0x0031&&pid!=0x0057&&!enumeration)return nack(V51_NR_UNKNOWN_PID);
    if((!enumeration&&sd!=0)||(enumeration&&sd>0xfff0))return nack(V51_NR_SD);
    if(n!=(enumeration?6u:2u))return nack(V51_NR_FORMAT);
    uint16_t code=r16(pd);
    if((enumeration&&(code<0x8000||code>0xffdf))||(pid==0x0057&&code<0x8000))return nack(V51_NR_RANGE);
    uint32_t index=enumeration?r32(pd+2):0,max=0;size_t len=0;uint8_t label[32];
    /* Registry lookup also verifies DS_ENUMERATION when enumeration=true. */
    if(!lookup(ctx,pid,sd,code,index,&max,label,&len)||len>32||(enumeration&&index>max))return nack(V51_NR_RANGE);
    size_t visible;
    if(!rdm_v51_text_valid(label,len,true,false,&visible))return nack(V51_NR_RANGE);
    if(prefix)w16(out,code);
    if(enumeration){w32(out+2,index);w32(out+6,max);}
    memcpy(out+prefix,label,len);*written=prefix+len;return ack();
}
bool v51_identify_set(v51_identify_t *s,bool active,uint64_t now){
    if(!s||now<s->last_us||(active&&s->off_event_pending))return false;
    s->last_us=now;
    if(active&&!s->active)s->started_us=now;
    s->active=active;return true;
}
bool v51_identify_timeout(v51_identify_t *s,uint16_t sec,uint64_t now){
    if(!s||now<s->last_us)return false;
    s->seconds=sec;s->last_us=now;return true;
}
bool v51_identify_due(const v51_identify_t *s, uint64_t now) {
    return s && s->active && s->seconds && now >= s->last_us && now >= s->started_us &&
           now - s->started_us >= (uint64_t)s->seconds * 1000000;
}
bool v51_identify_confirm_off(v51_identify_t *s, uint64_t now, bool accepted) {
    if (!accepted || !v51_identify_due(s, now)) return false;
    s->last_us = now;
    s->active = false;
    s->off_event_pending = true;
    return true;
}
bool v51_identify_service(v51_identify_t *s,uint64_t now,v51_identify_off_t off,v51_identify_event_t event,void *ctx){
    if(!s||!off||!event||now<s->last_us)return false;
    if (v51_identify_due(s, now)) {
        if (!v51_identify_confirm_off(s, now, off(ctx))) return false;
    } else {
        s->last_us = now;
    }
    if(s->off_event_pending){if(!event(ctx))return false;s->off_event_pending=false;}
    return true;
}
