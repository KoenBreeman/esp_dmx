#include <assert.h>
#include "host_mocks.h"
#include "driver/gptimer.h"

extern uint64_t hm_timer_counter, hm_timer_alarm;

static bool running;
static int fail_step;
static int init_fail_step;
static void *callback_arg;
static bool (*callback)(gptimer_handle_t, const gptimer_alarm_event_data_t *, void *);
esp_err_t gptimer_new_timer(const gptimer_config_t *c, gptimer_handle_t *h) { assert(c->resolution_hz == 1000000); if (init_fail_step == 1) return 1; *h = &hm_driver; return ESP_OK; }
esp_err_t gptimer_register_event_callbacks(gptimer_handle_t h, const gptimer_event_callbacks_t *c, void *arg) { (void)h; if (init_fail_step == 2) return 1; callback = c->on_alarm; callback_arg = arg; return ESP_OK; }
esp_err_t gptimer_enable(gptimer_handle_t h) { (void)h; return init_fail_step == 3 ? 1 : ESP_OK; }
esp_err_t gptimer_disable(gptimer_handle_t h) { (void)h; return ESP_OK; }
esp_err_t gptimer_del_timer(gptimer_handle_t h) { (void)h; return ESP_OK; }
esp_err_t gptimer_start(gptimer_handle_t h) { (void)h; if (fail_step == 3) return 1; running = true; return ESP_OK; }
esp_err_t gptimer_stop(gptimer_handle_t h) { (void)h; if (fail_step == 4) return 1; running = false; return ESP_OK; }
esp_err_t gptimer_set_raw_count(gptimer_handle_t h, uint64_t n) { (void)h; if (fail_step == 1) return 1; hm_timer_counter = n; return ESP_OK; }
esp_err_t gptimer_set_alarm_action(gptimer_handle_t h, const gptimer_alarm_config_t *a) { (void)h; if (fail_step == 2) return 1; hm_timer_alarm = a->alarm_count; return ESP_OK; }

int64_t esp_timer_get_time(void) {
  return hm_now_us;
}

bool dmx_uart_isr_quiesce(dmx_port_t p) { assert(p == 0); return true; }

bool hm_timer_running(void) {
  return running;
}

void hm_timer_fire(int64_t advance) {
  assert(running);
  assert(callback != NULL);
  assert(advance >= 0);
  hm_now_us += advance;
  hm_timer_counter += (uint64_t)advance;
  gptimer_alarm_event_data_t data = {
    .count_value = hm_timer_counter,
    .alarm_value = hm_timer_alarm
  };
  callback(&hm_driver, &data, callback_arg);
}

void hm_timer_fail(int step) {
  fail_step = step;
}
