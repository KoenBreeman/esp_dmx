#include "include/timer.h"

#include <stdbool.h>

#include "dmx/hal/include/uart.h"
#include "dmx/include/service.h"
#include "driver/gpio.h"

static struct dmx_timer_t {
#if ESP_IDF_VERSION_MAJOR >= 5
  gptimer_handle_t gptimer_handle;
#ifdef DMX_HAS_AUTO_TX
  bool auto_owned;
  uint64_t auto_epoch, auto_alarm;
#endif
#else
  bool initialized, callback_installed;
  timer_group_t group;  // The timer group to use for DMX functions.
  timer_idx_t idx;      // The timer index to use for DMX functions.
#endif
  bool is_running;
  dmx_timer_phase_t phase;
  /* Software lower bound for the currently armed interval. The timer may
   * deliver an old pending IRQ after stop/rearm. Access under the port lock. */
  uint64_t counter_at_set;
  uint64_t alarm_count;
  int64_t counter_set_us;
  int64_t earliest_alarm_us;
} dmx_timer_context[DMX_NUM_MAX] = {0};

#if defined(DMX_HAS_AUTO_TX) && ESP_IDF_VERSION_MAJOR >= 5
// Keep the low 20 bits for a sub-second interval. The high field tags
// pending callbacks on the simulated GPTimer, including after cancellation.
bool dmx_auto_alarm_arm(dmx_port_t port, uint64_t epoch, uint32_t delay_us) {
  struct dmx_timer_t *timer = &dmx_timer_context[port];
  if (!timer->gptimer_handle || timer->is_running || !delay_us ||
      delay_us >= (1U << 20)) return false;
  const uint64_t base = ((epoch & UINT64_C(0xffffffff)) + 1) << 20;
  const gptimer_alarm_config_t alarm = {.alarm_count = base + delay_us};
  if (gptimer_set_raw_count(timer->gptimer_handle, base) != ESP_OK ||
      gptimer_set_alarm_action(timer->gptimer_handle, &alarm) != ESP_OK ||
      gptimer_start(timer->gptimer_handle) != ESP_OK) return false;
  timer->auto_owned = timer->is_running = true;
  timer->auto_alarm = alarm.alarm_count;
  timer->auto_epoch = epoch;
  return true;
}

bool dmx_auto_alarm_cancel(dmx_port_t port) {
  struct dmx_timer_t *timer = &dmx_timer_context[port];
  if (!timer->auto_owned || !timer->is_running ||
      gptimer_stop(timer->gptimer_handle) != ESP_OK) return false;
  timer->auto_owned = timer->is_running = false;
  return true;
}
#endif

