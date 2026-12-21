/* Adapted from Claude independent review tests for fix 08.
 * Updated for fixes 14/15; original review artefacts retained separately.
 * Uses the repository's own tests/isr_regression host layer, the VERBATIM
 * production ISR, real rx_pool.c, rdm/driver.c, io.c (consumer side),
 * controller/utils.c and controller/discovery.c. Only the transport edge
 * (dmx_send_num/dmx_wait_sent) is replaced by a deterministic bus simulator.
 * Controller-level evidence is separate from ISR-level publication.
 * T2 physical spacing is informational and is not certified here.
 * Not hardware: no real UART timing, collisions are a bytewise model. */
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include "isr_driver.h"
#include "rdm/controller/include/utils.h"
#include "rdm/controller/include/discovery.h"
#include "test_framework.h"
#include "rdm/lease_access.h"
#define POOL (hm_driver.rx_pool)

/* ------------------------------------------------------------ bus model */
static uint64_t devs[16]; static bool muted[16]; static int ndev;
static unsigned g_tx, g_dub_probes, g_probe_cap; static bool g_cap_hit;
static bool g_noise_always, g_corrupt_next_dub, g_bad_mute;
static unsigned g_broadcast_mutes, g_first_found_tx;
static struct { bool has; uint8_t b[64]; size_t n; int64_t delay; bool brk; int err_at; } forced;
static uint64_t u48(const uint8_t *p) { uint64_t v = 0; for (int i = 0; i < 6; ++i) v = v << 8 | p[i]; return v; }
static void put48(uint8_t *p, uint64_t v) { for (int i = 5; i >= 0; --i) { p[i] = (uint8_t)v; v >>= 8; } }
static uint64_t uid48(const rdm_uid_t *u) { return (uint64_t)u->man_id << 32 | u->dev_id; }

