/* Real ISR, request consumer, dispatcher, registry, handler and codec.
 * TX start/completion are deterministic replaceable edges, not wire timing. */
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#include "isr_driver.h"
#include "rdm/responder.h"
#include "rdm/lease_access.h"
#include "dmx/hal/include/nvs.h"
#include "test_framework.h"
void dmx_uart_txfifo_reset(dmx_port_t p) { (void)p; }
#include "rdm/responder/include/queue_internal.h"
#include "lifecycle_extract.inc"

static size_t tx_size, tx_calls;
static bool fail_start, fail_done, fail_nvs;
static uint8_t tn;
static const rdm_parameter_definition_t *normal_def;
static rdm_parameter_definition_t bad_def;
const rdm_uid_t *rdm_uid_get(dmx_port_t p) { (void)p; return &hm_driver.uid; }
bool dmx_driver_is_accessible(dmx_port_t p) { return p == 0; }
uint8_t rdm_queue_size(dmx_port_t p) { (void)p; return 3; }
bool dmx_nvs_set(dmx_port_t p, rdm_sub_device_t s, rdm_pid_t pid,
                 const void *data, size_t n) {
  (void)p; (void)s; (void)pid; (void)data; (void)n; return !fail_nvs;
}
size_t dmx_send_num_with_reason(dmx_port_t p, size_t n, const char **reason) {
  *reason = NULL;
  (void)p; tx_size = n; ++tx_calls; return fail_start ? 0 : n;
}
bool dmx_wait_sent(dmx_port_t p, TickType_t t) { (void)p; (void)t; return !fail_done; }

