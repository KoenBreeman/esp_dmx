#include "rdm_v51_transaction.h"
#include "rdm_v51_wire.h"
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
#include <string.h>
#define GET 0x20u
#define SET 0x30u
#define ACK 0u
#define NACK 2u
#define OVERFLOW 3u
#define QUEUE 0x0020u
#define STATUS 0x0030u
static bool terminal(v51_tx_state_t s){return s>=V51_OK;}
static bool valid_clock(v51_tx_engine_t *e,uint64_t now){
    if(!e || !e->slots || now<e->last_now)return false;
    e->last_now=now;return true;
}
static uint64_t sat_add(uint64_t a,uint64_t b){return b>UINT64_MAX-a?UINT64_MAX:a+b;}
static void count(uint64_t *value){if(*value!=UINT64_MAX)++*value;}
static bool vendor(uint16_t pid){return pid>=0x8000 && pid<=0xffdf;}
static bool uid_valid(uint64_t uid){return uid<=UINT64_C(0xffffffffffff) && (uid&UINT32_MAX)!=UINT32_MAX;}
static v51_tx_slot_t *find_mut(v51_tx_engine_t *e,uint64_t id){
    if(!e || !id)return NULL;
    for(size_t i=0;i<e->count;i++)if(e->slots[i].state!=V51_FREE && e->slots[i].id==id)return &e->slots[i];
    return NULL;
}
const v51_tx_slot_t *v51_tx_find(const v51_tx_engine_t *e,uint64_t id){
    if(!e || !id)return NULL;
    for(size_t i=0;i<e->count;i++)if(e->slots[i].state!=V51_FREE && e->slots[i].id==id)return &e->slots[i];
    return NULL;
}
static void finish(v51_tx_slot_t *s,v51_tx_state_t state,bool uncertain){
    if(state!=V51_OK)s->length=0;
    s->state=state;
    s->quarantine=uncertain;
    s->maybe_applied=uncertain && s->request.cc==SET && s->sent>0;
}
bool v51_tx_init(v51_tx_engine_t *e,v51_tx_slot_t *slots,size_t count){
    if(!e || !slots || !count || count>SIZE_MAX/sizeof(*slots))return false;
    memset(slots,0,count*sizeof(*slots));*e=(v51_tx_engine_t){.slots=slots,.count=count};return true;
}
bool v51_tx_attach_stats(v51_tx_engine_t *e,v51_tx_stats_t *stats){
    if(!e||!e->slots||e->next_id||!stats)return false;
    e->stats=stats;return true;
}
bool v51_tx_allow_get_retry(v51_tx_engine_t *e,uint64_t id,uint8_t retries){
    v51_tx_slot_t *s=find_mut(e,id);
    if(!s||s->state!=V51_READY||s->sent||s->request.cc!=GET||
       s->request.allow_overflow||s->request.last_replay||retries>=s->request.max_requests)return false;
    switch(s->request.pid){
    case 0x0060: case 0x0082: case 0x00c0: case 0x00e0: case 0x00f0: case 0x1000:
        s->get_retries=retries;s->immediate_get=retries!=0;return true;
    default:return false;
    }
}
static bool language_letter(uint8_t byte) {
    return (byte >= 'a' && byte <= 'z') || (byte >= 'A' && byte <= 'Z');
}

// These GET replies repeat the complete selector ahead of any description.
// Other GETs, including indexed bulk reads, have independent wire contracts.
static bool echoes_selector(uint16_t pid) {
    switch (pid) {
        case 0x00d4:  // DEVICE_INFO_OFFSTAGE
        case 0x005a:  // ENUM_LABEL repeats the PID and the full 32-bit index
        case 0x0052:  // METADATA_PARAMETER_VERSION
        case 0x0051:  // PARAMETER_DESCRIPTION
        case 0x0057:  // NACK_DESCRIPTION
        case 0x00e2:  // DMX_PERSONALITY_ID
        case 0x00e1:  // DMX_PERSONALITY_DESCRIPTION
        case 0x0121:  // SLOT_DESCRIPTION
        case 0x0200:  // SENSOR_DEFINITION
        case 0x0201:  // SENSOR_VALUE
        case 0x0210:  // SENSOR_TYPE_CUSTOM
        case 0x0211:  // SENSOR_UNIT_CUSTOM
        case 0x0344:  // CURVE_DESCRIPTION
        case 0x0346:  // OUTPUT_RESPONSE_TIME_DESCRIPTION
        case 0x0348:  // MODULATION_FREQUENCY_DESCRIPTION
        case 0x0642:  // LOCK_STATE_DESCRIPTION
        case 0x1042:  // PRESET_STATUS
        case 0x1021:  // SELF_TEST_DESCRIPTION
            return true;
        default:
            return false;
    }
}