static void tx_done(uint16_t pid, bool bc) {         /* real TX_DONE branch, owner kept */
  TaskHandle_t owner = hm_driver.controller_owner;
  hm_driver.controller_rx_sequence_min = POOL.next_sequence;
  hm_driver.is_controller = true; hm_driver.dmx.last_controller_pid = pid;
  hm_driver.dmx.last_request_was_broadcast = bc; hm_driver.dmx.status = DMX_STATUS_SENDING;
  hm_hw_status |= DMX_INTR_TX_DONE; dmx_uart_isr(&hm_driver); hm_now_us += 100;
  hm_driver.controller_owner = owner;
}
static size_t resp_frame(uint8_t *f, const rdm_header_t *h, const uint8_t *pd, size_t pdl) {
  memset(f, 0, 260); f[0] = 0xCC; f[1] = 1; f[2] = (uint8_t)(24 + pdl);
  put48(f + 3, uid48(&h->src_uid)); put48(f + 9, uid48(&h->dest_uid));
  /* uid fields are man(2)+dev(4) big endian == 48-bit big endian */
  f[15] = h->tn; f[16] = 0 /*ACK*/; f[18] = h->sub_device >> 8; f[19] = (uint8_t)h->sub_device;
  f[20] = (uint8_t)(h->cc + 1); f[21] = h->pid >> 8; f[22] = (uint8_t)h->pid; f[23] = (uint8_t)pdl;
  if (pdl) memcpy(f + 24, pd, pdl);
  unsigned c = 0; for (size_t i = 0; i < 24 + pdl; ++i) c += f[i];
  f[24 + pdl] = c >> 8; f[25 + pdl] = (uint8_t)c; return 26 + pdl;
}
static void inject(const uint8_t *b, size_t n, int64_t delay, bool brk, int err_at) {
  hm_now_us += delay; if (brk) isr_break();
  for (size_t i = 0; i < n; ++i) {
    if ((int)i == err_at) isr_error_byte(b[i], DMX_INTR_RX_FRAMING_ERR); else isr_byte(b[i]);
  }
}
bool dmx_wait_sent(dmx_port_t p, TickType_t t) { (void)p; (void)t; return true; }
const rdm_uid_t *rdm_uid_get(dmx_port_t p) { static const rdm_uid_t u = {0x05e0, 7}; (void)p; return &u; }
size_t dmx_send_num(dmx_port_t p, size_t n) {
  (void)p; ++g_tx;
  rdm_header_t h; const bool ok = rdm_read_header_from_data(hm_driver.dmx.data, n, &h); assert(ok);
  const bool bc = rdm_uid_is_broadcast(&h.dest_uid);
  tx_done(h.pid, bc);
  if (forced.has) { inject(forced.b, forced.n, forced.delay, forced.brk, forced.err_at); return n; }
  const uint8_t *pd = hm_driver.dmx.data + 24;
  if (h.cc == RDM_CC_DISC_COMMAND && h.pid == RDM_PID_DISC_UNIQUE_BRANCH) {
    ++g_dub_probes;
    if (g_probe_cap && g_dub_probes > g_probe_cap) { g_cap_hit = true; return n; }   /* model goes quiet */
    const uint64_t lo = u48(pd), hi = u48(pd + 6);
    uint8_t acc[32]; size_t len = 0; int cnt = 0;
    for (int i = 0; i < ndev; ++i) {
      if (muted[i] || devs[i] < lo || devs[i] > hi) continue;
      uint8_t u[6]; put48(u, devs[i]); uint8_t r[32]; const size_t l = disc_response_build(r, 7, u);
      if (!cnt) { memcpy(acc, r, l); len = l; } else for (size_t k = 0; k < l; ++k) acc[k] &= r[k];
      ++cnt;
    }
    if (g_noise_always && !cnt) { uint8_t u[6] = {5, 0xe0, 9, 9, 9, 9}; len = disc_response_build(acc, 7, u); acc[len - 1] ^= 0x80; cnt = 1; }
    if (cnt && g_corrupt_next_dub) { acc[0] = 0x11; g_corrupt_next_dub = false; }
    if (cnt) inject(acc, len, 0, false, -1);
  } else if (h.cc == RDM_CC_DISC_COMMAND && h.pid == RDM_PID_DISC_UN_MUTE) {
    for (int i = 0; i < ndev; ++i) if (bc || devs[i] == uid48(&h.dest_uid)) muted[i] = false;
  } else if (h.cc == RDM_CC_DISC_COMMAND && h.pid == RDM_PID_DISC_MUTE) {
    if (bc) ++g_broadcast_mutes;
    for (int i = 0; i < ndev; ++i) if (devs[i] == uid48(&h.dest_uid)) {
      muted[i] = true; uint8_t g[260], z[2] = {0, 0};
      const size_t gl = resp_frame(g, &h, z, g_bad_mute ? 0 : 2);   /* wire: dest=controller(h.src), src=device(h.dest) */
      inject(g, gl, 0, true, -1);
    }
  }
  return n;
}

/* ----------------------------------------------------------- helpers */
static rdm_ack_t do_dub(uint64_t lo, uint64_t hi) {
  rdm_disc_unique_branch_t b = {{(uint16_t)(lo >> 32), (uint32_t)lo}, {(uint16_t)(hi >> 32), (uint32_t)hi}};
  rdm_ack_t ack = {0}; rdm_send_disc_unique_branch(0, &b, &ack);
  return ack;
}
static void sim_reset(void) {
  hm_reset(false); ndev = 0; memset(muted, 0, sizeof muted); forced.has = false; g_tx = 0;
  g_dub_probes = 0; g_probe_cap = 0; g_cap_hit = false; g_noise_always = g_corrupt_next_dub = g_bad_mute = false; g_broadcast_mutes = g_first_found_tx = 0;
}
static void settle(void) { CHECK(hm_guards == 0 && hm_leases == 0 && hm_mutex_depth == 0 && !hm_driver.controller_owner && !hm_driver.discovery_owner); }
static void dub_forced(const uint8_t *b, size_t n, int64_t delay, int err_at) {
  forced.has = true; memcpy(forced.b, b, n); forced.n = n; forced.delay = delay; forced.brk = false; forced.err_at = err_at;
}
static const uint8_t UID[6] = {0x05, 0xe0, 1, 2, 3, 4};
static const uint64_t U = 0x05e001020304ull;

