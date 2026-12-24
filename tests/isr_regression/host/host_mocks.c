#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#include "host_mocks.h"
#include "dmx/hal/include/uart.h"
#include "dmx/hal/include/timer.h"

dmx_driver_t hm_driver;
struct hm_notification hm_notify;
dmx_driver_t *dmx_driver[DMX_NUM_MAX] = {&hm_driver};
const char *TAG = "host";
struct hm_sem hm_dm, hm_rd, hm_mixed, hm_request, hm_start;
unsigned hm_mutex_calls;
int hm_mutex_depth, hm_guards, hm_leases, hm_task_id;
bool hm_mutex_busy;
int64_t hm_now_us = 1000;
TickType_t hm_ticks;
unsigned hm_crit_enters, hm_timer_stops, hm_callbacks;
void (*hm_on_wait)(void);
void (*hm_on_mutex_acquired)(void);
void (*hm_on_dmx_ready)(void);
uint32_t hm_before_clear;
uint32_t hm_after_snapshot;
uint32_t hm_after_clear;
uint8_t hm_irq_byte;
uint32_t hm_hw_status; uint8_t hm_fifo[1024]; int hm_fifo_len, hm_rts = 1;

void hm_reset(bool dmx_only) {
  assert(!hm_guards && !hm_leases && !hm_mutex_depth);
  memset(&hm_driver, 0, sizeof hm_driver);
  hm_notify = (struct hm_notification){0};
  /* Same order as dmx_driver_install(): init pool, then set the policy. */
  assert(dmx_rx_pool_init(&hm_driver.rx_pool, 1));
  hm_driver.rx_pool.dmx_only = dmx_only;
  hm_dm = hm_rd = (struct hm_sem){0, DMX_RX_POOL_BUFFER_COUNT};
  hm_mixed = hm_request = hm_start = (struct hm_sem){0, 1};
  hm_driver.dmx_num = 0; hm_driver.is_enabled = true; hm_driver.mux = &hm_mutex_depth;
  hm_driver.rx_dmx_ready = &hm_dm; hm_driver.rx_rdm_ready = &hm_rd;
  hm_driver.rx_mixed_ready = &hm_mixed; hm_driver.rx_request_ready = &hm_request;
  hm_driver.rx_controller_start = &hm_start;
  hm_driver.rx_active_index = DMX_RX_POOL_INVALID_INDEX;
  hm_driver.dmx.head = DMX_HEAD_WAITING_FOR_BREAK;
  hm_driver.dmx.progress = DMX_PROGRESS_STALE;
  hm_driver.dmx.size = DMX_PACKET_SIZE_MAX;
  hm_before_clear = 0;
  hm_after_snapshot = 0;
  hm_after_clear = 0;
  hm_irq_byte = 0;
  hm_hw_status = 0; hm_fifo_len = 0; hm_rts = 1; hm_now_us = 1000; hm_ticks = 0;
  hm_crit_enters = hm_timer_stops = hm_callbacks = 0; hm_mutex_busy = false; hm_on_wait = NULL;
  hm_on_mutex_acquired = NULL;
  hm_on_dmx_ready = NULL;
}

