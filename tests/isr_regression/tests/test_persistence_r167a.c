/* Reuse the production registry and responder fixture, replacing only NVS. */
#define main existing_responder_fixture_main
#define dmx_nvs_get existing_responder_nvs_get
#define dmx_nvs_set existing_responder_nvs_set
#include "test_responder_set.c"
#undef dmx_nvs_set
#undef dmx_nvs_get
#undef main

#include "rdm/v51/native_diagnostics.h"

typedef struct {
  rdm_sub_device_t sub_device;
  rdm_pid_t pid;
  uint8_t data[8];
  size_t size;
} saved_value_t;

static saved_value_t saved[4];
static size_t saved_count;
static rdm_pid_t attempts[16];
static rdm_sub_device_t attempt_subdevices[16];
static size_t attempt_count;
static size_t read_count;
static rdm_pid_t failed_pid;
static void (*during_write)(void);

size_t dmx_nvs_get(dmx_port_t port, rdm_sub_device_t sub_device, rdm_pid_t pid,
                   void *data, size_t size) {
  assert(port == 0);
  ++read_count;
  CHECK(hm_mutex_depth == 0);
  for (size_t i = 0; i < saved_count; ++i) {
    if (saved[i].sub_device == sub_device && saved[i].pid == pid &&
        saved[i].size == size) {
      memcpy(data, saved[i].data, size);
      return size;
    }
  }
  return 0;
}

bool dmx_nvs_set(dmx_port_t port, rdm_sub_device_t sub_device, rdm_pid_t pid,
                 const void *data, size_t size) {
  assert(port == 0 && size <= sizeof(saved[0].data));
  assert(attempt_count < sizeof(attempts) / sizeof(attempts[0]));
  attempt_subdevices[attempt_count] = sub_device;
  attempts[attempt_count++] = pid;
  CHECK(hm_mutex_depth == 0);
  if (during_write != NULL) {
    void (*callback)(void) = during_write;
    during_write = NULL;
    callback();
  }
  if (failed_pid == pid) return false;
  size_t index = 0;
  while (index < saved_count &&
         (saved[index].sub_device != sub_device || saved[index].pid != pid)) {
    ++index;
  }
  if (index == saved_count) {
    assert(saved_count < sizeof(saved) / sizeof(saved[0]));
    ++saved_count;
  }
  saved[index].sub_device = sub_device;
  saved[index].pid = pid;
  saved[index].size = size;
  memcpy(saved[index].data, data, size);
  return true;
}

static void clear_store(void) {
  memset(saved, 0, sizeof(saved));
  saved_count = attempt_count = read_count = 0;
  failed_pid = 0;
  during_write = NULL;
}

static void register_parameters(void) {
  assert(rdm_register_dmx_personality(0, 2, NULL, NULL));
  assert(rdm_register_dmx_start_address(0, NULL, NULL));
}

static void set_personality(uint8_t current) {
  const rdm_dmx_personality_t value = {.current = current, .count = 2};
  assert(dmx_parameter_set(0, 0, RDM_PID_DMX_PERSONALITY, &value,
                           sizeof(value)) == sizeof(value));
}

static void set_address(uint16_t address) {
  assert(dmx_parameter_set(0, 0, RDM_PID_DMX_START_ADDRESS, &address,
                           sizeof(address)) == sizeof(address));
}

static void change_personality_during_write(void) {
  CHECK(hm_driver.device.nvs_commit_active);
  CHECK(!dmx_parameter_commit(0));
  set_personality(1);
}
static void change_address_during_write(void) { set_address(300); }

static void multiple_retry_and_restart(void) {
  clear_store();
  reset();
  register_parameters();
  set_address(100);
  set_personality(2);
  CHECK(hm_driver.device.parameter_count.staged == 2);

  failed_pid = RDM_PID_DMX_PERSONALITY;
  CHECK(dmx_parameter_commit(0) == 0);
  CHECK(dmx_parameter_commit(0) == 0);
  CHECK(attempt_count == 2 && attempts[0] == RDM_PID_DMX_PERSONALITY &&
        attempts[1] == RDM_PID_DMX_PERSONALITY);
  CHECK(saved_count == 0 && hm_driver.device.parameter_count.staged == 2);

  set_personality(1);
  set_address(200);
  failed_pid = 0;
  CHECK(dmx_parameter_commit(0) == RDM_PID_DMX_PERSONALITY);
  CHECK(hm_driver.device.parameter_count.staged == 1);
  CHECK(dmx_parameter_commit(0) == RDM_PID_DMX_START_ADDRESS);
  CHECK(hm_driver.device.parameter_count.staged == 0);
  CHECK(!dmx_parameter_commit(0));
  CHECK(attempts[2] == RDM_PID_DMX_PERSONALITY &&
        attempts[3] == RDM_PID_DMX_START_ADDRESS);

  cleanup();
  reset();
  register_parameters();
  rdm_dmx_personality_t personality = {0};
  uint16_t address = 0;
  CHECK(dmx_parameter_copy(0, 0, RDM_PID_DMX_PERSONALITY, &personality,
                           sizeof(personality)) == sizeof(personality));
  CHECK(personality.current == 1 && personality.count == 2);
  CHECK(dmx_parameter_copy(0, 0, RDM_PID_DMX_START_ADDRESS, &address,
                           sizeof(address)) == sizeof(address));
  CHECK(address == 200 && hm_driver.device.parameter_count.staged == 0);
  CHECK(!hm_guards && !hm_mutex_depth && !hm_leases);
  cleanup();
}

