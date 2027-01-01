/* Uses the SET fixture's real registry, decoder, ISR and production dispatcher. */
#ifdef DMX_TEST_V51_R166
#ifdef ESP_DMX_V51_DIAGNOSTICS
#include "rdm/v51/native_diagnostics.h"
#endif
static void native_rx_edges(void) {
  reset();
#ifdef ESP_DMX_V51_DIAGNOSTICS
  assert(rdm_v51_register_uart_comms(0));
#endif
  uint8_t frame[260];
  size_t n = rdm_build(frame, 0, RDM_CC_GET_COMMAND, false, 0x0015);
  isr_break();
  isr_bytes(frame, 8);
  const uint8_t index = hm_driver.rx_active_index;
  CHECK(index != DMX_RX_POOL_INVALID_INDEX);
  hm_now_us += 50000;
  const TickType_t before = hm_ticks;
  CHECK(!rdm_receive_request(0, 3));
  CHECK(hm_ticks - before == 3);
  CHECK(hm_driver.rx_active_index == index && !hm_driver.rx_pool.rdm_ready.count);
#ifdef ESP_DMX_V51_DIAGNOSTICS
  CHECK(!hm_driver.comms_short && !hm_driver.comms_length);
#endif
  isr_bytes(frame+8, n-8);
  CHECK(hm_driver.rx_pool.rdm_ready.count == 1);
  dmx_rx_lease_t taken;
  assert(dmx_rx_pool_acquire(&hm_driver.rx_pool, DMX_RX_FRAME_KIND_RDM, &taken));
  const uint64_t seq = taken.metadata.sequence;
  const int64_t stamp = taken.metadata.completion_observed_us;
  isr_bytes(frame, n);
#ifdef ESP_DMX_V51_DIAGNOSTICS
  CHECK(hm_driver.comms_length == 1 && !hm_driver.comms_short && !hm_driver.comms_checksum);
#endif
  CHECK(taken.metadata.size == n && !memcmp(taken.data,frame,n));
  CHECK(stamp > 0 && taken.metadata.completion_observed_us == stamp);
  CHECK(!hm_driver.rx_pool.rdm_ready.count && hm_driver.rx_active_index == DMX_RX_POOL_INVALID_INDEX);
  assert(dmx_rx_pool_release(&hm_driver.rx_pool, &taken));
  isr_break();
  isr_bytes(frame, n);
  assert(dmx_rx_pool_acquire(&hm_driver.rx_pool, DMX_RX_FRAME_KIND_RDM, &taken));
  CHECK(taken.metadata.sequence == seq+1 && taken.metadata.completion_observed_us > stamp);
  CHECK(taken.metadata.size == n && !memcmp(taken.data, frame, n));
  assert(dmx_rx_pool_release(&hm_driver.rx_pool, &taken));
#ifdef ESP_DMX_V51_DIAGNOSTICS
  CHECK(hm_driver.comms_length == 1);
#endif
  CHECK(!hm_driver.rx_pool.dropped_total);
  // One FIFO drain: the declared prefix and the first tail bytes share an IRQ.
  isr_break();
  memcpy(hm_fifo, frame, n);
  hm_fifo[n] = 0x55;
  hm_fifo[n+1] = 0xaa;
  hm_fifo_len = (int)n+2;
  hm_hw_status |= DMX_INTR_RX_DATA;
  dmx_uart_isr(&hm_driver);
  CHECK(hm_driver.rx_pool.rdm_ready.count == 1);
  assert(dmx_rx_pool_acquire(&hm_driver.rx_pool, DMX_RX_FRAME_KIND_RDM, &taken));
  CHECK(taken.metadata.sequence == seq+2 && !memcmp(taken.data,frame,n));
  isr_byte(0x77);
  CHECK(!hm_driver.rx_pool.rdm_ready.count && !hm_driver.rx_pool.dropped_total);
#ifdef ESP_DMX_V51_DIAGNOSTICS
  CHECK(hm_driver.comms_length == 2);
#endif
  assert(dmx_rx_pool_release(&hm_driver.rx_pool, &taken));
  cleanup();
}

