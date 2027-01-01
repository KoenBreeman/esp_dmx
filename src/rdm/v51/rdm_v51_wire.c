#include "rdm_v51_wire.h"
#include <string.h>

uint8_t rdm_v51_request_flags(uint8_t wanted, uint8_t confirmed) {
  return (uint8_t)(wanted & confirmed & RDM_V51_FLAG_KNOWN);
}
bool rdm_v51_flags_allowed(uint8_t requested, uint8_t supported) {
  return (requested & RDM_V51_FLAG_KNOWN & (uint8_t)~supported) == 0;
}
bool rdm_v51_timer_encode(uint32_t ms, uint8_t requested, uint8_t supported,
                          rdm_v51_timer_wire_t *out) {
  if (!out || !ms || ms > UINT32_C(6553500) ||
      !rdm_v51_flags_allowed(requested, supported)) return false;
  const bool fine = (requested & supported & RDM_V51_FLAG_HIRES) && ms <= UINT16_MAX;
  const uint16_t units = (uint16_t)(fine ? ms : (ms + 99u) / 100u);
  const rdm_v51_timer_wire_t timer = {
    .response_type = fine ? RDM_V51_ACK_TIMER_HI_RES : RDM_V51_ACK_TIMER,
    .pd = {(uint8_t)(units >> 8), (uint8_t)units},
    .delay_us = (uint64_t)units * (fine ? UINT64_C(1000) : UINT64_C(100000)),
  };
  *out = timer;
  return true;
}
bool rdm_v51_timer_decode(uint8_t type, const uint8_t *pd, size_t pdl,
                          uint8_t requested, uint8_t confirmed, uint64_t *delay_us) {
  if (!pd || !delay_us || pdl != 2) return false;
  const bool fine = type == RDM_V51_ACK_TIMER_HI_RES;
  if (type != RDM_V51_ACK_TIMER &&
      !(fine && (requested & confirmed & RDM_V51_FLAG_HIRES))) return false;
  *delay_us = (uint64_t)(((uint16_t)pd[0] << 8) | pd[1]) *
              (fine ? UINT64_C(1000) : UINT64_C(100000));
  return true;
}
rdm_v51_pack_status_t rdm_v51_pack_next(const uint8_t *pd, size_t pdl,
                                       size_t *offset, rdm_v51_pack_record_t *record) {
  if (!offset || !record || pdl > RDM_V51_PD_MAX || *offset > pdl || (!pd && pdl))
    return RDM_V51_PACK_MALFORMED;
  const size_t remain = pdl - *offset;
  if (!remain) return RDM_V51_PACK_END;
  if (remain < 3) return RDM_V51_PACK_MALFORMED;
  const uint8_t *p = pd + *offset;
  const uint8_t len = p[2];
  if ((size_t)len > remain - 3) return RDM_V51_PACK_MALFORMED;
  *record = (rdm_v51_pack_record_t){
    .selector = (uint16_t)(((uint16_t)p[0] << 8) | p[1]), .pd = p + 3, .pdl = len,
  };
  *offset += (size_t)len + 3;
  return RDM_V51_PACK_RECORD;
}
rdm_v51_pack_check_t rdm_v51_pack_check_set(const uint8_t *pd, size_t pdl,
                                            bool sub, uint16_t last_subdevice) {
  const size_t prefix = sub ? 4u : 2u;
  size_t offset = prefix;
  rdm_v51_pack_record_t record;
  for (;;) {
    size_t start = offset;
    rdm_v51_pack_status_t status = rdm_v51_pack_next(pd, pdl, &offset, &record);
    if (status == RDM_V51_PACK_END) return RDM_V51_PACK_VALID;
    if (status != RDM_V51_PACK_RECORD) return RDM_V51_PACK_BAD_FRAME;
    if (sub && record.selector > last_subdevice) return RDM_V51_PACK_BAD_SELECTOR;
    // The scan is bounded by one SET packet. Audit before staging any item.
    size_t prior = prefix;
    while (prior < start) {
      rdm_v51_pack_record_t prev;
      if (rdm_v51_pack_next(pd, start, &prior, &prev) != RDM_V51_PACK_RECORD)
        return RDM_V51_PACK_BAD_FRAME;
      if (prev.selector == record.selector) return RDM_V51_PACK_BAD_SELECTOR;
    }
  }
}

bool rdm_v51_pack_append(uint8_t *out, size_t cap, size_t *used,
                         uint16_t selector, const uint8_t *pd, size_t pdl) {
  if (!out || !used || cap > RDM_V51_PD_MAX || *used > cap || (pdl && !pd) ||
      pdl > UINT8_MAX || cap - *used < 3 || pdl > cap - *used - 3) return false;
  uint8_t *p = out + *used;
  /* Input may overlap destination; copy before writing selector and length. */
  if (pdl) memmove(p + 3, pd, pdl);
  p[0] = (uint8_t)(selector >> 8); p[1] = (uint8_t)selector; p[2] = (uint8_t)pdl;
  *used += pdl + 3;
  return true;
}

