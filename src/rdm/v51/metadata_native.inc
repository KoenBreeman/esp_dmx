#include "rdm/v51/native_metadata.h"
#include "rdm/v51/rdm_v51_wire.h"
#include "rdm/lease_access.h"

#define V51_PRODUCT_DETAILS 0x0070u
#define V51_BOOT_ID 0x00c1u
#define V51_BOOT_LABEL 0x00c2u
#define V51_SLOT_INFO 0x0120u
#define V51_SLOT_DESCRIPTION 0x0121u
#define V51_SLOT_DEFAULT 0x0122u
#define V51_PERSONALITY_ID 0x00e2u
#define V51_SENSOR_TYPE 0x0210u
#define V51_SENSOR_UNIT 0x0211u
#define V51_OFFSTAGE 0x00d4u

typedef struct {
  uint8_t ascii_length, utf8_length;
  bool has_utf8;
  uint8_t ascii[32], utf8[32];
} v51_metadata_label_t;

typedef struct {
  const v51_metadata_personality_t *profiles;
  size_t count;
} v51_metadata_owner_t;

typedef struct {
  const v51_metadata_sensor_label_t *labels;
  size_t count;
} v51_metadata_sensor_owner_t;

typedef struct {
  v51_offstage_lookup_t lookup;
  void *ctx;
} v51_metadata_offstage_t;

static bool v51_metadata_label_valid(const uint8_t *ascii, size_t an,
                                     const uint8_t *utf8, size_t un) {
  size_t visible;
  return ascii && an <= 32 && un <= 32 && (utf8 || !un) &&
         rdm_v51_text_valid(ascii, an, false, false, &visible) &&
         (!utf8 || rdm_v51_text_valid(utf8, un, true, false, &visible));
}

static bool v51_metadata_unicode(const rdm_header_t *h) {
#ifdef ESP_DMX_V51_UNICODE
  return (h->message_count & 1u) != 0;
#else
  (void)h;
  return false;
#endif
}

static void v51_metadata_word(uint8_t *p, uint16_t v) {
  p[0] = (uint8_t)(v >> 8);
  p[1] = (uint8_t)v;
}

static void v51_metadata_dword(uint8_t *p, uint32_t v) {
  v51_metadata_word(p,(uint16_t)(v >> 16));
  v51_metadata_word(p+2,(uint16_t)v);
}

static bool v51_metadata_id_valid(v51_metadata_personality_id_t id) {
  return rdm_v51_personality_id_valid(id.major, id.minor);
}

static const v51_metadata_slot_t *v51_metadata_find(
    const v51_metadata_personality_t *p, uint16_t offset) {
  size_t lo = 0, hi = p->count;
  while (lo < hi) {
    size_t mid = lo + (hi - lo) / 2;
    if (p->slots[mid].offset < offset) lo = mid + 1;
    else hi = mid;
  }
  return lo < p->count && p->slots[lo].offset == offset ? &p->slots[lo] : NULL;
}

static bool v51_metadata_profile_valid(const v51_metadata_personality_t *p) {
  if (p->footprint > 512 || p->count > p->footprint || (p->count && !p->slots))
    return false;
  for (size_t i = 0; i < p->count; ++i) {
    const v51_metadata_slot_t *s = &p->slots[i];
    if (s->offset >= p->footprint || (i && p->slots[i-1].offset >= s->offset) ||
        (s->type > 7 && s->type != 255) ||
        (!s->ascii && (s->ascii_length || s->utf8 || s->utf8_length)) ||
        (s->ascii && !v51_metadata_label_valid(s->ascii, s->ascii_length,
                                              s->utf8, s->utf8_length)))
      return false;
  }
  for (size_t i = 0; i < p->count; ++i) {
    const v51_metadata_slot_t *s = &p->slots[i];
    if (s->type) {
      const v51_metadata_slot_t *primary = v51_metadata_find(p, s->label_or_primary);
      if (!primary || primary->type != 0) return false;
    }
  }
  return true;
}

/* Source is immutable throughout each transfer; personality changes already
 * invalidate the shared cursor in dmx_parameter_set and responder dispatch. */