static void native_discovery_rearm(void) {
  reset();
  const uint8_t a[] = {5, 0xe0, 1, 2, 3, 4};
  const uint8_t b[] = {5, 0xe0, 1, 2, 3, 5};
  uint8_t x[32], y[32];
  const size_t n = disc_response_build(x, 7, a);
  assert(disc_response_build(y, 7, b) == n);
  for (size_t i = 0; i < n; ++i) x[i] &= y[i];
  isr_tx_done(true);
  isr_bytes(x,n);
  dmx_rx_lease_t taken;
  CHECK(hm_driver.rx_pool.rdm_ready.count == 1 && hm_driver.rx_pool.dmx_ready.count == 0);
  assert(dmx_rx_pool_acquire(&hm_driver.rx_pool, DMX_RX_FRAME_KIND_RDM, &taken));
  CHECK(taken.metadata.error == DMX_ERR_IMPROPER_SLOT && taken.metadata.size == n);
  const uint64_t seq = taken.metadata.sequence;
  isr_bytes(y,n);
  CHECK(!hm_driver.rx_pool.rdm_ready.count && !memcmp(taken.data,x,n));
  assert(dmx_rx_pool_release(&hm_driver.rx_pool, &taken));
  isr_tx_done(true);
  isr_bytes(y,n);
  assert(dmx_rx_pool_acquire(&hm_driver.rx_pool, DMX_RX_FRAME_KIND_RDM, &taken));
  CHECK(taken.metadata.error == DMX_OK && taken.metadata.sequence == seq+1);
  CHECK(taken.metadata.size == n && !memcmp(taken.data,y,n));
  assert(dmx_rx_pool_release(&hm_driver.rx_pool, &taken));
  CHECK(!hm_driver.rx_pool.dropped_total && !hm_driver.rx_pool.dmx_ready.count);
  cleanup();
}
#endif
#ifdef ESP_DMX_V51_METADATA
#include "rdm/v51/native_metadata.h"
#include "rdm/v51/native_controls.h"
#include "rdm/v51/native_tags.h"
#include "rdm/v51/native_diagnostics.h"

static void native_get(uint16_t pid, uint16_t sd, const void *expected, uint8_t size) {
  request(RDM_CC_GET_COMMAND, pid, sd, NULL, 0);
  expect_response(RDM_RESPONSE_TYPE_ACK, size);
  if (size) CHECK(!memcmp(hm_driver.dmx.data + 24, expected, size));
}

#ifdef DMX_TEST_V51_R166
static void native_identify_admission(void) {
  v51_identify_member_t member = {.sd=0};
  v51_identify_bank_t bank = {0};
  assert(v51_identify_bank_init(&bank, &member, 1));
  assert(v51_identify_bank_timeout(&bank, 0, 1, bank.revision, 20));
  const uint64_t revision = bank.revision;
  CHECK(!v51_identify_bank_admit(&bank,0,true,21,NULL,NULL));
  CHECK(!member.timer.active && bank.revision == revision && member.timer.last_us == 20);
  assert(v51_identify_bank_transition(&bank,0,true,25));
  assert(v51_identify_bank_transition(&bank,0,true,30));
  CHECK(!v51_identify_due(&member.timer,1000024));
  CHECK(v51_identify_due(&member.timer,1000025));
  CHECK(!v51_identify_confirm_off(&member.timer,1000025,false));
  CHECK(member.timer.active && member.timer.last_us == 30 && !member.timer.off_event_pending);
  CHECK(!v51_identify_confirm_off(&member.timer,1000024,true));
  CHECK(!v51_identify_due(&member.timer,29));
  CHECK(member.timer.active && member.timer.started_us == 25);
}
static void native_identify_queue_retry(void) {
  reset();
  assert(rdm_register_queued_message(0,1,NULL,NULL));
  v51_identify_t timer = {0};
  assert(v51_identify_timeout(&timer,1,1));
  assert(v51_identify_set(&timer,true,1));
  // Start at the serialized owner's successful OFF confirmation boundary.
  // No synthetic output or clock. Only the timer and native queue run here.
  assert(v51_identify_confirm_off(&timer,1000001,true));
  CHECK(!v51_identify_confirm_off(&timer,1000001,true));
  CHECK(!v51_identify_set(&timer,true,1000002));
  CHECK(timer.last_us == 1000001 && !timer.active && timer.off_event_pending);
  const uint8_t level = RDM_STATUS_WARNING;
  assert(rdm_queue_push_response(0,0x8001,0,RDM_CC_GET_COMMAND_RESPONSE,
                                 RDM_RESPONSE_TYPE_ACK,0,NULL,0));
  CHECK(!rdm_v51_identify_retry_off(0,0,&timer));
  CHECK(!rdm_v51_identify_retry_off(0,0,&timer));
  CHECK(timer.off_event_pending && rdm_queue_size(0)==1);
  request(RDM_CC_GET_COMMAND,RDM_PID_QUEUED_MESSAGE,0,&level,1);
  expect_response(RDM_RESPONSE_TYPE_ACK,0);
  CHECK(hm_driver.dmx.data[21]==0x80 && hm_driver.dmx.data[22]==1 && !rdm_queue_size(0));
  CHECK(rdm_v51_identify_retry_off(0,0,&timer));
  CHECK(!timer.off_event_pending && rdm_queue_size(0)==1);
  CHECK(rdm_v51_identify_retry_off(0,0,&timer));
  request(RDM_CC_GET_COMMAND,RDM_PID_QUEUED_MESSAGE,0,&level,1);
  expect_response(RDM_RESPONSE_TYPE_ACK,1);
  CHECK(hm_driver.dmx.data[21]==0x10 && hm_driver.dmx.data[22]==0 && hm_driver.dmx.data[24]==0);
  CHECK(hm_driver.dmx.data[18]==0 && hm_driver.dmx.data[19]==0 && !rdm_queue_size(0));
  CHECK(rdm_v51_identify_retry_off(0,0,&timer) && !rdm_queue_size(0));
  CHECK(v51_identify_set(&timer,true,1000002));
  rdm_queue_reset_locked(&hm_driver);
  hm_driver.rdm.queue=NULL;
  cleanup();
}
#endif
#ifdef DMX_TEST_V51_R165
static void comms_expect(unsigned short_count, unsigned length, unsigned checksum) {
  const uint8_t expected[] = {short_count >> 8, short_count, length >> 8, length,
                              checksum >> 8, checksum};
  // Release malformed captures through the real receive consumer before GET.
  isr_break();
  assert(!rdm_receive_request(0, 0));
  native_get(0x0015, 0, expected, sizeof(expected));
}
static void native_unit_superseded(void) {
  reset();
  const uint8_t first[] = {0, 0, 0, 7};
  const uint8_t latest[] = {0, 0, 1, 0};
  assert(rdm_v51_register_unit_number(0, 0, 0));
  request(RDM_CC_SET_COMMAND, 0x0656, 0, first, 4);
  expect_response(RDM_RESPONSE_TYPE_ACK, 0);
  fail_nvs = true;
  CHECK(!dmx_parameter_commit(0));
  request(RDM_CC_SET_COMMAND, 0x0656, 0, latest, 4);
  expect_response(RDM_RESPONSE_TYPE_ACK, 0);
  CHECK(!dmx_parameter_commit(0));
  CHECK(!hm_driver.device.nvs_commit_active && hm_driver.device.parameter_count.staged == 1);
  fail_nvs = false;
  CHECK(dmx_parameter_commit(0) == 0x0656);
  CHECK(hm_driver.device.parameter_count.staged == 0);
  native_get(0x0656, 0, latest, 4);
  cleanup();
}

