/* Fix 08: real controller request logic, production ISR, decoder and pool.
 * Only TX/transport and registry/RTOS edges are mocked. Actual io.c consumer
 * behaviour is covered separately by test_rx_consumer_io.c. */
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#include "isr_driver.h"
#include "rdm/controller/include/utils.h"
#include "rdm/controller/include/queue.h"
#include "test_framework.h"

enum dub_case { SILENCE, VALID, BAD_MASK, BAD_CHECKSUM, BAD_DELIMITER,
                OUT_OF_RANGE, UNRELATED_RDM,
                NORMAL_TIMER, NORMAL_TIMER_BAD_PDL, NORMAL_NACK, NORMAL_OVERFLOW, NORMAL_WRONG_PID,
                NORMAL_WRONG_CC, NORMAL_WRONG_SUB, NORMAL_PREVIOUS_TN,
                NORMAL_WRONG_SRC, NORMAL_WRONG_DEST, NORMAL_STALE_THEN_CURRENT,
                QUEUE_GET, QUEUE_EMPTY, QUEUE_SET, QUEUE_OVERFLOW, QUEUE_WRONG_TN, QUEUE_WRONG_UID,
                QUEUE_TIMER, QUEUE_NACK, QUEUE_BAD_NACK, QUEUE_FOREIGN_TIMER,
                QUEUE_BAD_DEST, QUEUE_BAD_SUB, QUEUE_GET_ALL, QUEUE_SET_ALL,
                ENHANCED_TWO_PAGES, ENHANCED_DUPLICATE, ENHANCED_LEGACY,
                ENHANCED_BAD_PDL, INFO_VERSION };
static enum dub_case scenario;
static unsigned sent;
size_t dmx_tx_read(dmx_port_t p, size_t off, void *dst, size_t n) {
  (void)p;
  assert(off + n <= sizeof hm_driver.dmx.data);
  memcpy(dst, hm_driver.dmx.data + off, n);
  return n;
}
size_t dmx_write_offset(dmx_port_t p, size_t off, const void *src, size_t n) {
  (void)p;
  assert(off + n <= sizeof hm_driver.dmx.data);
  memcpy(hm_driver.dmx.data + off, src, n);
  return n;
}
bool dmx_wait_sent(dmx_port_t p, TickType_t t) { (void)p; (void)t; return true; }
const rdm_uid_t *rdm_uid_get(dmx_port_t p) {
  static const rdm_uid_t uid = {0x05e0, 7}; (void)p; return &uid;
}
bool dmx_rdm_pool_acquire(dmx_port_t p, dmx_rx_lease_t *l, TickType_t w) {
  if (xSemaphoreTake(hm_driver.rx_rdm_ready, w) != pdTRUE) return false;
  assert(dmx_rx_pool_acquire(&hm_driver.rx_pool, DMX_RX_FRAME_KIND_RDM, l));
  return dmx_driver_lease_acquired(p);
}
bool dmx_pool_release_lease(dmx_port_t p, dmx_rx_lease_t *l) {
  if (!dmx_rx_pool_release(&hm_driver.rx_pool, l)) return false;
  dmx_driver_lease_released(p);
  return true;
}
/* Normal RDM response injection through the same actual ISR/decoder path.
 * Build the response from the sent packet's UID and TN fields. */
