#include "rdm_v51_profile.h"
bool rdm_v51_start_address_valid(uint16_t address,uint16_t footprint,bool set) {
    if(footprint>512)return false;
    if(!footprint)return !set && address==0xffff;
    return address>=1 && address<=513u-footprint;
}
bool rdm_v51_sensor_selector_valid(uint8_t selector,uint8_t count,bool set) {
    if(selector==0xff)return set; /* all-call dispatch handles zero sensors separately */
    return selector<count;
}
bool rdm_v51_sensor_all_ack_valid(uint8_t requested,uint16_t sd,const uint8_t *pd,size_t pdl) {
    if(!pd || pdl!=9 || pd[0]!=requested)return false;
    if(requested==0xff || sd==0xffff)for(size_t i=1;i<9;i++)if(pd[i])return false;
    return true;
}
bool rdm_v51_metadata_pid_valid(uint16_t pid) {
    return pid>=0x8000 && pid<=0xffdf;
}
uint16_t rdm_v51_enhanced_flags(bool root,bool g,bool s,bool sub_g,bool sub_s,
    bool index_g,bool index_s,bool nonidentical,bool json) {
    return (uint16_t)((g?1:0)|(s?2:0)|(sub_g?4:0)|(sub_s?8:0)|
        (index_g?16:0)|(index_s?32:0)|(root&&nonidentical?64:0)|(json?128:0));
}
uint16_t rdm_v51_enhanced_read_flags(uint16_t flags,uint16_t sd) {
    return flags & (sd==0 ? 0x00ffu : 0x00bfu);
}
bool rdm_v51_pml_fragment(uint16_t requested,bool first,const uint8_t *pd,
    size_t pdl,const uint8_t **text,size_t *length) {
    if(!text || !length || !pd || !rdm_v51_metadata_pid_valid(requested) || pdl>231)return false;
    size_t prefix=first?2:0;
    if(first) {
        if(pdl<2 || ((uint16_t)pd[0]<<8 | pd[1])!=requested)return false;
    } else if(!pdl)return false;
    *text=pd+prefix;
    *length=pdl-prefix;
    return true;
}
