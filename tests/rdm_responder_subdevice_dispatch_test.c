/* Exercises the production responder with host stubs at its hardware edges. */
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdarg.h>
static char warning[200];
static int fail_tx;
#include <string.h>

#ifdef _MSC_VER
#define __attribute__(attributes)
#endif
static void test_log(const char *tag, const char *format, ...) {
  (void)tag;
  va_list args;
  va_start(args, format);
  vsnprintf(warning, sizeof warning, format, args);
  va_end(args);
}
#ifndef ESP_LOGW
#define ESP_LOGW(...) test_log(__VA_ARGS__)
#endif

#define TEST_FREERTOS_SEMPHR_EXTERNAL_RECURSIVE_MOCKS 1
#include "dmx/include/service.h"
#include "dmx/include/driver.h"
#include "rdm/include/driver.h"
#include "rdm/include/uid.h"

#ifndef taskENTER_CRITICAL
#define taskENTER_CRITICAL(lock) ((void)(lock))
#endif

#ifndef taskEXIT_CRITICAL
#define taskEXIT_CRITICAL(lock) ((void)(lock))
#endif

/* responder.c only uses this macro with its three required arguments. */
#undef DMX_CHECK
#define DMX_CHECK(condition, error_code, format) \
  do {                                             \
    (void)(format);                                \
    if (!(condition)) return (error_code);         \
  } while (0)

BaseType_t xSemaphoreTakeRecursive(SemaphoreHandle_t mux, TickType_t wait);
BaseType_t xSemaphoreGiveRecursive(SemaphoreHandle_t mux);

/* Include the actual implementation under test. */
#include "../src/rdm/responder.c"

static dmx_driver_t driver;
dmx_driver_t *dmx_driver[DMX_NUM_MAX] = {&driver};
bool dmx_driver_guard_acquire(dmx_port_t port,
                              dmx_driver_guard_t *guard) {
  if (port >= DMX_NUM_MAX || guard == NULL ||
      dmx_driver[port] == NULL) {
    return false;
  }

  guard->driver = dmx_driver[port];
  guard->port = port;
  return true;
}

void dmx_driver_guard_release(dmx_driver_guard_t *guard) {
  if (guard != NULL) {
    guard->driver = NULL;
  }
}
const char *TAG = "rdm-test";

static rdm_header_t request;
static int send_count;
static int subdevice_exists_calls;
static int definition_lookup_calls;
static int get_handler_calls;
static int set_handler_calls;
static rdm_nr_t written_nack;
static rdm_header_t written_header;
static bool is_installed = true;
static bool subdevices[ RDM_SUB_DEVICE_MAX ];
static dmx_rx_lease_t test_lease;

static size_t test_get(dmx_port_t port, const rdm_parameter_definition_t *def,
                       const rdm_header_t *header,
                       const dmx_rx_lease_t *lease) {
  (void)port; (void)def; (void)lease;
  ++get_handler_calls;
  return rdm_write_ack(0, header, NULL, NULL, 0);
}

static size_t test_set(dmx_port_t port, const rdm_parameter_definition_t *def,
                       const rdm_header_t *header,
                       const dmx_rx_lease_t *lease) {
  (void)port; (void)def; (void)lease;
  ++set_handler_calls;
  assert(header->sub_device == request.sub_device);
  return rdm_write_ack(0, header, NULL, NULL, 0);
}

static const rdm_parameter_definition_t root_definition = {
    .pid_cc = RDM_CC_GET_SET,
    .get = {.handler = test_get},
    .set = {.handler = test_set},
};
static const rdm_parameter_definition_t sub_definition = {
    .pid_cc = RDM_CC_GET_SET,
    .get = {.handler = test_get},
    .set = {.handler = test_set},
};

