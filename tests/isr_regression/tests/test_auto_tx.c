/* Production planner, controller and UART ISR. One checked fake alarm. */
#include "isr_driver.h"
#include "rdm/controller/include/utils.h"
#include "rdm/responder/include/queue_internal.h"
#include "test_framework.h"
void dmx_uart_txfifo_reset(dmx_port_t p) { (void)p; }
#include "lifecycle_extract.inc"

extern uint64_t hm_timer_counter, hm_timer_alarm;
static uint64_t epoch;
static int64_t due;
static bool fail_arm, fail_cancel, block;
static uint8_t frame[513];
static const uint8_t rgbw[] = {7, 8, 9, 10};
static unsigned requests;
static int response;

static void respond(void) {
  uint8_t bytes[260];
  const uint8_t *request = hm_driver.dmx.data;
  const unsigned length = rdm_build(bytes, 2, RDM_CC_GET_COMMAND_RESPONSE, false,
                                    RDM_PID_DMX_START_ADDRESS);
  memcpy(bytes + 3, request + 9, 6);
  memcpy(bytes + 9, request + 3, 6);
  bytes[15] = request[15];
  bytes[16] = response;
  bytes[17] = bytes[18] = bytes[19] = bytes[24] = 0;
  bytes[25] = 2;
  unsigned sum = 0;
  for (unsigned i = 0; i < length - 2; ++i) sum += bytes[i];
  bytes[length - 2] = sum >> 8;
  bytes[length - 1] = sum;
  hm_now_us += 200;
  isr_break();
  isr_bytes(bytes, length);
}