static bool device_info_valid(const uint8_t *pd, size_t length) {
    // DEVICE_INFO fields are scoped to the addressed device. The final
    // subdevice count describes the root even when the target is a child.
    if (!pd || length != 19)
        return false;
    const uint16_t footprint = ((uint16_t)pd[10] << 8) | pd[11];
    const uint16_t start = ((uint16_t)pd[14] << 8) | pd[15];
    const uint16_t children = ((uint16_t)pd[16] << 8) | pd[17];
    if (pd[12] > pd[13] || (pd[13] && !pd[12]) || children > 0xfff0)
        return false;
    return footprint ? (start >= 1 && start <= 512) : start == 0xffff;
}

// Called after the catalog has validated the exact field widths.
static bool pin_valid(const uint8_t *pd) {
    return (((uint16_t)pd[0] << 8) | pd[1]) <= 9999;
}

static bool scene_valid(const uint8_t *pd) {
    uint16_t scene = ((uint16_t)pd[0] << 8) | pd[1];
    return scene != 0 && scene != 0xffff;
}

static bool scalar_valid(uint16_t pid, const uint8_t *pd, size_t length, bool reply) {
    // E1.20 PAN_INVERT, TILT_INVERT, PAN_TILT_SWAP and IDENTIFY_DEVICE.
    if (pid == 0x0600 || pid == 0x0601 || pid == 0x0602 || pid == 0x1000)
        return pd && length == 1 && pd[0] <= 1;
    // E1.20-2025 Tables A-8, A-9 and A-11. Preserve the vendor ranges.
    if (pid == 0x0403 || pid == 0x0404 || pid == 0x1010 || pid == 0x1001) {
        if (!pd || length != 1)
            return false;
        uint8_t value = pd[0];
        if (pid == 0x1001)
            return value == 1 || value == 0xff;
        if (pid == 0x1010)
            return value <= 2 || value == 0xff;
        if (value >= 0x80 && value <= 0xdf)
            return true;
        return value <= 3 || (pid == 0x0403 && (value == 4 || value == 0x7f));
    }
    // E1.20 sections 10.6.1 and 10.6.2. Personality numbering starts at one.
    if (pid == 0x00e0)
        return pd && length == (reply ? 2u : 1u) && pd[0] && (!reply || pd[0] <= pd[1]);
    // E1.20 10.5.7/8: ACK_OVERFLOW pages contain whole language pairs.
    // Only the SET command may reset the language with two null bytes.
    if (pid == 0x00a0 || pid == 0x00b0) {
        if ((length && !pd) || (length & 1u) || (pid == 0x00b0 && length != 2))
            return false;
        if (!reply && pid == 0x00b0 && !pd[0] && !pd[1])
            return true;
        for (size_t i = 0; i < length; ++i)
            if (!language_letter(pd[i]))
                return false;
        return true;
    }
    if (pid == 0x0060 && reply)
        return device_info_valid(pd, length);
    // E1.37-5 section 4.17 embeds DEVICE_INFO after the four selectors.
    if (pid == 0x00d4 && reply)
        return pd && length == 23 && device_info_valid(pd + 4, length - 4);
    // E1.37-1 uses consecutive one-based ordinals for all three settings.
    // E1.37-1 sections 4.3-4.4. The two limit pairs are independent
    // big-endian values. Byte 8 is the curve count.
    if (pid == 0x0340 && reply)
        return pd && length == 11 && memcmp(pd, pd + 2, 2) <= 0 &&
               memcmp(pd + 4, pd + 6, 2) <= 0 &&
               pd[9] >= 1 && pd[9] <= 16 && pd[10] <= 1;
    if (pid == 0x0341)
        return pd && length == 5 && pd[4] <= 1;
    // E1.37-1 sections 3.7 and 3.9. Zero denotes the unlocked state.
    if (pid == 0x0641) {
        if (reply)
            return pd && length == 2 && pd[0] <= pd[1];
        return pd && length == 3 && pin_valid(pd);
    }
    if (pid == 0x0640)
        return pd && length == (reply ? 2u : 4u) && pin_valid(pd) &&
               (reply || pin_valid(pd + 2));
    // E1.20 Table A-7. OFF and ALL are playback commands, not capture targets.
    if (pid == 0x1030 && !reply)
        return pd && (length == 2 || length == 8) && scene_valid(pd);
    // E1.37-1 sections 3.2 and 3.6 use different one-byte domains.
    if (pid == 0x1040)
        return pd && length == 1 && (pd[0] == 0 || pd[0] == 0xff);
    if (pid == 0x1044)
        return pd && length == 1 && pd[0] <= 1;
    if (pid == 0x1041 && reply) {
        // Section 5.2. Six capability bytes, a scene limit and six min/max
        // pairs. Big-endian ordering also accepts paired FFFF sentinels.
        if (!pd || length != 32)
            return false;
        for (size_t i = 0; i < 6; ++i)
            if (pd[i] > 1)
                return false;
        for (size_t i = 8; i < length; i += 4)
            if (memcmp(pd + i, pd + i + 2, 2) > 0)
                return false;
        return true;
    }
    // E1.37-1 sections 5.3-5.4. Clearing a scene ignores the supplied times.
    if (pid == 0x1042) {
        if (!pd || length != 9)
            return false;
        if (!reply)
            return scene_valid(pd) && pd[8] <= 1;
        static const uint8_t zero_times[6] = {0};
        return pd[8] <= 2 && (pd[8] || !memcmp(pd + 2, zero_times, sizeof(zero_times)));
    }
    if (pid == 0x1043)
        return pd && length == 1 && (pd[0] <= 3 || pd[0] == 0xff);
    if (pid == 0x0343 || pid == 0x0345 || pid == 0x0347)
        return pd && length == (reply ? 2u : 1u) && pd[0] && (!reply || pd[0] <= pd[1]);
    if (pid == 0x0011 && reply)
        return pd && length == 3 && pd[2] <= 1;
    // E1.20-2025 section 10.3.6 permits ALL_CALL only on SET.
    if (pid == 0x0034)
        return reply ? (!length || (pd && !memchr(pd, 0xff, length)))
                     : (pd && length && pd[0] <= 1);
    if (pid == 0x0033)
        return pd && length == 1 && (pd[0] == 0 || (pd[0] >= 2 && pd[0] <= 4));
    if (pid == STATUS && reply) {
        if ((length && !pd) || length % 9)
            return false;
        for (size_t i = 0; i < length; i += 9) {
            uint16_t sd = ((uint16_t)pd[i] << 8) | pd[i + 1];
            uint8_t severity = pd[i + 2];
            if (sd > 0xfff0 || !((severity >= 2 && severity <= 4) ||
                                 (severity >= 0x12 && severity <= 0x14)))
                return false;
        }
    }
    // E1.37-5 Table A-2 permits partial locking only in a reply.
    if (pid == 0x0650)
        return pd && length == 1 && pd[0] <= (reply ? 2 : 1);
    if (reply && (pid == 0x1051 || pid == 0x0654 || pid == 0x1020))
        return pd && length == 1 && pd[0] <= 1;
    if (pid == 0x0653)
        return !length || (pd && !memchr(pd, 0, length));
    if (pid == 0x0500)
        return pd && length == 1 && pd[0] <= 2;
    if (pid == 0x0090 && reply)
        return pd && length == 1 && pd[0] <= 1;
    if (pid == 0x0603) {
        // E1.20-2025 Table 10-2 permits hour 24 and leap seconds through 61.
        if (!pd || length != 7)
            return false;
        uint16_t year = ((uint16_t)pd[0] << 8) | pd[1];
        return year >= 2003 && pd[2] >= 1 && pd[2] <= 12 &&
               pd[3] >= 1 && pd[3] <= 31 && pd[4] <= 24 &&
               pd[5] <= 59 && pd[6] <= 61;
    }
    if (pid == 0x00e2 && reply) {
        if (!pd || length != 5)
            return false;
        uint16_t major = ((uint16_t)pd[1] << 8) | pd[2];
        uint16_t minor = ((uint16_t)pd[3] << 8) | pd[4];
        return rdm_v51_personality_id_valid(major, minor);
    }
    if (pid == 0x0140) {
        if (!pd || length != (reply ? 4u : 2u))
            return false;
        const uint8_t *address = reply ? pd + 2 : pd;
        uint16_t base = ((uint16_t)address[0] << 8) | address[1];
        // Noncontiguous GET blocks may have a total footprint over 512.
        if (reply && base == UINT16_MAX)
            return true;
        uint16_t footprint = reply ? ((uint16_t)pd[0] << 8) | pd[1] : 0;
        return rdm_v51_block_fits(base, footprint);
    }
    if (pid == 0x00f0) {
        if (!pd || length != 2)
            return false;
        uint16_t address = ((uint16_t)pd[0] << 8) | pd[1];
        return (address >= 1 && address <= 512) || (reply && address == 0xffff);
    }
    return true;
}