BaseType_t xSemaphoreTakeRecursive(SemaphoreHandle_t mux, TickType_t wait) {
  (void)mux; (void)wait; return pdTRUE;
}
BaseType_t xSemaphoreGiveRecursive(SemaphoreHandle_t mux) {
  (void)mux; return pdTRUE;
}
bool dmx_driver_is_installed(dmx_port_t port) { (void)port; return is_installed; }
bool rdm_read_header_with_lease(dmx_port_t port, const dmx_rx_lease_t *lease,
                     rdm_header_t *header) {
  (void)port; (void)lease; *header = request; return true;
}
const rdm_uid_t *rdm_uid_get(dmx_port_t port) { return &dmx_driver[port]->uid; }
bool dmx_sub_device_exists(dmx_port_t port, dmx_device_num_t num) {
  (void)port;
  ++subdevice_exists_calls;
  assert(num < RDM_SUB_DEVICE_MAX);
  return subdevices[num];
}
const rdm_parameter_definition_t *rdm_definition_get(
    dmx_port_t port, rdm_sub_device_t subdevice, rdm_pid_t pid) {
  (void)port;
  ++definition_lookup_calls;
  if (pid != 0x1234) return NULL;
  if (subdevice == RDM_SUB_DEVICE_ROOT) return &root_definition;
  if (subdevice < RDM_SUB_DEVICE_MAX && subdevices[subdevice])
    return &sub_definition;
  return NULL;
}
size_t rdm_set_all_locked(dmx_port_t p, dmx_driver_t *driver,
                          const rdm_header_t *h, const dmx_rx_lease_t *lease,
                          bool answerless);
size_t rdm_write_nack_reason(dmx_port_t port, const rdm_header_t *header,
                             rdm_nr_t reason) {
  (void)port; written_nack = reason; written_header = *header; return 26;
}
size_t rdm_set_all_locked(dmx_port_t p, dmx_driver_t *driver,
                          const rdm_header_t *h, const dmx_rx_lease_t *lease,
                          bool answerless) {
  (void)driver;
  (void)lease;
  if (answerless) return 0;
  return rdm_write_nack_reason(p, h, RDM_NR_SUB_DEVICE_OUT_OF_RANGE);
}

size_t rdm_write_ack(dmx_port_t port, const rdm_header_t *header,
                     const char *format, const void *pd, size_t pdl) {
  (void)port; (void)format; (void)pd; (void)pdl;
  written_header = *header; return 24;
}
bool dmx_rx_pool_acquire(dmx_rx_pool_t *pool, dmx_rx_frame_kind_t kind,
                         dmx_rx_lease_t *lease) {
  (void)pool; (void)kind; (void)lease; return false;
}
bool dmx_rx_pool_release(dmx_rx_pool_t *pool, dmx_rx_lease_t *lease) {
  (void)pool; (void)lease; return true;
}
bool dmx_rx_pool_lease_is_valid(const dmx_rx_pool_t *pool,
                                const dmx_rx_lease_t *lease) {
  (void)pool;
  (void)lease;
  return true;
}
dmx_parameter_t *dmx_parameter_get_entry(dmx_port_t port,
                                         dmx_device_num_t device,
                                         rdm_pid_t pid) {
  (void)port; (void)device; (void)pid; return NULL;
}
size_t dmx_send_num_with_reason(dmx_port_t port, size_t size, const char **reason) {
  if (fail_tx == 1) {
    driver.dmx.controller_eop_timestamp = 1099;
    *reason = "rx-activity";
    return 0;
  }
  *reason = NULL;
  (void)port; ++send_count; return size;
}
bool dmx_wait_sent(dmx_port_t port, TickType_t ticks) {
  (void)port; (void)ticks; return fail_tx != 2;
}
void dmx_uart_set_rts(dmx_port_t port, int level) { (void)port; (void)level; }
static int64_t fake_now_us = 1100;
int64_t dmx_timer_get_micros_since_boot(void) { return fake_now_us; }
bool dmx_rdm_request_is_recent(const dmx_rx_lease_t *lease) {
  const int64_t observed = lease->metadata.completion_observed_us;
  return observed > 0 && fake_now_us >= observed &&
      fake_now_us - observed < RDM_TIMING_RESPONDER_MAX;
}
bool dmx_pending_rdm_release(dmx_port_t port, dmx_driver_t *d) {
  (void)port;
  memset(&d->rx_pending_rdm_lease, 0, sizeof(d->rx_pending_rdm_lease));
  d->rx_pending_rdm_owner = NULL;
  d->rx_pending_rdm_valid = false;
  return true;
}
bool dmx_pool_release_lease(dmx_port_t port, dmx_rx_lease_t *lease) {
  (void)port; (void)lease; return true;
}
bool rdm_read_header_from_data(const uint8_t *data, size_t size,
                               rdm_header_t *header) {
  (void)data; (void)size; *header = written_header; return true;
}
void rdm_set_boot_loader(dmx_port_t port) { (void)port; }

