#include "rdm_v52_owner.h"
#include <string.h>

static void w16(uint8_t *p,uint16_t v){p[0]=(uint8_t)(v>>8);p[1]=(uint8_t)v;}
static void w32(uint8_t *p,uint32_t v){w16(p,(uint16_t)(v>>16));w16(p+2,(uint16_t)v);}
static uint32_t r32(const uint8_t *p){return (uint32_t)p[0]<<24|(uint32_t)p[1]<<16|(uint32_t)p[2]<<8|p[3];}
static bool text_copy(uint8_t *out,size_t cap,v52_text_t text,size_t *written){
 if (text.length>cap || (text.length&&!text.bytes))return false;
 if (text.length)memcpy(out,text.bytes,text.length);
 *written=text.length;return true;
}
static const v52_interface_t *find(const v52_snapshot_t *s,uint32_t id){
 for(size_t i=0;i<s->count;++i)if(s->interfaces[i].id==id)return &s->interfaces[i];
 return NULL;
}
static bool inventory(const v52_snapshot_t *s){
 if(s->count>V52_MAX_INTERFACES||(s->count&&!s->interfaces))return false;
 for(size_t i=0;i<s->count;++i){
  uint32_t id=s->interfaces[i].id;
  if(!id||id>UINT32_C(0xffffff00))return false;
  for(size_t j=0;j<i;++j)if(s->interfaces[j].id==id)return false;
 }
 return true;
}
v52_owner_result_t v52_snapshot_get(const v52_snapshot_t *s,uint16_t pid,uint16_t sd,
    const uint8_t *request,size_t rn,uint8_t out[231],size_t *written){
 if(!s||!out||!written)return V52_OWNER_BAD_REQUEST;
 v52_check_t check=v52_ipv4_check(pid,0x20,sd,V52_REQUEST,request,rn);
 if(check==V52_PID||check==V52_CC)return V52_OWNER_UNSUPPORTED;
 if(check!=V52_OK)return V52_OWNER_BAD_REQUEST;
 if(!(s->get_mask&V52_PID_BIT(pid)))return V52_OWNER_UNSUPPORTED;
 if(!inventory(s))return V52_OWNER_BAD_SNAPSHOT;
 uint8_t reply[231];size_t n=0;
 const v52_interface_t *iface=NULL;
 if(pid>=0x701&&pid<=0x706){
  iface=find(s,r32(request));
  if(!iface)return V52_OWNER_BAD_SELECTOR;
  if(!(iface->get_mask&V52_PID_BIT(pid)))return V52_OWNER_UNSUPPORTED;
  memcpy(reply,request,4);n=4;
 }
 switch(pid){
 case 0x700:
  for(size_t i=0;i<s->count;++i){w32(reply+n,s->interfaces[i].id);w16(reply+n+4,s->interfaces[i].type);n+=6;}
  break;
 case 0x701:
  if(!text_copy(reply+4,32,iface->label,&n))return V52_OWNER_BAD_SNAPSHOT;
  n+=4;break;
 case 0x702:memcpy(reply+4,iface->hardware,6);n=10;break;
 case 0x703:reply[4]=(uint8_t)iface->dhcp;n=5;break;
 case 0x704:reply[4]=(uint8_t)iface->zeroconf;n=5;break;
 case 0x705:w32(reply+4,iface->current);reply[8]=iface->current_prefix;reply[9]=iface->dhcp_status;n=10;break;
 case 0x706:w32(reply+4,iface->configured);reply[8]=iface->configured_prefix;n=9;break;
 case 0x70a:
  if(s->route_id&&!find(s,s->route_id))return V52_OWNER_BAD_SNAPSHOT;
  w32(reply,s->route_id);w32(reply+4,s->route);n=8;break;
 case 0x70b:
  if(request[0]>2||!(s->dns_available&(1u<<request[0])))return V52_OWNER_BAD_SELECTOR;
  reply[0]=request[0];w32(reply+1,s->dns[request[0]]);n=5;break;
 case 0x70c:if(!text_copy(reply,63,s->hostname,&n))return V52_OWNER_BAD_SNAPSHOT;break;
 case 0x70d:if(!text_copy(reply,231,s->domain,&n))return V52_OWNER_BAD_SNAPSHOT;break;
 default:return V52_OWNER_UNSUPPORTED;
 }
 if(v52_ipv4_check(pid,0x20,sd,V52_ACK,reply,n)!=V52_OK)return V52_OWNER_BAD_SNAPSHOT;
 memcpy(out,reply,n);*written=n;
 return V52_OWNER_OK;
}

bool v52_mutation_init(v52_mutation_t *m,const v52_mutation_ops_t *ops,bool enabled){
 if(!m||!ops||(enabled&&(!ops->prepare||!ops->commit||!ops->cancel)))return false;
 *m=(v52_mutation_t){.ops=*ops,.enabled=enabled};return true;
}
v52_owner_result_t v52_mutation_prepare(v52_mutation_t *m,uint16_t pid,uint16_t sd,
                                       const uint8_t *pd,size_t n,bool broadcast){
 if(!m)return V52_OWNER_BAD_REQUEST;
 if(m->pending)return V52_OWNER_BUSY;
 if(!m->enabled||broadcast||(sd==65535&&!m->ops.all_atomic))return V52_OWNER_UNSUPPORTED;
 v52_check_t c=v52_ipv4_check(pid,0x30,sd,V52_REQUEST,pd,n);
 if(c==V52_PID||c==V52_CC)return V52_OWNER_UNSUPPORTED;
 if(c!=V52_OK)return V52_OWNER_BAD_REQUEST;
 if(!(m->ops.set_mask&V52_PID_BIT(pid)))return V52_OWNER_UNSUPPORTED;
 uint64_t ticket;
 if(!m->ops.prepare(m->ops.ctx,pid,sd,pd,n,&ticket))return V52_OWNER_REJECTED;
 m->ticket=ticket;m->pending=true;
 return V52_OWNER_OK;
}
v52_owner_result_t v52_mutation_finish(v52_mutation_t *m,bool response_confirmed){
 if(!m||!m->pending)return V52_OWNER_BAD_REQUEST;
 uint64_t ticket=m->ticket;
 m->pending=false;m->ticket=0;
 if(!response_confirmed){m->ops.cancel(m->ops.ctx,ticket);return V52_OWNER_CANCELLED;}
 v52_owner_result_t result=m->ops.commit(m->ops.ctx,ticket);
 return result==V52_OWNER_OK||result==V52_OWNER_ROLLED_BACK||result==V52_OWNER_AMBIGUOUS ?
    result : V52_OWNER_AMBIGUOUS;
}
