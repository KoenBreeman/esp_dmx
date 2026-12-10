#include "include/gpio.h"

#include "dmx/hal/include/timer.h"
#include "dmx/hal/include/uart.h"
#include "dmx/include/service.h"
#include "hal/gpio_hal.h"
#if !CONFIG_FREERTOS_UNICORE
#include "esp_ipc.h"
#endif

struct dmx_gpio_t {
  int sniffer_pin;
} dmx_gpio_context[DMX_NUM_MAX] = {
    {-1},
    {-1},
#if defined(SOC_UART_HP_NUM)
#if SOC_UART_HP_NUM > 2
    {-1},
#endif
#else
#if SOC_UART_NUM > 2 && !CONFIG_IDF_TARGET_ESP32C6
    {-1},
#endif
#endif
};

static void DMX_ISR_ATTR dmx_gpio_isr(void *arg) {
  const int64_t now = dmx_timer_get_micros_since_boot();
  dmx_driver_t *const driver = (dmx_driver_t *)arg;
  const dmx_port_t dmx_num = driver->dmx_num;

  if (dmx_gpio_read(dmx_num)) {
    /* If this ISR is called on a positive edge and the current DMX frame is in
    a break and a negative edge timestamp has been recorded then a break has
    just finished. Therefore the DMX break length is able to be recorded. It can
    also be deduced that the driver is now in a DMX mark-after-break. */

    if (driver->dmx.progress == DMX_PROGRESS_IN_BREAK &&
        driver->sniffer.last_neg_edge_ts > -1) {
      taskENTER_CRITICAL_ISR(DMX_SPINLOCK(dmx_num));
      driver->sniffer.buffer_index = !driver->sniffer.buffer_index;
      driver->sniffer.metadata[driver->sniffer.buffer_index].break_len =
          now - driver->sniffer.last_neg_edge_ts;
      taskEXIT_CRITICAL_ISR(DMX_SPINLOCK(dmx_num));
      driver->dmx.progress = DMX_PROGRESS_IN_MAB;
    }
    driver->sniffer.last_pos_edge_ts = now;
  } else {
    /* If this ISR is called on a negative edge in a DMX mark-after-break then
    the DMX mark-after-break has just finished. It can be recorded. Sniffer data
    is now available to be read by the user. */

    if (driver->dmx.progress == DMX_PROGRESS_IN_MAB) {
      taskENTER_CRITICAL_ISR(DMX_SPINLOCK(dmx_num));
      driver->sniffer.metadata[driver->sniffer.buffer_index].mab_len =
          now - driver->sniffer.last_pos_edge_ts;
      taskEXIT_CRITICAL_ISR(DMX_SPINLOCK(dmx_num));
      driver->dmx.progress = DMX_PROGRESS_IN_DATA;
    }
    driver->sniffer.last_neg_edge_ts = now;
  }
}

#if !CONFIG_FREERTOS_UNICORE
// A synchronous IPC callback runs as a task on the target core. The core cannot
// run that task until an ISR already executing there has returned.
static void dmx_gpio_isr_quiescence_barrier(void *arg) { (void)arg; }
#endif

static void dmx_gpio_clear_intr_status(int pin) {
  gpio_hal_context_t gpio_hal = {.dev = GPIO_HAL_GET_HW(GPIO_PORT_0)};
  gpio_hal_clear_intr_status_bit(&gpio_hal, pin);
}

bool dmx_gpio_init(dmx_port_t dmx_num, void *isr_context, int sniffer_pin) {
  struct dmx_gpio_t *gpio = &dmx_gpio_context[dmx_num];
  if (gpio_set_intr_type(sniffer_pin, GPIO_INTR_ANYEDGE) != ESP_OK) {
    return false;
  }

  // Discard any edge latched while this pin was not owned by the sniffer.
  gpio_intr_disable(sniffer_pin);
  dmx_gpio_clear_intr_status(sniffer_pin);
  if (gpio_isr_handler_add(sniffer_pin, dmx_gpio_isr, isr_context) != ESP_OK) {
    gpio_set_intr_type(sniffer_pin, GPIO_INTR_DISABLE);
    return false;
  }
  gpio->sniffer_pin = sniffer_pin;
  return true;
}

bool dmx_gpio_deinit(dmx_port_t dmx_num) {
  struct dmx_gpio_t *gpio = &dmx_gpio_context[dmx_num];
  const int pin = gpio->sniffer_pin;
  if (pin < 0) {
    return true;
  }

  // Mask and clear this pin only; the shared GPIO ISR service and other pin
  // handlers remain installed.
  const esp_err_t disable_err = gpio_intr_disable(pin);
  const esp_err_t type_err = gpio_set_intr_type(pin, GPIO_INTR_DISABLE);
  dmx_gpio_clear_intr_status(pin);
  const esp_err_t remove_err = gpio_isr_handler_remove(pin);
  dmx_gpio_clear_intr_status(pin);
  if (disable_err != ESP_OK || type_err != ESP_OK || remove_err != ESP_OK) {
    return false;
  }

#if !CONFIG_FREERTOS_UNICORE
  // gpio_isr_handler_remove() does not drain a callback already dispatched on
  // the other core. The current task cannot execute concurrently with an ISR
  // on its own core. After the pin is masked/cleared and removed, this blocking
  // IPC callback fences any already-running callback on the remote core.
  const uint32_t other_core = xPortGetCoreID() == 0 ? 1 : 0;
  if (esp_ipc_call_blocking(other_core, dmx_gpio_isr_quiescence_barrier, NULL) !=
      ESP_OK) {
    return false;
  }
#endif

  gpio->sniffer_pin = -1;
  return true;
}

int DMX_ISR_ATTR dmx_gpio_read(dmx_port_t dmx_num) {
  struct dmx_gpio_t *gpio = &dmx_gpio_context[dmx_num];
  return gpio_ll_get_level(GPIO_LL_GET_HW(GPIO_PORT_0), gpio->sniffer_pin);
}
