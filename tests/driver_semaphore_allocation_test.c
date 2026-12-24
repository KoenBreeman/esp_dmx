#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "dmx/include/driver.h"
#include "dmx/include/service.h"
#include <freertos/semphr.h>

enum { ALLOCATION_COUNT = 6 };
static unsigned failure_mask;
static unsigned allocated_mask;
static unsigned deleted_mask;
static unsigned allocation_attempts;
static int free_count;
static int tokens[ALLOCATION_COUNT];

static SemaphoreHandle_t allocate_semaphore(void)
{
    const unsigned index = allocation_attempts++;
    assert(index < ALLOCATION_COUNT);
    const unsigned bit = 1U << index;
    if (failure_mask & bit) return NULL;
    allocated_mask |= bit;
    return &tokens[index];
}

SemaphoreHandle_t xSemaphoreCreateRecursiveMutex(void)
{
    return allocate_semaphore();
}

SemaphoreHandle_t xSemaphoreCreateCounting(
    unsigned int max_count, unsigned int initial_count)
{
    assert(max_count == DMX_RX_POOL_BUFFER_COUNT && initial_count == 0);
    return allocate_semaphore();
}

SemaphoreHandle_t xSemaphoreCreateBinary(void)
{
    return allocate_semaphore();
}

void vSemaphoreDelete(SemaphoreHandle_t semaphore)
{
    for (unsigned i = 0; i < ALLOCATION_COUNT; ++i) {
        if (semaphore == &tokens[i]) {
            const unsigned bit = 1U << i;
            assert((allocated_mask & bit) != 0);
            assert((deleted_mask & bit) == 0);
            deleted_mask |= bit;
            return;
        }
    }
    assert(!"Unexpected semaphore handle");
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
    void *ptr = malloc(size);
    if (ptr != NULL) memset(ptr, 0xA5, size);
    return ptr;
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
    for (size_t i = 0; i < 6; ++i) mac[i] = (uint8_t)(0x10 + i);
    return 0;
}

/* Stub default registrations during successful install/delete cycles. */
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
{
    (void)p; (void)ctx; (void)flags;
#ifdef DMX_TEST_RX_INSTALL
    dmx_packet_t packet;
    uint8_t slot = 99;
    assert(dmx_receive_dmx_into(p, &slot, 1, 0, &packet, 0) == DMX_RX_FAILED);
    assert(slot == 99);
#endif
    return true;
}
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

static void run_case(unsigned mask, bool dmx_only)
{
    dmx_config_t config = {0};
    failure_mask = mask;
    allocation_attempts = allocated_mask = deleted_mask = 0;
    free_count = 0;

    config.rx_dmx_only = dmx_only;
    assert(!dmx_driver_install(DMX_NUM_0, &config, NULL, 0));
    assert(!dmx_driver_is_installed(DMX_NUM_0));
    assert(allocation_attempts == ALLOCATION_COUNT);
    assert(free_count == 1);
    assert(allocated_mask == (((1U << ALLOCATION_COUNT) - 1U) & ~mask));
    assert(deleted_mask == allocated_mask);
}

int main(void)
{
    /* Every nonempty combination of allocation failures, including each
     * individual binary semaphore failure, must clean up exactly once. */
    for (unsigned mask = 1; mask < (1U << ALLOCATION_COUNT); ++mask) {
        run_case(mask, false);
        run_case(mask, true);
    }
    /* Leave a populated index for driver_delete to destroy. */
    failure_mask = 0;
    for (unsigned cycle = 0; cycle < 3; ++cycle) {
        dmx_config_t config = {0};
        allocation_attempts = allocated_mask = deleted_mask = 0;
        free_count = 0;
        assert(dmx_driver_install(DMX_NUM_0, &config, NULL, 0));
        assert(dmx_driver[0]->uid.dev_id == 0x12131415U);
        assert(dmx_driver[0]->device.registration_generation == 0);
#ifdef DMX_HAS_AUTO_TX
        assert(dmx_driver[0]->automatic == NULL);
        assert(dmx_driver[0]->alarm_epoch == 0);
#endif
        assert(!dmx_driver[0]->device.index);
        assert(!dmx_driver[0]->device.index_capacity);
        assert(!dmx_device_get(0, 512));
        assert(!dmx_device_add(0, 512));
        assert(dmx_sub_device_set_index_capacity(0, 512));
        for (int sd = 1; sd <= 512; ++sd) assert(dmx_device_add(0, sd));
        assert(dmx_device_get(0, 512));
        uint16_t address = 512;
        assert(dmx_parameter_add(0, 512, 0x8001, DMX_PARAMETER_TYPE_DYNAMIC,
                                 &address, sizeof(address)));
        assert(dmx_parameter_add(0, 0, 0x8001, DMX_PARAMETER_TYPE_DYNAMIC,
                                 &address, sizeof(address)));
        assert(!dmx_parameter_get_entry(0, 0, 0x8001)->data_in_block);
        assert(dmx_parameter_get_entry(0, 512, 0x8001)->data_in_block);
        assert(dmx_driver_delete(DMX_NUM_0));
        assert(!dmx_driver_is_installed(DMX_NUM_0));
        assert(deleted_mask == allocated_mask && free_count == 1);
    }
    return 0;
}