static void native_uart_comms(void) {
  reset();
  uint8_t frame[260];
  size_t n = rdm_build(frame, 0, RDM_CC_GET_COMMAND, false, 0x0015);
  ++frame[23]; // PDL disagrees with the otherwise exact-length capture.
  isr_break();
  isr_bytes(frame, n);
  CHECK(!hm_driver.comms_checksum);
  isr_break();
  CHECK(!rdm_receive_request(0, 0));
  assert(rdm_v51_register_uart_comms(0));
  assert(rdm_v51_register_uart_comms(0));
  comms_expect(0, 0, 0);
  isr_break();
  isr_bytes(frame, n);
  comms_expect(0, 0, 1);
  const unsigned corrected = (((unsigned)frame[n - 2] << 8) | frame[n - 1]) + 1;
  frame[n - 2] = corrected >> 8;
  frame[n - 1] = corrected;
  isr_break();
  isr_bytes(frame, n);
  comms_expect(0, 0, 1);
  request(RDM_CC_SET_COMMAND, 0x0015, 0, NULL, 0);
  expect_response(RDM_RESPONSE_TYPE_ACK, 0);
  n = rdm_build(frame, 0, RDM_CC_GET_COMMAND, false, 0x0015);
  isr_break();
  isr_bytes(frame, 8);
  comms_expect(1, 0, 0);
  isr_break();
  isr_bytes(frame, 9);
  comms_expect(1, 1, 0);
  frame[n - 1] ^= 1;
  isr_break();
  isr_bytes(frame, n);
  comms_expect(1, 1, 1);
  frame[8] ^= 1;
  isr_break();
  isr_bytes(frame, 12);
  isr_break();
  isr_bytes(frame, n);
  comms_expect(1, 1, 1);
  n = rdm_build(frame, 0, RDM_CC_GET_COMMAND, true, 0x0015);
  frame[n - 1] ^= 1;
  isr_break();
  isr_bytes(frame, 12);
  isr_break();
  isr_bytes(frame, n);
  comms_expect(1, 2, 2);
  frame[3] = 0x05;
  frame[4] = 0xe0;
  isr_break();
  isr_bytes(frame, 10);
  comms_expect(1, 3, 2);
  frame[4] ^= 1;
  isr_break();
  isr_bytes(frame, 10);
  comms_expect(1, 3, 2);
  frame[4] ^= 1;
  const uint8_t bad[] = {1};
  request(RDM_CC_SET_COMMAND, 0x0015, 0, bad, 1);
  expect_nack(RDM_NR_FORMAT_ERROR);
  comms_expect(1, 3, 2);
  hm_driver.comms_short = hm_driver.comms_length = hm_driver.comms_checksum = UINT16_MAX - 1;
  for (int i = 0; i < 2; ++i) {
    isr_break();
    isr_bytes(frame, 8);
    isr_break();
    isr_bytes(frame, 12);
    isr_break();
    isr_bytes(frame, n);
  }
  comms_expect(UINT16_MAX, UINT16_MAX, UINT16_MAX);
  request(RDM_CC_SET_COMMAND, 0x0015, 0, NULL, 0);
  expect_response(RDM_RESPONSE_TYPE_ACK, 0);
  comms_expect(0, 0, 0);
  isr_break();
  isr_bytes(frame, 7);
  comms_expect(1, 0, 0);
  cleanup();
}
#endif

