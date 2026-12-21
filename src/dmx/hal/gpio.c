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
  bool isr_handler_registered;
} dmx_gpio_context[DMX_NUM_MAX] = {
    {-1, false},
    {-1, false},
#if defined(SOC_UART_HP_NUM)
#if SOC_UART_HP_NUM > 2
    {-1, false},
#endif
#else
#if SOC_UART_NUM > 2 && !CONFIG_IDF_TARGET_ESP32C6
    {-1, false},
#endif
#endif
#if defined(SOC_UART_LP_NUM) && SOC_UART_LP_NUM > 0
    {-1, false},
#endif
};

static void DMX_ISR_ATTR dmx_gpio_isr(void *arg) {
  const int64_t now = dmx_timer_get_micros_since_boot();
  dmx_driver_t *const driver = (dmx_driver_t *)arg;
  const dmx_port_t dmx_num = driver->dmx_num;

  const bool rising = dmx_gpio_read(dmx_num);
  taskENTER_CRITICAL_ISR(DMX_SPINLOCK(dmx_num));
  // Sniffer edges may be delivered on another core. TX owns progress from
  // the moment the send path commits under this same lock.
  const bool receiving = driver->dmx.status != DMX_STATUS_SENDING;
  if (rising) {
    /* If this ISR is called on a positive edge and the current DMX frame is in
    a break and a negative edge timestamp has been recorded then a break has
    just finished. Therefore the DMX break length is able to be recorded. It can
    also be deduced that the driver is now in a DMX mark-after-break. */

    if (receiving && driver->dmx.progress == DMX_PROGRESS_IN_BREAK &&
        driver->sniffer.last_neg_edge_ts > -1) {
      driver->sniffer.buffer_index = !driver->sniffer.buffer_index;
      driver->sniffer.metadata[driver->sniffer.buffer_index].break_len =
          now - driver->sniffer.last_neg_edge_ts;
      driver->dmx.progress = DMX_PROGRESS_IN_MAB;
    }
    driver->sniffer.last_pos_edge_ts = now;
  } else {
    /* If this ISR is called on a negative edge in a DMX mark-after-break then
    the DMX mark-after-break has just finished. It can be recorded. Sniffer data
    is now available to be read by the user. */

    if (receiving && driver->dmx.progress == DMX_PROGRESS_IN_MAB) {
      driver->sniffer.metadata[driver->sniffer.buffer_index].mab_len =
          now - driver->sniffer.last_pos_edge_ts;
      driver->dmx.progress = DMX_PROGRESS_IN_DATA;
    }
    driver->sniffer.last_neg_edge_ts = now;
  }
  taskEXIT_CRITICAL_ISR(DMX_SPINLOCK(dmx_num));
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
  gpio->isr_handler_registered = true;
  return true;
}

bool dmx_gpio_deinit(dmx_port_t dmx_num) {
  struct dmx_gpio_t *gpio = &dmx_gpio_context[dmx_num];
  const int pin = gpio->sniffer_pin;

  if (pin < 0) {
    return true;
  }

  // Mask and disable this pin before removing its handler.
  if (gpio_intr_disable(pin) != ESP_OK) {
    return false;
  }

  if (gpio_set_intr_type(pin, GPIO_INTR_DISABLE) != ESP_OK) {
    return false;
  }

  dmx_gpio_clear_intr_status(pin);

  // Remember successful removal so a retry does not remove it twice.
  if (gpio->isr_handler_registered) {
    if (gpio_isr_handler_remove(pin) != ESP_OK) {
      return false;
    }
    gpio->isr_handler_registered = false;
  }

  dmx_gpio_clear_intr_status(pin);

#if !CONFIG_FREERTOS_UNICORE
  // Fence any callback already running on the remote core.
  const uint32_t other_core = xPortGetCoreID() == 0 ? 1 : 0;
  if (esp_ipc_call_blocking(
          other_core, dmx_gpio_isr_quiescence_barrier, NULL) != ESP_OK) {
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
