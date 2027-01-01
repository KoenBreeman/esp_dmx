#include "rdm_v54_properties.h"
#include "rdm_v54_inventory.h"
#include "rdm/v51/rdm_v51_wire.h"
#include <string.h>

bool v54_policy_standard_status(uint8_t policy,uint8_t *status){
  if(policy>3||!status)return false;
  *status=policy?(uint8_t)(policy+1):0;return true;
}
bool v54_policy_standard_description(uint8_t policy,uint8_t *out,size_t cap,size_t *written){
  static const char *const text[]={
    "Status Type None","Status Type Advisory and higher",
    "Status Type Warning and higher","Status Type Error"
  };
  if(policy>3||!out||!written)return false;
  size_t n=strlen(text[policy]);
  if(n>cap)return false;
  memcpy(out,text[policy],n);*written=n;return true;
}
static uint16_t word(const uint8_t *p){return (uint16_t)((uint16_t)p[0]<<8|p[1]);}
static bool discovery(uint8_t v,bool set){
  return (!set&&v==0)||v==1||v==2||v==4||(v>=0x80&&v<=0xdf);
}
bool v54_property_known(uint16_t pid){
  return (pid>=0x0902&&pid<=0x090a)||(pid>=0x090d&&pid<=0x090f);
}
bool v54_property_writable(uint16_t pid){
  return (pid>=0x0902&&pid<=0x0909)||pid==0x090e;
}
static bool endpoint(uint16_t pid){
  return (pid>=0x0902&&pid<=0x0909)||pid==0x090d;
}
static bool uid(const uint8_t *p){
  uint16_t m=word(p);
  return m&&m!=0xffff&&!(p[2]==255&&p[3]==255&&p[4]==255&&p[5]==255);
}
uint16_t v54_property_shape(uint16_t pid,uint8_t cc,uint16_t sd,bool ack,size_t n){
  if(!v54_property_known(pid))return V54_PROPERTY_UNKNOWN;
  bool set=cc==0x30;
  if((cc!=0x20&&!set)||(set&&!v54_property_writable(pid)))return V54_PROPERTY_CLASS;
  if(sd&&(pid<0x090e||(sd>512&&!(set&&sd==0xffff))))return V54_PROPERTY_SD;
  if(n>V54_PROPERTY_PD_MAX)return V54_PROPERTY_FORMAT;
  size_t need=endpoint(pid)?2u:1u;
  if(!ack){
    if(pid==0x090d)need=8;
    if(pid==0x090e)need=set?1:0;
    if(set&&endpoint(pid))need=pid==0x0903?4u:3u;
    if(set&&pid==0x0905)return n>=2?V54_PROPERTY_OK:V54_PROPERTY_FORMAT;
  }else if(set)need=pid==0x090e?0u:2u;
  else {
    switch(pid){
      case 0x0902: case 0x0904: case 0x0906: case 0x0908: need=3;break;
      case 0x0903: case 0x0909: need=4;break;
      case 0x0905: return n>=2?V54_PROPERTY_OK:V54_PROPERTY_FORMAT;
      case 0x0907: need=5;break;
      case 0x090a: case 0x090f: return n>=1&&n<=33?V54_PROPERTY_OK:V54_PROPERTY_FORMAT;
      case 0x090d: need=16;break;
      case 0x090e: need=2;break;
      default: return V54_PROPERTY_UNKNOWN;
    }
  }
  return n==need?V54_PROPERTY_OK:V54_PROPERTY_FORMAT;
}
uint16_t v54_property_request(uint16_t pid,uint8_t cc,uint16_t sd,
                              const uint8_t *pd,size_t n,size_t *canonical){
  uint16_t status=v54_property_shape(pid,cc,sd,false,n);
  if(status!=V54_PROPERTY_OK)return status;
  if(!canonical||(!pd&&n))return V54_PROPERTY_FORMAT;
  bool set=cc==0x30;
  if(endpoint(pid)&&!v54_endpoint_valid(word(pd))&&!(set&&word(pd)==V54_ENDPOINT_ALL))
    return V54_PROPERTY_ENDPOINT;
  size_t used=n;
  if(set){
    switch(pid){
      case 0x0902: case 0x0906: case 0x0908:
        if(pd[2]>1)return V54_PROPERTY_RANGE;
        break;
      case 0x0903:
        if(word(pd+2)>0xf9ff)return V54_PROPERTY_RANGE;
        break;
      case 0x0904:
        if(pd[2]>2)return V54_PROPERTY_RANGE;
        break;
      case 0x0905:
        if(!rdm_v51_text_valid(pd+2,n-2,false,true,&used))return V54_PROPERTY_FORMAT;
        used+=2;
        break;
      case 0x0907:
        if(!discovery(pd[2],true))return V54_PROPERTY_ACTION;
        break;
      case 0x0909:
        if(!pd[2])return V54_PROPERTY_RANGE;
        break;
      default: break;
    }
  }else{
    if(pid==0x090a&&!pd[0])return V54_PROPERTY_RANGE;
    if(pid==0x090d&&!uid(pd+2))return V54_PROPERTY_UID;
  }
  *canonical=used;return V54_PROPERTY_OK;
}
bool v54_property_ack(uint16_t pid,uint8_t cc,uint16_t sd,
                      const uint8_t *req,size_t rn,const uint8_t *pd,size_t n,bool incoming){
  size_t canonical,visible;
  if(v54_property_request(pid,cc,sd,req,rn,&canonical)!=V54_PROPERTY_OK||
      (!pd&&n)||v54_property_shape(pid,cc,sd,true,n)!=V54_PROPERTY_OK)return false;
  if(cc==0x30)return pid==0x090e?n==0:n==2&&memcmp(req,pd,2)==0;
  size_t prefix=endpoint(pid)?2u:pid==0x090e?0u:1u;
  if(pid==0x090d)prefix=8;
  if(n<prefix||(prefix&&memcmp(pd,req,prefix)))return false;
  switch(pid){
    case 0x0902: case 0x0906: case 0x0908: return n==3&&pd[2]<=1;
    case 0x0903: return n==4&&(word(pd+2)<=0xf9ff||word(pd+2)==0xffff);
    case 0x0904: return n==3&&pd[2]<=2;
    case 0x0905: case 0x090a: case 0x090f:
      if(n-prefix>32||!rdm_v51_text_valid(pd+prefix,n-prefix,false,incoming,&visible))return false;
      if(pid==0x090f&&req[0]<4){
        uint8_t standard[32];size_t length;
        return v54_policy_standard_description(req[0],standard,sizeof(standard),&length)&&
            length==visible&&!memcmp(pd+prefix,standard,length);
      }
      return true;
    case 0x0907:
      return n==5&&discovery(pd[4],false)&&
          (pd[4]==0?word(pd+2)==0:(word(pd+2)<=0xf9ff||word(pd+2)==0xffff));
    case 0x0909: return n==4&&pd[2]&&pd[2]<=pd[3];
    case 0x090d: return n==16&&(uid(pd+10)||memcmp(pd+10,(uint8_t[6]){0},6)==0);
    case 0x090e: return n==2&&pd[1]>=4&&pd[0]<pd[1];
    default: return false;
  }
}