static void cleanup(void) {
  while (hm_driver.device.root.next) {
    dmx_device_t *last = hm_driver.device.root.next;
    while (last->next) last = last->next;
    assert(dmx_device_remove(0, last->num));
  }
  for (size_t i = 0; i < hm_driver.device.root.parameter_count; ++i)
    free(hm_driver.device.root.parameters[i]);
  free(hm_driver.device.root.parameters);
  hm_driver.device.root.parameters = NULL;
  hm_driver.device.root.parameter_count = 0;
}
static void add(rdm_sub_device_t sd, rdm_pid_t pid) {
  assert(dmx_parameter_add(0, sd, pid, DMX_PARAMETER_TYPE_STATIC, NULL, 0));
  if (normal_def) assert(rdm_definition_set(0, sd, pid, normal_def));
}
static void fill(rdm_sub_device_t sd, size_t count) {
  add(sd, RDM_PID_DEVICE_INFO);
  for (size_t i = 0; i < count; ++i) {
    if (sd == 0 && i == 42) add(sd, RDM_PID_IDENTIFY_DEVICE);
    if (sd == 0 && i == 115) add(sd, RDM_PID_SOFTWARE_VERSION_LABEL);
    add(sd, (rdm_pid_t)(0x8001 + i));
  }
  add(sd, RDM_PID_DISC_MUTE);
}
static void reset(size_t count) {
  hm_reset(false);
  hm_driver.uid = (rdm_uid_t){0x05e0, 0x01020304};
  tx_size = tx_calls = 0; fail_start = fail_done = false; tn = 254;
  assert(rdm_register_supported_parameters(0, NULL, NULL));
  normal_def = rdm_definition_get(0, 0, RDM_PID_SUPPORTED_PARAMETERS);
  assert(normal_def);
  fill(0, count);
}
static bool request(uint16_t pid, uint16_t sd, uint8_t source, uint8_t port,
                    size_t pdl) {
  uint8_t f[260];
  size_t n = rdm_build(f, pdl, RDM_CC_GET_COMMAND, false, pid);
  f[14] = source; f[15] = ++tn; f[16] = port;
  f[18] = sd >> 8; f[19] = (uint8_t)sd;
  unsigned sum = 0;
  for (size_t i = 0; i < n - 2; ++i) sum += f[i];
  f[n-2] = sum >> 8; f[n-1] = (uint8_t)sum;
  isr_break(); isr_bytes(f, n);
  assert(rdm_receive_request(0, 0));
  bool sent = rdm_send_response(0);
  CHECK(!hm_driver.rx_pending_rdm_valid && !hm_driver.rx_responder_snapshot);
  CHECK(hm_guards == 0 && hm_leases == 0 && hm_mutex_depth == 0);
  return sent;
}
static void page_expected(uint16_t sd, uint8_t source, uint8_t port, size_t first,
                          size_t count, bool more, const rdm_pid_t *expected) {
  CHECK(request(RDM_PID_SUPPORTED_PARAMETERS, sd, source, port, 0));
  rdm_header_t h = {0};
  CHECK(rdm_read_header_from_data(hm_driver.dmx.data, tx_size, &h));
  CHECK(tx_size == 26 + 2 * count && h.pdl == 2 * count);
  CHECK(h.response_type == (more ? RDM_RESPONSE_TYPE_ACK_OVERFLOW : RDM_RESPONSE_TYPE_ACK));
  CHECK(h.cc == RDM_CC_GET_COMMAND_RESPONSE && h.pid == RDM_PID_SUPPORTED_PARAMETERS);
  CHECK(h.sub_device == sd && h.tn == tn && h.message_count == 3);
  CHECK(h.dest_uid.man_id == 0x05e0 && h.dest_uid.dev_id == (0x09090900u | source));
  CHECK(rdm_uid_is_eq(&h.src_uid, &hm_driver.uid));
  for (size_t i = 0; i < count; ++i) {
    uint16_t pid = ((uint16_t)hm_driver.dmx.data[24+2*i] << 8) | hm_driver.dmx.data[25+2*i];
    CHECK(pid == (expected ? expected[i] : 0x8001 + first + i));
  }
  unsigned sum = 0;
  for (size_t i = 0; i < tx_size-2; ++i) sum += hm_driver.dmx.data[i];
  CHECK((uint16_t)sum == ((uint16_t)hm_driver.dmx.data[tx_size-2] << 8 | hm_driver.dmx.data[tx_size-1]));
}
static void page(uint16_t sd, uint8_t source, uint8_t port, size_t first,
                 size_t count, bool more) {
  page_expected(sd, source, port, first, count, more, NULL);
}
static void nack(rdm_nr_t reason) {
  rdm_header_t h = {0};
  CHECK(rdm_read_header_from_data(hm_driver.dmx.data, tx_size, &h));
  CHECK(h.response_type == RDM_RESPONSE_TYPE_NACK_REASON && h.pdl == 2);
  CHECK((((uint16_t)hm_driver.dmx.data[24] << 8) | hm_driver.dmx.data[25]) == reason);
}
static void t_pages(void) {
  const size_t cases[] = {0, 1, 104, 114, 115, 116, 230, 231, 512};
  for (size_t k = 0; k < sizeof cases / sizeof *cases; ++k) {
    size_t count = cases[k]; reset(count);
    uint16_t local[514]; memset(local, 0xFF, sizeof local);
    CHECK(rdm_get_supported_parameters(0, NULL, 0) == 2 * count);
    CHECK(rdm_get_supported_parameters(0, local, 3) == 2 * count);
    CHECK(local[0] == (count ? 0x8001 : 0xffff) && local[1] == 0xffff);
    CHECK(rdm_get_supported_parameters(0, local, sizeof local) == 2 * count);
    for (size_t i = 0; i < count; ++i) CHECK(local[i] == 0x8001+i);
    CHECK(local[count] == 0xffff);
    size_t first = 0;
    do {
      size_t n = count - first > 115 ? 115 : count - first;
      page(0, 9, 1, first, n, first + n < count); first += n;
    } while (first < count);
    page(0, 9, 1, 0, count > 115 ? 115 : count, count > 115);
    cleanup();
  }
}
static void t_interrupt(void) {
  reset(231);
  add(1, RDM_PID_SUPPORTED_PARAMETERS);
  assert(rdm_definition_set(0, 1, RDM_PID_SUPPORTED_PARAMETERS, normal_def));
  fill(1, 231);
  page(0, 9, 1, 0, 115, true);
  page(0, 8, 1, 0, 115, true);
  page(0, 8, 2, 0, 115, true);
  page(1, 8, 2, 0, 115, true);
  page(0, 8, 2, 0, 115, true);
  CHECK(request(0x7000, 0, 8, 2, 0)); nack(RDM_NR_UNKNOWN_PID);
  page(0, 8, 2, 0, 115, true);
  CHECK(request(RDM_PID_SUPPORTED_PARAMETERS, 0, 8, 2, 1)); nack(RDM_NR_FORMAT_ERROR);
  page(0, 8, 2, 0, 115, true);
  CHECK(request(RDM_PID_SUPPORTED_PARAMETERS, RDM_SUB_DEVICE_ALL, 8, 2, 0));
  nack(RDM_NR_SUB_DEVICE_OUT_OF_RANGE);
  page(0, 8, 2, 0, 115, true);
  add(0, 0x8001+231);
  page(0, 8, 2, 115, 115, true);
  page(0, 8, 2, 230, 1, false);
  page(0, 8, 2, 0, 115, true);
  page(0, 8, 2, 115, 115, true);
  page(0, 8, 2, 230, 2, false);
  cleanup();
}
static void t_failure(void) {
  reset(231);
  fail_start = true;
  CHECK(!request(RDM_PID_SUPPORTED_PARAMETERS, 0, 9, 1, 0));
  fail_start = false; page(0, 9, 1, 0, 115, true);
  fail_done = true;
  CHECK(!request(RDM_PID_SUPPORTED_PARAMETERS, 0, 9, 1, 0));
  fail_done = false;
  bad_def = *normal_def; bad_def.get.response.format = "w$";
  assert(rdm_definition_set(0, 0, RDM_PID_SUPPORTED_PARAMETERS, &bad_def));
  CHECK(request(RDM_PID_SUPPORTED_PARAMETERS, 0, 9, 1, 0));
  nack(RDM_NR_HARDWARE_FAULT);
  assert(rdm_definition_set(0, 0, RDM_PID_SUPPORTED_PARAMETERS, normal_def));
  page(0, 9, 1, 115, 115, true);
  fail_done = true;
  CHECK(!request(RDM_PID_SUPPORTED_PARAMETERS, 0, 9, 1, 0));
  fail_done = false;
  page(0, 8, 1, 0, 115, true);
  page(0, 8, 1, 115, 115, true);
  page(0, 8, 1, 230, 1, false);
  cleanup();
}
static void t_lifecycle(void) {
  reset(231);
  page(0, 9, 1, 0, 115, true);
  CHECK(dmx_driver_disable(0));
  CHECK(!hm_driver.is_enabled && hm_driver.rdm.supported.next == 0);
  CHECK(dmx_driver_enable(0));
  page(0, 9, 1, 0, 115, true);
  page(0, 9, 1, 115, 115, true);
  page(0, 9, 1, 230, 1, false);
  cleanup();
}
static void t_boundary(void) {
  reset(0);
  rdm_header_t h = {.cc=RDM_CC_GET_COMMAND, .pid=0x8001, .src_uid={0x05e0,7}};
  uint8_t pd[231]; memset(pd, 0xab, sizeof pd);
  const size_t valid[] = {0, 1, 230, 231};
  for (size_t i = 0; i < sizeof(valid) / sizeof(*valid); ++i) {
    const size_t n = valid[i];
    memset(hm_driver.dmx.data, 0x5a, DMX_PACKET_SIZE_MAX);
    CHECK(rdm_write_ack(0, &h, "b", pd, n) == n + 26);
    CHECK(hm_driver.dmx.data[26 + n] == 0x5a);
    CHECK(!memcmp(hm_driver.dmx.data + 24, pd, n));
  }
  CHECK(rdm_write_ack(0,&h,"b",pd,231) == 257);
  CHECK(hm_driver.dmx.data[2] == 255 && hm_driver.dmx.data[23] == 231);
  CHECK(rdm_write_ack_overflow(0,&h,"b",pd,231) == 257);
  CHECK(hm_driver.dmx.data[16] == RDM_RESPONSE_TYPE_ACK_OVERFLOW);
  uint8_t prior[257]; memcpy(prior,hm_driver.dmx.data,sizeof prior);
  CHECK(!rdm_write_ack(0, &h, "w", pd, 1));
  CHECK(!rdm_write_ack(0, &h, "a", "", 1));
  CHECK(!memcmp(prior, hm_driver.dmx.data, sizeof prior));
  const size_t sizes[] = {232,255,256,300,SIZE_MAX};
  for (size_t i=0;i<sizeof sizes/sizeof *sizes;++i) {
    CHECK(rdm_write_ack(0,&h,"b",pd,sizes[i]) == 0);
    CHECK(rdm_write_ack_overflow(0,&h,"b",pd,sizes[i]) == 0);
    CHECK(memcmp(prior,hm_driver.dmx.data,sizeof prior)==0);
  }
  CHECK(rdm_write_ack_overflow(0,&h,NULL,NULL,0)==0);
  bad_def=*normal_def; bad_def.pdl_size=231;
  CHECK(rdm_definition_set(0,0,RDM_PID_SUPPORTED_PARAMETERS,&bad_def));
  bad_def.pdl_size=232;
  CHECK(!rdm_definition_set(0,0,RDM_PID_SUPPORTED_PARAMETERS,&bad_def));
  cleanup();
}
static void shared_device(uint16_t sd) {
  add(sd, RDM_PID_SUPPORTED_PARAMETERS);
  assert(rdm_definition_set(0, sd, RDM_PID_SUPPORTED_PARAMETERS, normal_def));
}

