/* Exercise the actual timer.c ISR, not a copied state machine. Hardware is
 * simulated; callbacks can be injected even after stop or before an alarm. */
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "dmx/include/service.h"
#include "../src/dmx/hal/include/timer.h"
static dmx_driver_t driver;
dmx_driver_t *dmx_driver[DMX_NUM_MAX] = { &driver };
static int64_t now;
static uint64_t alarm_value, counter_value;
static bool running;
static int fail_step;
static int init_fail_step;
static unsigned invert_count, writes, notifications, start_events;
static int event, waiter;
static uint32_t expected_notification = DMX_OK;
static unsigned bus_releases;
static void *callback_arg;
static bool (*callback)(gptimer_handle_t, const gptimer_alarm_event_data_t *, void *);
esp_err_t gptimer_new_timer(const gptimer_config_t *c, gptimer_handle_t *h) { assert(c->resolution_hz == 1000000); if (init_fail_step == 1) return 1; *h = &driver; return ESP_OK; }
esp_err_t gptimer_register_event_callbacks(gptimer_handle_t h, const gptimer_event_callbacks_t *c, void *arg) { (void)h; if (init_fail_step == 2) return 1; callback = c->on_alarm; callback_arg = arg; return ESP_OK; }
esp_err_t gptimer_enable(gptimer_handle_t h) { (void)h; return init_fail_step == 3 ? 1 : ESP_OK; }
esp_err_t gptimer_disable(gptimer_handle_t h) { (void)h; return ESP_OK; }
esp_err_t gptimer_del_timer(gptimer_handle_t h) { (void)h; return ESP_OK; }
esp_err_t gptimer_start(gptimer_handle_t h) { (void)h; if (fail_step == 3) return 1; running = true; return ESP_OK; }
esp_err_t gptimer_stop(gptimer_handle_t h) { (void)h; if (fail_step == 4) return 1; running = false; return ESP_OK; }
esp_err_t gptimer_set_raw_count(gptimer_handle_t h, uint64_t n) { (void)h; if (fail_step == 1) return 1; counter_value = n; return ESP_OK; }
esp_err_t gptimer_set_alarm_action(gptimer_handle_t h, const gptimer_alarm_config_t *a) { (void)h; if (fail_step == 2) return 1; alarm_value = a->alarm_count; return ESP_OK; }
static void interrupt_at(int64_t at) { now = at; gptimer_alarm_event_data_t data = {0}; callback(&driver, &data, callback_arg); }
int64_t esp_timer_get_time(void) { return now; }
bool dmx_uart_isr_quiesce(dmx_port_t p) { assert(p == 0); return true; }
void dmx_uart_invert_tx(dmx_port_t p, int invert) { assert(p == 0 && invert == 0); ++invert_count; }
void dmx_uart_write_txfifo(dmx_port_t p, const void *buf, int *size) { assert(p == 0 && buf == driver.dmx.data && *size == 26); ++writes; }
void dmx_uart_enable_interrupt(dmx_port_t p, int mask) { (void)mask; assert(p == 0); }
BaseType_t xTaskNotifyFromISR(TaskHandle_t t, uint32_t value, eNotifyAction a, BaseType_t *woken) { assert(t == &waiter && value == expected_notification && a == eSetValueWithOverwrite); ++notifications; *woken = pdTRUE; return pdTRUE; }
BaseType_t xSemaphoreGiveFromISR(SemaphoreHandle_t s, BaseType_t *woken) { assert(s == &event); ++start_events; *woken = pdTRUE; return pdTRUE; }
void dmx_uart_disable_interrupt(dmx_port_t p, int mask) {
  (void)mask; assert(p == 0);
}
void dmx_uart_clear_interrupt(dmx_port_t p, int mask) {
  (void)mask; assert(p == 0);
}
void dmx_uart_txfifo_reset(dmx_port_t p) {
  assert(p == 0);
}
void dmx_uart_rxfifo_reset(dmx_port_t p) {
  assert(p == 0);
}
void dmx_uart_set_rts(dmx_port_t p, int set) {
  assert(p == 0 && set == 1);
  ++bus_releases;
}
static void arm(uint64_t counter, uint64_t alarm, dmx_timer_phase_t phase) { dmx_timer_set_counter(0, counter); dmx_timer_set_alarm(0, alarm, false); dmx_timer_start(0, phase); assert(running); }
#ifdef DMX_HAS_AUTO_TX
static int auto_events, auto_faults;
void dmx_auto_timer_fault_locked(dmx_driver_t *d) {
  assert(d == &driver);
  ++auto_faults;
}
void dmx_auto_alarm_locked(dmx_driver_t *d, uint64_t epoch, int64_t time) {
  assert(d == &driver && epoch == 8 && time == now);
  ++auto_events;
}
#endif
int main(void) {
  for (init_fail_step = 1; init_fail_step <= 3; ++init_fail_step) {
    assert(!dmx_timer_init(0, &driver, 0));
    assert(dmx_timer_deinit(0));
  }
  init_fail_step = 0;
  assert(dmx_timer_init(0, &driver, 0));
#ifdef DMX_HAS_AUTO_TX
  for (fail_step = 1; fail_step <= 3; ++fail_step) {
    assert(!dmx_auto_alarm_arm(0, 7, 25000) && !running);
  }
  fail_step = 0;
  assert(dmx_auto_alarm_arm(0, 7, 25000));
  gptimer_alarm_event_data_t old = {.alarm_value = alarm_value};
  assert(!dmx_auto_alarm_arm(0, 8, 25000));
  assert(dmx_auto_alarm_cancel(0));
  assert(dmx_auto_alarm_arm(0, 8, 25000));
  gptimer_alarm_event_data_t current = {.alarm_value = alarm_value};
  callback(&driver, &old, callback_arg);
  assert(!auto_events && running);
  callback(&driver, &current, callback_arg);
  assert(auto_events == 1 && !running);
  assert(dmx_auto_alarm_arm(0, 9, 176));
  current.alarm_value = alarm_value;
  fail_step = 4;
  callback(&driver, &current, callback_arg);
  assert(auto_faults == 1 && running && !dmx_auto_alarm_cancel(0));
  fail_step = 0;
  assert(dmx_auto_alarm_cancel(0));
  puts("PASS: checked GPTimer, generation, error and cancellation recovery");
#endif
  driver.rx_controller_start = &event;
  driver.task_waiting = &waiter;
  now = 1000;
  driver.controller_start_deadline_us = 6000;
  arm(0, 5000, DMX_TIMER_CONTROLLER_SOP);
  interrupt_at(1100);
  assert(running && start_events == 0 && alarm_value == 4900);
  interrupt_at(5999);
  assert(running && start_events == 0 && alarm_value == 1);
  interrupt_at(6000);
  assert(!running && start_events == 1 && !driver.controller_start_deadline_us);
  interrupt_at(6001);
  assert(start_events == 1 && notifications == 0);
  puts("PASS: controller start alarm ignores early/stopped callbacks");
  now = 7000;
  driver.dmx.status = DMX_STATUS_SENDING;
  driver.dmx.progress = DMX_PROGRESS_IN_BREAK;
  driver.tx_mab_len = 12;
  driver.dmx.size = 26;
  arm(0, 176, DMX_TIMER_TX_BREAK);
  dmx_timer_cancel(0, DMX_TIMER_TURNAROUND);
  assert(running);
  dmx_timer_cancel(0, DMX_TIMER_CONTROLLER_SOP);
  assert(running);
  interrupt_at(7001);
  assert(driver.dmx.progress == DMX_PROGRESS_IN_BREAK && !invert_count);
  interrupt_at(7176);
  assert(driver.dmx.progress == DMX_PROGRESS_IN_MAB && invert_count == 1);
  interrupt_at(7177);
  assert(driver.dmx.progress == DMX_PROGRESS_IN_MAB && !writes);
  interrupt_at(7188);
  assert(driver.dmx.progress == DMX_PROGRESS_IN_DATA && writes == 1 && !running);
  interrupt_at(7189);
  assert(writes == 1);
  puts("PASS: stale alarm cannot shorten BREAK or MAB");
  driver.dmx.status = DMX_STATUS_IDLE;
  now = 8000;
  arm(100, 176, DMX_TIMER_TURNAROUND);
  driver.controller_start_deadline_us = 9000; /* unrelated state */
  interrupt_at(8001);
  assert(!notifications && running);
  interrupt_at(8076);
  assert(notifications == 1 && !running);
  interrupt_at(8077);
  assert(notifications == 1);
  puts("PASS: stale alarm cannot shorten responder turnaround");
  driver.controller_start_deadline_us = 0;
  now = 9000;
  arm(0, 100, DMX_TIMER_TURNAROUND);
  dmx_timer_cancel(0, DMX_TIMER_TURNAROUND);
  interrupt_at(9200);
  assert(!running && notifications == 1);

  /* Initial timer programming failures. */
  fail_step = 1;
  assert(!dmx_timer_set_counter(0, 0));
  fail_step = 2;
  assert(!dmx_timer_set_alarm(0, 176, false));
  fail_step = 0;
  assert(dmx_timer_set_counter(0, 0));
  assert(dmx_timer_set_alarm(0, 176, false));
  fail_step = 3;
  assert(!dmx_timer_start(0, DMX_TIMER_TX_BREAK));
  assert(!running);
  fail_step = 0;

  /* BREAK-to-MAB programming failure must release the bus. */
  now = 10000;
  driver.dmx.status = DMX_STATUS_SENDING;
  driver.dmx.progress = DMX_PROGRESS_IN_BREAK;
  driver.tx_failed = false;
  arm(0, 176, DMX_TIMER_TX_BREAK);
  expected_notification = DMX_ERR_TIMEOUT;
  fail_step = 2;
  interrupt_at(10176);
  assert(driver.tx_failed);
  assert(driver.dmx.status == DMX_STATUS_IDLE);
  assert(bus_releases == 1 && writes == 1);
  assert(notifications == 2 && !running);
  fail_step = 0;
  interrupt_at(10200);
  assert(notifications == 2 && writes == 1);

  /* MAB stop failure must not write packet data. */
  now = 11000;
  driver.tx_failed = false;
  driver.dmx.status = DMX_STATUS_SENDING;
  driver.dmx.progress = DMX_PROGRESS_IN_MAB;
  arm(0, 12, DMX_TIMER_TX_MAB);
  fail_step = 4;
  interrupt_at(11012);
  assert(driver.tx_failed);
  assert(driver.dmx.status == DMX_STATUS_IDLE);
  assert(bus_releases == 2 && writes == 1);
  assert(notifications == 3 && running);
  interrupt_at(11020);
  assert(notifications == 3 && writes == 1);
  fail_step = 0;
  assert(dmx_timer_stop(0));
  assert(!running);

  /* Turnaround stop failure must notify an error. */
  now = 12000;
  arm(0, 100, DMX_TIMER_TURNAROUND);
  fail_step = 4;
  interrupt_at(12100);
  assert(notifications == 4 && running);
  fail_step = 0;
  assert(dmx_timer_stop(0));
  assert(!running);

  puts("PASS: legacy timer failure and recovery");

  assert(dmx_timer_deinit(0));
  return 0;
}