static void inject_normal_response(void) {
  uint8_t request[257];
  memcpy(request, hm_driver.dmx.data, sizeof request);
  const uint16_t pid = ((uint16_t)request[21] << 8) | request[22];
  const bool queue = pid == RDM_PID_QUEUED_MESSAGE;
  uint16_t reply_pid = queue ? RDM_PID_DMX_START_ADDRESS : pid;
  uint16_t sub_device = queue ? 7 : ((uint16_t)request[18] << 8) | request[19];
  uint8_t cc = request[20] + 1;
  uint8_t type = RDM_RESPONSE_TYPE_ACK;
  size_t pdl = 2;
  if (scenario == ENHANCED_TWO_PAGES || scenario == ENHANCED_DUPLICATE) {
    type = sent == 1 ? RDM_RESPONSE_TYPE_ACK_OVERFLOW : RDM_RESPONSE_TYPE_ACK;
    pdl = 4;
  } else if (scenario == ENHANCED_LEGACY && sent == 1) {
    type = RDM_RESPONSE_TYPE_NACK_REASON;
  } else if (scenario == ENHANCED_BAD_PDL) {
    pdl = 3;
  } else if (scenario == INFO_VERSION) {
    pdl = sizeof(rdm_device_info_t);
  } else if (scenario == QUEUE_TIMER || scenario == QUEUE_FOREIGN_TIMER) {
    type = RDM_RESPONSE_TYPE_ACK_TIMER;
    if (scenario == QUEUE_TIMER) {
      reply_pid = RDM_PID_QUEUED_MESSAGE;
      sub_device = RDM_SUB_DEVICE_ROOT;
    }
  } else if (scenario == QUEUE_NACK || scenario == QUEUE_BAD_NACK) {
    type = RDM_RESPONSE_TYPE_NACK_REASON;
    if (scenario == QUEUE_BAD_NACK) pdl = 3;
  } else if (scenario == QUEUE_BAD_SUB) {
    sub_device = RDM_SUB_DEVICE_WIRE_MAX + 1;
  } else if (scenario == QUEUE_GET_ALL || scenario == QUEUE_SET_ALL) {
    sub_device = RDM_SUB_DEVICE_ALL;
    if (scenario == QUEUE_SET_ALL) {
      cc = RDM_CC_SET_COMMAND_RESPONSE;
      pdl = 0;
    }
  } else if (scenario == QUEUE_EMPTY) {
    reply_pid = RDM_PID_STATUS_MESSAGE; sub_device = 0; pdl = 0;
  } else if (scenario == QUEUE_SET) {
    cc = RDM_CC_SET_COMMAND_RESPONSE; pdl = 0;
  } else if (scenario == QUEUE_OVERFLOW || scenario == NORMAL_OVERFLOW) {
    type = RDM_RESPONSE_TYPE_ACK_OVERFLOW; pdl = 231;
  } else if (scenario == NORMAL_TIMER || scenario == NORMAL_TIMER_BAD_PDL) {
    type = RDM_RESPONSE_TYPE_ACK_TIMER;
    if (scenario == NORMAL_TIMER_BAD_PDL) pdl = 1;
  } else if (scenario == NORMAL_NACK) {
    type = RDM_RESPONSE_TYPE_NACK_REASON;
  } else if (scenario == NORMAL_WRONG_PID) {
    reply_pid = RDM_PID_DEVICE_INFO;
  } else if (scenario == NORMAL_WRONG_CC) {
    cc = RDM_CC_SET_COMMAND_RESPONSE;
  } else if (scenario == NORMAL_WRONG_SUB) {
    ++sub_device;
  }
  uint8_t frame[260];
  const size_t len = rdm_build(frame, pdl, cc, false, reply_pid);
  memcpy(frame + 3, request + 9, 6);
  memcpy(frame + 9, request + 3, 6);
  frame[15] = request[15]; frame[16] = type; frame[17] = 3;
  frame[18] = sub_device >> 8; frame[19] = sub_device;
  if (scenario == QUEUE_WRONG_TN) ++frame[15];
  if (scenario == NORMAL_PREVIOUS_TN) {
    CHECK(frame[15] == 0);
    --frame[15];
  }
  if (scenario == QUEUE_BAD_DEST || scenario == NORMAL_WRONG_DEST) frame[8] ^= 1;
  if (scenario == QUEUE_WRONG_UID || scenario == NORMAL_WRONG_SRC) frame[14] ^= 1;
  if (pdl > 0) frame[24] = 0;
  if (pdl > 1) frame[25] = scenario == NORMAL_TIMER ? 20 : 2;
  if (pdl > 2) for (size_t i = 2; i < pdl; ++i) frame[24 + i] = (uint8_t)i;
  if (scenario == ENHANCED_TWO_PAGES || scenario == ENHANCED_DUPLICATE) {
    frame[24] = 0x81;
    frame[25] = scenario == ENHANCED_DUPLICATE ? 1 : sent;
    frame[26] = 0xaa; /* Reserved bits must be ignored. */
    frame[27] = 0x43;
  } else if (scenario == ENHANCED_LEGACY && sent == 1) {
    frame[25] = RDM_NR_UNKNOWN_PID;
  } else if (scenario == INFO_VERSION) {
    frame[24] = 2;
    frame[25] = 0;
  }
  unsigned checksum = 0;
  for (size_t i = 0; i < len - 2; ++i) checksum += frame[i];
  frame[len - 2] = checksum >> 8; frame[len - 1] = checksum;
  TaskHandle_t owner = hm_driver.controller_owner;
  isr_tx_done(false); hm_driver.controller_owner = owner;
  if (scenario == NORMAL_STALE_THEN_CURRENT) {
    uint8_t stale[260];
    memcpy(stale, frame, len);
    stale[15] = (uint8_t)(frame[15] - 1);
    stale[25] = 77;
    unsigned sum = 0;
    for (size_t i = 0; i < len - 2; ++i) sum += stale[i];
    stale[len - 2] = sum >> 8; stale[len - 1] = sum;
    isr_break(); isr_bytes(stale, len);
  }
  isr_break(); isr_bytes(frame, len);
}