static void t_storage(void) {
  reset(0);
  uint16_t address = 400, readback = 0;
  CHECK(dmx_parameter_add(0, 1, 0x8001, DMX_PARAMETER_TYPE_DYNAMIC, NULL, 2));
  CHECK(dmx_parameter_copy(0, 1, 0x8001, &readback, 2) == 2 && readback == 0);
  CHECK(dmx_parameter_set(0, 1, 0x8001, &address, 2) == 2);
  CHECK(dmx_parameter_add(0, 1, 0x8002, DMX_PARAMETER_TYPE_NON_VOLATILE, NULL, 2));
  CHECK(dmx_parameter_set(0, 1, 0x8002, &address, 2) == 2);
  CHECK(hm_driver.device.parameter_count.staged == 1);
  fail_nvs = true;
  CHECK(dmx_parameter_commit(0) == 0);
  CHECK(hm_driver.device.parameter_count.staged == 1);
  fail_nvs = false;
  CHECK(dmx_parameter_commit(0) == 0x8002);
  CHECK(hm_driver.device.parameter_count.staged == 0);
  CHECK(dmx_parameter_copy(0, 1, 0x8001, &readback, 2) == 2 && readback == address);
  CHECK(dmx_parameter_set(0, 1, 0x8002, &address, 2) == 2);
  CHECK(dmx_device_remove(0, 1));
  CHECK(hm_driver.device.parameter_count.staged == 0);
  cleanup();
}

