#include "rdm_v51_status.h"
#define MARK_NONE 0u
#define MARK_STAGED 1u
#define MARK_SENT 2u
static bool record_type(uint8_t t){return(t>=2&&t<=4)||(t>=0x12&&t<=0x14);}
bool v51_status_requested(uint8_t r){return r<=4;}
bool v51_status_threshold_valid(uint8_t t){return t==0||(t>=2&&t<=4);}
bool v51_status_matches(uint8_t r,uint8_t t){return r>=2&&r<=4&&record_type(t)&&(t&15)>=r;}
bool v51_status_init(v51_status_t *s,v51_status_record_t *records,size_t cap){
    if(!s||(!records&&cap))return false;
    *s=(v51_status_t){.records=records,.capacity=cap};return true;
}
bool v51_status_report(v51_status_t *s,uint8_t threshold,uint16_t sd,uint8_t t,uint16_t id,int16_t d1,int16_t d2){
    if(!s||sd>0xfff0||id>0xffdf||!record_type(t)||!v51_status_threshold_valid(threshold))return false;
    if(!v51_status_matches(threshold,t))return true;
    if(s->count==s->capacity||s->sequence==UINT64_MAX)return false;
    s->records[s->count++]=(v51_status_record_t){sd,id,d1,d2,t,MARK_NONE,++s->sequence};return true;
}
bool v51_status_confirm_previous(v51_status_t *s,uint8_t req){
    if(!s||s->pending||!v51_status_requested(req))return false;
    if(req==V51_STATUS_LAST||!s->has_sent)return true;
    size_t dst=0;
    for(size_t i=0;i<s->count;i++)if(s->records[i].mark!=MARK_SENT)s->records[dst++]=s->records[i];
    s->count=dst;s->has_sent=false;return true;
}
static void w16(uint8_t *p,uint16_t n){p[0]=(uint8_t)(n>>8);p[1]=(uint8_t)n;}
bool v51_status_page(v51_status_t *s,uint8_t req,uint64_t upper,uint8_t out[225],size_t *len,bool *more,uint64_t *tok){
    if(!s||s->pending||req==V51_STATUS_LAST||!v51_status_requested(req)||!out||!len||!more||!tok||s->token==UINT64_MAX)return false;
    size_t n=0;*more=false;
    for(size_t i=0;req!=V51_STATUS_NONE&&i<s->count;i++){
        v51_status_record_t *r=&s->records[i];
        if(r->mark!=MARK_NONE||r->sequence>upper||!v51_status_matches(req,r->type))continue;
        if(n==225){*more=true;break;}
        w16(out+n,r->sd);out[n+2]=r->type;w16(out+n+3,r->id);w16(out+n+5,(uint16_t)r->data1);w16(out+n+7,(uint16_t)r->data2);
        n+=9;r->mark=MARK_STAGED;
    }
    *len=n;*tok=++s->token;s->pending=true;s->has_staged=n!=0;return true;
}
bool v51_status_tx_done(v51_status_t *s,uint64_t t,bool sent){
    if(!s||!s->pending||t!=s->token)return false;
    if(s->has_staged){
        for(size_t i=0;i<s->count;i++)if(s->records[i].mark==MARK_STAGED)s->records[i].mark=sent?MARK_SENT:MARK_NONE;
        if(sent)s->has_sent=true;
    }
    s->pending=false;s->has_staged=false;return true;
}
static bool in_scope(uint16_t target,uint16_t sd){return target==0xffff?sd!=0:target==sd;}
bool v51_status_clear_can_apply(const v51_status_t *s,uint16_t sd,const v51_status_record_t *p,size_t n){
    if(!s||s->pending||(sd>0xfff0&&sd!=0xffff)||(n&&!p)||n>UINT64_MAX-s->sequence)return false;
    size_t keep=0;
    for(size_t i=0;i<s->count;i++)if(!in_scope(sd,s->records[i].sd))keep++;
    if(n>s->capacity-keep)return false;
    for(size_t i=0;i<n;i++)if(!in_scope(sd,p[i].sd)||p[i].sd>0xfff0||p[i].id>0xffdf||p[i].type<2||p[i].type>4)return false;
    return true;
}
bool v51_status_clear(v51_status_t *s,uint16_t sd,const v51_status_record_t *p,size_t n){
    if(!v51_status_clear_can_apply(s,sd,p,n))return false;
    size_t dst=0;
    for(size_t i=0;i<s->count;i++)if(!in_scope(sd,s->records[i].sd))s->records[dst++]=s->records[i];
    for(size_t i=0;i<n;i++){s->records[dst]=p[i];s->records[dst].mark=MARK_NONE;s->records[dst++].sequence=++s->sequence;}
    s->count=dst;return true;
}

void v51_status_reset_delivery(v51_status_t *s){
    if(!s)return;
    for(size_t i=0;i<s->count;i++)s->records[i].mark=MARK_NONE;
    s->pending=s->has_sent=s->has_staged=false;
}
