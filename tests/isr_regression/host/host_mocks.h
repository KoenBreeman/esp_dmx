/* Deterministic host-side edges for production sources. NOT a model of real
 * concurrency, interrupt latency, cache behaviour or hardware timing. */
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include "esp_idf_version.h"
#include "dmx/include/service.h"
#include "rdm/include/driver.h"
#include "dmx/hal/include/timer.h"

struct hm_sem { unsigned count, max; };
struct hm_notification {
  unsigned count;
  TaskHandle_t task;
  uint32_t value;
  eNotifyAction action;
};
extern struct hm_notification hm_notify;
extern dmx_driver_t hm_driver;
extern struct hm_sem hm_dm, hm_rd, hm_mixed, hm_request, hm_start;
extern int hm_mutex_depth, hm_guards, hm_leases;
extern bool hm_mutex_busy;
extern void (*hm_on_mutex_acquired)(void); /* one-shot hook after mutex take */
extern int64_t hm_now_us;
extern TickType_t hm_ticks;
extern unsigned hm_crit_enters;          /* counted ISR critical sections */
extern void (*hm_on_dmx_ready)(void);
extern void (*hm_on_wait)(void);         /* one-shot hook on a blocking take */
extern unsigned hm_timer_stops, hm_callbacks;
/* fake UART */
extern uint32_t hm_hw_status;
/* One-shot hardware edge after the ISR snapshot, just before W1C. */
extern uint32_t hm_before_clear;
extern uint32_t hm_after_snapshot;
extern uint32_t hm_after_clear;
extern uint8_t hm_irq_byte;
extern uint8_t hm_fifo[1024];
extern int hm_fifo_len, hm_rts;

void hm_reset(bool dmx_only);
