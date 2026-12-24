/* Production planner, controller and UART ISR. One checked fake alarm. */
#include "isr_driver.h"
#include "rdm/controller/include/utils.h"
#include "rdm/responder/include/queue_internal.h"
#include "test_framework.h"
void dmx_uart_txfifo_reset(dmx_port_t p) { (void)p; }
#include "lifecycle_extract.inc"

extern uint64_t hm_timer_counter, hm_timer_alarm;
static uint64_t epoch;
static int64_t previous_nsc_break;
static int64_t maximum_nsc_gap;
static int64_t due;
static bool fail_arm, fail_cancel, block, stale_notify;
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
  const uint64_t started = status().started;
  dmx_auto_alarm_locked(&hm_driver, epoch, hm_now_us);
  if (status().started != started) {
    if (previous_nsc_break) {
      const int64_t gap = hm_now_us - previous_nsc_break;
      CHECK(gap > 0);
      if (gap > maximum_nsc_gap) maximum_nsc_gap = gap;
    }
    previous_nsc_break = hm_now_us;
  }
}
static void done(void) {
  hm_now_us += hm_driver.dmx.size * 44;
  hm_hw_status |= DMX_INTR_TX_DONE;
  dmx_uart_isr(&hm_driver);
}
BaseType_t hm_spacing_wait(uint32_t *value) {
  if (block) return pdFALSE;
  if (stale_notify) {
    stale_notify = false;
    if (value) *value = DMX_OK;
    return pdTRUE;
  }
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
  if (value) *value = DMX_OK;
  return pdTRUE;
}
static void setup(void) {
  previous_nsc_break = 0;
  maximum_nsc_gap = 0;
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
  fail_cancel = fail_arm = block = stale_notify = false;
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
static void fault_recovery(void) {
  for (unsigned stage = 0; stage < 4; ++stage) {
    setup();

    CHECK(dmx_tx_is_idle(0));
    CHECK(dmx_wait_sent(0, 0));

    CHECK(dmx_auto_stop(0, 0));
    CHECK(!hm_guards && !hm_mutex_depth);

    CHECK(dmx_auto_start(0, frame, 513, 25, false));

    CHECK(!dmx_tx_is_idle(0));

    if (stage >= 1) fire();
    if (stage == 3) fire();

    CHECK(!dmx_tx_is_idle(0));

    if (stage < 2) {
      fail_arm = true;
      fire();
    } else {
      CHECK(hm_rts == 0);
      CHECK(status().phase ==
            (stage == 2 ? DMX_AUTO_BREAK : DMX_AUTO_MAB));
      dmx_auto_timer_fault_locked(&hm_driver);
    }

    CHECK(hm_rts == 1);

    CHECK(status().phase == DMX_AUTO_FAULT);
    CHECK(hm_driver.tx_failed);
    CHECK(hm_driver.dmx.status == DMX_STATUS_IDLE);
    CHECK(hm_driver.dmx.progress == DMX_PROGRESS_STALE);
    CHECK(!dmx_wait_sent(0, 0));

    CHECK(!dmx_tx_is_idle(0));

    const int64_t floor = hm_driver.dmx.next_controller_break_us;

    if (stage == 0) {
      CHECK(floor >= hm_now_us + 1205);
    }

    CHECK(dmx_auto_stop(0, 0));
    CHECK(status().phase == DMX_AUTO_STOPPED);
    CHECK(dmx_tx_is_idle(0));
    CHECK(!dmx_wait_sent(0, 0));
    CHECK(dmx_auto_stop(0, 0));
    CHECK(hm_driver.tx_failed);
    CHECK(!hm_guards && !hm_mutex_depth && !hm_leases);

    fail_arm = false;
    CHECK(dmx_auto_start(0, frame, 513, 25, false));
    CHECK(due >= floor);
    CHECK(!dmx_tx_is_idle(0));

    fire();
    CHECK(!hm_driver.tx_failed);
    CHECK(status().phase == DMX_AUTO_BREAK);

    fire();
    fire();
    done();

    CHECK(status().completed == 1);
    CHECK(dmx_wait_sent(0, 0));
    CHECK(dmx_auto_stop(0, 35));
    CHECK(dmx_tx_is_idle(0));
    CHECK(dmx_wait_sent(0, 0));
    CHECK(!hm_guards && !hm_mutex_depth && !hm_leases);
  }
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
static void refresh_notifications(void) {
  const rdm_uid_t target = {0x05e0, 9};
  const rdm_request_t rq = {
      .dest_uid = &target,
      .cc = RDM_CC_GET_COMMAND,
      .pid = RDM_PID_DMX_START_ADDRESS,
  };

  for (unsigned timeout = 0; timeout < 2; ++timeout) {
    setup();
    CHECK(dmx_auto_start(0, frame, 513, 25, true));

    stale_notify = !timeout;
    block = timeout;
    response = RDM_RESPONSE_TYPE_ACK;

    uint8_t bytes[231];
    rdm_ack_t ack = {0};
    rdm_send_request(0, &rq, "b", bytes, sizeof bytes, &ack);

    CHECK(hm_driver.task_waiting == NULL);
    CHECK(hm_driver.controller_owner == NULL);
    CHECK(!hm_mutex_depth && !hm_leases);

    if (timeout) {
      CHECK(requests == 0);
      CHECK(status().completed == 0);
      CHECK(status().phase == DMX_AUTO_INTERVAL && due);

      block = false;
      memset(&ack, 0, sizeof ack);
      rdm_send_request(0, &rq, "b", bytes, sizeof bytes, &ack);
    }

    CHECK(!stale_notify);
    CHECK(requests == 1);
    CHECK(ack.err == DMX_OK);
    CHECK(ack.type == RDM_RESPONSE_TYPE_ACK);
    CHECK(status().completed >= 1);
    CHECK(status().phase == DMX_AUTO_INTERVAL && due);
    CHECK(!status().missed_refresh);

    CHECK(dmx_auto_stop(0, 35));
    CHECK(!hm_guards && !hm_mutex_depth && !hm_leases);
  }
}

static void sustained_maximum(void) {
  const rdm_uid_t target = {0x05e0, 9};
  uint8_t payload[231];
  memset(payload, 42, sizeof payload);

  const rdm_request_t rq = {
      .dest_uid = &target,
      .cc = RDM_CC_SET_COMMAND,
      .pid = 0x8001,
      .format = "b",
      .pd = payload,
      .pdl = sizeof payload,
  };

  const uint32_t intervals[] = {25, 990};

  for (unsigned i = 0; i < 2; ++i) {
    setup();
    previous_nsc_break = 0;
    maximum_nsc_gap = 0;
    CHECK(dmx_auto_start(0, frame, 513, intervals[i], true));

    for (unsigned n = 0; n < 320; ++n) {
      response = -1;
      rdm_ack_t ack = {0};

      rdm_send_request(0, &rq, NULL, NULL, 0, &ack);

      CHECK(requests == n + 1);
      CHECK(status().phase == DMX_AUTO_INTERVAL);
      CHECK(!status().missed_refresh);
      CHECK(hm_driver.controller_owner == NULL);
      CHECK(hm_driver.task_waiting == NULL);
      CHECK(!hm_mutex_depth && !hm_leases);

      hm_now_us += 1000;
    }

    CHECK(status().completed > 1);
    printf("REFRESH interval=%u ms max_gap=%lld us completed=%llu\n",
           (unsigned) intervals[i],
           (long long) maximum_nsc_gap,
           (unsigned long long) status().completed);
    CHECK(maximum_nsc_gap > 0);
    CHECK(maximum_nsc_gap <= 1000000);
    previous_nsc_break = 0;
    maximum_nsc_gap = 0;
    CHECK(dmx_auto_stop(0, 35));
    CHECK(!hm_guards && !hm_mutex_depth && !hm_leases);
  }
}

int main(void) {
  TF_RUN(sustained_maximum);
  TF_RUN(refresh_notifications);
  TF_RUN(sustained);
  TF_RUN(lifecycle);
  TF_RUN(faults);
  TF_RUN(fault_recovery);
  TF_RUN(exchanges);
  return tf_finish(0, 0, 0);
}
