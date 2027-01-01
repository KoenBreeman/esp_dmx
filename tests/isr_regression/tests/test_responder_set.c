/* Exercise the registered handlers with wire requests, real storage and
 * forced storage failures. Only hardware transmission is replaced. */
#include "isr_driver.h"
#include "test_framework.h"
#include "dmx/hal/include/nvs.h"
#include "dmx/include/device.h"
#include "rdm/lease_access.h"
#include "rdm/responder.h"
#include "rdm/responder/include/queue_internal.h"

static size_t tx_size;
static rdm_pid_t queued_pid;

const rdm_uid_t *rdm_uid_get(dmx_port_t port) {
  (void)port;
  return &hm_driver.uid;
}
bool dmx_driver_is_accessible(dmx_port_t port) { return port == 0; }
#if !defined(DMX_TEST_REAL_QUEUE) && \
    ((!defined(DMX_TEST_V51_R164) && !defined(DMX_TEST_V51_R165) && !defined(DMX_TEST_V51_R166)) || !defined(ESP_DMX_V51_CONTROLS))
uint8_t rdm_queue_size(dmx_port_t port) { (void)port; return 0; }
bool rdm_queue_push(dmx_port_t port, rdm_pid_t pid) {
  (void)port;
  queued_pid = pid;
  return true;
}
#endif
size_t dmx_nvs_get(dmx_port_t port, rdm_sub_device_t sd, rdm_pid_t pid,
                   void *data, size_t size) {
  (void)port; (void)sd; (void)pid; (void)data; (void)size;
  return 0;
}
#include "responder_nvs_set.inc"
size_t dmx_send_num_with_reason(dmx_port_t port, size_t size, const char **why) {
  (void)port;
  *why = NULL;
  return tx_size = size;
}
bool dmx_wait_sent(dmx_port_t port, TickType_t wait) {
  (void)port; (void)wait;
  return true;
}
static void reset(void) {
  hm_reset(false);
  hm_driver.uid = (rdm_uid_t){0x05e0, 0x01020304};
  queued_pid = 0;
}
static void cleanup(void) {
  while (hm_driver.device.root.next) {
    dmx_device_t *last = hm_driver.device.root.next;
    while (last->next) last = last->next;
    assert(dmx_device_remove(0, last->num));
  }
  dmx_device_destroy_contents(&hm_driver.device.root);
}
static void request(rdm_cc_t cc, rdm_pid_t pid, uint16_t sd,
                    const void *pd, size_t size) {
  uint8_t frame[260];
  const size_t n = rdm_build(frame, size, cc, false, pid);
  frame[18] = sd >> 8;
  frame[19] = sd;
  if (size) memcpy(frame + 24, pd, size);
  unsigned checksum = 0;
  for (size_t i = 0; i < n - 2; ++i) checksum += frame[i];
  frame[n - 2] = checksum >> 8;
  frame[n - 1] = checksum;
  tx_size = 0;
  isr_break();
  isr_bytes(frame, n);
  assert(rdm_receive_request(0, 0));
  rdm_send_response(0);
  CHECK(!hm_guards && !hm_mutex_depth && !hm_leases);
}
static unsigned response_word(void) {
  return ((unsigned)hm_driver.dmx.data[24] << 8) | hm_driver.dmx.data[25];
}
static void expect_response(rdm_response_type_t type, uint8_t pdl) {
  rdm_header_t h = {0};
  CHECK(rdm_read_header_from_data(hm_driver.dmx.data, tx_size, &h));
  CHECK(h.response_type == type && h.pdl == pdl);
}
static void expect_nack(rdm_nr_t reason) {
  expect_response(RDM_RESPONSE_TYPE_NACK_REASON, 2);
  CHECK(response_word() == reason);
}
static void address_request(uint16_t sd, unsigned address) {
  const uint8_t pd[] = {address >> 8, address & 0xff};
  request(RDM_CC_SET_COMMAND, RDM_PID_DMX_START_ADDRESS, sd, pd, sizeof(pd));
}
static void address(void) {
  reset();
  rdm_dmx_personality_description_t descriptions[] = {
      {.personality_num = 1, .footprint = 1, .description = "One"},
      {.personality_num = 2, .footprint = 10, .description = "Ten"}};
  assert(rdm_register_dmx_personality(0, 2, NULL, NULL));
  assert(rdm_register_dmx_personality_description(0, descriptions, 2, NULL, NULL));
  assert(rdm_register_dmx_start_address(0, NULL, NULL));
  address_request(0, 512);
  expect_response(RDM_RESPONSE_TYPE_ACK, 0);
  CHECK(dmx_get_start_address(0) == 512);
  const unsigned invalid[] = {0, 513, 65535};
  for (size_t i = 0; i < sizeof(invalid) / sizeof(*invalid); ++i) {
    address_request(0, invalid[i]);
    expect_nack(RDM_NR_DATA_OUT_OF_RANGE);
    request(RDM_CC_GET_COMMAND, RDM_PID_DMX_START_ADDRESS, 0, NULL, 0);
    expect_response(RDM_RESPONSE_TYPE_ACK, 2);
    CHECK(response_word() == 512);
    CHECK(dmx_set_start_address(0, 1));
    address_request(0, 512);
  }
  CHECK(dmx_set_start_address(0, 1));
  CHECK(dmx_set_current_personality(0, 2));
  CHECK(dmx_set_start_address(0, 503));
  CHECK(!dmx_set_start_address(0, 504));
  address_request(0, 504);
  expect_nack(RDM_NR_DATA_OUT_OF_RANGE);
  request(RDM_CC_GET_COMMAND, RDM_PID_DMX_START_ADDRESS, 0, NULL, 0);
  CHECK(response_word() == 503);
  assert(dmx_device_add(0, 1));
  assert(rdm_subdevice_parameter_clone(0, 1, RDM_PID_DMX_START_ADDRESS));
  request(RDM_CC_GET_COMMAND, RDM_PID_DMX_START_ADDRESS, 1, NULL, 0);
  expect_response(RDM_RESPONSE_TYPE_ACK, 2);
  CHECK(response_word() == DMX_START_ADDRESS_NONE);
  address_request(1, 1);
  expect_nack(RDM_NR_DATA_OUT_OF_RANGE);
  assert(rdm_subdevice_parameter_clone(0, 1, RDM_PID_DMX_PERSONALITY));
  address_request(1, 504);
  expect_nack(RDM_NR_DATA_OUT_OF_RANGE);
  CHECK(dmx_set_current_personality(0, 1));
  address_request(RDM_SUB_DEVICE_ALL, 504);
  expect_nack(RDM_NR_ALL_CALL_SET_FAIL);
  CHECK(dmx_get_start_address(0) == 503);
  address_request(RDM_SUB_DEVICE_ALL, 502);
  expect_response(RDM_RESPONSE_TYPE_ACK, 0);
  request(RDM_CC_GET_COMMAND, RDM_PID_DMX_START_ADDRESS, 1, NULL, 0);
  expect_response(RDM_RESPONSE_TYPE_ACK, 2);
  CHECK(response_word() == 502);
  rdm_dmx_personality_t no_slots = {0};
  assert(dmx_parameter_set(0, 1, RDM_PID_DMX_PERSONALITY,
                           &no_slots, sizeof(no_slots)) == sizeof(no_slots));
  request(RDM_CC_GET_COMMAND, RDM_PID_DMX_START_ADDRESS, 1, NULL, 0);
  expect_response(RDM_RESPONSE_TYPE_ACK, 2);
  CHECK(response_word() == DMX_START_ADDRESS_NONE);
  address_request(1, 1);
  expect_nack(RDM_NR_DATA_OUT_OF_RANGE);
  cleanup();

  reset();
  assert(rdm_register_dmx_start_address(0, NULL, NULL));
  request(RDM_CC_GET_COMMAND, RDM_PID_DMX_START_ADDRESS, 0, NULL, 0);
  expect_response(RDM_RESPONSE_TYPE_ACK, 2);
  CHECK(response_word() == DMX_START_ADDRESS_NONE);
  address_request(0, 1);
  expect_nack(RDM_NR_DATA_OUT_OF_RANGE);
  CHECK(!dmx_set_start_address(0, 1));
  cleanup();
}
static const char supported_languages[][2] = {{'e','n'}, {'n','l'}, {'f','r'}};

