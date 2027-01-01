#define main existing_responder_fixture_main
#include "test_responder_set.c"
#undef main

#include "rdm/responder/include/device_control.h"
#include "rdm/responder/include/queue_status.h"
#include "rdm/v51/native_controls.h"

static v51_identify_op_t slots[2];
static v51_identify_ops_t operations;
static v51_identify_member_t members[2];
static v51_identify_bank_t bank;
static v51_identify_op_id_t current;
static uint64_t current_token;

static void identify_callback(dmx_port_t port, rdm_header_t *request_header,
                              rdm_header_t *response_header, void *context) {
  (void)port; (void)request_header; (void)response_header; (void)context;
}

/* Fixture-only admission; the production IDENTIFY_DEVICE SET handler is
 * not yet connected to the split-phase owner. */
static size_t deferred_identify(dmx_port_t port, const rdm_parameter_definition_t *def,
                                const rdm_header_t *h, const dmx_rx_lease_t *lease) {
  (void)def;
  uint8_t active;
  if (h->pdl!=1 || rdm_read_pd_with_lease(port,lease,"b",&active,1)!=1 || active>1)
    return rdm_write_nack_reason(port,h,RDM_NR_FORMAT_ERROR);
  if (!v51_identify_op_reserve(&operations,h->sub_device,active!=0,
                               V51_IDENTIFY_OP_UNICAST,&current))
    return rdm_write_nack_reason(port,h,RDM_NR_BUFFER_FULL);
  const size_t size=rdm_defer_response(port,h,100,&current_token);
  if (!size) {
    assert(v51_identify_op_cancel(&operations,current));
    assert(v51_identify_op_release(&operations,current));
    return rdm_write_nack_reason(port,h,RDM_NR_BUFFER_FULL);
  }
  return size;
}

static const rdm_parameter_definition_t identify_def = {
  .pid_cc=RDM_CC_GET_SET, .ds=RDM_DS_UNSIGNED_BYTE,
  .get={.handler=rdm_simple_response_handler,.response.format="b$"},
  .set={.handler=deferred_identify,.request.format="b$"},
  .pdl_size=1,.max_value=1
};

static void start_fixture(void) {
  reset();
  memset(&operations,0,sizeof(operations));
  memset(members,0,sizeof(members));
  members[1].sd=1;
  assert(v51_identify_ops_init(&operations,slots,2,1));
  assert(v51_identify_bank_init(&bank,members,2));
  assert(rdm_register_queued_message(0,2,NULL,NULL));
  assert(rdm_register_identify_device(0,identify_callback,NULL));
  assert(dmx_device_add(0,1));
  assert(rdm_subdevice_parameter_clone(0,1,RDM_PID_IDENTIFY_DEVICE));
  assert(rdm_definition_set(0,0,RDM_PID_IDENTIFY_DEVICE,&identify_def));
  assert(rdm_definition_set(0,1,RDM_PID_IDENTIFY_DEVICE,&identify_def));
}

static void stop_fixture(void) {
  rdm_queue_reset_locked(&hm_driver);
  hm_driver.rdm.queue=NULL;
  cleanup();
}

static void admit(uint16_t sd, uint8_t value) {
  request(RDM_CC_SET_COMMAND,RDM_PID_IDENTIFY_DEVICE,sd,&value,1);
  expect_response(RDM_RESPONSE_TYPE_ACK_TIMER,2);
  CHECK(rdm_response_pending(0,current_token));
  assert(rdm_v51_identify_start(0,&operations,current,current_token));
}

static void queued(rdm_response_type_t type, uint8_t pdl) {
  const uint8_t level=RDM_STATUS_WARNING;
  request(RDM_CC_GET_COMMAND,RDM_PID_QUEUED_MESSAGE,0,&level,1);
  expect_response(type,pdl);
  CHECK(hm_driver.dmx.data[21]==0x10 && hm_driver.dmx.data[22]==0);
}

