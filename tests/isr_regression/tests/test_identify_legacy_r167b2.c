#define main existing_responder_fixture_main
#include "test_responder_set.c"
#undef main

#include "rdm/responder/include/device_control.h"

static unsigned calls;
static bool callback_state;

static void identify_callback(dmx_port_t port, rdm_header_t *request_header,
                              rdm_header_t *response_header, void *context) {
  (void)response_header; (void)context;
  if (request_header->cc==RDM_CC_SET_COMMAND) {
    ++calls;
    assert(rdm_get_identify_device(port,&callback_state)==1);
  }
}

int main(void) {
  setvbuf(stdout,NULL,_IONBF,0);
  reset();
  assert(rdm_register_identify_device(0,identify_callback,NULL));
  const uint8_t on=1, off=0;
  request(RDM_CC_SET_COMMAND,RDM_PID_IDENTIFY_DEVICE,0,&on,1);
  expect_response(RDM_RESPONSE_TYPE_ACK,0);
  CHECK(calls==1 && callback_state);
  request(RDM_CC_GET_COMMAND,RDM_PID_IDENTIFY_DEVICE,0,NULL,0);
  expect_response(RDM_RESPONSE_TYPE_ACK,1);
  CHECK(hm_driver.dmx.data[24]==1);
  request(RDM_CC_SET_COMMAND,RDM_PID_IDENTIFY_DEVICE,0,&off,1);
  expect_response(RDM_RESPONSE_TYPE_ACK,0);
  CHECK(calls==2 && !callback_state);
  cleanup();
  return tf_finish(0,0,0);
}
