/* Exercise production registration/afmelding without pretending that host
 * mocks reproduce multicore ISR scheduling. */
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "esp_idf_version.h"
#include "dmx/include/service.h"
static dmx_driver_t driver;
static int context_a, context_b;
static void callback_a(dmx_port_t port, void *ctx, BaseType_t *awoken) { (void)port; (void)ctx; (void)awoken; }
static void callback_b(dmx_port_t port, void *ctx, BaseType_t *awoken) { (void)port; (void)ctx; (void)awoken; }
int main(void) {
  assert(!dmx_set_rx_ready_callback(0, callback_a, &context_a));
  memset(&driver, 0, sizeof(driver));
  dmx_driver[0] = &driver;
  assert(dmx_set_rx_ready_callback(0, callback_a, &context_a));
  assert(driver.rx_ready_callback == callback_a && driver.rx_ready_context == &context_a);
  driver.uart_isr_active = true;
  assert(!dmx_set_rx_ready_callback(0, NULL, NULL));
  assert(!dmx_set_rx_ready_callback(0, callback_b, &context_b));
  assert(driver.rx_ready_callback == callback_a && driver.rx_ready_context == &context_a);
  driver.uart_isr_active = false;
  assert(dmx_set_rx_ready_callback(0, callback_b, &context_b));
  assert(driver.rx_ready_callback == callback_b && driver.rx_ready_context == &context_b);
  assert(dmx_set_rx_ready_callback(0, NULL, &context_b));
  assert(!driver.rx_ready_callback && !driver.rx_ready_context);
  dmx_driver[0] = NULL;
  assert(!dmx_set_rx_ready_callback(0, callback_a, &context_a));
  puts("PASS: callback context retained during in-flight ISR; unregister after ISR");
  return 0;
}