static void confirmed_and_rejected(void) {
  start_fixture();
  admit(0,1);
  request(RDM_CC_GET_COMMAND,RDM_PID_IDENTIFY_DEVICE,0,NULL,0);
  expect_response(RDM_RESPONSE_TYPE_ACK,1);
  CHECK(hm_driver.dmx.data[24]==0 && !members[0].timer.active);
  CHECK(rdm_v51_identify_complete(0,&operations,&bank,current,V51_IDENTIFY_RESULT_SUCCESS,100)
        ==V51_IDENTIFY_COMPLETE_OK);
  CHECK(members[0].timer.active && members[0].timer.started_us==100);
  request(RDM_CC_GET_COMMAND,RDM_PID_IDENTIFY_DEVICE,0,NULL,0);
  expect_response(RDM_RESPONSE_TYPE_ACK,1);
  CHECK(hm_driver.dmx.data[24]==1);
  queued(RDM_RESPONSE_TYPE_ACK,0);
  admit(0,1);
  CHECK(rdm_v51_identify_complete(0,&operations,&bank,current,V51_IDENTIFY_RESULT_SUCCESS,200)
        ==V51_IDENTIFY_COMPLETE_OK);
  CHECK(members[0].timer.started_us==100);
  queued(RDM_RESPONSE_TYPE_ACK,0);
  const uint64_t revision=bank.revision;
  admit(0,0);
  CHECK(rdm_v51_identify_complete(0,&operations,&bank,current,V51_IDENTIFY_RESULT_REJECTED,201)
        ==V51_IDENTIFY_COMPLETE_OK);
  CHECK(bank.revision==revision && members[0].timer.active && members[0].timer.last_us==200);
  queued(RDM_RESPONSE_TYPE_NACK_REASON,2);
  CHECK(response_word()==RDM_NR_HARDWARE_FAULT);
  stop_fixture();
}

static void subdevice_and_exhaustion(void) {
  start_fixture();
  admit(1,1);
  CHECK(rdm_v51_identify_complete(0,&operations,&bank,current,V51_IDENTIFY_RESULT_SUCCESS,10)
        ==V51_IDENTIFY_COMPLETE_OK);
  CHECK(!members[0].timer.active && members[1].timer.active);
  request(RDM_CC_GET_COMMAND,RDM_PID_IDENTIFY_DEVICE,0,NULL,0);
  CHECK(hm_driver.dmx.data[24]==0);
  request(RDM_CC_GET_COMMAND,RDM_PID_IDENTIFY_DEVICE,1,NULL,0);
  CHECK(hm_driver.dmx.data[24]==1);
  queued(RDM_RESPONSE_TYPE_ACK,0);
  assert(rdm_queue_push_response(0,0x8001,0,RDM_CC_GET_COMMAND_RESPONSE,
                                 RDM_RESPONSE_TYPE_ACK,0,NULL,0));
  assert(rdm_queue_push_response(0,0x8002,0,RDM_CC_GET_COMMAND_RESPONSE,
                                 RDM_RESPONSE_TYPE_ACK,0,NULL,0));
  const uint8_t on=1;
  request(RDM_CC_SET_COMMAND,RDM_PID_IDENTIFY_DEVICE,0,&on,1);
  expect_nack(RDM_NR_BUFFER_FULL);
  CHECK(!members[0].timer.active && rdm_queue_size(0)==2);
  CHECK(slots[0].state==V51_IDENTIFY_OP_FREE && slots[1].state==V51_IDENTIFY_OP_FREE);
  stop_fixture();
}