size_t dmx_send_num(dmx_port_t p, size_t n) {
  (void)p;
  ++sent;
  if (scenario >= NORMAL_TIMER) {
    inject_normal_response();
    return n;
  }
  CHECK(n == 38);
  CHECK(hm_driver.dmx.data[0] == RDM_SC && hm_driver.dmx.data[20] == RDM_CC_DISC_COMMAND);
  /* The controller already owns the transaction. Simulate physical TX_DONE
   * without changing that ownership, then inject the selected wire data. */
  TaskHandle_t owner = hm_driver.controller_owner;
  isr_tx_done(true);
  hm_driver.controller_owner = owner;
  if (scenario == SILENCE) return n;
  if (scenario == UNRELATED_RDM) {
    uint8_t f[260]; size_t len = rdm_build(f, 0, RDM_CC_GET_COMMAND_RESPONSE, false, 0x0060);
    isr_break(); isr_bytes(f, len); return n;
  }
  uint8_t uid[6] = {0x05, 0xe0, 1, 2, 3, 4};
  if (scenario == OUT_OF_RANGE) uid[4] = 4;
  uint8_t r[32]; size_t len = disc_response_build(r, 7, uid);
  if (scenario == BAD_MASK) r[8] = 0x11;
  if (scenario == BAD_CHECKSUM) r[len - 1] ^= 0x80;
  if (scenario == BAD_DELIMITER) r[7] = 0x11;
  isr_bytes(r, len);
  return n;
}
static void run_case(enum dub_case c) {
  hm_reset(false); scenario = c; sent = 0;
  const rdm_uid_t bounds[2] = {{0x05e0, 0x01020300}, {0x05e0, 0x010203ff}};
  const rdm_request_t rq = {.dest_uid = &RDM_UID_BROADCAST_ALL,
      .sub_device = RDM_SUB_DEVICE_ROOT, .cc = RDM_CC_DISC_COMMAND,
      .pid = RDM_PID_DISC_UNIQUE_BRANCH, .format = "uu$", .pd = bounds, .pdl = sizeof bounds};
  rdm_ack_t ack = {0};
  size_t result = rdm_send_request(0, &rq, NULL, NULL, 0, &ack);
  CHECK(sent == 1);
  if (c == VALID) {
    CHECK(result == 1 && ack.type == RDM_RESPONSE_TYPE_ACK && ack.err == DMX_OK);
    CHECK(ack.src_uid.man_id == 0x05e0 && ack.src_uid.dev_id == 0x01020304);
  } else if (c == BAD_MASK || c == BAD_CHECKSUM || c == BAD_DELIMITER) {
    CHECK(result == 0 && ack.type == RDM_RESPONSE_TYPE_INVALID);
    CHECK(ack.err == DMX_ERR_IMPROPER_SLOT && ack.size > 0);
  } else {
    CHECK(result == 0 && ack.type == RDM_RESPONSE_TYPE_NONE && ack.err == DMX_ERR_TIMEOUT);
  }
  CHECK(hm_driver.rx_pool.rdm_ready.count == 0 && hm_rd.count == 0);
  CHECK(hm_driver.controller_owner == NULL && hm_driver.controller_start_deadline_us == 0);
  CHECK(hm_guards == 0 && hm_leases == 0 && hm_mutex_depth == 0);
}
static void test_dub_outcomes(void) {
  for (int c = SILENCE; c <= UNRELATED_RDM; ++c) run_case((enum dub_case)c);
}
static void check_idle(void) {
  CHECK(hm_driver.rx_pool.rdm_ready.count == 0 && hm_rd.count == 0);
  CHECK(hm_driver.controller_owner == NULL && hm_driver.controller_start_deadline_us == 0);
  CHECK(hm_guards == 0 && hm_leases == 0 && hm_mutex_depth == 0);
}
static void test_normal_responses(void) {
  const rdm_uid_t dest = {0x05e0, 0x01020304};
  const rdm_request_t request = {.dest_uid = &dest, .sub_device = 0,
      .cc = RDM_CC_GET_COMMAND, .pid = RDM_PID_DMX_START_ADDRESS};
  for (int c = NORMAL_TIMER; c <= NORMAL_STALE_THEN_CURRENT; ++c) {
    hm_reset(false); scenario = (enum dub_case)c; sent = 0;
    if (c == NORMAL_PREVIOUS_TN) hm_driver.rdm.tn = 0;
    rdm_ack_t ack = {0}; uint8_t data[231] = {0};
    const size_t result = rdm_send_request(0, &request, "b", data, sizeof data, &ack);
    CHECK(sent == 1 && result == (c == NORMAL_STALE_THEN_CURRENT ? 2u : 0u));
    if (c == NORMAL_TIMER) {
      CHECK(ack.type == RDM_RESPONSE_TYPE_ACK_TIMER && ack.err == DMX_OK);
      CHECK(ack.timer == dmx_ms_to_ticks(2000));
    } else if (c == NORMAL_NACK) {
      CHECK(ack.type == RDM_RESPONSE_TYPE_NACK_REASON && ack.err == DMX_OK);
      CHECK(ack.nack_reason == 2);
    } else if (c == NORMAL_OVERFLOW) {
      CHECK(ack.type == RDM_RESPONSE_TYPE_ACK_OVERFLOW && ack.err == DMX_OK);
      CHECK(ack.pdl == 231 && data[230] == 230);
    } else if (c == NORMAL_STALE_THEN_CURRENT) {
      CHECK(ack.type == RDM_RESPONSE_TYPE_ACK && ack.err == DMX_OK && data[1] == 2);
    } else {
      CHECK(ack.type == RDM_RESPONSE_TYPE_NONE && ack.err == DMX_ERR_TIMEOUT);
    }
    check_idle();
  }
}
static void test_queued_responses(void) {
  const rdm_uid_t dest = {0x05e0, 0x01020304};
  for (int c = QUEUE_GET; c <= QUEUE_WRONG_UID; ++c) {
    hm_reset(false); scenario = (enum dub_case)c; sent = 0;
    rdm_ack_t ack = {0}; rdm_queued_message_t message;
    memset(&message, 0xff, sizeof message);
    const size_t result = rdm_get_queued_message(0, &dest, RDM_STATUS_ERROR, &message, &ack);
    CHECK(sent == 1);
    if (c == QUEUE_WRONG_TN || c == QUEUE_WRONG_UID) {
      CHECK(result == 0 && ack.type == RDM_RESPONSE_TYPE_NONE && message.pid == 0);
    } else {
      const size_t pdl = c == QUEUE_EMPTY || c == QUEUE_SET ? 0 :
          c == QUEUE_OVERFLOW ? 231 : 2;
      CHECK(result == (pdl ? pdl : 1) && ack.err == DMX_OK);
      CHECK(message.pid == (c == QUEUE_EMPTY ? RDM_PID_STATUS_MESSAGE : RDM_PID_DMX_START_ADDRESS));
      CHECK(message.sub_device == (c == QUEUE_EMPTY ? 0 : 7));
      CHECK(message.cc == (c == QUEUE_SET ? RDM_CC_SET_COMMAND_RESPONSE : RDM_CC_GET_COMMAND_RESPONSE));
      CHECK(message.pdl == pdl && ack.pdl == pdl && ack.message_count == 3);
      CHECK(message.response_type == (c == QUEUE_OVERFLOW ? RDM_RESPONSE_TYPE_ACK_OVERFLOW : RDM_RESPONSE_TYPE_ACK));
      if (pdl > 1) CHECK(message.pd[0] == 0 && message.pd[1] == 2);
      if (pdl == 231) CHECK(message.pd[230] == 230);
    }
    check_idle();
  }
  hm_reset(false); scenario = QUEUE_EMPTY; sent = 0;
  rdm_queued_message_t message;
  CHECK(rdm_get_queued_message(0, &dest, RDM_STATUS_ERROR, &message, NULL) == 1);
  CHECK(message.pid == RDM_PID_STATUS_MESSAGE && message.pdl == 0);
  CHECK(rdm_get_queued_message(0, &dest, RDM_STATUS_NONE, &message, NULL) == 1);
  CHECK(rdm_get_queued_message(0, &RDM_UID_BROADCAST_ALL, RDM_STATUS_ERROR, &message, NULL) == 0);
  CHECK(sent == 2); check_idle();
}