static void native_details(void) {
  reset();
  uint16_t ids[] = {0x0102, 0x0201};
  assert(rdm_v51_register_product_details(0, 0, ids, 2));
  assert(rdm_v51_register_product_details(0, 0, ids, 2));
  ids[0] = 0x0304;
  CHECK(!rdm_v51_register_product_details(0, 0, ids, 2));
  const uint8_t original[] = {1, 2, 2, 1};
  native_get(0x0070, 0, original, 4);
  request(RDM_CC_GET_COMMAND, 0x0070, 0, "x", 1);
  expect_nack(RDM_NR_FORMAT_ERROR);
  native_get(0x0070, 0, original, 4);
  cleanup();
}

static void native_boot(void) {
  reset();
  uint8_t name[] = "Boot";
  assert(rdm_v51_register_boot_identity(0, 0, 0x12345678, name, 4, NULL, 0));
  name[0] = 'X';
  CHECK(!rdm_v51_register_boot_identity(0, 0, 7, name, 4, NULL, 0));
  const uint8_t id[] = {0x12, 0x34, 0x56, 0x78};
  native_get(0x00c1, 0, id, 4);
  native_get(0x00c2, 0, "Boot", 4);
  cleanup();
}

static void native_tag_registry(void) {
  reset();
  CHECK(!rdm_v51_register_tags(0, 0, 0));
  CHECK(!rdm_v51_register_tags(0, 0, 33));
  assert(rdm_v51_register_tags(0, 0, 1));
  assert(rdm_v51_register_tags(0, 0, 1));
  CHECK(!rdm_v51_register_tags(0, 0, 2));
  for (unsigned pid = 0x0651; pid <= 0x0655; ++pid)
    CHECK(rdm_definition_get(0, 0, pid) != NULL);
  native_get(0x0651, 0, NULL, 0);
  cleanup();
}

static void native_tag_capacity(void) {
  reset();
  assert(rdm_v51_register_tags(0, 0, 1));
  for (int i = 0; i < 2; ++i) {
    request(RDM_CC_SET_COMMAND, 0x0652, 0, "a", 1);
    expect_response(RDM_RESPONSE_TYPE_ACK, 0);
  }
  request(RDM_CC_SET_COMMAND, 0x0652, 0, "b", 1);
  expect_nack(RDM_NR_BUFFER_FULL);
  native_get(0x0651, 0, "a", 2);
  request(RDM_CC_SET_COMMAND, 0x0653, 0, "b", 1);
  expect_nack(RDM_NR_DATA_OUT_OF_RANGE);
  request(RDM_CC_SET_COMMAND, 0x0653, 0, "a", 1);
  expect_response(RDM_RESPONSE_TYPE_ACK, 0);
  request(RDM_CC_SET_COMMAND, 0x0652, 0, "b", 1);
  expect_response(RDM_RESPONSE_TYPE_ACK, 0);
  request(RDM_CC_GET_COMMAND, 0x0654, 0, "b", 1);
  expect_response(RDM_RESPONSE_TYPE_ACK, 1);
  CHECK(hm_driver.dmx.data[24] == 1);
  cleanup();
}

static void native_tags_all(void) {
  reset();
  for (unsigned sd = 0; sd <= 2; ++sd) {
    if (sd) assert(dmx_device_add(0, sd));
    assert(rdm_v51_register_tags(0, sd, 1));
  }
  request(RDM_CC_SET_COMMAND, 0x0652, 2, "x", 1);
  expect_response(RDM_RESPONSE_TYPE_ACK, 0);
  request(RDM_CC_SET_COMMAND, 0x0652, RDM_SUB_DEVICE_ALL, "y", 1);
  expect_nack(RDM_NR_ALL_CALL_SET_FAIL);
  native_get(0x0651, 1, NULL, 0);
  native_get(0x0651, 2, "x", 2);
  request(RDM_CC_SET_COMMAND, 0x0655, 2, NULL, 0);
  expect_response(RDM_RESPONSE_TYPE_ACK, 0);
  request(RDM_CC_SET_COMMAND, 0x0652, RDM_SUB_DEVICE_ALL, "y", 1);
  expect_response(RDM_RESPONSE_TYPE_ACK, 0);
  native_get(0x0651, 1, "y", 2);
  native_get(0x0651, 2, "y", 2);
  native_get(0x0651, 0, NULL, 0);
  cleanup();
}