bool rdm_v51_text_valid(const uint8_t *s,size_t n,bool unicode,bool incoming,size_t *visible){
  if ((!s&&n)||!visible||n>RDM_V51_PD_MAX)return false;
  size_t i=0;
  while(i<n){
    uint8_t c=s[i++];
    if(c==0){if(!incoming)return false;*visible=i-1;return true;}
    if(c<0x80)continue;
    if(!unicode)return false;
    size_t tail;uint8_t lo=0x80,hi=0xbf;
    if(c>=0xc2&&c<=0xdf)tail=1;
    else if(c>=0xe0&&c<=0xef){tail=2;if(c==0xe0)lo=0xa0;if(c==0xed)hi=0x9f;}
    else if(c>=0xf0&&c<=0xf4){tail=3;if(c==0xf0)lo=0x90;if(c==0xf4)hi=0x8f;}
    else return false;
    if(n-i<tail||s[i]<lo||s[i]>hi)return false;
    ++i;
    while(--tail){if(s[i]<0x80||s[i]>0xbf)return false;++i;}
  }
  *visible=n;return true;
}
#ifdef ESP_DMX_V51_UNICODE
bool rdm_v51_label_store(char out[33],const char *source,size_t size){
  size_t visible;
  if(!out||!source||size>33||
      !rdm_v51_text_valid((const uint8_t *)source,size,true,true,&visible)||
      visible>32)return false;
  memmove(out,source,visible);
  memset(out+visible,0,33-visible);
  return true;
}
#endif
bool rdm_v51_text_select(const uint8_t *ascii,size_t an,const uint8_t *utf8,size_t un,
    bool unicode,size_t limit,const uint8_t **selected,size_t *length){
  size_t visible;
  if(!selected||!length||limit>RDM_V51_PD_MAX||(!ascii&&an)||(!utf8&&un))return false;
  /* Explicit application-provided alternative, ASCII-only remains valid UTF-8. */
  const uint8_t *s=unicode&&utf8?utf8:ascii;
  size_t n=unicode&&utf8?un:an;
  if(!s||n>limit||!rdm_v51_text_valid(s,n,unicode,false,&visible))return false;
  *selected=s;*length=n;return true;
}
bool rdm_v51_text_pid(uint16_t pid,uint8_t cc,bool response,const uint8_t *pd,size_t pdl){
  size_t offset=0,visible;
  if(pid>=0x0651u&&pid<=0x0655u){
    if((pdl&&!pd)||pdl>231)return false;
    if(pid==0x0651u){
      if(cc!=0x20u)return false;
      if(!response)return pdl==0;
      /* E1.37-5: each page contains complete NUL-delimited tags.
       * Do not treat a page as one string or join a split tag. */
      return rdm_v51_tag_page_text_valid(pd,pdl,true);
    }
    if(pid==0x0654u){
      if(cc!=0x20u)return false;
      if(response)return pdl==1&&pd[0]<=1;
      return pdl<=32&&rdm_v51_text_valid(pd,pdl,true,false,&visible);
    }
    if(cc!=0x30u)return false;
    if(response||pid==0x0655u)return pdl==0;
    return pdl<=32&&rdm_v51_text_valid(pd,pdl,true,pid==0x0652u,&visible);
  }

  if(cc==0x30u){
    if(pid!=0x0082u)return false;
    if(response)return pdl==0;
  }else if(cc==0x20u){
    size_t limit;
    if(!rdm_v51_label_layout(pid,&offset,&limit))return false;
    if(!response)return true; /* Existing PID shape checks request fields. */
    if(pdl<offset||pdl-offset>limit||(!pd&&pdl))return false;
    return rdm_v51_text_valid(pd?pd+offset:NULL,pdl-offset,true,true,&visible);
  }else return false;
  if(pdl<offset||pdl-offset>32||(!pd&&pdl))return false;
  return rdm_v51_text_valid(pd?pd+offset:NULL,pdl-offset,true,response,&visible);
}

bool rdm_v51_label_layout(uint16_t pid,size_t *prefix,size_t *limit){
  if(!prefix||!limit)return false;
  size_t p=0,l=32;
  switch(pid){
    case 0x0031:case 0x0080:case 0x0081:case 0x0082:case 0x00c0:case 0x00c2:break;
    case 0x0051:p=20;break;
    case 0x0057:case 0x0121:p=2;break;
    case 0x005a:p=10;break;
    case 0x00d3:l=231;break;
    case 0x00e1:p=3;break;
    case 0x0200:p=13;break;
    case 0x0210:case 0x0211:case 0x0344:case 0x0346:case 0x0642:case 0x1021:p=1;break;
    case 0x0348:p=5;break;
    default:return false;
  }
  *prefix=p;*limit=l;return true;
}
bool rdm_v51_label_response(uint16_t pid,const uint8_t *pd,size_t n,bool unicode){
  size_t prefix,limit,visible;
  if(!rdm_v51_label_layout(pid,&prefix,&limit)||(!pd&&n)||n<prefix||n-prefix>limit)return false;
  return rdm_v51_text_valid(pd?pd+prefix:NULL,n-prefix,unicode,false,&visible);
}

bool rdm_v51_tag_page_text_valid(const uint8_t *pd,size_t n,bool unicode){
  if((n&&!pd)||n>231)return false;
  size_t start=0,visible;
  for(size_t i=0;i<n;++i)if(pd[i]==0){
    if(i-start>32||!rdm_v51_text_valid(pd+start,i-start,unicode,false,&visible))return false;
    start=i+1;
  }
  return start==n;
}