static void test_queue_matching(void) {
  const rdm_uid_t dest = {0x05e0, 0x01020304};
  for (int c = QUEUE_TIMER; c <= QUEUE_SET_ALL; ++c) {
    hm_reset(false);
    scenario = (enum dub_case)c;
    sent = 0;
    rdm_ack_t ack = {0};
    rdm_queued_message_t msg;
    memset(&msg, 0xff, sizeof msg);
    const size_t result = rdm_get_queued_message(0, &dest, RDM_STATUS_WARNING, &msg, &ack);
    CHECK(sent == 1);
    if (c == QUEUE_SET_ALL) {
      CHECK(result == 1 && ack.err == DMX_OK && msg.pdl == 0);
      CHECK(msg.cc == RDM_CC_SET_COMMAND_RESPONSE && msg.sub_device == RDM_SUB_DEVICE_ALL);
      CHECK(msg.pid == RDM_PID_DMX_START_ADDRESS && msg.status_type == RDM_STATUS_WARNING);
    } else {
      CHECK(result == 0 && msg.pid == 0 && msg.pdl == 0 && msg.pd[0] == 0);
      if (c == QUEUE_TIMER) {
        CHECK(ack.err == DMX_OK && ack.type == RDM_RESPONSE_TYPE_ACK_TIMER);
        CHECK(ack.pid == RDM_PID_QUEUED_MESSAGE && ack.timer == dmx_ms_to_ticks(200));
      } else if (c == QUEUE_NACK) {
        CHECK(ack.err == DMX_OK && ack.type == RDM_RESPONSE_TYPE_NACK_REASON);
        CHECK(ack.pid == RDM_PID_DMX_START_ADDRESS && ack.sub_device == 7);
        CHECK(ack.nack_reason == RDM_NR_HARDWARE_FAULT);
      } else {
        CHECK(ack.err == DMX_ERR_TIMEOUT && ack.type == RDM_RESPONSE_TYPE_NONE);
      }
    }
    check_idle();
  }
}