static void native_data_echo(void) {
  reset();
  assert(rdm_v51_register_test_data(0, 0));
  uint8_t bytes[231];
  for (size_t i = 0; i < sizeof(bytes); ++i) bytes[i] = (uint8_t)(255 - i);
  request(RDM_CC_SET_COMMAND, 0x0016, 0, bytes, sizeof(bytes));
  expect_response(RDM_RESPONSE_TYPE_ACK, sizeof(bytes));
  CHECK(!memcmp(hm_driver.dmx.data + 24, bytes, sizeof(bytes)));
  request(RDM_CC_SET_COMMAND, 0x0016, 0, NULL, 0);
  expect_response(RDM_RESPONSE_TYPE_ACK, 0);
  cleanup();
}

static void native_data_pages(void) {
  reset();
  assert(rdm_v51_register_test_data(0, 0));
  uint8_t length[] = {16, 1};
  request(RDM_CC_GET_COMMAND, 0x0016, 0, length, 2);
  expect_nack(RDM_NR_DATA_OUT_OF_RANGE);
  length[0] = 1;
  for (unsigned page = 0; page < 2; ++page) {
    request(RDM_CC_GET_COMMAND, 0x0016, 0, length, 2);
    unsigned count = page ? 26 : 231;
    expect_response(page ? RDM_RESPONSE_TYPE_ACK : RDM_RESPONSE_TYPE_ACK_OVERFLOW, count);
    for (unsigned i = 0; i < count; ++i)
      CHECK(hm_driver.dmx.data[24+i] == (uint8_t)(231*page+i));
  }
  length[1] = 0;
  request(RDM_CC_GET_COMMAND, 0x0016, 0, length, 1);
  expect_nack(RDM_NR_FORMAT_ERROR);
  cleanup();
}

static void native_unit(void) {
  reset();
  const uint8_t initial[] = {1, 2, 3, 4}, changed[] = {0xff, 0, 0, 1};
  assert(rdm_v51_register_unit_number(0, 0, 0x01020304));
  native_get(0x0656, 0, initial, 4);
  request(RDM_CC_SET_COMMAND, 0x0656, 0, changed, 3);
  expect_nack(RDM_NR_FORMAT_ERROR);
  native_get(0x0656, 0, initial, 4);
  request(RDM_CC_SET_COMMAND, 0x0656, 0, changed, 4);
  expect_response(RDM_RESPONSE_TYPE_ACK, 0);
  assert(rdm_v51_register_unit_number(0, 0, 0));
  native_get(0x0656, 0, changed, 4);
  cleanup();
}

/* Real native block owner. Its scratch array and context outlive cleanup. */
static void native_blocks(bool conflict) {
  reset();
  rdm_dmx_personality_description_t descriptions[] = {
      {.personality_num = 1, .footprint = 1, .description = "One"},
      {.personality_num = 2, .footprint = 10, .description = "Ten"}};
  assert(rdm_register_dmx_personality(0, 2, NULL, NULL));
  assert(rdm_register_dmx_personality_description(0, descriptions, 2, NULL, NULL));
  assert(rdm_register_dmx_start_address(0, NULL, NULL));
  for (unsigned sd = 1; sd <= 2; ++sd) {
    assert(dmx_device_add(0, sd));
    assert(rdm_subdevice_parameter_clone(0, sd, RDM_PID_DMX_START_ADDRESS));
    assert(rdm_subdevice_parameter_clone(0, sd, RDM_PID_DMX_PERSONALITY));
    address_request(sd, sd);
    expect_response(RDM_RESPONSE_TYPE_ACK, 0);
  }
  v51_block_member_t members[2];
  v51_native_block_owner_t owner = {.port=0, .members=members, .capacity=1};
  CHECK(!rdm_v51_register_native_block_address(&owner));
  owner.capacity = 2;
  assert(rdm_v51_register_native_block_address(&owner));
  if (conflict) {
    v51_native_block_owner_t other = owner;
    CHECK(!rdm_v51_register_native_block_address(&other));
    assert(rdm_v51_register_native_block_address(&owner));
    const uint8_t current[] = {0, 2, 0, 1};
    native_get(0x0140, 0, current, 4);
  } else {
    const uint8_t bad[] = {2, 0}, good[] = {1, 255};
    request(RDM_CC_SET_COMMAND, 0x0140, 0, bad, 2);
    expect_nack(RDM_NR_DATA_OUT_OF_RANGE);
    for (unsigned sd = 1; sd <= 2; ++sd) {
      request(RDM_CC_GET_COMMAND, RDM_PID_DMX_START_ADDRESS, sd, NULL, 0);
      expect_response(RDM_RESPONSE_TYPE_ACK, 2);
      CHECK(response_word() == sd);
    }
    request(RDM_CC_SET_COMMAND, 0x0140, 0, good, 2);
    expect_response(RDM_RESPONSE_TYPE_ACK, 0);
    for (unsigned sd = 1; sd <= 2; ++sd) {
      request(RDM_CC_GET_COMMAND, RDM_PID_DMX_START_ADDRESS, sd, NULL, 0);
      expect_response(RDM_RESPONSE_TYPE_ACK, 2);
      CHECK(response_word() == 510 + sd);
    }
    CHECK(dmx_get_start_address(0) == 1);
  }
  cleanup();
}
static void native_block_owner(void) { native_blocks(true); }
static void native_block_atomic(void) { native_blocks(false); }
// Only the established two production personalities are needed for selectors.
static void profiles_start(unsigned first, unsigned second) {
  reset();
  rdm_dmx_personality_description_t descriptions[] = {
      {.personality_num = 1, .footprint = first, .description = "First"},
      {.personality_num = 2, .footprint = second, .description = "Second"}};
  assert(rdm_register_dmx_personality(0, 2, NULL, NULL));
  assert(rdm_register_dmx_personality_description(0, descriptions, 2, NULL, NULL));
  assert(rdm_register_dmx_start_address(0, NULL, NULL));
  CHECK(dmx_set_start_address(0, 1));
  CHECK(dmx_set_current_personality(0, 1));
}

