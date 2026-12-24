/* Exercise production rdm/driver.c with real RX pool leases. */
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "esp_idf_version.h"
#include "dmx/include/service.h"
#include "rdm/include/driver.h"
#include "rdm/lease_access.h"
static dmx_driver_t driver;
dmx_driver_t *dmx_driver[DMX_NUM_MAX] = {&driver};
const char *TAG = "rdm-decoder";
static int depth, guards;
static int task_id;
TaskHandle_t xTaskGetCurrentTaskHandle(void) { return &task_id; }
BaseType_t xSemaphoreTakeRecursive(SemaphoreHandle_t mux, TickType_t wait) { (void)wait; assert(mux == &depth); ++depth; return pdTRUE; }
BaseType_t xSemaphoreGiveRecursive(SemaphoreHandle_t mux) { assert(mux == &depth && depth > 0); --depth; return pdTRUE; }
bool dmx_driver_guard_acquire(dmx_port_t p, dmx_driver_guard_t *g) { assert(p == 0); g->driver = &driver; g->port = p; ++guards; return true; }
void dmx_driver_guard_release(dmx_driver_guard_t *g) { assert(g->driver == &driver && guards > 0); --guards; g->driver = NULL; }
bool dmx_driver_is_installed(dmx_port_t p) { return p == 0; }
static void make_packet(uint8_t *frame, const uint8_t *pd, size_t pdl) {
  memset(frame, 0, 257);
  frame[0] = RDM_SC; frame[1] = RDM_SUB_SC; frame[2] = (uint8_t)(24 + pdl);
  frame[20] = RDM_CC_GET_COMMAND_RESPONSE;
  frame[23] = (uint8_t)pdl;
  if (pdl) memcpy(frame + 24, pd, pdl);
  unsigned checksum = 0;
  for (size_t i = 0; i < 24 + pdl; ++i) checksum += frame[i];
  frame[24 + pdl] = (uint8_t)(checksum >> 8);
  frame[25 + pdl] = (uint8_t)checksum;
}
static size_t read_pd(const uint8_t *pd, size_t pdl, const char *format, void *out, size_t capacity) {
  uint8_t frame[257];
  make_packet(frame, pd, pdl);
  const uint8_t idx = dmx_rx_pool_reserve(&driver.rx_pool, DMX_RX_FRAME_KIND_RDM);
  assert(idx != DMX_RX_POOL_INVALID_INDEX);
  memcpy(driver.rx_pool.buffers[idx].data, frame, 26 + pdl);
  const dmx_rx_frame_metadata_t meta = { .size = 26 + pdl, .start_code = RDM_SC, .error = DMX_OK };
  assert(dmx_rx_pool_publish(&driver.rx_pool, idx, &meta));
  dmx_rx_lease_t lease;
  assert(dmx_rx_pool_acquire(&driver.rx_pool, DMX_RX_FRAME_KIND_RDM, &lease));
  rdm_header_t header = {0};
  assert(rdm_read_header_with_lease(0, &lease, &header));
  assert(header.pdl == pdl);
  size_t result = rdm_read_pd_with_lease(0, &lease, format, out, capacity);
  assert(dmx_rx_pool_release(&driver.rx_pool, &lease));
  assert(!depth && !guards);
  return result;
}
int main(void) {
  assert(dmx_rx_pool_init(&driver.rx_pool, 1));
  driver.mux = &depth;
  uint8_t frame[257], pd[231];
  memset(pd, 0x41, sizeof(pd));
  make_packet(frame, pd, sizeof(pd));
  rdm_header_t header = {0};
  assert(rdm_read_header_from_data(frame, sizeof(frame), &header));
  assert(header.pdl == 231);
  for (size_t n = 0; n < sizeof(frame); ++n) assert(!rdm_read_header_from_data(frame, n, &header));
  frame[24] ^= 1;
  assert(!rdm_read_header_from_data(frame, sizeof(frame), &header));
  puts("PASS: maximum PDL, all truncated lengths and corrupt checksum");
  uint8_t out[32]; memset(out, 0xa5, sizeof(out));
  assert(read_pd(pd, 1, "w$", out, sizeof(out)) == 0);
  assert(read_pd(pd, 3, "d$", out, sizeof(out)) == 0);
  assert(read_pd(pd, 5, "u$", out, sizeof(out)) == 0);
  for (size_t i = 0; i < sizeof(out); ++i) assert(out[i] == 0xa5);
  puts("PASS: incomplete scalar and UID do not write outside destination");
  const uint8_t word[] = {0x12, 0x34};
  memset(out, 0xa5, sizeof(out));
  assert(read_pd(word, sizeof(word), "wv$", out, 8) == sizeof(word));
  uint16_t decoded; memcpy(&decoded, out, 2);
  assert(decoded == 0x1234);
  for (size_t i = 2; i < 8; ++i) assert(out[i] == 0);
  for (size_t i = 8; i < sizeof(out); ++i) assert(out[i] == 0xa5);
  puts("PASS: absent optional UID zero-filled within capacity");
  memset(out, 0xa5, sizeof(out));
  assert(read_pd(pd, 8, "a$", out, 4) == 8);
  assert(out[0] == 'A' && out[1] == 'A' && out[2] == 'A' && out[3] == 0);
  for (size_t i = 4; i < sizeof(out); ++i) assert(out[i] == 0xa5);
  puts("PASS: ASCII truncation and terminator remain in bounds");

  /* Verify production scalar encoding against independent wire bytes. */
  _Alignas(uint32_t) uint8_t input[7];
  const uint16_t w = 0x1234;
  const uint32_t d = 0x89abcdef;
  memcpy(input + 1, &w, sizeof(w));
  memcpy(input + 3, &d, sizeof(d));

  const uint8_t expected[] = {0x12, 0x34, 0x89, 0xab, 0xcd, 0xef};
  rdm_header_t tx = {0};
  tx.message_len = 30;
  tx.cc = RDM_CC_GET_COMMAND_RESPONSE;
  tx.pid = RDM_PID_DEVICE_INFO;
  tx.pdl = sizeof(expected);

  assert(rdm_write(0, &tx, "wd$", input + 1) == 32);
  assert(!memcmp(driver.dmx.data + 24, expected, sizeof(expected)));

  unsigned checksum = 0;
  for (size_t i = 0; i < 30; ++i) checksum += driver.dmx.data[i];
  assert(driver.dmx.data[30] == (uint8_t)(checksum >> 8));
  assert(driver.dmx.data[31] == (uint8_t)checksum);
  assert(!depth && !guards);
  puts("PASS: unaligned scalar encoding and wire checksum");
  return 0;
}