static bool DMX_ISR_ATTR dmx_timer_isr(
#if ESP_IDF_VERSION_MAJOR >= 5
    gptimer_handle_t gptimer_handle,
    const gptimer_alarm_event_data_t *event_data,
#endif
    void *arg) {
#if ESP_IDF_VERSION_MAJOR >= 5
  (void)gptimer_handle;
  (void)event_data;
#endif
  dmx_driver_t *const driver = (dmx_driver_t *)arg;
  const dmx_port_t dmx_num = driver->dmx_num;
  int task_awoken = false;

  taskENTER_CRITICAL_ISR(DMX_SPINLOCK(dmx_num));
  /* A stopped timer may still have a callback pending. It must not
   * advance TX or notify a waiter after cancellation. */
  struct dmx_timer_t *timer = &dmx_timer_context[dmx_num];
#if defined(DMX_HAS_AUTO_TX) && ESP_IDF_VERSION_MAJOR >= 5
  if (timer->auto_owned) {
    if (event_data && event_data->alarm_value == timer->auto_alarm) {
      const uint64_t epoch = timer->auto_epoch;
      if (dmx_auto_alarm_cancel(dmx_num))
        dmx_auto_alarm_locked(driver, epoch, dmx_timer_get_micros_since_boot());
      else
        dmx_auto_timer_fault_locked(driver);
    }
    taskEXIT_CRITICAL_ISR(DMX_SPINLOCK(dmx_num));
    return false;
  }
  if (event_data && event_data->alarm_value >= (UINT64_C(1) << 20)) {
    taskEXIT_CRITICAL_ISR(DMX_SPINLOCK(dmx_num));
    return false;
  }
#endif
  if (!timer->is_running) {
    taskEXIT_CRITICAL_ISR(DMX_SPINLOCK(dmx_num));
    return false;
  }
  const int64_t now = dmx_timer_get_micros_since_boot();
  if (timer->phase == DMX_TIMER_CONTROLLER_SOP) {
    if (driver->controller_start_deadline_us == 0) {
      dmx_timer_stop(dmx_num);
      taskEXIT_CRITICAL_ISR(DMX_SPINLOCK(dmx_num));
      return false;
    }
    const int64_t remaining = driver->controller_start_deadline_us - now;
    if (remaining > 0) {
      /* A pending alarm from an earlier timer phase must not expire SOP. */
      dmx_timer_set_counter(dmx_num, 0);
      dmx_timer_set_alarm(dmx_num, (uint64_t)remaining, false);
    } else {
      dmx_timer_stop(dmx_num);
      driver->controller_start_deadline_us = 0;
      xSemaphoreGiveFromISR(driver->rx_controller_start, &task_awoken);
    }
  } else if (now < timer->earliest_alarm_us) {
    /* Do not advance BREAK/MAB or wake a turnaround waiter early. Re-arm
     * only the remaining interval, without waiting or changing the phase. */
    const uint64_t remaining = (uint64_t)(timer->earliest_alarm_us - now);
    dmx_timer_set_counter(dmx_num, 0);
    dmx_timer_set_alarm(dmx_num, remaining, false);
  } else if (timer->phase == DMX_TIMER_TX_BREAK ||
             timer->phase == DMX_TIMER_TX_MAB) {
    if (timer->phase == DMX_TIMER_TX_BREAK &&
        driver->dmx.status == DMX_STATUS_SENDING &&
        driver->dmx.progress == DMX_PROGRESS_IN_BREAK) {
      dmx_uart_invert_tx(dmx_num, 0);
      driver->dmx.progress = DMX_PROGRESS_IN_MAB;
      timer->phase = DMX_TIMER_TX_MAB;

      // Reset the alarm for the end of the DMX mark-after-break
      dmx_timer_set_counter(dmx_num, 0);
      dmx_timer_set_alarm(dmx_num, driver->tx_mab_len, false);
    } else if (timer->phase == DMX_TIMER_TX_MAB &&
               driver->dmx.status == DMX_STATUS_SENDING &&
               driver->dmx.progress == DMX_PROGRESS_IN_MAB) {
      driver->dmx.progress = DMX_PROGRESS_IN_DATA;
      // Write data to the UART
      int write_len = driver->dmx.size;
      dmx_uart_write_txfifo(dmx_num, driver->dmx.data, &write_len);
      driver->dmx.head = write_len;

      // Pause MAB timer alarm
      dmx_timer_stop(dmx_num);  // TODO: is this needed?

      // Enable DMX write interrupts
      dmx_uart_enable_interrupt(dmx_num, DMX_INTR_TX_ALL);
    } else {
      dmx_timer_stop(dmx_num);
    }
  } else if (timer->phase == DMX_TIMER_TURNAROUND) {
    dmx_timer_stop(dmx_num);
    if (driver->task_waiting) {
      xTaskNotifyFromISR(driver->task_waiting, DMX_OK, eSetValueWithOverwrite,
                         &task_awoken);
    }
  } else {
    dmx_timer_stop(dmx_num);
  }
  taskEXIT_CRITICAL_ISR(DMX_SPINLOCK(dmx_num));

  return task_awoken;
}

bool dmx_timer_init(dmx_port_t dmx_num, void *isr_context, int isr_flags) {
  struct dmx_timer_t *timer = &dmx_timer_context[dmx_num];

  // Initialize hardware timer
#if ESP_IDF_VERSION_MAJOR >= 5
  (void)isr_flags;
  const gptimer_config_t timer_config = {
      .clk_src = GPTIMER_CLK_SRC_DEFAULT,
      .direction = GPTIMER_COUNT_UP,
      .resolution_hz = 1000000,  // 1MHz resolution timer
  };
  esp_err_t err = gptimer_new_timer(&timer_config, &timer->gptimer_handle);
  if (err != ESP_OK) {
    return false;
  }
  const gptimer_event_callbacks_t gptimer_cb = {.on_alarm = dmx_timer_isr};
  err = gptimer_register_event_callbacks(timer->gptimer_handle, &gptimer_cb,
                                         isr_context);
  if (err != ESP_OK) {
    return false;
  }
  err = gptimer_enable(timer->gptimer_handle);
  if (err != ESP_OK) {
    return false;
  }
#else
  timer->group = dmx_num / 2;
#ifdef CONFIG_IDF_TARGET_ESP32C3
  timer->idx = 0;  // ESP32C3 uses idx 1 for Watchdog
#else
  timer->idx = dmx_num % 2;
#endif
  const timer_config_t timer_config = {
      .divider = 80,  // (80MHz / 80) == 1MHz resolution timer
      .counter_dir = TIMER_COUNT_UP,
      .counter_en = false,
      .alarm_en = true,
      .auto_reload = true,
  };
  esp_err_t err = timer_init(timer->group, timer->idx, &timer_config);
  if (err != ESP_OK) {
    return false;
  }
  timer->initialized = true;
  err = timer_isr_callback_add(timer->group, timer->idx, dmx_timer_isr,
                               isr_context, isr_flags);
  if (err != ESP_OK) return false;  // Driver rollback deinitializes the timer.
  timer->callback_installed = true;
#endif
  timer->is_running = false;
  timer->phase = DMX_TIMER_IDLE;
  timer->counter_at_set = 0;
  timer->alarm_count = 0;
  timer->counter_set_us = 0;
  timer->earliest_alarm_us = 0;

  return true;
}

