#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>

#include "dmx/include/driver.h"
#include "dmx/include/service.h"
#include <freertos/semphr.h>

static int recursive_fails;
static int counting_fails;
static int free_count;
static int delete_count;
static int deleted_recursive;
static int deleted_counting;

static int recursive_token;
static int counting_token;

SemaphoreHandle_t xSemaphoreCreateRecursiveMutex(void)
{
    return recursive_fails ? NULL : &recursive_token;
}

SemaphoreHandle_t xSemaphoreCreateCounting(
    unsigned int max_count, unsigned int initial_count)
{
    (void)max_count;
    (void)initial_count;
    return counting_fails ? NULL : &counting_token;
}

void vSemaphoreDelete(SemaphoreHandle_t semaphore)
{
    ++delete_count;
    if (semaphore == &recursive_token) ++deleted_recursive;
    if (semaphore == &counting_token) ++deleted_counting;
}

BaseType_t xSemaphoreTakeRecursive(SemaphoreHandle_t semaphore, TickType_t ticks)
{
    (void)semaphore;
    (void)ticks;
    return pdTRUE;
}

BaseType_t xSemaphoreGiveRecursive(SemaphoreHandle_t semaphore)
{
    (void)semaphore;
    return pdTRUE;
}

BaseType_t xSemaphoreTake(SemaphoreHandle_t semaphore, TickType_t ticks)
{
    (void)semaphore;
    (void)ticks;
    return pdTRUE;
}

BaseType_t xSemaphoreGive(SemaphoreHandle_t semaphore)
{
    (void)semaphore;
    return pdTRUE;
}

void *heap_caps_malloc(size_t size, int caps)
{
    (void)caps;
    return malloc(size);
}

void heap_caps_free(void *ptr)
{
    ++free_count;
    free(ptr);
}

void dmx_nvs_init(dmx_port_t port) { (void)port; }

/* The identify callback is registered but never invoked by this test. */
void *dmx_parameter_get_data(
    dmx_port_t port, rdm_sub_device_t sub_device, rdm_pid_t pid)
{
    (void)port;
    (void)sub_device;
    (void)pid;
    return NULL;
}

int esp_efuse_mac_get_default(uint8_t *mac)
{
    for (size_t i = 0; i < 6; ++i) mac[i] = 0;
    return 0;
}

/* RDM registration stubs: these paths must not execute in this test. */
bool rdm_register_disc_unique_branch(dmx_port_t p, rdm_callback_t cb, void *c)
{ (void)p; (void)cb; (void)c; return true; }
bool rdm_register_disc_mute(dmx_port_t p, rdm_callback_t cb, void *c)
{ (void)p; (void)cb; (void)c; return true; }
bool rdm_register_disc_un_mute(dmx_port_t p, rdm_callback_t cb, void *c)
{ (void)p; (void)cb; (void)c; return true; }
bool rdm_register_device_info(dmx_port_t p, uint16_t m, uint16_t c,
                              uint32_t v, rdm_callback_t cb, void *ctx)
{ (void)p; (void)m; (void)c; (void)v; (void)cb; (void)ctx; return true; }
bool rdm_register_software_version_label(dmx_port_t p, const char *s,
                                         rdm_callback_t cb, void *ctx)
{ (void)p; (void)s; (void)cb; (void)ctx; return true; }
bool rdm_register_identify_device(dmx_port_t p, rdm_callback_t cb, void *ctx)
{ (void)p; (void)cb; (void)ctx; return true; }
bool rdm_register_dmx_start_address(dmx_port_t p, rdm_callback_t cb, void *ctx)
{ (void)p; (void)cb; (void)ctx; return true; }
bool rdm_register_queued_message(dmx_port_t p, uint32_t n,
                                 rdm_callback_t cb, void *ctx)
{ (void)p; (void)n; (void)cb; (void)ctx; return true; }
bool rdm_register_manufacturer_label(dmx_port_t p, char *s,
                                     rdm_callback_t cb, void *ctx)
{ (void)p; (void)s; (void)cb; (void)ctx; return true; }
bool rdm_register_dmx_personality(dmx_port_t p, uint8_t n,
                                  rdm_callback_t cb, void *ctx)
{ (void)p; (void)n; (void)cb; (void)ctx; return true; }
bool rdm_register_dmx_personality_description(
    dmx_port_t p, rdm_dmx_personality_description_t *d, uint32_t n,
    rdm_callback_t cb, void *ctx)
{ (void)p; (void)d; (void)n; (void)cb; (void)ctx; return true; }
bool rdm_register_device_label(dmx_port_t p, const char *s,
                               rdm_callback_t cb, void *ctx)
{ (void)p; (void)s; (void)cb; (void)ctx; return true; }
bool rdm_register_supported_parameters(dmx_port_t p, rdm_callback_t cb, void *ctx)
{ (void)p; (void)cb; (void)ctx; return true; }
bool rdm_register_parameter_description(dmx_port_t p, rdm_callback_t cb, void *ctx)
{ (void)p; (void)cb; (void)ctx; return true; }

bool dmx_uart_init(dmx_port_t p, void *ctx, int flags)
{ (void)p; (void)ctx; (void)flags; return true; }
bool dmx_timer_init(dmx_port_t p, void *ctx, int flags)
{ (void)p; (void)ctx; (void)flags; return true; }

bool dmx_sniffer_disable_for_delete(dmx_port_t port, dmx_driver_t *driver)
{
    (void)port;
    (void)driver;
    return true;
}

bool dmx_timer_deinit(dmx_port_t port)
{
    (void)port;
    return true;
}

bool dmx_uart_deinit(dmx_port_t port)
{
    (void)port;
    return true;
}

void dmx_uart_enable_interrupt(dmx_port_t port, int mask)
{
    (void)port;
    (void)mask;
}

void dmx_uart_set_rts(dmx_port_t port, int set)
{
    (void)port;
    (void)set;
}

static void reset_mocks(void)
{
    recursive_fails = 0;
    counting_fails = 0;
    free_count = 0;
    delete_count = 0;
    deleted_recursive = 0;
    deleted_counting = 0;
}

static void run_case(bool fail_recursive, bool fail_counting,
                     int expected_recursive_deletes,
                     int expected_counting_deletes)
{
    dmx_config_t config = {0};

    reset_mocks();
    recursive_fails = fail_recursive;
    counting_fails = fail_counting;

    assert(!dmx_driver_install(DMX_NUM_0, &config, NULL, 0));
    assert(!dmx_driver_is_installed(DMX_NUM_0));
    assert(free_count == 1);
    assert(deleted_recursive == expected_recursive_deletes);
    assert(deleted_counting == expected_counting_deletes);
    assert(delete_count ==
           expected_recursive_deletes + expected_counting_deletes);
}

int main(void)
{
    run_case(false, true, 1, 0);
    run_case(true, false, 0, 1);
    run_case(true, true, 0, 0);
    return 0;
}