/* ============ Part A: ISR-level corruption sweep (no controller) =========== */
enum { O_NOTHING, O_VALID, O_ERRFRAME, O_DMXKIND, O_FALSE_ACK };
static int classify(const uint8_t *fr, size_t n, int err_at, const uint8_t *orig, size_t on) {
  hm_reset(false); hm_driver.controller_owner = xTaskGetCurrentTaskHandle();
  tx_done(RDM_PID_DISC_UNIQUE_BRANCH, true);
  for (size_t i = 0; i < n; ++i) { if ((int)i == err_at) isr_error_byte(fr[i], DMX_INTR_RX_FRAMING_ERR); else isr_byte(fr[i]); }
  int out = O_NOTHING; dmx_rx_lease_t l;
  if (POOL.rdm_ready.count) {
    assert(dmx_rx_pool_acquire(&POOL, DMX_RX_FRAME_KIND_RDM, &l));
    if (l.metadata.error == DMX_OK) out = (l.metadata.size == on && !memcmp(l.data, orig, on)) ? O_VALID : O_FALSE_ACK;
    else out = O_ERRFRAME;
    assert(dmx_rx_pool_release(&POOL, &l));
  } else if (POOL.dmx_ready.count) out = O_DMXKIND;
  hm_driver.controller_owner = NULL; return out;
}
static void t_a_single_byte_corruption_sweep(void) {
  unsigned cnt[3][5] = {{0}};          /* [pos0 | preamble/delim | data] x outcome */
  unsigned false_ack = 0, nothing_late = 0;
  for (int pre = 0; pre <= 7; ++pre) {
    uint8_t r[32]; const size_t n = disc_response_build(r, pre, UID);
    for (size_t pos = 0; pos < n; ++pos) for (int v = 0; v < 256; ++v) {
      if (v == r[pos]) continue;
      uint8_t c[32]; memcpy(c, r, n); c[pos] = (uint8_t)v;
      const int o = classify(c, n, -1, r, n);
      const int cls = pos == 0 ? 0 : (pos <= (size_t)pre ? 1 : 2);
      ++cnt[cls][o]; if (o == O_FALSE_ACK) ++false_ack;
      if (pos >= 1 && o == O_NOTHING) ++nothing_late;
    }
  }
  INFO_VAL("sweep byte0:   nothing=%u valid=%u errframe=%u dmxkind=%u", cnt[0][0], cnt[0][1], cnt[0][2], cnt[0][3]);
  INFO_VAL("sweep preamble/delim: nothing=%u valid=%u errframe=%u dmxkind=%u", cnt[1][0], cnt[1][1], cnt[1][2], cnt[1][3]);
  INFO_VAL("sweep data/checksum:  nothing=%u valid=%u errframe=%u dmxkind=%u", cnt[2][0], cnt[2][1], cnt[2][2], cnt[2][3]);
  CHECK(false_ack == 0);                                   /* never a different UID accepted as valid */
  CHECK(cnt[2][O_ERRFRAME] > 0 && cnt[2][O_VALID] == 0);   /* data/checksum corruption always rejected */
  CHECK(cnt[2][O_NOTHING] == 0 && cnt[2][O_DMXKIND] == 0); /* ...and always visible as RDM error frame */
  INFO_VAL("corruptions at byte>=1 that stay invisible (length ambiguity): %u", nothing_late);
  /* No synthetic pool frame is required: the controller uses the separate
   * no-BREAK observation on timeout. Never route a damaged DUB to DMX. */
  CHECK(cnt[0][O_DMXKIND] == 0);
}
static void t_a_delimiter_and_preamble_edges(void) {
  uint8_t r[32]; size_t n;
  for (int pre = 1; pre <= 7; ++pre) {                      /* bad delimiter at its legal offset (pre=0 is byte 0: see B3) */
    n = disc_response_build(r, pre, UID); r[pre] = 0x11;
    CHECK(classify(r, n, -1, r, n) == O_ERRFRAME);
  }
  uint8_t e[32]; memset(e, 0xFE, 8); memcpy(e + 8, r + 8, 16);   /* eight preamble bytes: illegal */
  { int o8 = classify(e, 24, -1, e, 24); INFO_VAL("eight preambles outcome=%d", o8); CHECK(o8 == O_ERRFRAME); }
  n = disc_response_build(r, 7, UID);                        /* trailing bytes never republish */
  r[10] ^= 1; hm_reset(false); hm_driver.controller_owner = xTaskGetCurrentTaskHandle();
  tx_done(RDM_PID_DISC_UNIQUE_BRANCH, true); isr_bytes(r, n); for (int i = 0; i < 40; ++i) isr_byte(0x55);
  CHECK(POOL.rdm_ready.count == 1 && POOL.dropped_total == 0); hm_driver.controller_owner = NULL;
}
static void t_a_bad_delimiter_published_before_nominal_end(void) {
  uint8_t r[32]; const size_t n = disc_response_build(r, 7, UID); r[7] = 0x11;
  hm_reset(false); hm_driver.controller_owner = xTaskGetCurrentTaskHandle(); tx_done(RDM_PID_DISC_UNIQUE_BRANCH, true);
  size_t at = 0; for (size_t i = 0; i < n; ++i) { isr_byte(r[i]); if (!at && POOL.rdm_ready.count) at = i + 1; }
  dmx_rx_lease_t l; assert(dmx_rx_pool_acquire(&POOL, DMX_RX_FRAME_KIND_RDM, &l));
  INFO_VAL("bad delimiter: frame published after byte %zu of %zu, lease size=%zu (up to %zu bytes still on wire)", at, n, l.metadata.size, n - at);
  CHECK(at == 17 && l.metadata.size == 17); assert(dmx_rx_pool_release(&POOL, &l)); hm_driver.controller_owner = NULL;
}
static void t_a_truncated_and_noise(void) {
  uint8_t r[32]; const size_t n = disc_response_build(r, 7, UID);
  for (size_t cut = 1; cut < n; ++cut) {
    const int o = classify(r, cut, -1, r, n);
    if (cut < 17) CHECK(o == O_NOTHING);                      /* too short to judge: no frame */
    else CHECK(o == O_NOTHING || o == O_VALID);               /* 17..23 bytes of 24: waits for the rest */
  }
  /* truncated, then the next controller BREAK arrives */
  hm_reset(false); hm_driver.controller_owner = xTaskGetCurrentTaskHandle(); tx_done(RDM_PID_DISC_UNIQUE_BRANCH, true);
  isr_bytes(r, 10); isr_break();
  dmx_rx_lease_t l; if (POOL.rdm_ready.count && dmx_rx_pool_acquire(&POOL, DMX_RX_FRAME_KIND_RDM, &l)) {
    CHECK(l.metadata.error == DMX_ERR_NOT_ENOUGH_SLOTS); dmx_rx_pool_release(&POOL, &l);
  } else INFO_VAL("%s", "truncated DUB + BREAK: no frame published");
  hm_driver.controller_owner = NULL;
}
static void t_a_framing_error_first_byte_reaches_dmx_consumer(void) {
  hm_reset(false); hm_driver.controller_owner = xTaskGetCurrentTaskHandle(); tx_done(RDM_PID_DISC_UNIQUE_BRANCH, true);
  unsigned calls = 0; hm_driver.rx_ready_callback = (void *)0; (void)calls;
  isr_error_byte(0x00, DMX_INTR_RX_FRAMING_ERR);
  INFO_VAL("framing error on byte 0 (0x00): rdm_ready=%u dmx_ready=%u dm_token=%u",
           (unsigned)POOL.rdm_ready.count, (unsigned)POOL.dmx_ready.count, hm_dm.count);
  CHECK(POOL.dmx_ready.count == 0 && hm_dm.count == 0);          /* DUB-window noise must not become a DMX frame */
  hm_driver.controller_owner = NULL;
}