static void reset_request(uint16_t subdevice, uint8_t cc, uint16_t pid,
                          bool broadcast) {
  static uint64_t next_sequence = 1;
  fake_now_us = 1100;
  driver.rx_request_observed_us = 1000;
  driver.rx_request_sequence = next_sequence++;
  test_lease.metadata.completion_observed_us = 1000;
  test_lease.metadata.sequence = driver.rx_request_sequence;
  memset(&request, 0, sizeof(request));
  request.dest_uid = broadcast ? RDM_UID_BROADCAST_ALL : driver.uid;
  request.src_uid = (rdm_uid_t){.man_id = 0x1234, .dev_id = 0x5678};
  request.sub_device = subdevice;
  request.cc = cc;
  request.pid = pid;
  request.pdl = 0;
  written_nack = 0;
  written_header = (rdm_header_t){0};
  definition_lookup_calls = subdevice_exists_calls = 0;
  get_handler_calls = set_handler_calls = 0;
}

#define CHECK(expr, label) do { \
  if (!(expr)) { fprintf(stderr, "FAIL: %s\n", label); return 1; } \
  printf("PASS: %s\n", label); \
} while (0)

int main(void) {
  for (unsigned cc = 0; cc < 256; ++cc) {
    const int expected = cc == 0x10 || cc == 0x11 || cc == 0x20 ||
                         cc == 0x21 || cc == 0x30 || cc == 0x31;
    if (rdm_cc_is_valid(cc) != expected) {
      fprintf(stderr, "FAIL: command class 0x%02x\n", cc);
      return 1;
    }
  }
  memset(&driver, 0, sizeof(driver));
  driver.mux = (SemaphoreHandle_t)1;
  driver.is_enabled = true;
  driver.uid = (rdm_uid_t){.man_id = 0x1111, .dev_id = 0x2222};
  test_lease.owner = &driver.rx_pool;
  test_lease.kind = DMX_RX_FRAME_KIND_RDM;
  test_lease.valid = true;
  memset(subdevices, 0, sizeof(subdevices));
  subdevices[1] = true;
  subdevices[512] = true;

  reset_request(RDM_SUB_DEVICE_ALL, RDM_CC_GET_COMMAND, 0x1234, false);
  CHECK(rdm_send_response_with_lease(0, &test_lease), "known PID GET ALL sends NACK");
  CHECK(written_nack == RDM_NR_SUB_DEVICE_OUT_OF_RANGE &&
        written_header.sub_device == RDM_SUB_DEVICE_ALL,
        "known PID GET ALL returns NACK 9 with ALL header");
  CHECK(definition_lookup_calls == 0 && get_handler_calls == 0,
        "GET ALL exits before PID lookup and handler");

  reset_request(RDM_SUB_DEVICE_ALL, RDM_CC_GET_COMMAND, 0x4321, false);
  CHECK(rdm_send_response_with_lease(0, &test_lease), "unknown PID GET ALL sends NACK");
  CHECK(written_nack == RDM_NR_SUB_DEVICE_OUT_OF_RANGE &&
        definition_lookup_calls == 0,
        "unknown PID GET ALL returns NACK 9 before lookup");

  reset_request(RDM_SUB_DEVICE_ALL, RDM_CC_SET_COMMAND, 0x1234, false);
  CHECK(rdm_send_response_with_lease(0, &test_lease), "ALL SET sends response");
  CHECK(set_handler_calls == 0 && written_header.sub_device == RDM_SUB_DEVICE_ALL,
        "ALL SET retains its address without invoking root PID handler");

  reset_request(RDM_SUB_DEVICE_ROOT, RDM_CC_GET_COMMAND, 0x1234, false);
  CHECK(rdm_send_response_with_lease(0, &test_lease) && get_handler_calls == 1,
        "root GET dispatch remains intact");
  reset_request(RDM_SUB_DEVICE_ROOT, RDM_CC_SET_COMMAND, 0x1234, false);
  CHECK(rdm_send_response_with_lease(0, &test_lease) && set_handler_calls == 1,
        "root SET dispatch remains intact");
  reset_request(1, RDM_CC_GET_COMMAND, 0x1234, false);
  CHECK(rdm_send_response_with_lease(0, &test_lease) && get_handler_calls == 1,
        "registered subdevice GET dispatch remains intact");
  reset_request(1, RDM_CC_SET_COMMAND, 0x1234, false);
  CHECK(rdm_send_response_with_lease(0, &test_lease) && set_handler_calls == 1,
        "registered subdevice SET dispatch remains intact");
  reset_request(512, RDM_CC_GET_COMMAND, 0x1234, false);
  CHECK(rdm_send_response_with_lease(0, &test_lease) && get_handler_calls == 1 &&
        written_header.sub_device == 512,
        "boundary subdevice 512 GET dispatch remains intact");
  reset_request(512, RDM_CC_SET_COMMAND, 0x1234, false);
  CHECK(rdm_send_response_with_lease(0, &test_lease) && set_handler_calls == 1 &&
        written_header.sub_device == 512,
        "boundary subdevice 512 SET dispatch remains intact");

  reset_request(2, RDM_CC_GET_COMMAND, 0x4321, false);
  CHECK(rdm_send_response_with_lease(0, &test_lease) &&
        written_nack == RDM_NR_SUB_DEVICE_OUT_OF_RANGE &&
        definition_lookup_calls == 0,
        "missing subdevice returns NACK 9 before PID lookup");

  reset_request(513, RDM_CC_GET_COMMAND, 0x1234, false);
  CHECK(rdm_send_response_with_lease(0, &test_lease) &&
        written_nack == RDM_NR_SUB_DEVICE_OUT_OF_RANGE &&
        subdevice_exists_calls == 0 && definition_lookup_calls == 0,
        "subdevice 513 returns NACK 9 without device/PID lookup");
  reset_request(65534, RDM_CC_GET_COMMAND, 0x1234, false);
  CHECK(rdm_send_response_with_lease(0, &test_lease) &&
        written_nack == RDM_NR_SUB_DEVICE_OUT_OF_RANGE &&
        subdevice_exists_calls == 0 && definition_lookup_calls == 0,
        "subdevice 65534 returns NACK 9 without device/PID lookup");

  reset_request(RDM_SUB_DEVICE_ALL, RDM_CC_GET_COMMAND, 0x1234, false);
  CHECK(rdm_send_response_with_lease(0, &test_lease) &&
        written_nack == RDM_NR_SUB_DEVICE_OUT_OF_RANGE &&
        definition_lookup_calls == 0 && get_handler_calls == 0,
        "subdevice 65535 GET returns NACK 9 before lookup");
  reset_request(RDM_SUB_DEVICE_ALL, RDM_CC_SET_COMMAND, 0x1234, false);
  CHECK(rdm_send_response_with_lease(0, &test_lease) && set_handler_calls == 0 &&
        written_header.sub_device == RDM_SUB_DEVICE_ALL,
        "subdevice 65535 SET retains ALL dispatch and request header");

  int before = send_count;
  reset_request(RDM_SUB_DEVICE_ALL, RDM_CC_GET_COMMAND, 0x1234, true);
  CHECK(!rdm_send_response_with_lease(0, &test_lease) && send_count == before,
        "broadcast GET ALL response is suppressed");

  reset_request(RDM_SUB_DEVICE_ROOT, RDM_CC_SET_COMMAND, 0x1234, false);
  before = send_count;
  fake_now_us = 4000;
  CHECK(!rdm_send_response_with_lease(0, &test_lease) &&
        send_count == before && set_handler_calls == 0,
        "expired unicast SET neither mutates nor transmits");

  reset_request(RDM_SUB_DEVICE_ROOT, RDM_CC_SET_COMMAND, 0x1234, true);
  fake_now_us = 4000;
  CHECK(!rdm_send_response_with_lease(0, &test_lease) &&
        send_count == before && set_handler_calls == 1,
        "current broadcast SET executes without late transmission");
  CHECK(!rdm_send_response_with_lease(0, &test_lease) &&
        set_handler_calls == 1,
        "consumed broadcast request cannot execute twice");

  reset_request(RDM_SUB_DEVICE_ROOT, RDM_CC_SET_COMMAND, 0x1234, true);
  driver.rx_request_sequence = 0;
  driver.rx_request_observed_us = 0;
  fake_now_us = 4000;
  CHECK(!rdm_send_response_with_lease(0, &test_lease) &&
        set_handler_calls == 1 && send_count == before,
        "broadcast SET survives BREAK and deadline");
  CHECK(!rdm_send_response_with_lease(0, &test_lease) && set_handler_calls == 1,
        "stale broadcast explicit lease cannot execute twice");

  reset_request(RDM_SUB_DEVICE_ROOT, RDM_CC_SET_COMMAND, 0x1234, true);
  request.dest_uid.man_id = driver.uid.man_id;
  driver.rx_request_sequence = 0;
  driver.rx_request_observed_us = 0;
  CHECK(!rdm_send_response_with_lease(0, &test_lease) &&
        set_handler_calls == 1 && send_count == before,
        "matching manufacturer broadcast is dispatched without TX");

  reset_request(RDM_SUB_DEVICE_ALL, RDM_CC_SET_COMMAND, 0x1234, true);
  request.dest_uid.man_id = driver.uid.man_id;
  CHECK(!rdm_send_response_with_lease(0, &test_lease) &&
        set_handler_calls == 0 && send_count == before,
        "manufacturer broadcast SET ALL dispatches once without TX");
  CHECK(!rdm_send_response_with_lease(0, &test_lease) &&
        set_handler_calls == 0 && send_count == before,
        "manufacturer broadcast SET ALL cannot be replayed");

  reset_request(RDM_SUB_DEVICE_ROOT, RDM_CC_SET_COMMAND, 0x1234, true);
  request.dest_uid.man_id = 0x4321;
  driver.rx_request_sequence = 0;
  driver.rx_request_observed_us = 0;
  CHECK(!rdm_send_response_with_lease(0, &test_lease) &&
        set_handler_calls == 0 && send_count == before,
        "foreign manufacturer broadcast is not dispatched");

  reset_request(RDM_SUB_DEVICE_ROOT, RDM_CC_SET_COMMAND, 0x1234, true);
  driver.rx_answerless_sequence_consumed = test_lease.metadata.sequence;
  CHECK(!rdm_send_response_with_lease(0, &test_lease) &&
        set_handler_calls == 0 && send_count == before,
        "invalidated broadcast cannot use a still-current identity");

  reset_request(RDM_SUB_DEVICE_ROOT, RDM_CC_GET_COMMAND, 0x1234, false);
  ++driver.rx_request_sequence;
  CHECK(!rdm_send_response_with_lease(0, &test_lease) &&
        send_count == before && get_handler_calls == 0,
        "equal timestamp does not authorize a replaced request sequence");

  CHECK(!warning[0], "no TX warnings on success or skipped requests");
  reset_request(RDM_SUB_DEVICE_ROOT, RDM_CC_GET_COMMAND, 0x1234, false);
  fail_tx = 1;
  CHECK(!rdm_send_response_with_lease(0, &test_lease) &&
        strstr(warning, "reason=rx-activity request_age_us=100"),
        "warning uses original request even after live EOP changes");
  reset_request(RDM_SUB_DEVICE_ROOT, RDM_CC_GET_COMMAND, 0x1234, false);
  fail_tx = 2;
  CHECK(!rdm_send_response_with_lease(0, &test_lease) &&
        strstr(warning, "reason=tx-completion-unconfirmed"),
        "completion failure is distinct from TX rejection");

  printf("All production responder dispatch tests passed.\n");
  return 0;
}