static void native_slot_registration(void) {
  profiles_start(1, 2);
  const v51_metadata_slot_t primary = {.offset=0, .label_or_primary=1};
  const v51_metadata_slot_t invalid[] = {
      {.offset=0, .type=1, .label_or_primary=1},
      {.offset=1, .type=1, .label_or_primary=0}};
  const v51_metadata_personality_t bad[] = {{1,1,&primary}, {2,2,invalid}};
  const v51_metadata_personality_t good[] = {{1,1,&primary}, {2,1,&primary}};
  CHECK(!rdm_v51_register_slot_metadata(0, 0, good, 1));
  CHECK(!rdm_v51_register_slot_metadata(0, 0, bad, 2));
  for (uint16_t pid = 0x0120; pid <= 0x0122; ++pid)
    CHECK(!rdm_definition_get(0, 0, pid));
  assert(rdm_v51_register_slot_metadata(0, 0, good, 2));
  assert(rdm_v51_register_slot_metadata(0, 0, good, 2));
  v51_metadata_personality_t different[2];
  memcpy(different, good, sizeof(good));
  CHECK(!rdm_v51_register_slot_metadata(0, 0, different, 2));
  const uint8_t expected[] = {0, 0, 0, 0, 1};
  native_get(0x0120, 0, expected, sizeof(expected));
  cleanup();
}

static void native_slot_switch(void) {
  profiles_start(1, 2);
  const v51_metadata_slot_t slots[] = {
      {.offset=0, .label_or_primary=1, .default_value=77},
      {.offset=1, .type=1, .label_or_primary=0, .default_value=255}};
  const v51_metadata_personality_t profiles[] = {{1,1,slots},{2,2,slots}};
  assert(rdm_v51_register_slot_metadata(0, 0, profiles, 2));
  const uint8_t expected[] = {0, 0, 77, 0, 1, 255};
  native_get(0x0122, 0, expected, 3);
  const uint8_t two = 2;
  request(RDM_CC_SET_COMMAND, RDM_PID_DMX_PERSONALITY, 0, &two, 1);
  expect_response(RDM_RESPONSE_TYPE_ACK, 0);
  native_get(0x0122, 0, expected, 6);
  const uint8_t info[] = {0,0,0,0,1, 0,1,1,0,0};
  native_get(0x0120, 0, info, sizeof(info));
  CHECK(dmx_set_current_personality(0, 1));
  native_get(0x0122, 0, expected, 3);
  cleanup();
}

static void native_slot_description(void) {
  profiles_start(1, 3);
  const uint8_t label[] = "Dim";
  const v51_metadata_slot_t slots[] = {
      {.offset=0, .label_or_primary=1},
      {.offset=2, .label_or_primary=2, .ascii=label, .ascii_length=3}};
  const v51_metadata_personality_t profiles[] = {{1,1,slots},{3,2,slots}};
  assert(rdm_v51_register_slot_metadata(0, 0, profiles, 2));
  uint8_t selector[] = {0,2};
  request(RDM_CC_GET_COMMAND, 0x0121, 0, selector, 2);
  expect_nack(RDM_NR_DATA_OUT_OF_RANGE);
  CHECK(dmx_set_current_personality(0, 2));
  request(RDM_CC_GET_COMMAND, 0x0121, 0, selector, 1);
  expect_nack(RDM_NR_FORMAT_ERROR);
  selector[1] = 1;
  request(RDM_CC_GET_COMMAND, 0x0121, 0, selector, 2);
  expect_nack(RDM_NR_DATA_OUT_OF_RANGE);
  selector[1] = 2;
  request(RDM_CC_GET_COMMAND, 0x0121, 0, selector, 2);
  expect_response(RDM_RESPONSE_TYPE_ACK, 5);
  CHECK(response_word() == 2 && !memcmp(hm_driver.dmx.data + 26, label, 3));
  cleanup();
}