/* ============ Part B: real rdm_send_request + real io.c consumer ============ */
static void t_b_outcome_table(void) {
  rdm_ack_t a; uint8_t r[32]; size_t n;
  sim_reset(); a = do_dub(0, ~0ull >> 16); CHECK(a.type == RDM_RESPONSE_TYPE_NONE && a.err == DMX_ERR_TIMEOUT); settle();      /* silence */
  sim_reset(); ndev = 1; devs[0] = U; a = do_dub(0, 0xffffffffffffull);
  CHECK(a.type == RDM_RESPONSE_TYPE_ACK && uid48(&a.src_uid) == U); settle();                                                 /* valid */
  for (int v = 0; v < 4; ++v) {                                                                                               /* bad frames */
    sim_reset(); n = disc_response_build(r, 7, UID);
    if (v == 0) r[8] = 0x11;
    if (v == 1) r[n - 1] ^= 0x80;
    if (v == 2) r[7] = 0x11;
    if (v == 3) { memset(r, 0xFE, 8); }
    dub_forced(r, n, 0, -1); a = do_dub(0, 0xffffffffffffull);
    CHECK(a.type == RDM_RESPONSE_TYPE_INVALID && a.err == DMX_ERR_IMPROPER_SLOT); settle();
  }
  /* range edges are inclusive; outside is ignored */
  sim_reset(); ndev = 1; devs[0] = U;
  CHECK(do_dub(U, U + 5).type == RDM_RESPONSE_TYPE_ACK); settle();
  sim_reset(); ndev = 1; devs[0] = U; CHECK(do_dub(U - 5, U).type == RDM_RESPONSE_TYPE_ACK); settle();
  sim_reset(); n = disc_response_build(r, 7, UID); dub_forced(r, n, 0, -1);
  CHECK(do_dub(U + 1, U + 9).type == RDM_RESPONSE_TYPE_NONE); settle();
  sim_reset(); dub_forced(r, n, 0, -1); CHECK(do_dub(U - 9, U - 1).type == RDM_RESPONSE_TYPE_NONE); settle();
}
static void t_b_corrupt_first_byte_and_partial_activity(void) {
  uint8_t r[32]; const size_t n = disc_response_build(r, 7, UID); rdm_ack_t a;
  sim_reset(); r[0] = 0x11; dub_forced(r, n, 0, -1); a = do_dub(0, 0xffffffffffffull);
  INFO_VAL("first byte corrupted (0x11): ack.type=%d (NONE=%d INVALID=%d)", (int)a.type, (int)RDM_RESPONSE_TYPE_NONE, (int)RDM_RESPONSE_TYPE_INVALID);
  CHECK(a.type == RDM_RESPONSE_TYPE_INVALID && a.size == 0); settle();
  disc_response_build(r, 7, UID);
  sim_reset(); dub_forced(r, 10, 0, -1); a = do_dub(0, 0xffffffffffffull);   /* 10 of 24 bytes, then silence */
  INFO_VAL("truncated DUB (10/24 bytes, activity seen): ack.type=%d", (int)a.type);
  CHECK(a.type == RDM_RESPONSE_TYPE_INVALID && a.size == 0); settle();
  sim_reset(); uint8_t noise[8] = {0x31, 0x32, 0x33, 0x34, 0x35, 0x36, 0x37, 0x38}; dub_forced(noise, 8, 0, -1);
  a = do_dub(0, 0xffffffffffffull);                                          /* bus noise, no RDM prefix */
  INFO_VAL("non-RDM noise burst: ack.type=%d", (int)a.type);
  CHECK(a.type == RDM_RESPONSE_TYPE_INVALID && a.size == 0); settle();
  /* BREAK-armed normal DMX is not no-BREAK DUB activity. */
  sim_reset(); dub_forced(noise, sizeof noise, 0, -1); forced.brk = true;
  a = do_dub(0, 0xffffffffffffull); CHECK(a.type == RDM_RESPONSE_TYPE_NONE); settle();
}
static void t_b_late_and_unrelated(void) {
  uint8_t r[32]; const size_t n = disc_response_build(r, 7, UID); rdm_ack_t a;
  sim_reset(); dub_forced(r, n, 6000, -1);                                   /* first byte 6 ms after TX_DONE */
  a = do_dub(0, 0xffffffffffffull); CHECK(a.type == RDM_RESPONSE_TYPE_NONE); settle();
  INFO_VAL("late response left in pool: rdm_ready=%u", (unsigned)POOL.rdm_ready.count);
  forced.has = false; a = do_dub(0, 0xffffffffffffull);                     /* next transaction, silence */
  CHECK(a.type == RDM_RESPONSE_TYPE_NONE);                                   /* stale frame must not answer it */
  CHECK(POOL.rdm_ready.count == 0 && hm_leases == 0); settle();
  sim_reset(); ndev = 1; devs[0] = U; dub_forced(r, n, 6000, -1); (void)do_dub(0, ~0ull >> 16);
  forced.has = false; a = do_dub(0, ~0ull >> 16);                            /* stale ignored, fresh valid accepted */
  CHECK(a.type == RDM_RESPONSE_TYPE_ACK && uid48(&a.src_uid) == U); settle();
  sim_reset(); uint8_t f[260]; const size_t fl = rdm_build(f, 0, RDM_CC_GET_COMMAND_RESPONSE, false, 0x0060);
  forced.has = true; memcpy(forced.b, f, fl); forced.n = fl; forced.delay = 0; forced.brk = true; forced.err_at = -1;
  a = do_dub(0, ~0ull >> 16); CHECK(a.type == RDM_RESPONSE_TYPE_NONE); settle();   /* unrelated 0xCC response */
}
static void t_b_spacing_after_invalid(void) {
  uint8_t r[32]; const size_t n = disc_response_build(r, 7, UID); r[n - 1] ^= 0x80;
  sim_reset(); dub_forced(r, n, 0, -1); rdm_ack_t a = do_dub(0, 0xffffffffffffull);
  CHECK(a.type == RDM_RESPONSE_TYPE_INVALID);
  INFO_VAL("after INVALID: responder_sent_last=%d last_controller_pid=0x%04x (valid DUB sets responder_sent_last=1 -> TRANSACTION_MIN=%d us; false -> %d us)",
           (int)hm_driver.dmx.responder_sent_last, (unsigned)hm_driver.dmx.last_controller_pid,
           (int)RDM_TIMING_CONTROLLER_DISCOVERY_TRANSACTION_MIN, (int)RDM_TIMING_CONTROLLER_DISCOVERY_TO_REQUEST_MIN);
  /* Only observable when the Kconfig spacing exceeds the 5800 us floor (default: equal). */
  /* T2 remains unverified; no hardware spacing claim in this suite. */
}
static void t_b_pool_exhaustion_during_discovery(void) {
  sim_reset(); ndev = 1; devs[0] = U;
  /* An application holds the RDM-reserved buffer (LEASED) while DMX frames fill buffers 1 and 2. */
  uint8_t f[260]; const size_t fl = rdm_build(f, 0, RDM_CC_GET_COMMAND, false, 0x0060);
  isr_break(); isr_bytes(f, fl);
  dmx_rx_lease_t held; assert(dmx_rx_pool_acquire(&POOL, DMX_RX_FRAME_KIND_RDM, &held)); assert(dmx_driver_lease_acquired(0));
  isr_dmx_frame(4, 1); isr_dmx_frame(4, 2); isr_break();
  CHECK(POOL.dmx_ready.count == 2 && held.owner != NULL);
  const uint32_t d0 = POOL.dropped_rdm + POOL.dropped_dmx;
  rdm_ack_t a = do_dub(0, 0xffffffffffffull);
  INFO_VAL("pool exhausted: ack.type=%d drops +%u (valid device answered)", (int)a.type, (unsigned)(POOL.dropped_rdm + POOL.dropped_dmx - d0));
  CHECK(a.type == RDM_RESPONSE_TYPE_INVALID && a.size == 0);   /* a lost response must not be read as 'empty branch' */
  CHECK(dmx_pool_release_lease(0, &held));
  /* recovery: once the buffer is free the same probe works */
  muted[0] = false; a = do_dub(0, 0xffffffffffffull); CHECK(a.type == RDM_RESPONSE_TYPE_ACK);
  settle();
}