static size_t v51_metadata_page(dmx_port_t port, const rdm_header_t *h,
                                size_t count, const void *source,
                                size_t width) {
  dmx_driver_t *d = dmx_driver[port];
  size_t start = d->rdm.supported.next;
  if (start && (start >= count || d->rdm.supported.limit != count)) start = 0;
  size_t n = count - start;
  if (n > 231 / width) n = 231 / width;
  uint8_t out[231];
  for (size_t i = 0; i < n; ++i) {
    uint8_t *pd = out + i * width;
    if (h->pid == V51_PRODUCT_DETAILS) {
      v51_metadata_word(pd, ((const uint16_t *)source)[start+i]);
    } else {
      const v51_metadata_slot_t *slot = &((const v51_metadata_slot_t *)source)[start+i];
      v51_metadata_word(pd, slot->offset);
      if (width == 5) {
        pd[2] = slot->type;
        v51_metadata_word(pd+3, slot->label_or_primary);
      } else {
        pd[2] = slot->default_value;
      }
    }
  }
  size_t bytes = n * width;
  bool more = start + n < count;
  size_t written = more ? rdm_write_ack_overflow(port,h,"b",out,bytes) :
      rdm_write_ack(port,h,bytes ? "b" : NULL,bytes ? out : NULL,bytes);
  if (written != 26 + bytes) return SIZE_MAX;
  d->rdm.supported.staged = true;
  d->rdm.supported.staged_next = more ? start+n : 0;
  d->rdm.supported.staged_limit = count;
  return written;
}

