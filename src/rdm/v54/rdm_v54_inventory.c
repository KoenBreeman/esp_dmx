#include "rdm_v54_inventory.h"

static void put(uint8_t *p,uint64_t v,size_t n){
  while(n){p[--n]=(uint8_t)v;v>>=8;}
}
bool v54_endpoint_valid(uint16_t id){return id&&id<=0xf9ff;}
bool v54_endpoints_valid(const v54_endpoints_t *s){
  if(!s||!s->entries||!s->count||s->count>0xf9ff)return false;
  for(size_t i=0;i<s->count;++i)
    if(!v54_endpoint_valid(s->entries[i].id)||s->entries[i].type>1||
       (i&&s->entries[i-1].id>=s->entries[i].id))return false;
  return true;
}
bool v54_responders_valid(const v54_responders_t *s){
  if(!s||!v54_endpoint_valid(s->endpoint)||(s->count&&!s->uids)||s->count>65535)return false;
  for(size_t i=0;i<s->count;++i){
    uint64_t uid=s->uids[i];
    if(uid>>48||!(uid>>32)||(uid>>32)==0xffff||(uint32_t)uid==UINT32_MAX||
       (i&&s->uids[i-1]>=uid))return false;
  }
  return true;
}
static size_t capacity(size_t n,size_t header,size_t width){
  if(n>231)n=231;
  return n>=header?(n-header)/width:0;
}
static v54_page_t endpoint_page_validated(const v54_endpoints_t *s,size_t pos,uint8_t *out,size_t cap,size_t *written,size_t *next){
  if(!s||!out||!written||!next||pos>=s->count)return V54_INVALID;
  size_t header=pos?0:4,n=capacity(cap,header,3);
  if(!n)return V54_INVALID;
  if(n>s->count-pos)n=s->count-pos;
  if(!pos)put(out,s->change,4);
  for(size_t i=0;i<n;++i){put(out+header+3*i,s->entries[pos+i].id,2);out[header+3*i+2]=s->entries[pos+i].type;}
  *written=header+3*n;*next=pos+n;
  return *next==s->count?V54_FINAL:V54_MORE;
}
static v54_page_t responder_page_validated(const v54_responders_t *s,size_t pos,uint8_t *out,size_t cap,size_t *written,size_t *next){
  if(!s||!out||!written||!next||
     (s->count?pos>=s->count:pos!=0))return V54_INVALID;
  size_t header=pos?0:6,n=capacity(cap,header,6);
  if(cap<header||(!n&&s->count))return V54_INVALID;
  if(n>s->count-pos)n=s->count-pos;
  if(!pos){put(out,s->endpoint,2);put(out+2,s->change,4);}
  for(size_t i=0;i<n;++i)put(out+header+6*i,s->uids[pos+i],6);
  *written=header+6*n;*next=pos+n;
  return *next==s->count?V54_FINAL:V54_MORE;
}
bool v54_endpoint_change(const v54_endpoints_t *s,uint8_t *out,size_t cap){
  if(!v54_endpoints_valid(s)||!out||cap<4)return false;
  put(out,s->change,4);return true;
}
bool v54_responder_change(const v54_responders_t *s,uint8_t *out,size_t cap){
  if(!v54_responders_valid(s)||!out||cap<6)return false;
  put(out,s->endpoint,2);put(out+2,s->change,4);return true;
}

v54_page_t v54_endpoint_page(const v54_endpoints_t *s,size_t pos,uint8_t *out,size_t cap,size_t *written,size_t *next){
  if(!v54_endpoints_valid(s))return V54_INVALID;
  return endpoint_page_validated(s,pos,out,cap,written,next);
}
v54_page_t v54_responder_page(const v54_responders_t *s,size_t pos,uint8_t *out,size_t cap,size_t *written,size_t *next){
  if(!v54_responders_valid(s))return V54_INVALID;
  return responder_page_validated(s,pos,out,cap,written,next);
}
bool v54_view_endpoints(v54_view_t *v,const v54_endpoints_t *s,uint64_t generation){
  if(!v||!generation||!v54_endpoints_valid(s))return false;
  *v=(v54_view_t){.generation=generation,.kind=V54_VIEW_ENDPOINTS,.endpoints=*s};
  return true;
}
bool v54_view_endpoints_next(v54_view_t *out,const v54_view_t *previous,
                             const v54_endpoint_t *entries,size_t count,uint64_t generation){
  if(!out||(previous&&(previous->kind!=V54_VIEW_ENDPOINTS||!previous->generation||
      generation<=previous->generation)))return false;
  const v54_endpoints_t next={.entries=entries,.count=count};
  v54_view_t prepared;
  if(!v54_view_endpoints(&prepared,&next,generation))return false;
  if(previous){
    const v54_endpoints_t *old=&previous->endpoints;
    bool changed=old->count!=count;
    for(size_t i=0;!changed&&i<count;++i)
      changed=old->entries[i].id!=entries[i].id||old->entries[i].type!=entries[i].type;
    prepared.endpoints.change=old->change+(uint32_t)changed;
  }
  *out=prepared;
  return true;
}
bool v54_view_responders(v54_view_t *v,const v54_responders_t *s,uint64_t generation){
  if(!v||!generation||!v54_responders_valid(s))return false;
  *v=(v54_view_t){.generation=generation,.kind=V54_VIEW_RESPONDERS,.responders=*s};
  return true;
}
v54_page_t v54_view_page(const v54_view_t *v,uint64_t generation,size_t pos,uint8_t *out,size_t cap,size_t *written,size_t *next){
  if(!v||!generation||generation!=v->generation)return V54_INVALID;
  if(v->kind==V54_VIEW_ENDPOINTS)return endpoint_page_validated(&v->endpoints,pos,out,cap,written,next);
  if(v->kind==V54_VIEW_RESPONDERS)return responder_page_validated(&v->responders,pos,out,cap,written,next);
  return V54_INVALID;
}