/* ============ Part C: real discovery.c over the bus model ================== */
struct found { uint64_t u[32]; int n; };
static void on_found(dmx_port_t p, rdm_uid_t uid, int num, const rdm_disc_mute_t *m, void *ctx) {
  (void)p; (void)m; if (num == 0) g_first_found_tx = g_tx; struct found *f = ctx; if (f->n < 32) f->u[f->n++] = uid48(&uid);
}
static int run_disc(const uint64_t *d, int n, struct found *f) {
  sim_reset(); ndev = n; if (n) memcpy(devs, d, n * sizeof *d); f->n = 0;
  return rdm_discover_with_callback(0, on_found, f);
}
static bool has(const struct found *f, uint64_t u) { for (int i = 0; i < f->n; ++i) if (f->u[i] == u) return true; return false; }
static void t_c_discovery_tree(void) {
  struct found f; int r;
  r = run_disc(NULL, 0, &f); CHECK(r == 0 && f.n == 0); INFO_VAL("0 devices: %u DUB probes", g_dub_probes); settle();
  const uint64_t one[] = {U}; r = run_disc(one, 1, &f); CHECK(r == 1 && has(&f, U)); INFO_VAL("1 device: %u DUB probes", g_dub_probes); settle();
  const uint64_t adj[] = {0x05e001020304ull, 0x05e001020305ull};
  r = run_disc(adj, 2, &f); CHECK(r == 2 && has(&f, adj[0]) && has(&f, adj[1])); INFO_VAL("2 adjacent devices: %u DUB probes", g_dub_probes); settle();
  const uint64_t ext[] = {0x000000000000ull, 0xfffffffffffeull};
  r = run_disc(ext, 2, &f); CHECK(r == 2 && has(&f, ext[0]) && has(&f, ext[1])); settle();
  const uint64_t top[] = {0x05e000000001ull, 0x85e000000001ull, 0x05e100000001ull};
  r = run_disc(top, 3, &f); CHECK(r == 3 && has(&f, top[0]) && has(&f, top[1]) && has(&f, top[2])); INFO_VAL("3 devices differing in man_id: %u probes", g_dub_probes); settle();
  uint64_t many[8]; for (int i = 0; i < 8; ++i) many[i] = 0x05e000000000ull + (uint64_t)(i * 0x1234567 + 1);
  r = run_disc(many, 8, &f); bool all = r == 8; for (int i = 0; i < 8; ++i) all = all && has(&f, many[i]); CHECK(all); INFO_VAL("8 devices: %u probes", g_dub_probes); settle();
  const uint64_t pair[] = {0x05e0fffffffeull, 0x05e100000000ull};      /* straddle a 32-bit dev_id boundary; dev_id FFFFFFFF is a broadcast, not a device */
  r = run_disc(pair, 2, &f); INFO_VAL("pair across dev_id boundary: found=%d n=%d %012llx %012llx probes=%u", r, f.n, (unsigned long long)(f.n>0?f.u[0]:0), (unsigned long long)(f.n>1?f.u[1]:0), g_dub_probes); CHECK(r == 2 && has(&f, pair[0]) && has(&f, pair[1])); settle();
}
static void t_c_discovery_with_one_corrupted_probe(void) {
  /* one transient corrupted response in an otherwise valid single-device bus must not lose the device */
  struct found f; sim_reset(); ndev = 1; devs[0] = U; f.n = 0;
  g_corrupt_next_dub = true;
  const int found = rdm_discover_with_callback(0, on_found, &f);
  CHECK(!g_corrupt_next_dub && found == 1 && has(&f, U)); settle();
}
static void t_c_discovery_persistent_garbage_terminates(void) {
  struct found f; sim_reset(); g_noise_always = true; g_probe_cap = 20000; f.n = 0;
  bool exhausted = false;
  const int result = rdm_discover_with_callback_bounded(0, on_found, &f, 256, &exhausted);
  CHECK(result == 0 && exhausted && g_tx == 256 && !g_cap_hit && !g_broadcast_mutes);
  settle();
  sim_reset(); g_noise_always = true; g_probe_cap = 20000; f.n = 0;
  CHECK(rdm_discover_with_callback(0, on_found, &f) == 0);
  CHECK(g_tx <= RDM_DISCOVERY_REQUEST_BUDGET && !g_cap_hit && !g_broadcast_mutes);
  settle();
  sim_reset(); f.n = 0; exhausted = false;
  CHECK(rdm_discover_with_callback_bounded(0, on_found, &f, 0, &exhausted) == 0);
  CHECK(exhausted && g_tx == 0); settle();
  sim_reset(); f.n = 0; exhausted = true;
  CHECK(rdm_discover_with_callback_bounded(0, on_found, &f, 4, &exhausted) == 0);
  CHECK(!exhausted && g_tx == 4); settle();
  const uint64_t pair[] = {U, U + 1};
  CHECK(run_disc(pair, 2, &f) == 2); const unsigned first_tx = g_first_found_tx;
  CHECK(first_tx > 0 && first_tx < g_tx); settle();
  sim_reset(); ndev = 2; memcpy(devs, pair, sizeof pair); f.n = 0;
  CHECK(rdm_discover_with_callback_bounded(0, on_found, &f, first_tx, &exhausted) == 1);
  CHECK(exhausted && g_tx == first_tx && f.n == 1 && has(&f, U)); settle();
  sim_reset(); ndev = 1; devs[0] = U; g_bad_mute = true; f.n = 0;
  CHECK(rdm_discover_with_callback(0, on_found, &f) == 0 && f.n == 0); settle();
  sim_reset(); f.n = 0; hm_driver.discovery_owner = xTaskGetCurrentTaskHandle();
  CHECK(rdm_discover_with_callback_bounded(0, on_found, &f, 4, &exhausted) == 0);
  CHECK(!exhausted && g_tx == 0 && hm_driver.discovery_owner == xTaskGetCurrentTaskHandle());
  hm_driver.discovery_owner = NULL; settle();
}