static void native_personality_ids(void) {
  profiles_start(1, 2);
  v51_metadata_personality_id_t ids[] = {{0x7fff,0}, {0xffff,1}};
  CHECK(!rdm_v51_register_personality_ids(0, 0, ids, 2));
  CHECK(!rdm_definition_get(0, 0, 0x00e2));
  ids[1].minor = 0xffff;
  assert(rdm_v51_register_personality_ids(0, 0, ids, 2));
  ids[0].major = 0;
  ids[1].minor = 3;
  for (uint8_t index = 0; index <= 3; ++index) {
    request(RDM_CC_GET_COMMAND, 0x00e2, 0, &index, 1);
    if (!index || index == 3) {
      expect_nack(RDM_NR_DATA_OUT_OF_RANGE);
    } else {
      const uint8_t primary[] = {1, 0x7f, 0xff, 0, 0};
      const uint8_t custom[] = {2, 255, 255, 255, 255};
      expect_response(RDM_RESPONSE_TYPE_ACK, 5);
      CHECK(!memcmp(hm_driver.dmx.data + 24, index == 1 ? primary : custom, 5));
    }
  }
  cleanup();
}

static void native_identify_owner_gate(void) {
  reset();
  v51_identify_member_t member = {.sd=0};
  v51_identify_bank_t bank = {0};
  assert(v51_identify_bank_init(&bank, &member, 1));
  v51_identify_bank_owner_t owner = {.bank=&bank};
  CHECK(!rdm_v51_register_identify_bank(0, 0, &owner));
  CHECK(!rdm_definition_get(0, 0, 0x1050));
  request(RDM_CC_GET_COMMAND, 0x1050, 0, NULL, 0);
  expect_nack(RDM_NR_UNKNOWN_PID);
  assert(v51_identify_bank_transition(&bank, 0, true, 100));
  const uint64_t revision = bank.revision;
  CHECK(!v51_identify_bank_timeout(&bank, 0, 7, revision-1, 101));
  CHECK(!v51_identify_bank_timeout(&bank, 0, 7, revision, 99));
  CHECK(bank.revision == revision && member.timer.seconds == 0);
  CHECK(v51_identify_bank_timeout(&bank, 0, 2, revision, 101));
  CHECK(!rdm_v51_identify_service_task(0, &bank, 2000100, NULL, NULL));
  CHECK(member.timer.active && member.timer.seconds == 2);
  CHECK(!member.timer.off_event_pending);
  cleanup();
}

static void native_comms_owner_gate(void) {
  reset();
  const v51_comms_ops_t incomplete = {0};
  CHECK(!rdm_v51_register_comms_status(0, NULL));
  CHECK(!rdm_v51_register_comms_status(0, &incomplete));
  CHECK(!rdm_definition_get(0, 0, 0x0015));
  request(RDM_CC_GET_COMMAND, 0x0015, 0, NULL, 0);
  expect_nack(RDM_NR_UNKNOWN_PID);
  request(RDM_CC_SET_COMMAND, 0x0015, 0, NULL, 0);
  expect_nack(RDM_NR_UNKNOWN_PID);
  cleanup();
}

