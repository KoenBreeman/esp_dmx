/* C ABI entry points for the existing native fixture. No replacement driver,
 * parameter store, scheduler or additional persistence implementation. */
#define DMX_TEST_COMMIT_INTERVAL 1
#define main responder_set_fixture_main
#include "test_responder_set.c"
#undef main

void native_commit_start(void) {
  reset();
  commit_attempts = commit_value = 0;
  fail_nvs = true;
}
void native_commit_write(uint8_t value) {
  const uint8_t bytes[4] = {0, 0, 0, value};
  request(RDM_CC_SET_COMMAND, 0x0656, 0, bytes, 4);
  assert(tx_size == 26 && hm_driver.dmx.data[16] == RDM_RESPONSE_TYPE_ACK);
}
unsigned native_commit_attempts(void) { return commit_attempts; }
unsigned native_commit_last(void) { return commit_value; }
unsigned native_commit_value(void) {
  uint32_t value = 0;
  assert(dmx_parameter_copy(0, 0, 0x0656, &value, sizeof(value)) == 4);
  return value;
}
unsigned native_commit_staged(void) { return hm_driver.device.parameter_count.staged; }
void native_commit_recover(void) { fail_nvs = false; }
void native_commit_end(void) {
  fail_nvs = false;
  cleanup();
}