static void t_b_corrupt_first_byte_sweep(void) {
  uint8_t original[32], frame[32];
  for (int pre = 0; pre <= 7; ++pre) {
    const size_t n = disc_response_build(original, pre, UID);
    for (unsigned v = 0; v < 256; ++v) {
      if (v == original[0]) continue;
      sim_reset(); memcpy(frame, original, n); frame[0] = (uint8_t)v;
      dub_forced(frame, n, 0, -1);
      const rdm_ack_t a = do_dub(0, 0xffffffffffffull);
      CHECK(a.type == RDM_RESPONSE_TYPE_INVALID);
      CHECK(POOL.dmx_ready.count == 0 && hm_dm.count == 0);
      settle();
    }
  }
}

int main(void) {
  TF_RUN(t_a_single_byte_corruption_sweep);
  TF_RUN(t_a_delimiter_and_preamble_edges);
  TF_RUN(t_a_bad_delimiter_published_before_nominal_end);
  TF_RUN(t_a_truncated_and_noise);
  TF_RUN(t_a_framing_error_first_byte_reaches_dmx_consumer);
  TF_RUN(t_b_outcome_table);
  TF_RUN(t_b_corrupt_first_byte_sweep);
  TF_RUN(t_b_corrupt_first_byte_and_partial_activity);
  TF_RUN(t_b_late_and_unrelated);
  TF_RUN(t_b_spacing_after_invalid);
  TF_RUN(t_b_pool_exhaustion_during_discovery);
  TF_RUN(t_c_discovery_tree);
  TF_RUN(t_c_discovery_with_one_corrupted_probe);
  TF_RUN(t_c_discovery_persistent_garbage_terminates);
  return tf_finish(0, 0, 0);
}