static size_t v51_metadata_get(dmx_port_t port, const rdm_parameter_definition_t *def,
                               const rdm_header_t *h, const dmx_rx_lease_t *lease) {
  dmx_driver_t *d = dmx_driver[port];
  size_t request = h->pid == V51_SLOT_DESCRIPTION ? 2 :
      h->pid == V51_OFFSTAGE ? 4 :
      (h->pid == V51_PERSONALITY_ID || h->pid == V51_SENSOR_TYPE || h->pid == V51_SENSOR_UNIT) ? 1 : 0;
  if (h->cc != RDM_CC_GET_COMMAND || h->pdl != request)
    return rdm_write_nack_reason(port,h,RDM_NR_FORMAT_ERROR);
  const dmx_parameter_t *p = dmx_entry_locked(dmx_device_find(d,h->sub_device),h->pid);
  if (!p || p->definition != def || p->callback || !p->data ||
      p->type != DMX_PARAMETER_TYPE_DYNAMIC || d->device.preparing_set_all)
    return rdm_write_nack_reason(port,h,RDM_NR_HARDWARE_FAULT);
  if (h->pid == V51_PRODUCT_DETAILS) {
    if (!p->size || p->size % 2 || p->size / 2 > V51_METADATA_DETAIL_MAX)
      return rdm_write_nack_reason(port,h,RDM_NR_HARDWARE_FAULT);
    return v51_metadata_page(port,h,p->size / 2,p->data,2);
  }
  if (h->pid == V51_BOOT_ID) {
    if (p->size != sizeof(uint32_t))
      return rdm_write_nack_reason(port,h,RDM_NR_HARDWARE_FAULT);
    return rdm_write_ack(port,h,"d$",p->data,p->size);
  }
  const uint8_t *text;
  size_t length;
  if (h->pid == V51_BOOT_LABEL) {
    if (p->size != sizeof(v51_metadata_label_t))
      return rdm_write_nack_reason(port,h,RDM_NR_HARDWARE_FAULT);
    const v51_metadata_label_t *label = p->data;
    if (!v51_metadata_label_valid(label->ascii,label->ascii_length,
          label->has_utf8 ? label->utf8 : NULL,label->utf8_length) ||
        !rdm_v51_text_select(label->ascii,label->ascii_length,
          label->has_utf8 ? label->utf8 : NULL,label->utf8_length,
          v51_metadata_unicode(h),32,&text,&length))
      return rdm_write_nack_reason(port,h,RDM_NR_FORMAT_ERROR);
    return rdm_write_ack(port,h,length ? "b" : NULL,length ? text : NULL,length);
  }
  if (h->pid == V51_PERSONALITY_ID) {
    uint8_t out[5];
    if (rdm_read_pd_with_lease(port,lease,"b",out,1) != 1)
      return rdm_write_nack_reason(port,h,RDM_NR_FORMAT_ERROR);
    rdm_device_info_t info;
    size_t count = p->size / sizeof(v51_metadata_personality_id_t);
    if (p->size % sizeof(v51_metadata_personality_id_t) ||
        get_device_info_locked(port,h->sub_device,&info) != sizeof(info) ||
        count != info.personality.count)
      return rdm_write_nack_reason(port,h,RDM_NR_HARDWARE_FAULT);
    if (!out[0] || out[0] > count)
      return rdm_write_nack_reason(port,h,RDM_NR_DATA_OUT_OF_RANGE);
    v51_metadata_personality_id_t id = ((const v51_metadata_personality_id_t *)p->data)[out[0]-1];
    if (!v51_metadata_id_valid(id))
      return rdm_write_nack_reason(port,h,RDM_NR_HARDWARE_FAULT);
    v51_metadata_word(out+1,id.major);
    v51_metadata_word(out+3,id.minor);
    return rdm_write_ack(port,h,"b",out,sizeof(out));
  }
  if (h->pid == V51_SENSOR_TYPE || h->pid == V51_SENSOR_UNIT) {
    uint8_t out[33];
    if (rdm_read_pd_with_lease(port,lease,"b",out,1) != 1)
      return rdm_write_nack_reason(port,h,RDM_NR_FORMAT_ERROR);
    if (p->size != sizeof(v51_metadata_sensor_owner_t))
      return rdm_write_nack_reason(port,h,RDM_NR_HARDWARE_FAULT);
    const v51_metadata_sensor_owner_t *sensor = p->data;
    if (out[0] < 0x80u)
      return rdm_write_nack_reason(port,h,RDM_NR_DATA_OUT_OF_RANGE);
    for (size_t i = 0; i < sensor->count; ++i) {
      const v51_metadata_sensor_label_t *label = &sensor->labels[i];
      if (label->code != out[0]) continue;
      if (!rdm_v51_text_select(label->ascii,label->ascii_length,label->utf8,label->utf8_length,
                               v51_metadata_unicode(h),32,&text,&length))
        return rdm_write_nack_reason(port,h,RDM_NR_FORMAT_ERROR);
      memcpy(out+1,text,length);
      return rdm_write_ack(port,h,"b",out,length+1);
    }
    return rdm_write_nack_reason(port,h,RDM_NR_DATA_OUT_OF_RANGE);
  }
  if (h->pid == V51_OFFSTAGE) {
    uint8_t out[23];
    if (h->sub_device)
      return rdm_write_nack_reason(port,h,RDM_NR_SUB_DEVICE_OUT_OF_RANGE);
    if (rdm_read_pd_with_lease(port,lease,"b",out,4) != 4)
      return rdm_write_nack_reason(port,h,RDM_NR_FORMAT_ERROR);
    uint16_t sd = (uint16_t)((uint16_t)out[1] << 8 | out[2]);
    if (sd > 512) return rdm_write_nack_reason(port,h,RDM_NR_SUB_DEVICE_OUT_OF_RANGE);
    if (!out[0] || (!sd && out[3]))
      return rdm_write_nack_reason(port,h,RDM_NR_DATA_OUT_OF_RANGE);
    if (p->size != sizeof(v51_metadata_offstage_t))
      return rdm_write_nack_reason(port,h,RDM_NR_HARDWARE_FAULT);
    const v51_metadata_offstage_t *offstage = p->data;
    rdm_device_info_t info = {0};
    d->device.preparing_set_all = true;
    uint16_t result = offstage->lookup(offstage->ctx,out[0],sd,out[3],&info);
    d->device.preparing_set_all = false;
    if (result) {
      rdm_nr_t reason = (result == RDM_NR_SUB_DEVICE_OUT_OF_RANGE ||
          result == RDM_NR_DATA_OUT_OF_RANGE) ? (rdm_nr_t)result : RDM_NR_HARDWARE_FAULT;
      return rdm_write_nack_reason(port,h,reason);
    }
    if (info.footprint > 512 || info.sub_device_count > 512 ||
        (sd && sd > info.sub_device_count) ||
        info.personality.current != (sd ? out[3] : out[0]) ||
        info.personality.current > info.personality.count ||
        (!info.footprint && info.dmx_start_address != UINT16_MAX) ||
        (info.footprint && info.dmx_start_address != UINT16_MAX &&
          (!info.dmx_start_address || (uint32_t)info.dmx_start_address + info.footprint - 1 > 512)))
      return rdm_write_nack_reason(port,h,RDM_NR_HARDWARE_FAULT);
    out[4]=info.protocol_major;out[5]=info.protocol_minor;
    v51_metadata_word(out+6,info.model_id);
    v51_metadata_word(out+8,info.product_category);
    v51_metadata_dword(out+10,info.software_version_id);
    v51_metadata_word(out+14,info.footprint);
    out[16]=info.personality.current;out[17]=info.personality.count;
    v51_metadata_word(out+18,info.dmx_start_address);
    v51_metadata_word(out+20,info.sub_device_count);
    out[22]=info.sensor_count;
    return rdm_write_ack(port,h,"b",out,sizeof(out));
  }
  if (p->size != sizeof(v51_metadata_owner_t))
    return rdm_write_nack_reason(port,h,RDM_NR_HARDWARE_FAULT);
  const v51_metadata_owner_t *owner = p->data;
  rdm_device_info_t info;
  if (get_device_info_locked(port,h->sub_device,&info) != sizeof(info) ||
      !info.personality.current || info.personality.current > owner->count ||
      info.personality.count != owner->count)
    return rdm_write_nack_reason(port,h,RDM_NR_HARDWARE_FAULT);
  const v51_metadata_personality_t *profile = &owner->profiles[info.personality.current-1];
  if (profile->footprint != info.footprint)
    return rdm_write_nack_reason(port,h,RDM_NR_HARDWARE_FAULT);
  if (h->pid != V51_SLOT_DESCRIPTION)
    return v51_metadata_page(port,h,profile->count,profile->slots,
                             h->pid == V51_SLOT_INFO ? 5 : 3);
  uint8_t out[34];
  if (rdm_read_pd_with_lease(port,lease,"b",out,2) != 2)
    return rdm_write_nack_reason(port,h,RDM_NR_FORMAT_ERROR);
  uint16_t offset = (uint16_t)((uint16_t)out[0] << 8 | out[1]);
  const v51_metadata_slot_t *slot = v51_metadata_find(profile,offset);
  if (!slot || !slot->ascii)
    return rdm_write_nack_reason(port,h,RDM_NR_DATA_OUT_OF_RANGE);
  if (!rdm_v51_text_select(slot->ascii,slot->ascii_length,slot->utf8,slot->utf8_length,
                          v51_metadata_unicode(h),32,&text,&length))
    return rdm_write_nack_reason(port,h,RDM_NR_FORMAT_ERROR);
  memcpy(out+2,text,length);
  return rdm_write_ack(port,h,"b",out,length+2);
}

