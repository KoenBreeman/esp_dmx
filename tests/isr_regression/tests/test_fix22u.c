#define main baseline_main
#include "test_responder_overflow.c"
#undef main
#define PID 0x8101
static const rdm_parameter_definition_t simple = {
  .pid_cc=RDM_CC_GET_SET, .ds=RDM_DS_UNSIGNED_BYTE,
  .get={.handler=rdm_simple_response_handler,.response.format="b$"},
  .set={.handler=rdm_simple_response_handler,.request.format="b$"},
  .pdl_size=1, .min_value=0,.max_value=255,
};
static void set_parameter(unsigned sd, uint8_t value) {
  assert(dmx_parameter_add(0,sd,PID,DMX_PARAMETER_TYPE_DYNAMIC,&value,1));
  assert(rdm_definition_set(0,sd,PID,&simple));
}
static uint8_t val(unsigned sd) {
  uint8_t a=0;
  assert(dmx_parameter_copy(0,sd,PID,&a,1)==1);
  return a;
}
static void free_all(void) {
  while (hm_driver.device.root.next) {
    dmx_device_t *last = hm_driver.device.root.next;
    while (last->next) last = last->next;
    assert(dmx_device_remove(0, last->num));
  }
  dmx_device_destroy_contents(&hm_driver.device.root);
}
static bool send_set(unsigned sd, bool broadcast, uint8_t v) {
  uint8_t f[260];
  size_t n=rdm_build(f,1,RDM_CC_SET_COMMAND,broadcast,PID);
  f[15]=++tn; f[18]=sd>>8; f[19]=sd; f[24]=v;
  unsigned sum=0; for(size_t i=0;i<n-2;++i) sum+=f[i];
  f[n-2]=sum>>8; f[n-1]=sum;
  tx_size=0;
  isr_break(); isr_bytes(f,n);
  assert(rdm_receive_request(0,0));
  bool sent=rdm_send_response(0);
  assert(hm_guards==0 && hm_leases==0 && hm_mutex_depth==0);
  assert(!hm_driver.rx_responder_snapshot);
  return sent;
}
static int reason(void) {
  rdm_header_t h={0};
  if (!tx_size || !rdm_read_header_from_data(hm_driver.dmx.data,tx_size,&h)) return -1;
  if (h.response_type==RDM_RESPONSE_TYPE_ACK) return -2;
  if(h.response_type!=RDM_RESPONSE_TYPE_NACK_REASON || h.pdl!=2) return -3;
  return ((unsigned)hm_driver.dmx.data[24]<<8)|hm_driver.dmx.data[25];
}
static void t_all_no_sub(void) {
  reset(0); set_parameter(0,3);
  bool sent=send_set(65535,false,9);
  INFO_VAL("sent=%d reason=%d root=%u",sent,reason(),val(0));
  CHECK(sent && reason()==9 && val(0)==3);
  free_all();
}
static void t_all_root_exclusion(void) {
  reset(0); set_parameter(0,3); set_parameter(1,4); set_parameter(2,5);
  bool sent=send_set(65535,false,9);
  INFO_VAL("sent=%d reason=%d root=%u sd1=%u sd2=%u",sent,reason(),val(0),val(1),val(2));
  CHECK(sent && reason()==-2 && val(1)==9 && val(2)==9);
  CHECK(val(0)==3);
  free_all();
}
static void t_all_missing(void) {
  reset(0); set_parameter(0,3); set_parameter(1,4); assert(dmx_device_add(0,2));
  bool sent=send_set(65535,false,9);
  INFO_VAL("sent=%d reason=%d root=%u sd1=%u auto_clone=%d",sent,reason(),val(0),val(1),dmx_parameter_exists(0,2,PID));
  CHECK(sent && reason()==0x20 && val(0)==3 && val(1)==4 && !dmx_parameter_exists(0,2,PID));
  free_all();
}
static void t_all_without_root(void) {
  reset(0); set_parameter(1,4); set_parameter(2,5);
  bool sent=send_set(65535,false,9);
  INFO_VAL("sent=%d reason=%d sd1=%u sd2=%u",sent,reason(),val(1),val(2));
  CHECK(sent && reason()==-2 && val(1)==9 && val(2)==9);
  free_all();
}
static void t_all_broadcast(void) {
  reset(0); set_parameter(0,3); set_parameter(1,4); assert(dmx_device_add(0,2));
  bool sent=send_set(65535,true,9);
  INFO_VAL("sent=%d tx_calls=%zu root=%u sd1=%u auto_clone=%d",sent,tx_calls,val(0),val(1),dmx_parameter_exists(0,2,PID));
  CHECK(!sent && tx_calls==0);
  CHECK(val(0)==3 && val(1)==4 && !dmx_parameter_exists(0,2,PID));
  free_all();
}
static void t_address_echo(void) {
  reset(0);
  for(unsigned i=0;i<7;++i){
    const unsigned addresses[]={1,512,513,65520,65521,65534,65535};
    unsigned sd=addresses[i];
    tx_size=0;
    bool sent=request(RDM_PID_SUPPORTED_PARAMETERS,sd,9,1,0);
    rdm_header_t h={0};
    bool decoded=tx_size && rdm_read_header_from_data(hm_driver.dmx.data,tx_size,&h);
    INFO_VAL("sd=%u sent=%d reason=%d echo=%u",sd,sent,reason(),decoded?h.sub_device:0);
    CHECK(sent && decoded && reason()==9 && h.sub_device==sd);
  }
  free_all();
}
static void t_classic_list(void) {
  reset(0); shared_device(1); shared_device(2);
  add(1,0x8101); add(2,0x8102);
  assert(request(RDM_PID_SUPPORTED_PARAMETERS,1,9,1,0));
  uint8_t saved[32]; size_t pdl=hm_driver.dmx.data[23]; assert(pdl<=sizeof saved);
  memcpy(saved,hm_driver.dmx.data+24,pdl);
  assert(request(RDM_PID_SUPPORTED_PARAMETERS,2,9,1,0));
  size_t pdl2=hm_driver.dmx.data[23];
  INFO_VAL("sd1 pdl=%zu pid=%02x%02x sd2 pdl=%zu pid=%02x%02x",pdl,saved[0],saved[1],pdl2,hm_driver.dmx.data[24],hm_driver.dmx.data[25]);
  CHECK(pdl == 4 && pdl == pdl2 && memcmp(saved, hm_driver.dmx.data + 24, pdl) == 0);
  CHECK(saved[0] == 0x81 && saved[1] == 1 && saved[2] == 0x81 && saved[3] == 2);
  free_all();
}
static void t_commit_transport(void) {
  reset(0);
  set_parameter(0, 3);
  set_parameter(1, 4);
  set_parameter(2, 5);
  fail_start = true;
  CHECK(!send_set(RDM_SUB_DEVICE_ALL, false, 8));
  CHECK(val(0) == 3 && val(1) == 8 && val(2) == 8);
  uint64_t generation = 0;
  uint8_t values[2] = {0};
  const dmx_parameter_snapshot_item_t items[] = {
    {1, PID, &values[0], 1}, {2, PID, &values[1], 1},
  };
  CHECK(dmx_parameter_copy_snapshot(0, items, 2, &generation));
  CHECK(generation == 1 && values[0] == 8 && values[1] == 8);
  fail_start = false;
  fail_done = true;
  CHECK(!send_set(RDM_SUB_DEVICE_ALL, false, 9));
  CHECK(val(1) == 9 && val(2) == 9 && hm_driver.device.value_generation == 2);
  fail_done = false;
  CHECK(!send_set(RDM_SUB_DEVICE_ALL, true, 10));
  CHECK(val(0) == 3 && val(1) == 10 && val(2) == 10);
  free_all();
}