// Eight 30-byte labels plus terminators force a seven-record first page.
static void native_tag_fill(uint16_t sd, char seed) {
  for (int i = 0; i < 8; ++i) {
    uint8_t label[30];
    memset(label, seed + i, sizeof(label));
    request(RDM_CC_SET_COMMAND, 0x0652, sd, label, sizeof(label));
    expect_response(RDM_RESPONSE_TYPE_ACK, 0);
  }
}
static void native_tag_page(uint16_t sd, char seed, bool first) {
  request(RDM_CC_GET_COMMAND, 0x0651, sd, NULL, 0);
  expect_response(first ? RDM_RESPONSE_TYPE_ACK_OVERFLOW : RDM_RESPONSE_TYPE_ACK, first ? 217 : 31);
  const uint8_t *pd = hm_driver.dmx.data + 24;
  for (int i = 0; i < (first ? 7 : 1); ++i) {
    for (int j = 0; j < 30; ++j) CHECK(pd[31*i+j] == seed + (first ? i : 7));
    CHECK(!pd[31*i+30]);
  }
}
static void native_tag_interrupt(void) {
  reset();
  assert(rdm_v51_register_tags(0, 0, 8));
  native_tag_fill(0, 'a');
  native_tag_page(0, 'a', true);
  request(RDM_CC_GET_COMMAND, 0x0651, 0, "x", 1);
  expect_nack(RDM_NR_FORMAT_ERROR);
  native_tag_page(0, 'a', true);
  native_tag_page(0, 'a', false);
  cleanup();
}
static void native_tag_target(void) {
  reset();
  assert(dmx_device_add(0, 1));
  assert(rdm_v51_register_tags(0, 0, 8));
  assert(rdm_v51_register_tags(0, 1, 8));
  native_tag_fill(0, 'A');
  native_tag_fill(1, 'a');
  native_tag_page(0, 'A', true);
  native_tag_page(1, 'a', true);
  native_tag_page(0, 'A', true);
  native_tag_page(0, 'A', false);
  cleanup();
}
static void native_tag_mutation(void) {
  reset();
  assert(rdm_v51_register_tags(0, 0, 8));
  native_tag_fill(0, 'a');
  native_tag_page(0, 'a', true);
  request(RDM_CC_SET_COMMAND, 0x0655, 0, NULL, 0);
  expect_response(RDM_RESPONSE_TYPE_ACK, 0);
  native_get(0x0651, 0, NULL, 0);
  native_tag_fill(0, 'k');
  native_tag_page(0, 'k', true);
  native_tag_page(0, 'k', false);
  cleanup();
}

static void native_unit_retry(void) {
  reset();
  const uint8_t value[] = {0, 0, 0, 19};
  assert(rdm_v51_register_unit_number(0, 0, 0));
  request(RDM_CC_SET_COMMAND, 0x0656, 0, value, 4);
  expect_response(RDM_RESPONSE_TYPE_ACK, 0);
  CHECK(hm_driver.device.parameter_count.staged == 1);
  fail_nvs = true;
  CHECK(dmx_parameter_commit(0) == 0);
  fail_nvs = false;
  CHECK(!hm_driver.device.nvs_commit_active && hm_driver.device.parameter_count.staged == 1);
  native_get(0x0656, 0, value, 4);
  CHECK(dmx_parameter_commit(0) == 0x0656);
  CHECK(!hm_driver.device.nvs_commit_active && !hm_driver.device.parameter_count.staged);
  CHECK(!dmx_parameter_commit(0));
  cleanup();
}
#else
static void native_disabled(void) {
  reset();
#ifdef DMX_TEST_V51_R166
  const uint16_t pids[] = {0x1050};
#elif defined(DMX_TEST_V51_R165)
  const uint16_t pids[] = {0x0015, 0x0656};
#elif defined(DMX_TEST_V51_R164)
  const uint16_t pids[] = {0x0120, 0x0121, 0x0122, 0x00e2, 0x1050, 0x0015};
#else
  const uint16_t pids[] = {0x0070, 0x0140, 0x0651, 0x0016, 0x0656};
#endif
  for (size_t i = 0; i < sizeof(pids)/sizeof(*pids); ++i) {
    CHECK(!rdm_definition_get(0, 0, pids[i]));
    request(RDM_CC_GET_COMMAND, pids[i], 0, NULL, 0);
    expect_nack(RDM_NR_UNKNOWN_PID);
  }
  cleanup();
}
#endif

static void native_v51_cases(void) {
#ifdef ESP_DMX_V51_METADATA
#ifdef DMX_TEST_V51_R166
  TF_RUN(native_identify_admission);
  TF_RUN(native_identify_queue_retry);
  TF_RUN(native_rx_edges);
  TF_RUN(native_discovery_rearm);
#elif defined(DMX_TEST_V51_R165)
  TF_RUN(native_uart_comms);
  TF_RUN(native_unit_superseded);
#elif defined(DMX_TEST_V51_R164)
  TF_RUN(native_slot_registration);
  TF_RUN(native_slot_switch);
  TF_RUN(native_slot_description);
  TF_RUN(native_personality_ids);
  TF_RUN(native_identify_owner_gate);
  TF_RUN(native_comms_owner_gate);
  TF_RUN(native_tag_interrupt);
  TF_RUN(native_tag_target);
  TF_RUN(native_tag_mutation);
  TF_RUN(native_unit_retry);
#else
  TF_RUN(native_details);
  TF_RUN(native_boot);
  TF_RUN(native_tag_registry);
  TF_RUN(native_tag_capacity);
  TF_RUN(native_tags_all);
  TF_RUN(native_data_echo);
  TF_RUN(native_data_pages);
  TF_RUN(native_unit);
  TF_RUN(native_block_owner);
  TF_RUN(native_block_atomic);
#endif
#else
#ifdef DMX_TEST_V51_R166
  TF_RUN(native_rx_edges);
  TF_RUN(native_discovery_rearm);
#endif
  TF_RUN(native_disabled);
#endif
}