static void t_shared(void) {
  reset(0);
  CHECK(dmx_sub_device_set_index_capacity(0, 512));
  uint16_t addresses[512];
  hm_driver.device.parameter_count.sub_devices = 8;
  add(0, RDM_PID_DEVICE_LABEL);
  for (unsigned sd = 1; sd <= 512; ++sd) {
    addresses[sd - 1] = sd;
    const rdm_pid_t pid = 0x8000 + sd;
    CHECK(dmx_parameter_add(0, sd, pid, DMX_PARAMETER_TYPE_DYNAMIC,
                            &addresses[sd - 1], sizeof(uint16_t)));
    CHECK(dmx_parameter_get_entry(0, sd, pid)->data_in_block);
    shared_device(sd);
    add(0, pid);
  }
  add(0, 0x8201);  /* Excluded trailing entry must not cause another page. */
  CHECK(!rdm_set_shared_subdevice_pid_range(0, 0x8001, 0x8000));
  CHECK(!rdm_set_shared_subdevice_pid_range(0, 0, 0x8200));
  CHECK(!rdm_set_shared_subdevice_pid_range(0, 0x8000, 0xffe0));
  hm_mutex_busy = true;
  CHECK(!rdm_set_shared_subdevice_pid_range(0, 0x8001, 0x8200));
  hm_mutex_busy = false;
  dmx_rx_lease_t active = {0};
  hm_driver.rx_responder_snapshot = &active;
  CHECK(!rdm_set_shared_subdevice_pid_range(0, 0x8001, 0x8200));
  hm_driver.rx_responder_snapshot = NULL;
  CHECK(rdm_get_supported_parameters(0, NULL, 0) == 514 * 2);
  CHECK(rdm_set_shared_subdevice_pid_range(0, 0x8001, 0x8200));
  uint16_t root[2] = {0};
  CHECK(rdm_get_supported_parameters(0, root, sizeof root) == 4);
  CHECK(root[0] == RDM_PID_DEVICE_LABEL && root[1] == 0x8201);
  CHECK(request(RDM_PID_SUPPORTED_PARAMETERS, 0, 9, 1, 0));
  CHECK(hm_driver.dmx.data[23] == 4 && hm_driver.dmx.data[24] == 0 &&
        hm_driver.dmx.data[25] == RDM_PID_DEVICE_LABEL &&
        hm_driver.dmx.data[26] == 0x82 && hm_driver.dmx.data[27] == 1);
  page(1, 9, 1, 0, 115, true);
  page(512, 9, 1, 0, 115, true);
  fail_done = true;
  CHECK(!request(RDM_PID_SUPPORTED_PARAMETERS, 512, 9, 1, 0));
  fail_done = false;
  CHECK(rdm_set_shared_subdevice_pid_range(0, 0x8001, 0x8200));
  CHECK(dmx_sub_device_set_index_capacity(0, 104));
  page(512, 9, 1, 115, 115, true);
  page(512, 9, 1, 230, 115, true);
  page(512, 9, 1, 345, 115, true);
  page(512, 9, 1, 460, 52, false);
  page(512, 9, 1, 0, 115, true);
  CHECK(rdm_set_shared_subdevice_pid_range(0, 0x8001, 0x8073));
  page(512, 9, 1, 0, 115, false);
  CHECK(rdm_set_shared_subdevice_pid_range(0, 0x8001, 0x8074));
  page(512, 9, 1, 0, 115, true);
  page(512, 9, 1, 115, 1, false);
  CHECK(rdm_set_shared_subdevice_pid_range(0, 0, 0));
  page(512, 9, 1, 0, 0, false);
  CHECK(dmx_sub_device_set_index_capacity(0, 0));
  CHECK(!hm_guards && !hm_mutex_depth && !hm_leases);
  cleanup();
}

