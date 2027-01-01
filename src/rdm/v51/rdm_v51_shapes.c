#include "rdm_v51_shapes.h"
#ifdef ESP_DMX_V52_NETWORK
#include "rdm/v52/rdm_v52_ipv4.h"
#endif
#ifdef ESP_DMX_V54_PROPERTIES
#include "rdm/v54/rdm_v54_properties.h"
#endif
#ifdef ESP_DMX_V54_CONTROLLER_INVENTORY
#include "rdm/v54/rdm_v54_controller.h"
#endif
/* Three bytes per length descriptor. 254 = unsupported phase, 255 = context. */
typedef struct { uint8_t low, high, step; } span_t;
typedef struct {
    uint16_t pid;
    uint8_t cc, scope;
    uint16_t sd_max;
    span_t req, ack, next;
} rdm_v51_command_shape_t;
#include "rdm_v51_shapes.inc"
#define COUNT (sizeof(shapes)/sizeof(shapes[0]))
static size_t lower_bound(uint16_t pid, uint8_t cc) {
    size_t l=0,r=COUNT;
    while(l<r) {
        size_t m=l+(r-l)/2;
        if(shapes[m].pid<pid || (shapes[m].pid==pid && shapes[m].cc<cc)) l=m+1;
        else r=m;
    }
    return l;
}
static const rdm_v51_command_shape_t *lookup(uint16_t pid, uint8_t cc) {
    size_t n=lower_bound(pid,cc);
    return n<COUNT && shapes[n].pid==pid && shapes[n].cc==cc ? &shapes[n] : NULL;
}
static rdm_v51_shape_result_t check_span(span_t span, size_t pdl) {
    if(span.low==254)return RDM_V51_SHAPE_BAD_PHASE;
    if(pdl>231)return RDM_V51_SHAPE_BAD_LENGTH;
    if(span.low==255)return RDM_V51_SHAPE_CONTEXT;
    if(pdl<span.low || pdl>span.high)return RDM_V51_SHAPE_BAD_LENGTH;
    if(!span.step)return pdl==span.low || pdl==span.high ? RDM_V51_SHAPE_OK : RDM_V51_SHAPE_BAD_LENGTH;
    return (pdl-span.low)%span.step==0 ? RDM_V51_SHAPE_OK : RDM_V51_SHAPE_BAD_LENGTH;
}
rdm_v51_shape_result_t rdm_v51_shape_check(uint16_t pid,uint8_t cc,
                      uint16_t sd,rdm_v51_phase_t phase,size_t pdl) {
#ifdef ESP_DMX_V52_NETWORK
    if(pid>=0x700&&pid<=0x70d){
#ifdef ESP_DMX_V52_NETWORK_SET
        if(cc!=0x20&&cc!=0x30)return RDM_V51_SHAPE_BAD_CC;
#else
        if(cc!=0x20)return RDM_V51_SHAPE_BAD_CC;
#endif
        if(sd)return RDM_V51_SHAPE_BAD_SD;
        if(phase!=RDM_V51_PHASE_REQUEST&&phase!=RDM_V51_PHASE_ACK_FIRST)return RDM_V51_SHAPE_BAD_PHASE;
        v52_check_t check=v52_ipv4_shape(pid,cc,sd,
            phase==RDM_V51_PHASE_REQUEST?V52_REQUEST:V52_ACK,pdl);
        return check==V52_OK?RDM_V51_SHAPE_OK:check==V52_CC?
            RDM_V51_SHAPE_BAD_CC:RDM_V51_SHAPE_BAD_LENGTH;
    }
#endif
#ifdef ESP_DMX_V54_PROPERTIES
    if(v54_property_known(pid)){
        if(phase!=RDM_V51_PHASE_REQUEST&&phase!=RDM_V51_PHASE_ACK_FIRST)return RDM_V51_SHAPE_BAD_PHASE;
        uint16_t status=v54_property_shape(pid,cc,sd,phase==RDM_V51_PHASE_ACK_FIRST,pdl);
        return status==V54_PROPERTY_OK?RDM_V51_SHAPE_OK:
            status==V54_PROPERTY_CLASS?RDM_V51_SHAPE_BAD_CC:
            status==V54_PROPERTY_SD?RDM_V51_SHAPE_BAD_SD:RDM_V51_SHAPE_BAD_LENGTH;
    }
#endif
#ifdef ESP_DMX_V54_CONTROLLER_INVENTORY
    if(v54_inventory_pid(pid)){
        if(cc!=0x20)return RDM_V51_SHAPE_BAD_CC;
        if(sd)return RDM_V51_SHAPE_BAD_SD;
        if(phase!=RDM_V51_PHASE_REQUEST&&phase!=RDM_V51_PHASE_ACK_FIRST&&
           (phase!=RDM_V51_PHASE_ACK_NEXT||!v54_inventory_list(pid)))return RDM_V51_SHAPE_BAD_PHASE;
        return v54_inventory_shape(pid,phase==RDM_V51_PHASE_REQUEST,
            phase==RDM_V51_PHASE_ACK_NEXT,pdl)?RDM_V51_SHAPE_OK:RDM_V51_SHAPE_BAD_LENGTH;
    }
#endif
    if(cc!=0x10 && cc!=0x20 && cc!=0x30)return RDM_V51_SHAPE_BAD_CC;
    const rdm_v51_command_shape_t *row=lookup(pid,cc);
    if(!row) {
        size_t n=lower_bound(pid,0);
        return n<COUNT && shapes[n].pid==pid ? RDM_V51_SHAPE_BAD_CC : RDM_V51_SHAPE_UNKNOWN_PID;
    }
    unsigned flag=sd==0 ? 1u : sd==0xffff ? 4u : (sd<=row->sd_max ? 2u : 0u);
    if(!(row->scope & flag))return RDM_V51_SHAPE_BAD_SD;
    switch(phase) {
        case RDM_V51_PHASE_REQUEST:return check_span(row->req,pdl);
        case RDM_V51_PHASE_ACK_FIRST:return check_span(row->ack,pdl);
        case RDM_V51_PHASE_ACK_NEXT:return check_span(row->next,pdl);
        default:return RDM_V51_SHAPE_BAD_PHASE;
    }
}
bool rdm_v51_shape_can_continue(uint16_t pid,uint8_t cc) {
#ifdef ESP_DMX_V54_CONTROLLER_INVENTORY
    if(v54_inventory_pid(pid))return cc==0x20&&v54_inventory_list(pid);
#endif
    const rdm_v51_command_shape_t *row=lookup(pid,cc);
    return row && row->next.low!=254;
}
size_t rdm_v51_shape_command_count(void) {return COUNT;}