static void stale_and_uncertain(void) {
  start_fixture();
  admit(0,1);
  v51_identify_op_id_t wrong=current;
  ++wrong.generation;
  CHECK(rdm_v51_identify_complete(0,&operations,&bank,wrong,V51_IDENTIFY_RESULT_SUCCESS,10)
        ==V51_IDENTIFY_COMPLETE_INVALID);
  CHECK(rdm_v51_identify_complete(0,&operations,&bank,current,V51_IDENTIFY_RESULT_SUCCESS,10)
        ==V51_IDENTIFY_COMPLETE_OK);
  queued(RDM_RESPONSE_TYPE_ACK,0);
  admit(0,0);
  const uint64_t revision=bank.revision;
  CHECK(rdm_v51_identify_complete(0,&operations,&bank,current,V51_IDENTIFY_RESULT_SUCCESS,9)
        ==V51_IDENTIFY_COMPLETE_UNCERTAIN);
  CHECK(bank.revision==revision && members[0].timer.active);
  CHECK(v51_identify_op_find(&operations,current)->state==V51_IDENTIFY_OP_REVOKED_SUCCEEDED);
  rdm_queue_reset_locked(&hm_driver);
  CHECK(v51_identify_op_reconcile(&operations,current,false));
  CHECK(v51_identify_op_release(&operations,current));
  admit(0,0);
  rdm_queue_reset_locked(&hm_driver);
  CHECK(rdm_v51_identify_complete(0,&operations,&bank,current,V51_IDENTIFY_RESULT_SUCCESS,11)
        ==V51_IDENTIFY_COMPLETE_UNCERTAIN);
  CHECK(bank.revision==revision && members[0].timer.active);
  CHECK(v51_identify_op_find(&operations,current)->state==V51_IDENTIFY_OP_REVOKED_SUCCEEDED);
  assert(v51_identify_op_reconcile(&operations,current,false));
  assert(v51_identify_op_release(&operations,current));
  stop_fixture();
}

static void start_and_publication_guards(void) {
  start_fixture();
  const uint8_t on=1;
  request(RDM_CC_SET_COMMAND,RDM_PID_IDENTIFY_DEVICE,0,&on,1);
  expect_response(RDM_RESPONSE_TYPE_ACK_TIMER,2);
  CHECK(!rdm_v51_identify_start(0,&operations,current,current_token+1));
  CHECK(v51_identify_op_find(&operations,current)->state==V51_IDENTIFY_OP_RESERVED);
  hm_driver.rdm.queue->waiting->entry.sub_device=1;
  CHECK(!rdm_v51_identify_start(0,&operations,current,current_token));
  hm_driver.rdm.queue->waiting->entry.sub_device=0;
  CHECK(rdm_v51_identify_start(0,&operations,current,current_token));
  hm_driver.rdm.queue->busy=true;
  CHECK(rdm_v51_identify_complete(0,&operations,&bank,current,V51_IDENTIFY_RESULT_SUCCESS,10)
        ==V51_IDENTIFY_COMPLETE_RETRY);
  CHECK(v51_identify_op_find(&operations,current)->state==V51_IDENTIFY_OP_RUNNING);
  CHECK(!members[0].timer.active && rdm_response_pending(0,current_token));
  hm_driver.rdm.queue->busy=false;
  CHECK(rdm_v51_identify_complete(0,&operations,&bank,current,V51_IDENTIFY_RESULT_SUCCESS,10)
        ==V51_IDENTIFY_COMPLETE_OK);
  queued(RDM_RESPONSE_TYPE_ACK,0);
  request(RDM_CC_SET_COMMAND,RDM_PID_IDENTIFY_DEVICE,0,&on,1);
  expect_response(RDM_RESPONSE_TYPE_ACK_TIMER,2);
  rdm_queue_reset_locked(&hm_driver);
  CHECK(!rdm_v51_identify_start(0,&operations,current,current_token));
  CHECK(v51_identify_op_cancel(&operations,current));
  CHECK(v51_identify_op_release(&operations,current));
  stop_fixture();
}

static void enabled_legacy_without_binding(void) {
  reset();
  assert(rdm_register_identify_device(0,identify_callback,NULL));
  const uint8_t on=1;
  request(RDM_CC_SET_COMMAND,RDM_PID_IDENTIFY_DEVICE,0,&on,1);
  expect_response(RDM_RESPONSE_TYPE_ACK,0);
  bool state=false;
  CHECK(rdm_get_identify_device(0,&state)==1 && state);
  request(RDM_CC_GET_COMMAND,RDM_PID_IDENTIFY_DEVICE,0,NULL,0);
  expect_response(RDM_RESPONSE_TYPE_ACK,1);
  CHECK(hm_driver.dmx.data[24]==1);
  cleanup();
}

int main(void) {
  setvbuf(stdout,NULL,_IONBF,0);
  TF_RUN(confirmed_and_rejected);
  TF_RUN(subdevice_and_exhaustion);
  TF_RUN(stale_and_uncertain);
  TF_RUN(start_and_publication_guards);
  TF_RUN(enabled_legacy_without_binding);
  return tf_finish(0,0,0);
}