/* ESPHome's 11 baseline root parameters and a common channel PID list.
 * Expected wire order is supplied by the fixture, independent of the handler.
 * Keep this test self-contained in esp_dmx; no ESPHome checkout is needed. */
static void t_shared_registration_order(void) {
  const rdm_pid_t root[] = {
    RDM_PID_DISC_UNIQUE_BRANCH, RDM_PID_DISC_MUTE, RDM_PID_DISC_UN_MUTE,
    RDM_PID_DEVICE_INFO, RDM_PID_SOFTWARE_VERSION_LABEL, RDM_PID_IDENTIFY_DEVICE,
    RDM_PID_QUEUED_MESSAGE, RDM_PID_MANUFACTURER_LABEL, RDM_PID_DEVICE_LABEL
  };
  const rdm_pid_t expected_root[] = {
    RDM_PID_MANUFACTURER_LABEL, RDM_PID_DEVICE_LABEL
  };
  unsigned requests = 0;
  /* Retain every existing count and extend to the 256/512 scale points. */
  for (unsigned trial = 1; trial <= 106; ++trial) {
    const unsigned count = trial <= 104 ? trial : (trial == 105 ? 256 : 512);
    for (unsigned order = 0; order < 4; ++order) {
      rdm_pid_t expected[512];
      unsigned used = 0;
      const unsigned delayed = (count + 1) / 2;
      for (unsigned ch = 1; ch <= count; ++ch) {
        if (order == 2 && !(ch % 2)) continue;
        if (order == 3 && ch == delayed) continue;
        expected[used++] = 0x8000 + (order == 1 ? count + 1 - ch : ch);
      }
      if (order == 2) {
        for (unsigned ch = 2; ch <= count; ch += 2)
          expected[used++] = 0x8000 + ch;
      }
      if (order == 3) expected[used++] = 0x8000 + delayed;
      assert(used == count);

      for (unsigned indexed = 0; indexed <= 1; ++indexed) {
        hm_reset(false);
        hm_driver.uid = (rdm_uid_t){0x05e0, 0x01020304};
        tx_size = tx_calls = 0;
        fail_start = fail_done = false;
        tn = 254;
        for (unsigned i = 0; i < sizeof root / sizeof root[0]; ++i) add(0, root[i]);
        assert(rdm_register_supported_parameters(0, NULL, NULL));
        normal_def = rdm_definition_get(0, 0, RDM_PID_SUPPORTED_PARAMETERS);
        assert(normal_def);
        add(0, RDM_PID_PARAMETER_DESCRIPTION);
        assert(rdm_set_shared_subdevice_pid_range(0, 0x8001, 0x8000 + count));
        assert(dmx_sub_device_set_index_capacity(0, indexed ? count : 0));

        for (unsigned sd = 1; sd <= count; ++sd) assert(dmx_device_add(0, sd));
        for (unsigned i = 0; i < count; ++i) {
          const uint16_t sd = expected[i] - 0x8000;
          /* Leave one root prototype absent until the retry; the sub-device
           * still exists. Model registration state, not concurrent activity. */
          if (order != 3 || i + 1 < count) add(0, expected[i]);
          assert(dmx_parameter_add(0, sd, expected[i], DMX_PARAMETER_TYPE_STATIC,
                                   NULL, 0));
          shared_device(sd);
        }
        for (unsigned phase = 0; phase <= (unsigned)(order == 3); ++phase) {
          const unsigned registered = count - (order == 3 && phase == 0);
          if (phase) {
            add(0, expected[count - 1]);
            add(0, expected[count - 1]); /* Must not append a duplicate. */
          }
          CHECK(hm_driver.device.root.parameter_count == 12 + registered);
          page_expected(0, 9, 1, 0, 2, false, expected_root);
          ++requests;
          for (unsigned sd = 1; sd <= count; ++sd) {
            size_t first = 0;
            do {
              const size_t remaining = registered - first;
              const size_t n = remaining > 115 ? 115 : remaining;
              page_expected(sd, 9, 1, first, n, first + n < registered,
                            expected + first);
              ++requests;
              first += n;
            } while (first < registered);
          }
        }
        CHECK(dmx_sub_device_set_index_capacity(0, 0));
        CHECK(!hm_guards && !hm_mutex_depth && !hm_leases);
        cleanup();
      }
    }
  }
  CHECK(requests == 88940);
  INFO_VAL("Shared PID registration order: %u requests", requests);
}