static void mutation_during_write(void) {
  clear_store();
  reset();
  register_parameters();
  set_personality(2);
  set_address(100);
  during_write = change_personality_during_write;
  CHECK(dmx_parameter_commit(0) == RDM_PID_DMX_PERSONALITY);
  CHECK(hm_driver.device.parameter_count.staged == 2);
  rdm_dmx_personality_t persisted = {0};
  CHECK(dmx_nvs_get(0, 0, RDM_PID_DMX_PERSONALITY, &persisted,
                    sizeof(persisted)) == sizeof(persisted));
  CHECK(persisted.current == 2);
  CHECK(dmx_parameter_commit(0) == RDM_PID_DMX_PERSONALITY);
  CHECK(dmx_parameter_commit(0) == RDM_PID_DMX_START_ADDRESS);
  CHECK(hm_driver.device.parameter_count.staged == 0);
  CHECK(dmx_nvs_get(0, 0, RDM_PID_DMX_PERSONALITY, &persisted,
                    sizeof(persisted)) == sizeof(persisted));
  CHECK(persisted.current == 1);

  set_personality(2);
  set_address(200);
  during_write = change_address_during_write;
  CHECK(dmx_parameter_commit(0) == RDM_PID_DMX_PERSONALITY);
  CHECK(hm_driver.device.parameter_count.staged == 2);
  CHECK(dmx_parameter_commit(0) == RDM_PID_DMX_PERSONALITY);
  CHECK(dmx_parameter_commit(0) == RDM_PID_DMX_START_ADDRESS);
  uint16_t address = 0;
  CHECK(dmx_nvs_get(0, 0, RDM_PID_DMX_START_ADDRESS, &address,
                    sizeof(address)) == sizeof(address));
  CHECK(address == 300 && hm_driver.device.parameter_count.staged == 0);
  CHECK(!hm_guards && !hm_mutex_depth && !hm_leases);
  cleanup();
}

static void unit_number_restart(void) {
  clear_store();
  reset();
  assert(rdm_v51_register_unit_number(0, 0, 0));
  assert(dmx_device_add(0, 1));
  assert(rdm_v51_register_unit_number(0, 1, 123));
  uint32_t initial = 0;
  CHECK(dmx_parameter_copy(0, 1, 0x0656, &initial, sizeof(initial)) ==
        sizeof(initial));
  CHECK(initial == 123);
  const uint32_t value = 18;
  const uint32_t child_value = 29;
  assert(dmx_parameter_set(0, 0, 0x0656, &value, sizeof(value)) == sizeof(value));
  assert(dmx_parameter_set(0, 1, 0x0656, &child_value, sizeof(child_value)) ==
         sizeof(child_value));
  CHECK(hm_driver.device.parameter_count.staged == 2);
  CHECK(dmx_parameter_commit(0) == 0x0656);
  CHECK(hm_driver.device.parameter_count.staged == 1);
  CHECK(dmx_parameter_commit(0) == 0x0656);
  CHECK(attempt_subdevices[0] == 0 && attempt_subdevices[1] == 1);
  uint32_t persisted = 0;
  CHECK(dmx_nvs_get(0, 0, 0x0656, &persisted, sizeof(persisted)) ==
        sizeof(persisted));
  CHECK(persisted == value);
  cleanup();

  reset();
  assert(rdm_v51_register_unit_number(0, 0, 0));
  assert(dmx_device_add(0, 1));
  assert(rdm_v51_register_unit_number(0, 1, 123));
  uint32_t restored = 0;
  CHECK(dmx_parameter_copy(0, 0, 0x0656, &restored, sizeof(restored)) ==
        sizeof(restored));
  CHECK(restored == value);
  CHECK(dmx_parameter_copy(0, 1, 0x0656, &restored, sizeof(restored)) ==
        sizeof(restored));
  CHECK(restored == child_value);
  const uint32_t latest = 37;
  assert(dmx_parameter_set(0, 0, 0x0656, &latest, sizeof(latest)) ==
         sizeof(latest));
  const size_t reads_before = read_count;
  CHECK(rdm_v51_register_unit_number(0, 0, 0));
  CHECK(read_count == reads_before);
  CHECK(dmx_parameter_copy(0, 0, 0x0656, &restored, sizeof(restored)) ==
        sizeof(restored));
  CHECK(restored == latest && hm_driver.device.parameter_count.staged == 1);
  CHECK(!rdm_v51_register_unit_number(0, 2, 0));
  CHECK(!rdm_v51_register_unit_number(0, 513, 0));
  CHECK(read_count == reads_before);
  cleanup();
}

int main(int argc, char **argv) {
  setvbuf(stdout, NULL, _IONBF, 0);
  if (argc > 1 && !strcmp(argv[1], "unit-restart")) {
    TF_RUN(unit_number_restart);
  } else {
    TF_RUN(multiple_retry_and_restart);
    TF_RUN(mutation_during_write);
    TF_RUN(unit_number_restart);
  }
  return tf_finish(0, 0, 0);
}
