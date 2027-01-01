#include "rdm_v51_dimmer.h"
#include <string.h>
static v51_r_result_t ack(void){return(v51_r_result_t){V51_R_ACK,0};}
static v51_r_result_t nack(uint16_t r){return(v51_r_result_t){V51_R_NACK,r};}
static uint16_t r16(const uint8_t *p){return(uint16_t)((uint16_t)p[0]<<8|p[1]);}
static void w16(uint8_t *p,uint16_t v){p[0]=(uint8_t)(v>>8);p[1]=(uint8_t)v;}
static bool between(uint16_t v,uint16_t lo,uint16_t hi){return v>=lo&&v<=hi;}
bool v51_dimmer_profile_valid(const v51_dimmer_profile_t *p){
    if(!p||!p->resolution||p->resolution>16||p->min_lo>p->min_hi||p->max_lo>p->max_hi||
       (p->split&&!p->min_supported)||(p->fixed_min_only&&(!p->min_supported||p->split||
        !between(p->fixed_min,p->min_lo,p->min_hi))))return false;
    for(unsigned i=0;i<3;i++){
        if(p->count[i]&&!p->options[i])return false;
        for(unsigned j=0;j<p->count[i];j++){const v51_dimmer_option_t *o=&p->options[i][j];
            if(o->length>32||(o->length&&!o->label))return false;
            for(unsigned k=0;k<o->length;k++)if(o->label[k]>127||!o->label[k])return false;
        }
    }
    return true;
}
static bool selection(const v51_dimmer_profile_t *p,unsigned family,uint8_t value){
    return value&&value<=p->count[family]&&(!p->supports_option||p->supports_option(p->ctx,family,value));
}
v51_r_result_t v51_dimmer_get(const v51_dimmer_profile_t *p,const v51_dimmer_state_t *s,
    uint16_t pid,const uint8_t *req,size_t n,uint8_t out[231],size_t *written){
    if(!p||!s||!out||!written||(n&&!req))return nack(V51_NR_FORMAT);
    if(pid<0x0340||pid>0x0348)return nack(V51_NR_UNKNOWN_PID);
    bool desc=pid==0x0344||pid==0x0346||pid==0x0348;
    if(n!=(desc?1u:0u))return nack(V51_NR_FORMAT);
    if(pid==0x0340){
        w16(out,p->min_supported?p->min_lo:0);w16(out+2,p->min_supported?p->min_hi:0);
        w16(out+4,p->max_supported?p->max_lo:0xffff);w16(out+6,p->max_supported?p->max_hi:0xffff);
        out[8]=p->count[0];out[9]=p->resolution;out[10]=p->split;*written=11;
    }else if(pid==0x0341){
        if(!p->min_supported)return nack(V51_NR_UNKNOWN_PID);
        w16(out,s->min_up);w16(out+2,p->split?s->min_down:s->min_up);out[4]=s->on_below;*written=5;
    }else if(pid==0x0342){
        if(!p->max_supported)return nack(V51_NR_UNKNOWN_PID);
        w16(out,s->max);*written=2;
    }else{
        unsigned family=(pid-0x0343u)/2;
        if(!p->count[family])return nack(V51_NR_UNKNOWN_PID);
        if(!desc){out[0]=s->selected[family];out[1]=p->count[family];*written=2;}
        else{
            unsigned k=req[0];if(!k||k>p->count[family])return nack(V51_NR_RANGE);
            const v51_dimmer_option_t *o=&p->options[family][k-1];
            out[0]=(uint8_t)k;size_t off=1;
            if(family==2){w16(out+1,(uint16_t)(o->hz>>16));w16(out+3,(uint16_t)o->hz);off=5;}
            if(o->length)memcpy(out+off,o->label,o->length);
            *written=off+o->length;
        }
    }
    return ack();
}
v51_r_result_t v51_dimmer_prepare(const v51_dimmer_profile_t *p,const v51_dimmer_state_t *s,
    uint16_t pid,const uint8_t *r,size_t n,v51_dimmer_state_t *staged){
    if(!p||!s||!staged||(n&&!r))return nack(V51_NR_FORMAT);
    v51_dimmer_state_t t=*s;
    if(pid==0x0341){
        if(!p->min_supported)return nack(V51_NR_UNKNOWN_PID);
        if(n!=5)return nack(V51_NR_FORMAT);
        uint16_t up=r16(r),down=r16(r+2);
        if(p->fixed_min_only)up=up?p->fixed_min:0;
        else if(!between(up,p->min_lo,p->min_hi))return nack(V51_NR_RANGE);
        if(p->split&&!between(down,p->min_lo,p->min_hi))return nack(V51_NR_RANGE);
        if(p->on_configurable&&r[4]>1)return nack(V51_NR_RANGE);
        t.min_up=up;t.min_down=p->split?down:up;
        if(p->on_configurable)t.on_below=r[4]!=0;
    }else if(pid==0x0342){
        if(!p->max_supported)return nack(V51_NR_UNKNOWN_PID);
        if(n!=2)return nack(V51_NR_FORMAT);
        t.max=r16(r);if(!between(t.max,p->max_lo,p->max_hi))return nack(V51_NR_RANGE);
    }else if(pid==0x0343||pid==0x0345||pid==0x0347){
        unsigned family=(pid-0x0343u)/2;
        if(!p->count[family])return nack(V51_NR_UNKNOWN_PID);
        if(n!=1)return nack(V51_NR_FORMAT);
        if(!selection(p,family,r[0]))return nack(V51_NR_RANGE);
        t.selected[family]=r[0];
    }else return nack(pid>=0x0340&&pid<=0x0348?V51_NR_UNSUPPORTED_CC:V51_NR_UNKNOWN_PID);
    /* Product policy: reject contradictory min/max, never silently clamp. */
    if(p->min_supported&&p->max_supported&&(t.min_up>t.max||t.min_down>t.max))return nack(V51_NR_RANGE);
    *staged=t;return ack();
}