// E1.37-5 LIST_TAGS pages end on tag boundaries. Prior pages have
// already passed this check and reside in the caller's result buffer.
static bool tags_valid(const v51_tx_slot_t *slot, const uint8_t *page, size_t length) {
    for (size_t offset = 0; offset < length;) {
        const uint8_t *tag = page + offset;
        const uint8_t *end = memchr(tag, 0, length - offset);
        if (!end || end - tag > 32)
            return false;
        size_t width = (size_t)(end - tag) + 1;
        for (size_t i = 0; i < slot->length + offset;) {
            const uint8_t *prior = i < slot->length ? slot->request.result + i
                                                    : page + (i - slot->length);
            size_t available = i < slot->length ? slot->length - i : slot->length + offset - i;
            const uint8_t *terminator = memchr(prior, 0, available);
            if (!terminator)
                return false;
            size_t previous_width = (size_t)(terminator - prior) + 1;
            if (previous_width == width && !memcmp(prior, tag, width))
                return false;
            i += previous_width;
        }
        offset += width;
    }
    return true;
}

// Each overflow page contains whole records. An empty page may follow a
// prefix, so use the transaction phase to locate the first record.
static bool packed_page_valid(const v51_tx_slot_t *slot, const uint8_t *pd,
                              size_t length, bool continuation) {
    const bool sub = slot->request.pid == 0x0058;
    size_t offset = continuation ? 0u : (sub ? 4u : 2u);
    if (offset && (!pd || length < offset || memcmp(pd, slot->request_copy, offset)))
        return false;
    rdm_v51_pack_record_t item;
    rdm_v51_pack_status_t status;
    while ((status = rdm_v51_pack_next(pd, length, &offset, &item)) == RDM_V51_PACK_RECORD) {
        if (sub && item.selector > 0xfff0)
            return false;
    }
    return status == RDM_V51_PACK_END;
}