#define V51_METADATA_DEF(req_fmt,length) { .pid_cc=RDM_CC_GET, .ds=RDM_DS_NOT_DEFINED, \
  .get={.handler=v51_metadata_get,.request.format=req_fmt,.response.format="b"},.pdl_size=length }
static const rdm_parameter_definition_t v51_metadata_defs[] = {
  V51_METADATA_DEF(NULL,230), V51_METADATA_DEF(NULL,4), V51_METADATA_DEF(NULL,32),
  V51_METADATA_DEF(NULL,230), V51_METADATA_DEF("b",34), V51_METADATA_DEF(NULL,231),
  V51_METADATA_DEF("b",5), V51_METADATA_DEF("b",33), V51_METADATA_DEF("b",33), V51_METADATA_DEF("b",23)
};
#undef V51_METADATA_DEF
static const rdm_pid_t v51_metadata_pids[] = {
  V51_PRODUCT_DETAILS,V51_BOOT_ID,V51_BOOT_LABEL,V51_SLOT_INFO,V51_SLOT_DESCRIPTION,V51_SLOT_DEFAULT,
  V51_PERSONALITY_ID,V51_SENSOR_TYPE,V51_SENSOR_UNIT,V51_OFFSTAGE
};

typedef struct {void *data; size_t size;} v51_metadata_registration_t;

