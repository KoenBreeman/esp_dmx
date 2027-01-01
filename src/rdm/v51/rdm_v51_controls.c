#include "rdm_v51_wire.h"
#include "rdm_v51_controls.h"

bool v51_block_summary(const v51_block_member_t *m,size_t n,uint16_t *total,uint16_t *base) {
  if (!m || !n || n > V51_CONTROL_MAX_SD || !total || !base) return false;
  uint32_t sum=0;
  bool contiguous=true;
  const uint16_t first=m[0].address;
  for (size_t i=0;i<n;++i) {
    if (m[i].sd != i+1 || !m[i].footprint || m[i].footprint > 512 ||
        (m[i].address != UINT16_MAX && (!m[i].address || m[i].address > 512))) return false;
    if (first == UINT16_MAX || m[i].address != (uint32_t)first+sum ||
        (uint32_t)m[i].address+m[i].footprint-1 > 512) contiguous=false;
    sum += m[i].footprint;
    if (sum > UINT16_MAX) return false;
  }
  *total=(uint16_t)sum;
  *base=contiguous ? first : UINT16_MAX;
  return true;
}

bool v51_block_plan(const v51_block_member_t *m,size_t n,uint16_t base,
                    uint16_t *addresses,size_t capacity) {
  uint16_t total,old;
  if (!addresses || capacity<n || !v51_block_summary(m,n,&total,&old) ||
      !rdm_v51_block_fits(base, total)) return false;
  uint16_t next=base;
  for (size_t i=0;i<n;++i) {
    addresses[i]=next;
    next=(uint16_t)(next+m[i].footprint);
  }
  return true;
}

static v51_identify_member_t *find(const v51_identify_bank_t *b,uint16_t sd) {
  if (!b || !b->members) return NULL;
  for (size_t i=0;i<b->count;++i) if (b->members[i].sd==sd) return &b->members[i];
  return NULL;
}

bool v51_identify_bank_init(v51_identify_bank_t *b,v51_identify_member_t *m,size_t n) {
  if (!b || !m || !n || n>V51_CONTROL_MAX_SD+1u) return false;
  for (size_t i=0;i<n;++i)
    if (m[i].sd>V51_CONTROL_MAX_SD || (i && m[i-1].sd>=m[i].sd) ||
        m[i].timer.off_event_pending || (m[i].timer.active && m[i].timer.started_us>m[i].timer.last_us))
      return false;
  *b=(v51_identify_bank_t){.members=m,.count=n,.revision=1};
  return true;
}

bool v51_identify_bank_can_transition(const v51_identify_bank_t *b,uint16_t sd,bool active,uint64_t now) {
  const v51_identify_member_t *m=find(b,sd);
  return m && b->revision!=UINT64_MAX && now>=m->timer.last_us &&
      !(active && m->timer.off_event_pending);
}

bool v51_identify_bank_admit(v51_identify_bank_t *bank, uint16_t sd, bool active, uint64_t now,
                             v51_identify_member_action_t apply, void *ctx) {
  if (!apply || !v51_identify_bank_can_transition(bank, sd, active, now)) return false;
  if (!apply(ctx, sd)) return false;
  return v51_identify_bank_transition(bank, sd, active, now);
}

bool v51_identify_bank_transition(v51_identify_bank_t *b,uint16_t sd,bool active,uint64_t now) {
  if (!v51_identify_bank_can_transition(b,sd,active,now)) return false;
  if (!v51_identify_set(&find(b,sd)->timer,active,now)) return false;
  ++b->revision;
  return true;
}

bool v51_identify_bank_read(const v51_identify_bank_t *b,uint16_t sd,uint16_t *seconds,uint64_t *revision) {
  const v51_identify_member_t *m=find(b,sd);
  if (!m || !seconds || !revision) return false;
  *seconds=m->timer.seconds;
  *revision=b->revision;
  return true;
}

bool v51_identify_bank_timeout(v51_identify_bank_t *b,uint16_t sd,uint16_t seconds,
                               uint64_t expected,uint64_t now) {
  if (!b || !b->members || expected!=b->revision || b->revision==UINT64_MAX) return false;
  size_t selected=0;
  for (size_t i=0;i<b->count;++i) {
    v51_identify_member_t *m=&b->members[i];
    if (sd==V51_CONTROL_ALL ? m->sd!=0 : m->sd==sd) {
      if (now<m->timer.last_us) return false;
      ++selected;
    }
  }
  if (!selected) return false;
  /* P16 timeout operation cannot fail after the monotonic preflight. */
  for (size_t i=0;i<b->count;++i) {
    v51_identify_member_t *m=&b->members[i];
    if (sd==V51_CONTROL_ALL ? m->sd!=0 : m->sd==sd)
      (void)v51_identify_timeout(&m->timer,seconds,now);
  }
  ++b->revision;
  return true;
}

typedef struct {
  v51_identify_member_action_t off,event;
  void *ctx;
  uint16_t sd;
} service_context_t;
static bool off_adapter(void *ctx) {
  service_context_t *c=ctx;
  return c->off(c->ctx,c->sd);
}
static bool event_adapter(void *ctx) {
  service_context_t *c=ctx;
  return c->event(c->ctx,c->sd);
}
bool v51_identify_bank_service(v51_identify_bank_t *b,uint64_t now,
                               v51_identify_member_action_t off,
                               v51_identify_member_action_t event,void *ctx) {
  if (!b || !b->members || !off || !event || b->revision==UINT64_MAX) return false;
  for (size_t i=0;i<b->count;++i) if (now<b->members[i].timer.last_us) return false;
  bool ok=true;
  service_context_t c={.off=off,.event=event,.ctx=ctx};
  for (size_t i=0;i<b->count;++i) {
    c.sd=b->members[i].sd;
    if (!v51_identify_service(&b->members[i].timer,now,off_adapter,event_adapter,&c)) ok=false;
  }
  ++b->revision;
  return ok;
}
