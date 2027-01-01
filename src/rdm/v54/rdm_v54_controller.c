#include "rdm_v54_controller.h"
#include <string.h>

static uint64_t read_be(const uint8_t *p,size_t n){
  uint64_t value=0;
  while(n--)value=(value<<8)|*p++;
  return value;
}
bool v54_inventory_pid(uint16_t pid){
  return pid==0x0900||pid==0x0901||pid==0x090b||pid==0x090c;
}
bool v54_inventory_list(uint16_t pid){return pid==0x0900||pid==0x090b;}
static bool responders(uint16_t pid){return pid==0x090b||pid==0x090c;}
bool v54_inventory_shape(uint16_t pid,bool request,bool continuation,size_t pdl){
  if(!v54_inventory_pid(pid)||pdl>231)return false;
  if(request)return !continuation&&pdl==(responders(pid)?2u:0u);
  if(!v54_inventory_list(pid))
    return !continuation&&pdl==(responders(pid)?6u:4u);
  size_t width=responders(pid)?6:3;
  size_t prefix=continuation?0:(responders(pid)?6:4);
  return pdl>=prefix&&(!continuation||pdl>=width)&&
      (responders(pid)||pdl>=prefix+width)&&(pdl-prefix)%width==0;
}
bool v54_inventory_request(uint16_t pid,const uint8_t *pd,size_t pdl){
  return v54_inventory_shape(pid,true,false,pdl)&&
      (!pdl||(pd&&v54_endpoint_valid((uint16_t)read_be(pd,2))));
}
static bool entry_valid(bool uid,const uint8_t *p){
  if(!uid)return v54_endpoint_valid((uint16_t)read_be(p,2))&&p[2]<=1;
  uint64_t v=read_be(p,6);
  return (v>>32)!=0&&(v>>32)!=0xffff&&(uint32_t)v!=UINT32_MAX;
}
bool v54_inventory_ack(uint16_t pid,const uint8_t *selector,size_t selector_size,
                       const uint8_t *prior,size_t prior_size,
                       const uint8_t *pd,size_t pdl,bool more){
  if(!v54_inventory_request(pid,selector,selector_size)||!pd||
     (prior_size&&!prior)||!v54_inventory_shape(pid,false,prior_size!=0,pdl))
    return false;
  bool uid=responders(pid);
  size_t header=uid?6:4,width=uid?6:3,key=uid?6:2;
  if(uid&&!prior_size&&memcmp(pd,selector,2))return false;
  if(!v54_inventory_list(pid))return !more;
  if(prior_size&&(prior_size<header+width||(prior_size-header)%width||
      (uid&&memcmp(prior,selector,2))))return false;
  size_t offset=prior_size?0:header;
  if(more&&pdl==offset)return false;
  /* Compare keys only: endpoint type changes do not make a duplicate legal.
   * Do not assume the remote sender uses our native provider's sorted order. */
  for(size_t i=offset;i<pdl;i+=width){
    if(!entry_valid(uid,pd+i))return false;
    for(size_t j=offset;j<i;j+=width)
      if(!memcmp(pd+i,pd+j,key))return false;
    for(size_t j=header;j<prior_size;j+=width)
      if(!memcmp(pd+i,prior+j,key))return false;
  }
  return true;
}
bool v54_inventory_result(uint16_t pid,const uint8_t *pd,size_t pdl,
                          v54_inventory_result_t *out){
  if(!v54_inventory_list(pid)||!pd||!out)return false;
  bool uid=responders(pid);
  size_t prefix=uid?6:4,width=uid?6:3;
  if(pdl<prefix||(!uid&&pdl<prefix+width)||(pdl-prefix)%width)return false;
  uint16_t ep=uid?(uint16_t)read_be(pd,2):0;
  if(uid&&!v54_endpoint_valid(ep))return false;
  *out=(v54_inventory_result_t){.endpoint=ep,
      .change=(uint32_t)read_be(pd+(uid?2:0),4),.count=(pdl-prefix)/width};
  return true;
}
bool v54_inventory_matches(uint16_t pid,const v54_inventory_result_t *list,
                           const uint8_t *pd,size_t pdl){
  if(!list||!pd)return false;
  if(pid==0x0900)return !list->endpoint&&pdl==4&&read_be(pd,4)==list->change;
  if(pid==0x090b)return v54_endpoint_valid(list->endpoint)&&pdl==6&&
      read_be(pd,2)==list->endpoint&&read_be(pd+2,4)==list->change;
  return false;
}