const rdm_uid_t *rdm_uid_get(dmx_port_t p) { return &hm_driver.uid; }
bool dmx_auto_alarm_arm(dmx_port_t p, uint64_t gen, uint32_t delay) {
  CHECK(!due && delay);
  if (fail_arm || due) return false;
  epoch = gen;
  due = hm_now_us + delay;
  return true;
}
bool dmx_auto_alarm_cancel(dmx_port_t p) {
  if (fail_cancel) return false;
  due = 0;
  return true;
}
static dmx_auto_status_t status(void) {
  dmx_auto_status_t s = {0};
  CHECK(dmx_auto_status(0, &s));
  return s;
}
static void fire(void) {
  CHECK(due > 0);
  hm_now_us = due;
  due = 0;
  dmx_auto_alarm_locked(&hm_driver, epoch, hm_now_us);
}
static void done(void) {
  hm_now_us += hm_driver.dmx.size * 44;
  hm_hw_status |= DMX_INTR_TX_DONE;
  dmx_uart_isr(&hm_driver);
}
BaseType_t hm_spacing_wait(void) {
  if (block) return pdFALSE;
  if (status().phase == DMX_AUTO_RDM_TX) {
    ++requests;
    CHECK(!due && !hm_rts);
    CHECK(dmx_auto_update(0, 1, rgbw, sizeof rgbw));
    CHECK(!dmx_write_offset(0, 1, frame, 1));
    CHECK(!dmx_auto_stop(0, 0));
    hm_now_us += 188;
    done();
    CHECK(status().phase == DMX_AUTO_RDM_WAIT && !due);
    if (response >= 0) respond();
  } else if (due) {
    for (unsigned i = 0; due && i < 3; ++i) fire();
    CHECK(status().phase == DMX_AUTO_DATA);
    done();
  } else if (status().phase == DMX_AUTO_DATA) {
    done();
  } else {
    CHECK(hm_timer_alarm >= hm_timer_counter);
    hm_now_us += hm_timer_alarm - hm_timer_counter;
  }
  return pdTRUE;
}
static void setup(void) {
  hm_reset(false);
  hm_driver.uid = (rdm_uid_t){0x05e0, 7};
  hm_now_us = 4294967200LL;
  hm_driver.break_len = 92;
  hm_driver.mab_len = 12;
  memset(frame, 42, sizeof frame);
  frame[0] = 0;
  requests = 0;
  response = -1;
  due = 0;
  fail_cancel = fail_arm = block = false;
}
static void lifecycle(void) {
  const uint32_t intervals[] = {1, 10, 22, 23, 25, 1000, 5000};
  for (int mixed = 0; mixed <= 1; ++mixed) {
    for (size_t size = 5; size <= 513; size += 508) {
      for (unsigned i = 0; i < 7; ++i) {
        setup();
        CHECK(!dmx_auto_start(0, frame, 514, 1, mixed));
        CHECK(dmx_auto_start(0, frame, size, intervals[i], mixed));
        CHECK(!dmx_auto_start(0, frame, size, 1, mixed));
        CHECK(!dmx_driver_disable(0));
        CHECK(!dmx_send_num(0, 5));
        CHECK(!dmx_write(0, frame, size));
        CHECK(!dmx_auto_update(0, 1, frame, SIZE_MAX));
        CHECK(status().effective_us >= 1205 && status().effective_us <= 990000);
        fire();
        const int64_t start = hm_now_us;
        CHECK(due - start == (mixed ? 176 : 92));
        const uint64_t stale = epoch;
        CHECK(dmx_auto_update(0, 1, rgbw, 4));
        CHECK(hm_driver.dmx.data[1] == 42);
        fire();
        dmx_auto_alarm_locked(&hm_driver, stale, hm_now_us + 100);
        CHECK(status().phase == DMX_AUTO_MAB);
        fire();
        CHECK(!dmx_wait_sent(0, 0));
        done();
        CHECK(status().completed == 1 && due - start == status().effective_us);
        fire();
        CHECK(!memcmp(hm_driver.dmx.data + 1, rgbw, 4));
        CHECK(!dmx_auto_stop(0, 0));
        CHECK(status().stopping);
        CHECK(dmx_auto_stop(0, 35));
        dmx_auto_alarm_locked(&hm_driver, epoch, hm_now_us + 50000);
        CHECK(!due && !hm_guards && !hm_mutex_depth);
        CHECK(status().phase == DMX_AUTO_STOPPED);
        CHECK(dmx_driver_disable(0) && dmx_driver_enable(0));
        CHECK(!due);
      }
    }
  }
}
static void faults(void) {
  setup();
  fail_arm = true;
  CHECK(!dmx_auto_start(0, frame, 513, 25, false));
  CHECK(!hm_guards);
  fail_arm = false;
  CHECK(dmx_auto_start(0, frame, 513, 25, false));
  fail_cancel = true;
  CHECK(!dmx_auto_stop(0, 0) && hm_guards == 1);
  fail_cancel = false;
  CHECK(dmx_auto_stop(0, 0));
  CHECK(dmx_auto_start(0, frame, 513, 25, false));
  fire();
  fail_arm = true;
  fire();
  CHECK(status().phase == DMX_AUTO_FAULT);
  CHECK(dmx_auto_stop(0, 0));
}
static void exchanges(void) {
  const rdm_uid_t target = {0x05e0, 9};
  const rdm_uid_t bounds[2] = {{0, 0}, {0xffff, 0xffffffff}};
  for (int kind = 0; kind < 3; ++kind) {
    setup();
    CHECK(dmx_auto_start(0, frame, 513, 25, true));
    fire();
    const uint64_t old = epoch;
    if (kind == 2) hm_driver.discovery_owner = xTaskGetCurrentTaskHandle();
    const rdm_request_t rq = {.dest_uid = kind ? &RDM_UID_BROADCAST_ALL : &target,
      .cc = kind == 2 ? RDM_CC_DISC_COMMAND : kind ? RDM_CC_SET_COMMAND : RDM_CC_GET_COMMAND,
      .pid = kind == 2 ? RDM_PID_DISC_UNIQUE_BRANCH : RDM_PID_DMX_START_ADDRESS,
      .format = kind == 2 ? "uu$" : NULL, .pd = kind == 2 ? bounds : NULL,
      .pdl = kind == 2 ? sizeof bounds : 0};
    rdm_ack_t ack = {0};
    rdm_send_request(0, &rq, NULL, NULL, 0, &ack);
    CHECK(requests == 1 && status().phase == DMX_AUTO_INTERVAL);
    CHECK(hm_rts == (kind != 1));
    CHECK(due >= hm_driver.dmx.controller_eop_timestamp +
          (kind == 2 ? 5800 : kind ? 176 : 3000));
    dmx_auto_alarm_locked(&hm_driver, old, due);
    CHECK(status().phase == DMX_AUTO_INTERVAL);
    fire();
    CHECK(hm_driver.dmx.size == 513 && !hm_rts && !hm_driver.dmx.last_controller_pid);
    CHECK(!memcmp(hm_driver.dmx.data + 1, rgbw, 4) && hm_driver.dmx.data[512] == 42);
    if (kind == 2) CHECK(hm_driver.discovery_owner == xTaskGetCurrentTaskHandle());
    hm_driver.discovery_owner = NULL;
    CHECK(dmx_auto_stop(0, 35));
    CHECK(!hm_guards && !hm_mutex_depth && !hm_leases);
  }
}
static void sustained(void) {
  setup();
  CHECK(dmx_auto_start(0, frame, 513, 25, true));
  const rdm_uid_t target = {0x05e0, 9};
  const rdm_request_t rq = {.dest_uid = &target, .cc = RDM_CC_GET_COMMAND,
                            .pid = RDM_PID_DMX_START_ADDRESS};
  const int types[] = {RDM_RESPONSE_TYPE_ACK, RDM_RESPONSE_TYPE_ACK_TIMER,
                       RDM_RESPONSE_TYPE_ACK_OVERFLOW};
  for (unsigned n = 0; n < 320; ++n) {
    response = types[n % 3];
    uint8_t bytes[231];
    rdm_ack_t ack = {0};
    rdm_send_request(0, &rq, "b", bytes, sizeof bytes, &ack);
    CHECK(ack.type == response && ack.err == DMX_OK);
    CHECK(status().phase == DMX_AUTO_INTERVAL && due > hm_now_us);
    CHECK(hm_driver.controller_owner == NULL);
    hm_now_us += 1000;
  }
  CHECK(requests == 320 && status().completed > 1 && !status().missed_refresh);
  CHECK(dmx_auto_stop(0, 35));
}
int main(void) {
  TF_RUN(sustained);
  TF_RUN(lifecycle);
  TF_RUN(faults);
  TF_RUN(exchanges);
  return tf_finish(0, 0, 0);
}