static void test_enhanced_controller(void) {
  const rdm_uid_t uid = {0x05e0, 0x01020304};
  rdm_supported_parameter_t entries[2];
  size_t count;
  bool enhanced;
  rdm_ack_t ack;

  hm_reset(false);
  sent = 0;
  scenario = ENHANCED_TWO_PAGES;
  CHECK(rdm_send_get_supported_parameters(0, &uid, 513, entries, 2, &count,
                                           &enhanced, &ack));
  CHECK(sent == 2 && count == 2 && enhanced);
  CHECK(entries[0].pid == 0x8101 && entries[1].pid == 0x8102);
  CHECK(entries[0].support == 3 && entries[1].support == 3);
  check_idle();

  for (int c = ENHANCED_DUPLICATE; c <= ENHANCED_BAD_PDL; ++c) {
    hm_reset(false);
    sent = 0;
    scenario = (enum dub_case)c;
    CHECK(rdm_send_get_supported_parameters(0, &uid, 0, entries, 2, &count,
                                            &enhanced, &ack) == (c == ENHANCED_LEGACY));
    CHECK(sent == (c == ENHANCED_BAD_PDL ? 1 : 2));
    CHECK(count == (c == ENHANCED_LEGACY ? 1 : 0));
    CHECK(!enhanced);
    check_idle();
  }

  hm_reset(false);
  sent = 0;
  scenario = INFO_VERSION;
  rdm_device_info_t info = {0};
  CHECK(rdm_send_get_device_info(0, &uid, 65520, &info, &ack) == sizeof(info));
  CHECK(info.protocol_major == 2 && info.protocol_minor == 0);
  check_idle();
}
int main(void) {
  TF_RUN(test_dub_outcomes);
  TF_RUN(test_normal_responses);
  TF_RUN(test_queued_responses);
  TF_RUN(test_queue_matching);
  TF_RUN(test_enhanced_controller);
  return tf_finish(0, 0, 0);
}