static bool register_test_languages(void) {
  return rdm_register_language_with_capabilities(0, "en", supported_languages,
      sizeof(supported_languages) / sizeof(supported_languages[0]), NULL, NULL);
}

static void language(void) {
  reset();
  assert(rdm_register_device_label(0, "Fixture", NULL, NULL));
  const char empty[3] = {0};
  CHECK(!rdm_register_language(0, NULL, NULL, NULL));
  CHECK(!rdm_register_language(0, empty, NULL, NULL));
  CHECK(!rdm_register_language(0, "e", NULL, NULL));
  CHECK(!rdm_register_language(0, "eng", NULL, NULL));
  CHECK(!rdm_register_language(0, "1n", NULL, NULL));
  CHECK(register_test_languages());
  CHECK(rdm_set_language(0, "nl"));
  char code[3] = {0};
  CHECK(rdm_get_language(0, code) == sizeof(code) && !strcmp(code, "nl"));
  CHECK(queued_pid == RDM_PID_LANGUAGE);
  CHECK(!strcmp(dmx_parameter_get_data(0, 0, RDM_PID_DEVICE_LABEL), "Fixture"));
  CHECK(!rdm_set_language(0, empty));
  CHECK(!rdm_set_language(0, "1n"));
  CHECK(!strcmp(dmx_parameter_get_data(0, 0, RDM_PID_DEVICE_LABEL), "Fixture"));
  dmx_parameter_t *entry = dmx_parameter_get_entry(0, 0, RDM_PID_LANGUAGE);
  if (entry) {
    request(RDM_CC_SET_COMMAND, RDM_PID_LANGUAGE, 0, "fr", 2);
    expect_response(RDM_RESPONSE_TYPE_ACK, 0);
    request(RDM_CC_SET_COMMAND, RDM_PID_LANGUAGE, 0, empty, 2);
    expect_response(RDM_RESPONSE_TYPE_ACK, 0);
    request(RDM_CC_GET_COMMAND, RDM_PID_LANGUAGE, 0, NULL, 0);
    CHECK(response_word() == ('e' << 8 | 'n'));
    request(RDM_CC_SET_COMMAND, RDM_PID_LANGUAGE, 0, "e1", 2);
    expect_nack(RDM_NR_DATA_OUT_OF_RANGE);
    void *data = entry->data;
    entry->data = NULL;
    request(RDM_CC_SET_COMMAND, RDM_PID_LANGUAGE, 0, "nl", 2);
    expect_nack(RDM_NR_HARDWARE_FAULT);
    entry->data = data;
    request(RDM_CC_GET_COMMAND, RDM_PID_LANGUAGE, 0, NULL, 0);
    expect_response(RDM_RESPONSE_TYPE_ACK, 2);
    CHECK(response_word() == ('e' << 8 | 'n'));
  }
  cleanup();
}
static void language_null(void) {
  reset();
  // An old build incorrectly accepts "eng", so still enter its NULL path.
  if (!register_test_languages())
    assert(rdm_register_language(0, "eng", NULL, NULL));
  char old[3], current[3];
  assert(rdm_get_language(0, old) == 3);
  CHECK(rdm_register_language(0, NULL, NULL, NULL));
  CHECK(!rdm_set_language(0, NULL));
  CHECK(rdm_get_language(0, current) == 3 && !memcmp(old, current, 3));
  const char fixed_code[2] = {'f', 'r'};
  CHECK(rdm_set_language(0, fixed_code));
  CHECK(rdm_get_language(0, current) == 3 && !strcmp(current, "fr"));
  cleanup();
}
static void language_all(void) {
  reset();
  assert(register_test_languages());
  assert(dmx_device_add(0, 1));
  request(RDM_CC_SET_COMMAND, RDM_PID_LANGUAGE, RDM_SUB_DEVICE_ALL, "fr", 2);
  expect_nack(RDM_NR_ALL_CALL_SET_FAIL);
  assert(rdm_subdevice_parameter_clone(0, 1, RDM_PID_LANGUAGE));
  request(RDM_CC_SET_COMMAND, RDM_PID_LANGUAGE, RDM_SUB_DEVICE_ALL, "fr", 2);
  expect_response(RDM_RESPONSE_TYPE_ACK, 0);
  request(RDM_CC_GET_COMMAND, RDM_PID_LANGUAGE, 1, NULL, 0);
  expect_response(RDM_RESPONSE_TYPE_ACK, 2);
  CHECK(response_word() == ('f' << 8 | 'r'));
  const uint8_t defaults[] = {0, 0};
  request(RDM_CC_SET_COMMAND, RDM_PID_LANGUAGE, RDM_SUB_DEVICE_ALL,
          defaults, sizeof(defaults));
  expect_response(RDM_RESPONSE_TYPE_ACK, 0);
  request(RDM_CC_GET_COMMAND, RDM_PID_LANGUAGE, 1, NULL, 0);
  CHECK(response_word() == ('e' << 8 | 'n'));
  request(RDM_CC_GET_COMMAND, RDM_PID_LANGUAGE_CAPABILITIES, 1, NULL, 0);
  expect_response(RDM_RESPONSE_TYPE_ACK, sizeof(supported_languages));
  CHECK(!memcmp(hm_driver.dmx.data + 24, supported_languages, sizeof(supported_languages)));
  cleanup();
}
static void target_info_and_sensor_all(void) {
  reset();
  assert(rdm_register_device_info(0, 123, 456, 789, NULL, NULL));
  assert(dmx_device_add(0, 1));
  assert(dmx_device_add(0, 2));
  assert(rdm_register_sensor_value(0, 1, NULL, NULL));
  assert(rdm_subdevice_parameter_clone(0, 2, RDM_PID_SENSOR_VALUE));
  CHECK(rdm_sensor_set(0, 0, 0, 17));
  CHECK(rdm_sensor_set(0, 2, 0, 23));
  const uint8_t all = RDM_SENSOR_NUM_MAX;
  request(RDM_CC_SET_COMMAND, RDM_PID_SENSOR_VALUE, RDM_SUB_DEVICE_ALL, &all, 1);
  expect_response(RDM_RESPONSE_TYPE_ACK, 9);
  static const uint8_t sensor_response[] = {RDM_SENSOR_NUM_MAX, 0, 0, 0, 0, 0, 0, 0, 0};
  CHECK(!memcmp(hm_driver.dmx.data + 24, sensor_response, sizeof(sensor_response)));
  rdm_sensor_value_t value;
  CHECK(rdm_sensor_get(0, 0, 0, &value) && value.recorded_value == 0);
  CHECK(rdm_sensor_get(0, 2, 0, &value) && value.recorded_value == 23);
  request(RDM_CC_GET_COMMAND, RDM_PID_DEVICE_INFO, 2, NULL, 0);
  expect_response(RDM_RESPONSE_TYPE_ACK, sizeof(rdm_device_info_t));
  CHECK(hm_driver.dmx.data[24] == 1 && hm_driver.dmx.data[25] == 0);
  CHECK(hm_driver.dmx.data[38] == 0xff && hm_driver.dmx.data[39] == 0xff);
  CHECK(hm_driver.dmx.data[40] == 0 && hm_driver.dmx.data[41] == 2);
  CHECK(hm_driver.dmx.data[42] == 1);
  cleanup();
}