bool dmx_timer_deinit(dmx_port_t dmx_num) {
  struct dmx_timer_t *timer = &dmx_timer_context[dmx_num];

  // The UART ISR calls timer operations. Quiesce it before timer teardown.
  // Keep the UART peripheral clocked: the timer ISR may still use UART.
  if (!dmx_uart_isr_quiesce(dmx_num)) {
    return false;
  }

#if ESP_IDF_VERSION_MAJOR >= 5
  if (timer->gptimer_handle != NULL) {
    esp_err_t err = gptimer_disable(timer->gptimer_handle);
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
      return false;
    }

    err = gptimer_del_timer(timer->gptimer_handle);
    if (err != ESP_OK) {
      return false;
    }

    timer->gptimer_handle = NULL;
  }
#else
  if (timer->callback_installed) {
    if (timer_isr_callback_remove(timer->group, timer->idx) != ESP_OK) return false;
    timer->callback_installed = false;
  }
  if (timer->initialized) {
    if (timer_deinit(timer->group, timer->idx) != ESP_OK) return false;
    timer->initialized = false;
  }
#endif

  timer->is_running = false;
  timer->phase = DMX_TIMER_IDLE;
  return true;
}

void DMX_ISR_ATTR dmx_timer_stop(dmx_port_t dmx_num) {
  struct dmx_timer_t *timer = &dmx_timer_context[dmx_num];
  if (timer->is_running) {
#if ESP_IDF_VERSION_MAJOR >= 5
    gptimer_stop(timer->gptimer_handle);
    gptimer_set_raw_count(timer->gptimer_handle, 0);
#else
    timer_group_set_counter_enable_in_isr(timer->group, timer->idx, 0);
#endif
    timer->is_running = false;
  }
  timer->phase = DMX_TIMER_IDLE;
}

void DMX_ISR_ATTR dmx_timer_cancel(dmx_port_t dmx_num, dmx_timer_phase_t phase) {
  if (dmx_timer_context[dmx_num].phase == phase) dmx_timer_stop(dmx_num);
}

void DMX_ISR_ATTR dmx_timer_set_counter(dmx_port_t dmx_num, uint64_t counter) {
  struct dmx_timer_t *timer = &dmx_timer_context[dmx_num];
  timer->counter_at_set = counter;
  timer->counter_set_us = dmx_timer_get_micros_since_boot();
#if ESP_IDF_VERSION_MAJOR >= 5
  gptimer_set_raw_count(timer->gptimer_handle, counter);
#else
  timer_set_counter_value(timer->group, timer->idx, counter);
#endif
}

void DMX_ISR_ATTR dmx_timer_set_alarm(dmx_port_t dmx_num, uint64_t alarm,
                                      bool auto_reload) {
  struct dmx_timer_t *timer = &dmx_timer_context[dmx_num];
  timer->alarm_count = alarm;
  if (timer->is_running) {
    const uint64_t interval = alarm > timer->counter_at_set
        ? alarm - timer->counter_at_set : 0;
    timer->earliest_alarm_us = timer->counter_set_us + (int64_t)interval;
  }
#if ESP_IDF_VERSION_MAJOR >= 5
  const gptimer_alarm_config_t alarm_config = {
      .alarm_count = alarm,
      .reload_count = 0,
      .flags.auto_reload_on_alarm = auto_reload};
  gptimer_set_alarm_action(timer->gptimer_handle, &alarm_config);
#else
  (void)auto_reload;
  timer_group_set_alarm_value_in_isr(timer->group, timer->idx, alarm);
#endif
}

void DMX_ISR_ATTR dmx_timer_start(dmx_port_t dmx_num, dmx_timer_phase_t phase) {
  struct dmx_timer_t *timer = &dmx_timer_context[dmx_num];
  if (!timer->is_running && phase != DMX_TIMER_IDLE) {
    timer->phase = phase;
    const uint64_t interval = timer->alarm_count > timer->counter_at_set
        ? timer->alarm_count - timer->counter_at_set : 0;
    timer->counter_set_us = dmx_timer_get_micros_since_boot();
    timer->earliest_alarm_us = timer->counter_set_us + (int64_t)interval;
#if ESP_IDF_VERSION_MAJOR >= 5
    gptimer_start(timer->gptimer_handle);
#else
    timer_start(timer->group, timer->idx);
#endif
    timer->is_running = true;
  }
}

int64_t DMX_ISR_ATTR dmx_timer_get_micros_since_boot(void) {
  return esp_timer_get_time();
}