bool v51_tx_submit(v51_tx_engine_t *e,const v51_tx_request_t *r,uint64_t now,uint64_t *id){
    if(!valid_clock(e,now)||!r||!id||!uid_valid(r->uid)||r->pdl>231||
       (r->pdl && !r->pd)||(r->result_capacity&&!r->result)||
       (r->cc!=GET && r->cc!=SET)||
       (!r->last_replay&&(r->pid==QUEUE||(r->pid==STATUS && r->pdl==1 && r->pd[0]==1)))||
       (r->last_replay&&((r->pid!=QUEUE&&r->pid!=STATUS)||r->cc!=GET||r->sd||
                        r->pdl!=1||r->pd[0]!=1||r->allow_overflow))||
       !r->max_requests||!r->wire_cost_us||!r->poll_interval_us||
       r->deadline_us<=now || e->next_id==UINT64_MAX)return false;
    if(r->sd>0xfff0 && !(r->sd==0xffff && r->cc==SET))return false;
    if(!r->protocol_2025 && (r->flags || r->confirmed_flags || (r->sd>512 && r->sd!=0xffff)))return false;
    if(r->flags!=rdm_v51_request_flags(r->flags,r->confirmed_flags))return false;
    rdm_v51_shape_result_t shape=rdm_v51_shape_check(r->pid,r->cc,r->sd,RDM_V51_PHASE_REQUEST,r->pdl);
    if(shape!=RDM_V51_SHAPE_OK && !(shape==RDM_V51_SHAPE_UNKNOWN_PID && vendor(r->pid) && r->vendor_contract))return false;
    // E1.20 sections 10.4.7-8. A sparse index span limits the number
    // requested, not the spacing between successive returned indices.
    if (r->pid == 0x0058 || r->pid == 0x0059) {
        bool sub = r->pid == 0x0058;
        if (r->cc == SET) {
            if (rdm_v51_pack_check_set(r->pd, r->pdl, sub, 0xfff0) != RDM_V51_PACK_VALID)
                return false;
        } else {
            const uint8_t *range = r->pd + (sub ? 4 : 2);
            uint16_t first = ((uint16_t)range[0] << 8) | range[1];
            uint16_t count = ((uint16_t)range[2] << 8) | range[3];
            if ((sub && first > 0xfff0) || !count ||
                (count != 0xffff && (uint32_t)first + count > (sub ? 0xfff1u : 0xffffu)))
                return false;
        }
    }
    if (r->cc == GET && r->pid == 0x00d4) {
        uint16_t child = ((uint16_t)r->pd[1] << 8) | r->pd[2];
        if (!r->pd[0] || child > 512 || (!child && r->pd[3]))
            return false;
    }
    // E1.20 section 10.4.3 and E1.37-5 sections 5.3-5.4 use vendor PIDs.
    if (r->cc == GET && (r->pid == 0x0052 || r->pid == 0x0053 || r->pid == 0x005a) &&
        !vendor(((uint16_t)r->pd[0] << 8) | r->pd[1]))
        return false;
    if (r->cc == GET && r->pid == 0x0642 &&
        (!r->pd[0] || (r->lock_count_known && r->pd[0] > r->declared_lock_count)))
        return false;
    if (r->cc == SET && r->pid == 0x0641 &&
        r->lock_count_known && r->pd[2] > r->declared_lock_count)
        return false;
    if (r->cc == GET && r->pid == 0x1042 && !scene_valid(r->pd))
        return false;
    if (r->cc == GET && (r->pid == 0x0210 || r->pid == 0x0211) && r->pd[0] < 0x80)
        return false;
    if (r->cc == GET && r->pid == 0x0016 &&
        (((uint16_t)r->pd[0] << 8) | r->pd[1]) > 4096)
        return false;
    if (r->cc == GET && r->pid == STATUS && (!r->pd || r->pd[0] > 4))
        return false;
    if (r->cc == GET && (r->pid == 0x0344 || r->pid == 0x0346 || r->pid == 0x0348) &&
        (!r->pd || !r->pd[0]))
        return false;
    if (r->cc == GET && (((r->pid == 0x00e1 || r->pid == 0x00e2) && !r->pd[0]) ||
                         (r->pid == 0x0200 && (!r->pd || r->pd[0] == 0xff))))
        return false;
    if (r->cc == SET && !scalar_valid(r->pid, r->pd, r->pdl, false))
        return false;
#ifdef ESP_DMX_V52_NETWORK
    if(r->pid>=0x700&&r->pid<=0x70d&&
       v52_ipv4_check(r->pid,r->cc,r->sd,V52_REQUEST,r->pd,r->pdl)!=V52_OK)return false;
#endif
#ifdef ESP_DMX_V54_PROPERTIES
    if(v54_property_known(r->pid)){
        size_t canonical;
        if(v54_property_request(r->pid,r->cc,r->sd,r->pd,r->pdl,&canonical)!=V54_PROPERTY_OK||
           canonical!=r->pdl)return false;
    }
#endif
#ifdef ESP_DMX_V54_CONTROLLER_INVENTORY
    if(v54_inventory_pid(r->pid)&&!v54_inventory_request(r->pid,r->pd,r->pdl))return false;
#endif
    if((r->flags & RDM_V51_FLAG_UNICODE) &&
       !rdm_v51_text_pid(r->pid,r->cc,false,r->pd,r->pdl))return false;
    if(r->allow_overflow && (r->cc!=GET || (!rdm_v51_shape_can_continue(r->pid,r->cc) && !(vendor(r->pid)&&r->vendor_contract))))return false;
    v51_tx_slot_t *free_slot=NULL;
    for(size_t i=0;i<e->count;i++){
        v51_tx_slot_t *s=&e->slots[i];
        if(s->state==V51_FREE){if(!free_slot)free_slot=s;}
        else if(s->request.uid==r->uid && (!terminal(s->state)||s->quarantine))return false;
    }
    if(!free_slot)return false;
    /* Immutable request bytes; output is caller-owned until release. */
    *free_slot=(v51_tx_slot_t){.request=*r,.id=++e->next_id,.state=V51_READY,.not_before=now};
    if(r->pdl)memcpy(free_slot->request_copy,r->pd,r->pdl);
    free_slot->request.pd=free_slot->request_copy;
    if(e->stats)count(&e->stats->admitted);
    *id=free_slot->id;return true;
}
bool v51_tx_take(v51_tx_engine_t *e,uint64_t now,uint64_t slack,v51_tx_action_t *a){
    if(!valid_clock(e,now)||!a||e->in_flight||e->next_ticket==UINT64_MAX)return false;
    for(size_t i=0;i<e->count;i++){
        v51_tx_slot_t *s=&e->slots[i];
        if(s->state==V51_FREE||terminal(s->state))continue;
        if(now>=s->request.deadline_us)finish(s,V51_TIMEOUT,s->sent>0);
        else if(s->sent>=s->request.max_requests)finish(s,V51_BUDGET,s->sent>0);
        if(e->stats&&terminal(s->state))count(&e->stats->terminal[s->state]);
    }
    for(size_t j=0;j<e->count;j++){
        size_t i=(e->cursor+j)%e->count;v51_tx_slot_t *s=&e->slots[i];
        if(s->state!=V51_READY && s->state!=V51_DEFERRED && s->state!=V51_OVERFLOW)continue;
        if(now<s->not_before||slack<s->request.wire_cost_us||
           s->request.deadline_us-now<s->request.wire_cost_us)continue;
        bool poll=s->state==V51_DEFERRED;
        *a=(v51_tx_action_t){.id=s->id,.ticket=++e->next_ticket,.uid=s->request.uid,
             .pid=poll?QUEUE:s->request.pid,.sd=poll?0:s->request.sd,
             .cc=poll?GET:s->request.cc,.flags=s->request.flags,
             .pdl=poll?1:s->request.pdl,.poll=poll};
        if(poll)a->pd[0]=s->request.protocol_2025?0:4;
        else if(a->pdl)memcpy(a->pd,s->request_copy,a->pdl);
        if(e->stats){
            count(&e->stats->actions);
            if(s->state==V51_READY&&s->sent)count(&e->stats->retries);
        }
        s->previous=s->state;s->state=V51_IN_FLIGHT;s->sent++;s->issued_us=now;
        e->in_flight=a->ticket;e->flight_index=i;e->cursor=(i+1)%e->count;return true;
    }
    return false;
}
static bool complete(v51_tx_slot_t *s,const v51_tx_reply_t *r,uint64_t now){
    bool poll=s->previous==V51_DEFERRED, continuation=s->previous==V51_OVERFLOW;
    if(s->cancel_pending){finish(s,V51_CANCELLED,true);return true;}
    if(now>=s->request.deadline_us){finish(s,V51_TIMEOUT,true);return true;}
    if(!r->wire_valid){
        if(r->no_response&&s->previous==V51_READY&&s->get_retries&&s->sent<s->request.max_requests){
            uint64_t due=sat_add(now,s->request.poll_interval_us);
            if(due<s->request.deadline_us&&s->request.deadline_us-due>=s->request.wire_cost_us){
                --s->get_retries;
                s->state=V51_READY;s->not_before=due;return true;
            }
        }
        finish(s,V51_TIMEOUT,true);return true;
    }
    if(r->uid!=s->request.uid||r->pdl>231||(r->pdl&&!r->pd)||(r->received_us>now||r->received_us<s->issued_us)){
        finish(s,V51_PROTOCOL,true);return true;
    }
    if(s->request.last_replay){
        /* Capture one replay verbatim. It is not completion of the original
         * SET/GET, and ACK_OVERFLOW here never starts another page request. */
        const bool sd_ok=r->sd<=0xfff0||(r->sd==0xffff&&r->cc==SET+1);
        const bool type_ok=r->response_type==ACK||r->response_type==NACK||r->response_type==OVERFLOW;
        if(!r->pid||!sd_ok||(r->cc!=GET+1&&r->cc!=SET+1)||!type_ok||!r->payload_valid||
           (r->pid==QUEUE&&r->response_type!=NACK)||(r->response_type==NACK&&r->pdl!=2)||
           (r->response_type==OVERFLOW&&(!r->pdl||r->cc!=GET+1))){
            finish(s,V51_PROTOCOL,true);return true;
        }
        if(r->pdl>s->request.result_capacity){finish(s,V51_NO_SPACE,false);return true;}
        if(r->pdl)memmove(s->request.result,r->pd,r->pdl);
        s->length=r->pdl;s->replay_pid=r->pid;s->replay_sd=r->sd;
        s->replay_cc=r->cc;s->replay_type=r->response_type;s->replay_message_count=r->message_count;
        finish(s,V51_OK,false);return true;
    }
    bool tuple=r->pid==s->request.pid && r->sd==s->request.sd && r->cc==s->request.cc+1;
    if(poll){
        /* External queue consumer receives even matching events. No blind RPC.
         * This engine does not own unsolicited overflow continuations. */
        if(!tuple){
            if(r->pid==QUEUE && r->response_type==NACK){finish(s,V51_PROTOCOL,true);return true;}
            if(r->response_type!=ACK && r->response_type!=NACK){finish(s,V51_PROTOCOL,true);return true;}
            if(!r->payload_valid ||
               (r->response_type==NACK && r->pdl!=2)){
                finish(s,V51_PROTOCOL,true);return true;
            }
            if(!r->queue_accepted){
                finish(s,V51_AMBIGUOUS,true);return true;
            }
            s->state=V51_DEFERRED;s->not_before=sat_add(now,s->request.poll_interval_us);return true;
        }
        /* Reject malformed queued replies before considering correlation.
         * A matching tuple is not proof of transaction ownership. */
        if(!r->payload_valid ||
           (r->response_type!=ACK && r->response_type!=NACK) ||
           (r->response_type==NACK && r->pdl!=2)){
            finish(s,V51_PROTOCOL,true);return true;
        }
        if(!r->queue_accepted || !r->correlated){
            finish(s,V51_AMBIGUOUS,true);return true;
        }
    } else if(!tuple){finish(s,V51_PROTOCOL,true);return true;}
    if(r->response_type==NACK){
        if(r->pdl!=2){finish(s,V51_PROTOCOL,true);return true;}
        s->nack=(uint16_t)((uint16_t)r->pd[0]<<8|r->pd[1]);
        finish(s,V51_NACK,continuation);return true;
    }
    if(r->response_type==RDM_V51_ACK_TIMER || r->response_type==RDM_V51_ACK_TIMER_HI_RES){
        // E1.37-5 section 4.9 ties both counter commands to the NSC packet boundary.
        if (s->immediate_get || s->request.pid == 0x0017) {
            finish(s, V51_PROTOCOL, true);
            return true;
        }
        uint64_t delay;
        if(poll||continuation||!rdm_v51_timer_decode(r->response_type,r->pd,r->pdl,s->request.flags,s->request.confirmed_flags,&delay)){
            finish(s,V51_PROTOCOL,true);return true;
        }
        s->not_before=sat_add(r->received_us,delay);
        /* Zero timer can be immediately eligible, bounded by request budget. */
        s->state=V51_DEFERRED;return true;
    }
    if((r->response_type!=ACK && r->response_type!=OVERFLOW)||!r->payload_valid||
       (r->response_type==OVERFLOW && (!s->request.allow_overflow || !r->pdl || poll))){
        finish(s,V51_PROTOCOL,true);return true;
    }
    rdm_v51_shape_result_t shape=rdm_v51_shape_check(s->request.pid,s->request.cc,s->request.sd,
        continuation?RDM_V51_PHASE_ACK_NEXT:RDM_V51_PHASE_ACK_FIRST,r->pdl);
    if(shape!=RDM_V51_SHAPE_OK && !(shape==RDM_V51_SHAPE_UNKNOWN_PID && vendor(s->request.pid)&&s->request.vendor_contract)){
        finish(s,V51_PROTOCOL,true);return true;
    }
    // E1.37-5 section 4.8: SET loops back the request, while GET returns
    // a continuous incrementing pattern of exactly the requested length.
    if (s->request.pid == 0x0016) {
        bool valid = true;
        if (s->request.cc == SET) {
            valid = r->pdl == s->request.pdl &&
                    (!r->pdl || !memcmp(r->pd, s->request_copy, r->pdl));
        } else {
            size_t expected = ((size_t)s->request_copy[0] << 8) | s->request_copy[1];
            size_t total = s->length + r->pdl;
            valid = total <= expected &&
                    (r->response_type == OVERFLOW ? total < expected : total == expected);
            for (size_t i = 0; valid && i < r->pdl; ++i)
                valid = r->pd[i] == (uint8_t)(s->length + i);
        }
        if (!valid) {
            finish(s, V51_PROTOCOL, true);
            return true;
        }
    }
    if (s->request.pid == 0x0651 && !tags_valid(s, r->pd, r->pdl)) {
        finish(s, V51_PROTOCOL, true);
        return true;
    }
    if (s->request.cc == GET && !scalar_valid(s->request.pid, r->pd, r->pdl, true)) {
        finish(s,V51_PROTOCOL,true);
        return true;
    }
    // E1.20 section 10.11.8. Only the first page carries the result PID.
    // The catalog enforces whole six-byte records on every page.
    if (s->request.pid == 0x1022) {
        // Successful overflow pages already reside in the caller's result.
        // Validate against the same enumeration even on later continuations.
        if (continuation && (s->length < 2 || !s->request.result)) {
            finish(s, V51_PROTOCOL, true);
            return true;
        }
        const uint8_t *prefix = continuation ? s->request.result : r->pd;
        uint16_t enumeration = ((uint16_t)prefix[0] << 8) | prefix[1];
        if (enumeration && !vendor(enumeration)) {
            finish(s, V51_PROTOCOL, true);
            return true;
        }
        for (size_t i = continuation ? 0u : 2u; i < r->pdl; i += 6) {
            uint8_t status = r->pd[i + 1];
            // Table 10-5 permits every nonzero vendor code when supported.
            if (!r->pd[i] || (status > 7 && status != 0xff) ||
                (!enumeration && (r->pd[i + 4] || r->pd[i + 5]))) {
                finish(s, V51_PROTOCOL, true);
                return true;
            }
        }
    }
    // E1.20 Table 10-1 applies to each record, including cleared events.
    // The catalog has already checked nine-byte alignment for every page.
    if (s->request.pid == STATUS) {
        for (size_t i = 0; i < r->pdl; i += 9) {
            if (!s->request_copy[0] || (r->pd[i + 2] & 0x0f) < s->request_copy[0]) {
                finish(s, V51_PROTOCOL, true);
                return true;
            }
        }
    }
    if (s->request.cc == GET &&
        (s->request.pid == 0x0058 || s->request.pid == 0x0059) &&
        !packed_page_valid(s, r->pd, r->pdl, continuation)) {
        finish(s, V51_PROTOCOL, true);
        return true;
    }
    // Both indices are big-endian unsigned values of the same width.
    if (s->request.pid == 0x005a && memcmp(r->pd + 2, r->pd + 6, 4) > 0) {
        finish(s, V51_PROTOCOL, true);
        return true;
    }
    // Compare both bytes for 16-bit selectors, including after ACK_TIMER.
    // METADATA_JSON carries its selector only on the first page.
    if (((s->request.cc == GET && (echoes_selector(s->request.pid) ||
          (s->request.pid == 0x0053 && !continuation))) ||
         s->request.pid == 0x0201) &&
        (!r->pd || r->pdl < s->request.pdl ||
         memcmp(r->pd, s->request_copy, s->request.pdl))) {
        finish(s,V51_PROTOCOL,true);
        return true;
    }
    // E1.20 section 10.7.2. An all-call resets multiple values. Never
    // attribute one sensor's readings to the group.
    if (s->request.cc == SET && s->request.pid == 0x0201 &&
        (s->request.sd == 0xffff || s->request_copy[0] == 0xff)) {
        for (size_t i = 1; i < r->pdl; ++i) {
            if (r->pd[i]) {
                finish(s,V51_PROTOCOL,true);
                return true;
            }
        }
    }
#ifdef ESP_DMX_V52_NETWORK
    if(s->request.pid>=0x700&&s->request.pid<=0x70d){
        if(v52_ipv4_check(s->request.pid,s->request.cc,s->request.sd,V52_ACK,r->pd,r->pdl)!=V52_OK||
           (s->request.cc==GET&&s->request.pdl&&(!r->pd||r->pdl<s->request.pdl||
            memcmp(s->request.pd,r->pd,s->request.pdl)))){
            finish(s,V51_PROTOCOL,true);return true;
        }
    }
#endif
#ifdef ESP_DMX_V54_PROPERTIES
    if(v54_property_known(s->request.pid)&&
       !v54_property_ack(s->request.pid,s->request.cc,s->request.sd,
           s->request.pd,s->request.pdl,r->pd,r->pdl,true)){
        finish(s,V51_PROTOCOL,true);return true;
    }
#endif
#ifdef ESP_DMX_V54_CONTROLLER_INVENTORY
    if(v54_inventory_pid(s->request.pid)&&
       !v54_inventory_ack(s->request.pid,s->request.pd,s->request.pdl,
           s->request.result,s->length,r->pd,r->pdl,r->response_type==OVERFLOW)){
        finish(s,V51_PROTOCOL,true);return true;
    }
#endif
    if((s->request.flags & RDM_V51_FLAG_UNICODE) &&
       !rdm_v51_text_pid(s->request.pid,s->request.cc,true,r->pd,r->pdl)){
        finish(s,V51_PROTOCOL,true);return true;
    }
    if(r->pdl>s->request.result_capacity-s->length){finish(s,V51_NO_SPACE,r->response_type==OVERFLOW);s->maybe_applied=s->request.cc==SET;return true;}
    if(r->pdl)memmove(s->request.result+s->length,r->pd,r->pdl);
    s->length+=r->pdl;
    if(r->response_type==OVERFLOW){s->state=V51_OVERFLOW;s->not_before=now;}
    else finish(s,V51_OK,false);
    return true;
}
bool v51_tx_complete(v51_tx_engine_t *e,const v51_tx_reply_t *r,uint64_t now){
    if(!e||!r||!e->in_flight||r->ticket!=e->in_flight||!valid_clock(e,now))return false;
    v51_tx_slot_t *s=&e->slots[e->flight_index];e->in_flight=0;
    const bool ok=complete(s,r,now);
    if(e->stats){
        if(r->wire_valid)count(&e->stats->replies);
        else if(r->no_response)count(&e->stats->no_response);
        if(terminal(s->state))count(&e->stats->terminal[s->state]);
    }
    return ok;
}
bool v51_tx_cancel(v51_tx_engine_t *e,uint64_t id){
    v51_tx_slot_t *s=find_mut(e,id);if(!s||terminal(s->state))return false;
    if(s->state==V51_IN_FLIGHT)s->cancel_pending=true;
    else {
        finish(s,V51_CANCELLED,s->sent>0);
        if(e->stats)count(&e->stats->terminal[V51_CANCELLED]);
    }
    return true;
}
bool v51_tx_release(v51_tx_engine_t *e,uint64_t id,bool reconciled){
    v51_tx_slot_t *s=find_mut(e,id);
    if(!s||!terminal(s->state)||(s->quarantine&&!reconciled))return false;
    memset(s,0,sizeof(*s));return true;
}