static void reset_callback(dmx_port_t port, rdm_header_t *req,
                           rdm_header_t *res, void *ctx) {
  (void)port; (void)req; (void)res; (void)ctx;
}
static void reset_and_discovery(void) {
  reset();
  assert(rdm_register_disc_mute(0, NULL, NULL));
  assert(rdm_register_disc_un_mute(0, NULL, NULL));
  assert(rdm_register_reset_device(0, reset_callback, NULL));
  request(RDM_CC_DISC_COMMAND, RDM_PID_DISC_MUTE, 0, NULL, 0);
  CHECK(tx_size >= 26);
  uint8_t *mute = dmx_parameter_get_data(0, 0, RDM_PID_DISC_MUTE);
  assert(mute && *mute == 1);
  dmx_parameter_t *entry = dmx_parameter_get_entry(0, 0, RDM_PID_RESET_DEVICE);
  void *data = entry->data;
  entry->data = NULL;
  const uint8_t warm = RDM_RESET_TYPE_WARM;
  request(RDM_CC_SET_COMMAND, RDM_PID_RESET_DEVICE, 0, &warm, 1);
  expect_nack(RDM_NR_HARDWARE_FAULT);
  CHECK(*mute == 1);
  entry->data = data;
  request(RDM_CC_SET_COMMAND, RDM_PID_RESET_DEVICE, 0, &warm, 1);
  expect_response(RDM_RESPONSE_TYPE_ACK, 0);
  CHECK(!*mute);
  const rdm_pid_t pids[] = {RDM_PID_DISC_MUTE, RDM_PID_DISC_UN_MUTE};
  for (size_t i = 0; i < sizeof(pids) / sizeof(*pids); ++i) {
    entry = dmx_parameter_get_entry(0, 0, pids[i]);
    data = entry->data;
    entry->data = NULL;
    request(RDM_CC_DISC_COMMAND, pids[i], 0, NULL, 0);
    CHECK(!tx_size);
    entry->data = data;
  }
  cleanup();
}
#ifdef DMX_TEST_V51_NATIVE
#include "native_v51_cases.inc"
#endif

int main(int argc, char **argv) {
  setvbuf(stdout, NULL, _IONBF, 0);
#ifdef DMX_TEST_V51_NATIVE
  native_v51_cases();
  return tf_finish(0,0,0);
#endif
  if (argc > 1 && !strcmp(argv[1], "null")) {
    TF_RUN(language_null);
  } else {
    TF_RUN(address);
    TF_RUN(language);
    TF_RUN(reset_and_discovery);
    if (argc == 1) {
      TF_RUN(language_null);
      TF_RUN(language_all);
      TF_RUN(target_info_and_sensor_all);
    }
  }
  return tf_finish(0,0,0);
}