static rdm_nr_t reentrant_validate(dmx_port_t port, rdm_sub_device_t sd,
                                   const void *value, size_t size) {
  CHECK(!dmx_device_add(port, 3));
  CHECK(!dmx_device_remove(port, 2));
  CHECK(!dmx_parameter_set(port, sd, PID, value, size));
  CHECK(!rdm_callback_set(port, sd, PID, NULL, NULL));
  CHECK(!dmx_driver_disable(port));
  if (sd == 2) hm_now_us += RDM_TIMING_RESPONDER_MAX;
  return 0;
}

static void t_all_bounds(void) {
  reset(0);
  set_parameter(1, 4);
  set_parameter(2, 5);
  rdm_parameter_definition_t checked = simple;
  checked.min_value = 1;
  checked.max_value = 8;
  assert(rdm_definition_set(0, 1, PID, &checked));
  assert(rdm_definition_set(0, 2, PID, &checked));
  CHECK(send_set(RDM_SUB_DEVICE_ALL, false, 9));
  CHECK(reason() == RDM_NR_ALL_CALL_SET_FAIL);
  CHECK(val(1) == 4 && val(2) == 5);
  CHECK(send_set(RDM_SUB_DEVICE_ALL, false, 8));
  CHECK(reason() == -2 && val(1) == 8 && val(2) == 8);
  free_all();
}

