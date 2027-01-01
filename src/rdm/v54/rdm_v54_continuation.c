#include "rdm_v54_continuation.h"
v54_page_t v54_stage_page(v51_cont_t *c,const v54_view_t *v,const v51_cont_key_t *k,
                         uint64_t now,uint64_t deadline,uint8_t *out,size_t cap,
                         size_t *written,uint64_t *token){
  if(!c||!v||!k||!out||!written||!token||!v->generation||
     k->generation!=v->generation||k->sd||k->cc!=0x20)return V54_INVALID;
  if(v->kind==V54_VIEW_ENDPOINTS){
    if(k->pid!=0x0900||k->pdl)return V54_INVALID;
  }else if(v->kind==V54_VIEW_RESPONDERS){
    if(k->pid!=0x090b||k->pdl!=2||!k->pd||
       ((uint16_t)k->pd[0]<<8|k->pd[1])!=v->responders.endpoint)return V54_INVALID;
  }else return V54_INVALID;
  size_t pos,n,next;
  if(!v51_cont_open(c,k,now,deadline,&pos))return V54_INVALID;
  v54_page_t result=v54_view_page(v,k->generation,pos,out,cap,&n,&next);
  if(result==V54_INVALID||!v51_cont_stage(c,next,result==V54_FINAL,now,token)){
    v51_cont_abort(c);return V54_INVALID;
  }
  *written=n;return result;
}