static bool v51_metadata_register(dmx_port_t port, rdm_sub_device_t sd,
    size_t first, size_t count, const v51_metadata_registration_t *rows) {
  DMX_DRIVER_GUARD_OR_RETURN(port,false);
  dmx_driver_t *d = _dmx_driver_guard.driver;
  if (sd > 512 || sd >= RDM_SUB_DEVICE_MAX ||
      !xSemaphoreTakeRecursive(d->mux,portMAX_DELAY)) return false;
  bool ok = false;
  dmx_device_t *dev = dmx_device_find(d,sd);
  if (!dev || d->device.preparing_set_all) goto done;
  size_t existing = 0, added = 0;
  for (size_t i = 0; i < count; ++i) {
    const dmx_parameter_t *p = dmx_entry_locked(dev,v51_metadata_pids[first+i]);
    if (p) {
      if (p->definition != &v51_metadata_defs[first+i] || p->callback ||
          p->type != DMX_PARAMETER_TYPE_DYNAMIC || p->size != rows[i].size ||
          !p->data || memcmp(p->data,rows[i].data,p->size)) goto done;
      ++existing;
    }
  }
  if (existing) {ok = existing == count; goto done;}
  for (size_t i = 0; i < count; ++i) {
    size_t j = first+i;
    if (!dmx_parameter_add(port,sd,v51_metadata_pids[j],DMX_PARAMETER_TYPE_DYNAMIC,
                           rows[i].data,rows[i].size)) goto rollback;
    ++added;
    if (!rdm_definition_set(port,sd,v51_metadata_pids[j],&v51_metadata_defs[j])) goto rollback;
  }
  ok = true;
  goto done;
rollback:
  while (added) dmx_parameter_discard_provider_tail_locked(d,dev,v51_metadata_pids[first+ --added]);
done:
  xSemaphoreGiveRecursive(d->mux);
  return ok;
}

bool rdm_v51_register_product_details(dmx_port_t port, rdm_sub_device_t sd,
                                     const uint16_t *ids, size_t count) {
  if (!ids || !count || count > V51_METADATA_DETAIL_MAX) return false;
  v51_metadata_registration_t row = {(void *)ids,count*sizeof(*ids)};
  return v51_metadata_register(port,sd,0,1,&row);
}

bool rdm_v51_register_boot_identity(dmx_port_t port, rdm_sub_device_t sd,
                                   uint32_t version,const uint8_t *ascii,
                                   size_t an,const uint8_t *utf8,size_t un) {
  if (!v51_metadata_label_valid(ascii,an,utf8,un)) return false;
  v51_metadata_label_t label;
  memset(&label,0,sizeof(label));
  label.ascii_length = (uint8_t)an;
  label.utf8_length = (uint8_t)un;
  label.has_utf8 = utf8 != NULL;
  memcpy(label.ascii,ascii,an);
  if (utf8) memcpy(label.utf8,utf8,un);
  v51_metadata_registration_t rows[] = {{&version,sizeof(version)},{&label,sizeof(label)}};
  return v51_metadata_register(port,sd,1,2,rows);
}

bool rdm_v51_register_slot_metadata(dmx_port_t port, rdm_sub_device_t sd,
                                    const v51_metadata_personality_t *profiles,
                                    size_t count) {
  DMX_DRIVER_GUARD_OR_RETURN(port,false);
  dmx_driver_t *d = _dmx_driver_guard.driver;
  if (!profiles || !count || count > 255 || sd > 512 || sd >= RDM_SUB_DEVICE_MAX ||
      !xSemaphoreTakeRecursive(d->mux,portMAX_DELAY)) return false;
  bool ok = false;
  rdm_device_info_t info;
  if (!dmx_device_find(d,sd) || d->device.preparing_set_all ||
      get_device_info_locked(port,sd,&info) != sizeof(info) || info.personality.count != count)
    goto done;
  for (size_t i = 0; i < count; ++i)
    if (!v51_metadata_profile_valid(&profiles[i]) ||
        profiles[i].footprint != dmx_get_footprint(port,(uint8_t)(i+1))) goto done;
  v51_metadata_owner_t owner;
  memset(&owner,0,sizeof(owner));
  owner.profiles = profiles;
  owner.count = count;
  v51_metadata_registration_t rows[] = {
    {&owner,sizeof(owner)},{&owner,sizeof(owner)},{&owner,sizeof(owner)}
  };
  ok = v51_metadata_register(port,sd,3,3,rows);
done:
  xSemaphoreGiveRecursive(d->mux);
  return ok;
}