/* ---- FreeRTOS ---- */
TaskHandle_t xTaskGetCurrentTaskHandle(void) { return &hm_task_id; }
void vTaskSetTimeOutState(TimeOut_t *s) { s->dummy = hm_ticks; }
BaseType_t xTaskCheckForTimeOut(TimeOut_t *s, TickType_t *rem) {
  const TickType_t el = hm_ticks - s->dummy; s->dummy = hm_ticks;
  if (*rem == portMAX_DELAY) return pdFALSE;
  if (el >= *rem) { *rem = 0; return pdTRUE; }
  *rem -= el; return pdFALSE;
}
BaseType_t xSemaphoreTakeRecursive(SemaphoreHandle_t m, TickType_t w) {
  assert(m == &hm_mutex_depth); (void)w;
  if (hm_mutex_busy) return pdFALSE;
  ++hm_mutex_calls;
  ++hm_mutex_depth;
  if (hm_on_mutex_acquired) {
    void (*hook)(void) = hm_on_mutex_acquired;
    hm_on_mutex_acquired = NULL;
    hook();
  }
  return pdTRUE;
}
BaseType_t xSemaphoreGiveRecursive(SemaphoreHandle_t m) {
  assert(m == &hm_mutex_depth && hm_mutex_depth > 0); --hm_mutex_depth; return pdTRUE;
}
BaseType_t xSemaphoreGive(SemaphoreHandle_t h) {
  struct hm_sem *s = h; if (s->count == s->max) return pdFALSE; ++s->count; return pdTRUE;
}
BaseType_t xSemaphoreGiveFromISR(SemaphoreHandle_t h, BaseType_t *w) {
  (void)w;
  BaseType_t result = xSemaphoreGive(h);
  if (result == pdTRUE && h == &hm_dm && hm_on_dmx_ready) {
    void (*hook)(void) = hm_on_dmx_ready;
    hm_on_dmx_ready = NULL;
    hook();
  }
  return result;
}
BaseType_t xSemaphoreTake(SemaphoreHandle_t h, TickType_t wait) {
  struct hm_sem *s = h;
  if (wait > 0 && !s->count && hm_on_wait) { void (*k)(void) = hm_on_wait; hm_on_wait = NULL; k(); }
  if (!s->count) { hm_ticks += wait == portMAX_DELAY ? 0 : wait; return pdFALSE; }
  --s->count; return pdTRUE;
}
BaseType_t xTaskNotifyFromISR(TaskHandle_t t, uint32_t v, eNotifyAction a, BaseType_t *w) {
  (void)w;
  hm_notify = (struct hm_notification){hm_notify.count + 1, t, v, a};
  return pdTRUE;
}
/* ---- driver registry (normally driver.c) ---- */
bool dmx_driver_guard_acquire(dmx_port_t p, dmx_driver_guard_t *g) { assert(p == 0); g->driver = &hm_driver; g->port = p; ++hm_guards; return true; }
void dmx_driver_guard_release(dmx_driver_guard_t *g) {
  if (!g->driver) return;
  assert(hm_guards > 0);
  g->driver = NULL;
  --hm_guards;
}
bool dmx_driver_lease_acquired(dmx_port_t p) { assert(p == 0); ++hm_leases; return true; }
void dmx_driver_lease_released(dmx_port_t p) { assert(p == 0 && hm_leases > 0); --hm_leases; }
bool dmx_driver_is_installed(dmx_port_t p) { return p == 0; }
bool dmx_driver_is_enabled(dmx_port_t p) { return p == 0 && hm_driver.is_enabled; }
/* ---- timer ---- */
#ifndef DMX_TEST_REAL_TIMER
int64_t dmx_timer_get_micros_since_boot(void) { return hm_now_us; }
#endif
#ifndef DMX_TEST_REAL_TIMER
bool dmx_timer_stop(dmx_port_t p) { (void)p; ++hm_timer_stops;  return true; }
#endif
#ifndef DMX_TEST_REAL_TIMER
bool dmx_timer_start(dmx_port_t p, dmx_timer_phase_t phase) { (void)p; (void)phase;  return true; }
#endif
#ifndef DMX_TEST_REAL_TIMER
bool dmx_timer_cancel(dmx_port_t p, dmx_timer_phase_t phase) { (void)phase; dmx_timer_stop(p);  return true; }
#endif
uint64_t hm_timer_counter, hm_timer_alarm;
int64_t hm_break_at;
unsigned hm_break_count;
#ifndef DMX_TEST_REAL_TIMER
bool dmx_timer_set_counter(dmx_port_t p, uint64_t c) { (void)p; hm_timer_counter = c;  return true; }
#endif
#ifndef DMX_TEST_REAL_TIMER
bool dmx_timer_set_alarm(dmx_port_t p, uint64_t a, bool r) { (void)p; hm_timer_alarm = a; (void)r;  return true; }
#endif
/* ---- fake UART ---- */
int dmx_uart_get_interrupt_status(dmx_port_t p) {
  (void)p;
  const uint32_t snapshot = hm_hw_status;
  hm_hw_status |= hm_after_snapshot;
  hm_after_snapshot = 0;
  return (int)snapshot;
}
void dmx_uart_clear_interrupt(dmx_port_t p, int m) {
  (void)p;
  if (hm_before_clear & DMX_INTR_RX_DATA) {
    assert(hm_fifo_len == 0);
    hm_fifo[hm_fifo_len++] = hm_irq_byte;
  }
  hm_hw_status |= hm_before_clear;
  hm_before_clear = 0;
  hm_hw_status &= ~(uint32_t)m;
  if (hm_after_clear & DMX_INTR_RX_DATA) {
    assert(hm_fifo_len == 0);
    hm_fifo[hm_fifo_len++] = hm_irq_byte;
  }
  hm_hw_status |= hm_after_clear;
  hm_after_clear = 0;
}
void dmx_uart_enable_interrupt(dmx_port_t p, int m) { (void)p; (void)m; }
void dmx_uart_disable_interrupt(dmx_port_t p, int m) { (void)p; (void)m; }
uint32_t dmx_uart_get_rxfifo_len(dmx_port_t p) { (void)p; return (uint32_t)hm_fifo_len; }
void dmx_uart_read_rxfifo(dmx_port_t p, uint8_t *b, int *s) {
  (void)p; if (*s > hm_fifo_len) *s = hm_fifo_len;
  memcpy(b, hm_fifo, (size_t)*s); memmove(hm_fifo, hm_fifo + *s, (size_t)(hm_fifo_len - *s)); hm_fifo_len -= *s;
}
void dmx_uart_rxfifo_reset(dmx_port_t p) { (void)p; hm_fifo_len = 0; }
void dmx_uart_set_rts(dmx_port_t p, int v) { (void)p; hm_rts = v; }
int dmx_uart_get_rts(dmx_port_t p) { (void)p; return hm_rts; }
void dmx_uart_write_txfifo(dmx_port_t p, const void *b, int *s) { (void)p; (void)b; (void)s; }
void dmx_uart_invert_tx(dmx_port_t p, int i) {
  (void)p;
  if (i) { hm_break_at = hm_now_us; ++hm_break_count; }
}
