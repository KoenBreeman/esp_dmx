#include "rdm_v51_providers.h"
#include <string.h>
#include "rdm_v51_wire.h"
static v51_r_result_t ack(void){return(v51_r_result_t){V51_R_ACK,0};}
static v51_r_result_t nack(uint16_t r){return(v51_r_result_t){V51_R_NACK,r};}
static bool tags_valid(const v51_tags_t *s){return s&&s->count<=s->capacity&&(!s->capacity||s->tags);}
static bool text(const uint8_t *pd,size_t n,v51_tag_t *out){
    size_t visible;
    if(n>32||!rdm_v51_text_valid(pd,n,true,true,&visible))return false;
    /* Preserve bytes exactly; stop at first NUL, as defined for ADD.
       Text encoding/negotiation is checked by existing text codec before this. */
    *out=(v51_tag_t){0};
    for(size_t i=0;i<visible;i++)out->data[out->len++]=pd[i];
    return true;
}
static size_t lookup(const v51_tags_t *s,const v51_tag_t *v){
    for(size_t i=0;i<s->count;i++)if(s->tags[i].len==v->len&&!memcmp(s->tags[i].data,v->data,v->len))return i;
    return s->count;
}
bool v51_tag_check(const v51_tags_t *s,const uint8_t *pd,size_t n,bool *present){
    v51_tag_t v;if(!tags_valid(s)||!present||!text(pd,n,&v)||(n&&memchr(pd,0,n)))return false;
    *present=lookup(s,&v)<s->count;return true;
}
v51_r_result_t v51_tag_prepare(const v51_tags_t *s,v51_tag_op_t op,const uint8_t *pd,size_t n,v51_tag_delta_t *d){
    if(!tags_valid(s)||!d||(op!=V51_TAG_ADD&&op!=V51_TAG_REMOVE&&op!=V51_TAG_CLEAR))return nack(V51_NR_FORMAT);
    v51_tag_t v;if(!text(pd,n,&v)||(op==V51_TAG_CLEAR&&n)||(op==V51_TAG_REMOVE&&n&&memchr(pd,0,n)))return nack(V51_NR_FORMAT);
    if(op==V51_TAG_CLEAR){*d=(v51_tag_delta_t){.op=op,.changed=s->count>0};return ack();}
    size_t i=lookup(s,&v);bool has=i<s->count;
    if(op==V51_TAG_ADD&&!has&&s->count==s->capacity)return nack(V51_NR_BUFFER);
    if(op==V51_TAG_REMOVE&&!has)return nack(V51_NR_RANGE);
    *d=(v51_tag_delta_t){op,i,v,op==V51_TAG_REMOVE||!has};return ack();
}
void v51_tag_commit(v51_tags_t *s,const v51_tag_delta_t *d){
    /* Contract: previously successful prepare, same immutable generation under lock. */
    if(!d->changed)return;
    if(d->op==V51_TAG_CLEAR)s->count=0;
    else if(d->op==V51_TAG_ADD)s->tags[s->count++]=d->value;
    else {memmove(s->tags+d->index,s->tags+d->index+1,(s->count-d->index-1)*sizeof(*s->tags));s->count--;}
}
bool v51_tag_page(const v51_tags_t *s,size_t cur,uint8_t out[231],size_t *pdl,size_t *next,bool *final){
    if(!tags_valid(s)||cur>s->count||!out||!pdl||!next||!final)return false;
    /* Preflight one page; do not rescan all remaining tags per continuation. */
    size_t end=cur,n=0;
    while(end<s->count){
        const v51_tag_t *t=&s->tags[end];size_t visible;
        if(t->len>32||!rdm_v51_text_valid(t->data,t->len,true,false,&visible))return false;
        if(t->len+1u>231-n)break;
        n+=t->len+1u;end++;
    }
    n=0;
    while(cur<end){
        const v51_tag_t *t=&s->tags[cur++];
        memcpy(out+n,t->data,t->len);n+=t->len;out[n++]=0;
    }
    *pdl=n;*next=cur;*final=cur==s->count;return true;
}
bool v51_nsc_init(v51_nsc_t *s,uint8_t supported){
    if(!s||!supported||(supported&0xc0))return false;
    *s=(v51_nsc_t){.supported=supported};return true;
}
void v51_nsc_reset(v51_nsc_t *s){if(s){uint8_t m=s->supported;*s=(v51_nsc_t){.supported=m};}}
static uint32_t inc(uint32_t n){return n<UINT32_MAX-1?n+1:UINT32_MAX-1;}
void v51_nsc_observe(v51_nsc_t *s,bool valid_start,uint32_t checksum,uint32_t slots,bool error){
    if(!s)return;
    if(error)s->errors=inc(s->errors);
    if(!valid_start)return;
    uint16_t n=(uint16_t)(slots>0xfffe?0xfffe:slots);
    s->count=inc(s->count);s->checksum=checksum;s->last=n;
    if(!s->seen||n<s->min)s->min=n;
    if(!s->seen||n>s->max)s->max=n;
    s->seen=true;
}
static void w16(uint8_t *p,uint16_t v){p[0]=(uint8_t)(v>>8);p[1]=(uint8_t)v;}
static void w32(uint8_t *p,uint32_t v){w16(p,(uint16_t)(v>>16));w16(p+2,(uint16_t)v);}
void v51_nsc_encode(const v51_nsc_t *s,uint8_t out[19]){
    uint8_t m=s->supported;out[0]=m;
    w32(out+1,m&1?s->checksum:UINT32_MAX);w32(out+5,m&2?s->count:UINT32_MAX);
    w16(out+9,m&4?s->last:UINT16_MAX);w16(out+11,m&8?s->min:UINT16_MAX);
    w16(out+13,m&16?s->max:UINT16_MAX);w32(out+15,m&32?s->errors:UINT32_MAX);
}
v51_sensor_event_t v51_sensor_event(const uint8_t mask[32],uint8_t count,uint16_t sd,
    const uint8_t pd[9],bool changed,v51_sensor_push_fn push,void *ctx){
    if(!mask||!pd||!push||sd>0xfff0||pd[0]>=count)return V51_SENSOR_INVALID;
    if(!changed||!v51_sensor_subscribed(mask,count,pd[0]))return V51_SENSOR_SKIPPED;
    return push(ctx,sd,pd)?V51_SENSOR_QUEUED:V51_SENSOR_BACKPRESSURE;
}