bool rdm_v51_register_personality_ids(dmx_port_t port,rdm_sub_device_t sd,
    const v51_metadata_personality_id_t *ids,size_t count) {
  DMX_DRIVER_GUARD_OR_RETURN(port,false);
  dmx_driver_t *d = _dmx_driver_guard.driver;
  if (!ids || !count || count > 255 || sd > 512 || sd >= RDM_SUB_DEVICE_MAX ||
      !xSemaphoreTakeRecursive(d->mux,portMAX_DELAY)) return false;
  bool ok = false;
  rdm_device_info_t info;
  if (!dmx_device_find(d,sd) || d->device.preparing_set_all ||
      get_device_info_locked(port,sd,&info) != sizeof(info) || count != info.personality.count)
    goto done;
  for (size_t i=0;i<count;++i) if (!v51_metadata_id_valid(ids[i])) goto done;
  v51_metadata_registration_t row = {(void *)ids,count*sizeof(*ids)};
  ok = v51_metadata_register(port,sd,6,1,&row);
done:
  xSemaphoreGiveRecursive(d->mux);
  return ok;
}

bool rdm_v51_register_custom_sensor_labels(dmx_port_t port,rdm_sub_device_t sd,
    bool unit,const v51_metadata_sensor_label_t *labels,size_t count) {
  if (!labels || !count || count > 128) return false;
  for (size_t i=0;i<count;++i)
    if (labels[i].code < 0x80 || (i && labels[i-1].code >= labels[i].code) ||
        !v51_metadata_label_valid(labels[i].ascii,labels[i].ascii_length,
                                  labels[i].utf8,labels[i].utf8_length)) return false;
  v51_metadata_sensor_owner_t owner;
  memset(&owner,0,sizeof(owner));
  owner.labels=labels;owner.count=count;
  v51_metadata_registration_t row={&owner,sizeof(owner)};
  return v51_metadata_register(port,sd,unit ? 8 : 7,1,&row);
}

bool rdm_v51_register_offstage(dmx_port_t port,v51_offstage_lookup_t lookup,void *ctx) {
  if (!lookup) return false;
  v51_metadata_offstage_t owner;
  memset(&owner,0,sizeof(owner));
  owner.lookup=lookup;owner.ctx=ctx;
  v51_metadata_registration_t row={&owner,sizeof(owner)};
  return v51_metadata_register(port,0,9,1,&row);
}

#ifdef ESP_DMX_V52_FIXTURE
bool rdm_v52_register_fixture(dmx_port_t port,rdm_sub_device_t sd,
    const v51_metadata_personality_t *profiles,const v51_metadata_personality_id_t *ids,size_t count){
  DMX_DRIVER_GUARD_OR_RETURN(port,false);
  dmx_driver_t *d=_dmx_driver_guard.driver;
  if(!profiles||!ids||!count||count>255||sd>512||sd>=RDM_SUB_DEVICE_MAX||
      !xSemaphoreTakeRecursive(d->mux,portMAX_DELAY))return false;
  bool ok=false;
  rdm_device_info_t info;
  if(!dmx_device_find(d,sd)||d->device.preparing_set_all||
      get_device_info_locked(port,sd,&info)!=sizeof(info)||info.personality.count!=count)goto done;
  for(size_t i=0;i<count;i++){
    const v51_metadata_personality_t *p=profiles+i;
    if(!v51_metadata_profile_valid(p)||p->count!=p->footprint||
        p->footprint!=dmx_get_footprint(port,(uint8_t)(i+1))||!v51_metadata_id_valid(ids[i]))goto done;
  }
  v51_metadata_owner_t owner;
  memset(&owner,0,sizeof(owner));owner.profiles=profiles;owner.count=count;
  v51_metadata_registration_t rows[]={{&owner,sizeof(owner)},{&owner,sizeof(owner)},
      {&owner,sizeof(owner)},{(void *)ids,count*sizeof(*ids)}};
  ok=v51_metadata_register(port,sd,3,4,rows);
done:
  xSemaphoreGiveRecursive(d->mux);
  return ok;
}
#endif