static bool dimmer_same(const v51_dimmer_state_t *a,const v51_dimmer_state_t *b){
    return a->min_up==b->min_up&&a->min_down==b->min_down&&a->max==b->max&&
        a->on_below==b->on_below&&!memcmp(a->selected,b->selected,sizeof(a->selected));
}
static bool dimmer_state_valid(const v51_dimmer_profile_t *p,const v51_dimmer_state_t *s){
    if(p->min_supported){
        if(p->fixed_min_only){
            if(s->min_up&&s->min_up!=p->fixed_min)return false;
        }else if(!between(s->min_up,p->min_lo,p->min_hi))return false;
        if(p->split){if(!between(s->min_down,p->min_lo,p->min_hi))return false;}
        else if(s->min_down!=s->min_up)return false;
    }
    if(p->max_supported&&!between(s->max,p->max_lo,p->max_hi))return false;
    if(p->min_supported&&p->max_supported&&(s->min_up>s->max||s->min_down>s->max))return false;
    for(unsigned family=0;family<3;family++)
        if(p->count[family]&&!selection(p,family,s->selected[family]))return false;
    return true;
}
v51_dimmer_outcome_t v51_dimmer_backend_get(const v51_dimmer_profile_t *p,
    const v51_dimmer_backend_t *b,uint16_t pid,const uint8_t *req,size_t n,
    uint8_t out[231],size_t *written,uint16_t *reason){
    v51_dimmer_state_t state;uint64_t generation;
    if(!reason||!b||!b->read||!v51_dimmer_profile_valid(p)||
       !b->read(b->ctx,&state,&generation)||!dimmer_state_valid(p,&state))return V51_DIM_BACKEND_FAULT;
    v51_r_result_t r=v51_dimmer_get(p,&state,pid,req,n,out,written);
    if(r.status!=V51_R_ACK){*reason=r.reason;return V51_DIM_NACK;}
    *reason=0;return V51_DIM_OK;
}
v51_dimmer_outcome_t v51_dimmer_backend_set(const v51_dimmer_profile_t *p,
    const v51_dimmer_backend_t *b,uint16_t pid,const uint8_t *req,size_t n,uint16_t *reason){
    v51_dimmer_state_t state,staged;uint64_t generation;
    if(!reason||!b||!b->read||!b->apply||!v51_dimmer_profile_valid(p)||
       !b->read(b->ctx,&state,&generation)||!dimmer_state_valid(p,&state))return V51_DIM_BACKEND_FAULT;
    v51_r_result_t r=v51_dimmer_prepare(p,&state,pid,req,n,&staged);
    if(r.status!=V51_R_ACK){*reason=r.reason;return V51_DIM_NACK;}
    if(dimmer_same(&state,&staged)){*reason=0;return V51_DIM_OK;}
    v51_dimmer_apply_t applied=b->apply(b->ctx,generation,&staged);
    if(applied==V51_DIM_REJECTED)return V51_DIM_BACKEND_FAULT;
    if(applied!=V51_DIM_APPLIED)return V51_DIM_AMBIGUOUS;
    v51_dimmer_state_t actual;uint64_t after;
    if(!b->read(b->ctx,&actual,&after)||after==generation||!dimmer_same(&actual,&staged))
        return V51_DIM_AMBIGUOUS;
    *reason=0;return V51_DIM_OK;
}