extern unsigned hm_mutex_calls;
static void t_k18(void) {
  const unsigned scales[] = {8, 104, 256, 512};
  for (unsigned index = 0; index <= 1; ++index) {
    for (unsigned k = 0; k < 4; ++k) {
      const unsigned n = scales[k];
      reset(0);
      CHECK(dmx_sub_device_set_index_capacity(0, index ? n : 0));
      for (unsigned sd = 1; sd <= n; ++sd) {
        CHECK(dmx_device_add(0, sd));
        add(sd, 0x8000 + sd);
        add(0, 0x8000 + sd);
      }
      for (unsigned enhanced = 0; enhanced <= 1; ++enhanced) {
        for (unsigned sub = 0; sub <= 1; ++sub) {
          const unsigned before = hm_mutex_calls;
          unsigned pages = 0;
          do {
            CHECK(request(enhanced ? RDM_PID_SUPPORTED_PARAMETERS_ENHANCED :
                          RDM_PID_SUPPORTED_PARAMETERS, sub ? n : 0, 9, 1, 0));
            CHECK(++pages <= 12);
            printf("K18 %u %u %u %u %u ", n, index, enhanced, sub, pages);
            for (size_t b = 0; b < tx_size; ++b) printf("%02x", hm_driver.dmx.data[b]);
            puts("");
          } while (hm_driver.rdm.supported.next && pages < 12);
          CHECK(!hm_driver.rdm.supported.next);
          INFO_VAL("K18 locks %u/%u/%u/%u = %u over %u pages", n, index,
                   enhanced, sub, hm_mutex_calls - before, pages);
          CHECK(hm_mutex_calls - before <= 24 * pages);
        }
      }
      CHECK(dmx_sub_device_set_index_capacity(0, 0));
      cleanup();
    }
  }
}

int main(void) {
  TF_RUN(t_k18);
  TF_RUN(t_storage); TF_RUN(t_shared); TF_RUN(t_shared_registration_order);
  TF_RUN(t_pages); TF_RUN(t_interrupt); TF_RUN(t_failure); TF_RUN(t_lifecycle); TF_RUN(t_boundary);
  return tf_finish(0,0,0);
}