static void t_prepare_reentrancy_and_deadline(void) {
  reset(0);
  set_parameter(1, 4);
  set_parameter(2, 5);
  rdm_parameter_definition_t checked = simple;
  checked.validate_all = reentrant_validate;
  assert(rdm_definition_set(0, 1, PID, &checked));
  assert(rdm_definition_set(0, 2, PID, &checked));
  CHECK(!send_set(RDM_SUB_DEVICE_ALL, false, 9));
  CHECK(val(1) == 4 && val(2) == 5);
  CHECK(!hm_driver.device.preparing_set_all && !hm_driver.device.value_generation);
  CHECK(dmx_sub_device_get_count(0) == 2 && hm_driver.is_enabled);
  free_all();
}

static void t_enhanced_pages(void) {
  static const size_t records[] = {56, 57, 58, 114, 115, 512};
  for (size_t j = 0; j < sizeof(records) / sizeof(*records); ++j) {
    reset(0);
    for (size_t i = 0; i < records[j] - 3; ++i) add(0, 0x8100 + i);
    const size_t total = records[j];
    size_t seen = 0;
    while (seen < total) {
      CHECK(request(RDM_PID_SUPPORTED_PARAMETERS_ENHANCED, 0, 9, 1, 0));
      rdm_header_t h = {0};
      CHECK(rdm_read_header_from_data(hm_driver.dmx.data, tx_size, &h));
      const size_t page_count = total - seen > 57 ? 57 : total - seen;
      CHECK(h.pdl == 4 * page_count);
      CHECK(h.response_type == (seen + page_count < total ?
             RDM_RESPONSE_TYPE_ACK_OVERFLOW : RDM_RESPONSE_TYPE_ACK));
      seen += page_count;
    }
    free_all();
  }
}

static void t_try_snapshot(void) {
  reset(0);
  uint64_t before, after;
  CHECK(dmx_parameter_try_snapshot(0, NULL, 0, &before));
  hm_mutex_busy = true;
  CHECK(!dmx_parameter_try_snapshot(0, NULL, 0, &after));
  hm_mutex_busy = false;
  set_parameter(1, 23);
  uint8_t value = 0;
  dmx_parameter_snapshot_item_t item = {1, PID, &value, sizeof(value)};
  CHECK(dmx_parameter_try_snapshot(0, &item, 1, &after));
  CHECK(value == 23 && before != after);
  CHECK(dmx_device_remove(0, 1));
  CHECK(!dmx_parameter_try_snapshot(0, &item, 1, &before));
  CHECK(value == 23);
  set_parameter(1, 42);
  CHECK(dmx_parameter_try_snapshot(0, &item, 1, &before));
  CHECK(value == 42 && before != after);
  free_all();
}

int main(void){
  TF_RUN(t_try_snapshot);
  TF_RUN(t_all_no_sub); TF_RUN(t_all_root_exclusion); TF_RUN(t_all_missing);
  TF_RUN(t_all_without_root); TF_RUN(t_all_broadcast); TF_RUN(t_address_echo);
  TF_RUN(t_classic_list); TF_RUN(t_commit_transport);
  TF_RUN(t_all_bounds); TF_RUN(t_prepare_reentrancy_and_deadline);
  TF_RUN(t_enhanced_pages);
  return tf_finish(0,0,0);
}
