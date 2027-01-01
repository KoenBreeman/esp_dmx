#include "dmx/include/driver.h"

#include <string.h>
#include <stdlib.h>

#include "dmx/hal/include/gpio.h"
#include "dmx/hal/include/nvs.h"
#include "dmx/hal/include/timer.h"
#include "dmx/hal/include/uart.h"
#include "dmx/include/service.h"
#include "dmx/driver_lifetime_gate.h"
#include "dmx/sniffer.h"
#include "endian.h"
#include "rdm/include/types.h"
#include "rdm/responder/include/utils.h"
#include "rdm/responder/include/queue_internal.h"

#include "esp_mac.h"  // TODO: Make this hardware agnostic

#ifdef CONFIG_RDM_DEVICE_UID_MAN_ID
/** @brief This is the RDM Manufacturer ID used with this library. It may be set
 * using the Kconfig file. The default value is 0x05e0.*/
#define RDM_UID_MANUFACTURER_ID (CONFIG_RDM_DEVICE_UID_MAN_ID)
#else
/** @brief This is the RDM Manufacturer ID that was registered with ESTA for use
 * with this software. Any device that uses this ID is associated with this
 * library. Users of this library are welcome to use this manufacturer ID (as
 * long as it is used responsibly) or may choose to register their own
 * manufacturer ID.*/
#define RDM_UID_MANUFACTURER_ID (0x05e0)
#endif

#ifdef CONFIG_RDM_DEVICE_UID_DEV_ID
/** @brief This is the RDM Device ID used with this library. It may be set
 * using the Kconfig file. The default value is a function of this device's MAC
 * address.*/
#define RDM_UID_DEVICE_ID (CONFIG_RDM_DEVICE_UID_DEV_ID)
#else
/** @brief This is the RDM Device ID used with this library. The default value
 * is a function of this device's MAC address.*/
#define RDM_UID_DEVICE_ID (0xffffffff)
#endif

#ifdef CONFIG_RDM_MANUFACTURER_LABEL
/** @brief This is the default manufacturer label for the RDM responder. Its
 * value may be updated using the Kconfig file.*/
#define RDM_MANUFACTURER_LABEL CONFIG_RDM_MANUFACTURER_LABEL
#else
/** @brief This is the default manufacturer label for the RDM responder.*/
#define RDM_MANUFACTURER_LABEL "esp_dmx"
#endif

const char *TAG = "dmx";  // The log tagline for the library.

dmx_driver_t *dmx_driver[DMX_NUM_MAX] = {};  // The DMX drivers for each port.
static portMUX_TYPE registry_mux = portMUX_INITIALIZER_UNLOCKED;
static unsigned registry_guards[DMX_NUM_MAX];
static unsigned registry_leases[DMX_NUM_MAX];
static bool registry_deleting[DMX_NUM_MAX];
static bool registry_installing[DMX_NUM_MAX];
static bool registry_teardown_failed[DMX_NUM_MAX];
static TaskHandle_t registry_installer[DMX_NUM_MAX];

bool dmx_driver_guard_acquire(dmx_port_t port, dmx_driver_guard_t *guard) {
  if (port >= DMX_NUM_MAX || guard == NULL) return false;
  taskENTER_CRITICAL(&registry_mux);
  dmx_driver_t *driver = dmx_driver[port];
  bool installer_call = registry_installing[port] &&
      registry_installer[port] == xTaskGetCurrentTaskHandle();
  bool acquired = driver != NULL && !registry_deleting[port] &&
      !registry_teardown_failed[port] &&
      (!registry_installing[port] || installer_call);
  if (acquired) ++registry_guards[port];
  taskEXIT_CRITICAL(&registry_mux);
  if (!acquired) return false;
  guard->driver = driver; guard->port = port; return true;
}

void dmx_driver_guard_release(dmx_driver_guard_t *guard) {
  if (guard == NULL || guard->driver == NULL || guard->port >= DMX_NUM_MAX) return;
  taskENTER_CRITICAL(&registry_mux);
  if (registry_guards[guard->port] > 0) --registry_guards[guard->port];
  taskEXIT_CRITICAL(&registry_mux);
  guard->driver = NULL;
}

bool dmx_driver_is_accessible(dmx_port_t port) {
  if (port >= DMX_NUM_MAX) return false;

  taskENTER_CRITICAL(&registry_mux);
  bool accessible =
      dmx_driver[port] != NULL &&
      !registry_deleting[port] &&
      !registry_teardown_failed[port] &&
      (!registry_installing[port] ||
       registry_installer[port] == xTaskGetCurrentTaskHandle());
  taskEXIT_CRITICAL(&registry_mux);

  return accessible;
}

bool dmx_driver_lease_acquired(dmx_port_t port) {
  if (port >= DMX_NUM_MAX) return false;
  taskENTER_CRITICAL(&registry_mux);
  bool ok = dmx_driver[port] != NULL && !registry_deleting[port] &&
      !registry_teardown_failed[port] &&
      (!registry_installing[port] ||
        registry_installer[port] == xTaskGetCurrentTaskHandle());
  if (ok) ++registry_leases[port];
  taskEXIT_CRITICAL(&registry_mux); return ok;
}

void dmx_driver_lease_released(dmx_port_t port) {
  if (port >= DMX_NUM_MAX) return;
  taskENTER_CRITICAL(&registry_mux);
  if (registry_leases[port] > 0) --registry_leases[port];
  taskEXIT_CRITICAL(&registry_mux);
}

static void dmx_driver_delete_mark_teardown_failed(
    dmx_port_t port, bool installer_call) {
  taskENTER_CRITICAL(&registry_mux);
  registry_teardown_failed[port] = true;
  registry_deleting[port] = false;

  if (installer_call) {
    registry_installing[port] = false;
    registry_installer[port] = NULL;
  }

  taskEXIT_CRITICAL(&registry_mux);
}

static void rdm_default_identify_cb(dmx_port_t dmx_num, rdm_header_t *request,
                                    rdm_header_t *response, void *context) {
  if (request->cc == RDM_CC_SET_COMMAND &&
      request->sub_device == RDM_SUB_DEVICE_ROOT) {
    const uint8_t *identify = dmx_parameter_get_data(dmx_num, request->sub_device,
                                                RDM_PID_IDENTIFY_DEVICE);
#ifdef ARDUINO
    printf("RDM identify device is %s\n", *identify ? "on" : "off");
#else
    ESP_LOGI(TAG, "RDM identify device is %s", *identify ? "on" : "off");
#endif
  }
}

bool dmx_set_rx_ready_callback(dmx_port_t port,
                               dmx_rx_ready_callback_t callback,
                               void *context) {
  DMX_DRIVER_GUARD_OR_RETURN(port, false);
  dmx_driver_t *const driver = _dmx_driver_guard.driver;
  taskENTER_CRITICAL(DMX_SPINLOCK(port));
  /* An in-flight ISR may still use the old callback context. */
  if (driver->uart_isr_active) {
    taskEXIT_CRITICAL(DMX_SPINLOCK(port));
    return false;
  }
  driver->rx_ready_callback = callback;
  driver->rx_ready_context = callback != NULL ? context : NULL;
  taskEXIT_CRITICAL(DMX_SPINLOCK(port));
  return true;
}

bool dmx_driver_install(dmx_port_t dmx_num, const dmx_config_t *config,
                        const dmx_personality_t *personalities,
                        int personality_count) {
  DMX_CHECK(dmx_num < DMX_NUM_MAX, false, "dmx_num error");
  DMX_CHECK(config != NULL, false, "config is null");
  DMX_CHECK(personality_count >= 0 && personality_count <= 255, false,
            "personality_count error");
  DMX_CHECK(!dmx_driver_is_installed(dmx_num), false,
            "driver is already installed");
  bool uses_dmx = false;
  for (int i = 0; i < personality_count; ++i) {
    DMX_CHECK((personalities[i].footprint > 0 &&
               personalities[i].footprint < DMX_PACKET_SIZE_MAX),
              false, "footprint error");
    if (personalities[i].footprint > 0) {
      uses_dmx = true;
    }
  }

  int interrupt_flags = config->interrupt_flags;
#ifdef DMX_ISR_IN_IRAM
  // Driver ISR is in IRAM so interrupt flags must include IRAM flag
  if (!(interrupt_flags & ESP_INTR_FLAG_IRAM)) {
    interrupt_flags |= ESP_INTR_FLAG_IRAM;
    ESP_LOGI(TAG, "%s", "ESP_INTR_FLAG_IRAM flag not set, flag updated");
  }
#endif

  // Ensure the parameter count is valid
  const int required_parameter_count = uses_dmx ? 7 : 6;
  int root_param_count = config->root_device_parameter_count;
  if (root_param_count > 0 && root_param_count < required_parameter_count) {
    DMX_WARN(
        "root_device_parameter_count must be 0 or at least %i, "
        "root_device_parameter_count updated to %i",
        required_parameter_count, required_parameter_count);
    root_param_count = required_parameter_count;
  }

  // Initialize NVS
  dmx_nvs_init(dmx_num);

  // Allocate the DMX driver
  const size_t driver_size = sizeof(dmx_driver_t);
  dmx_driver_t *driver = heap_caps_malloc(
      driver_size,
      MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT
  );
  DMX_CHECK(driver != NULL, false, "DMX driver malloc error");
  /* Initialize all state before publishing the driver. */
  memset(driver, 0, driver_size);
  taskENTER_CRITICAL(&registry_mux);
  if (dmx_driver[dmx_num] != NULL ||
      registry_installing[dmx_num] ||
      registry_deleting[dmx_num] ||
      registry_teardown_failed[dmx_num]) {
    taskEXIT_CRITICAL(&registry_mux);
    heap_caps_free(driver);
    return false;
  }
  dmx_driver[dmx_num] = driver;
  registry_installing[dmx_num] = true;
  registry_installer[dmx_num] = xTaskGetCurrentTaskHandle();
  ++registry_guards[dmx_num]; /* Pin partial initialization from deletion. */
  taskEXIT_CRITICAL(&registry_mux);

  // Initialize RX frame pool
  if (!dmx_rx_pool_init(&driver->rx_pool, (uint64_t) dmx_num)) {
    taskENTER_CRITICAL(&registry_mux);
    dmx_driver[dmx_num] = NULL;
    registry_installing[dmx_num] = false;
    registry_installer[dmx_num] = NULL;
    taskEXIT_CRITICAL(&registry_mux);
    dmx_driver_guard_t failed_install = {driver, dmx_num};
    dmx_driver_guard_release(&failed_install);
    heap_caps_free(driver);
    DMX_CHECK(false, false, "RX pool init error");
  }

  /* Set the immutable RX policy before UART initialization. */
  driver->rx_pool.dmx_only = config->rx_dmx_only;
  driver->rx_answerless_sequence_consumed = 0;
  driver->rx_dmx_at_capacity = false;
  driver->rx_dmx_trailing_overlength = 0;
  driver->mux = NULL;
  driver->rx_ready_callback = NULL;
  driver->rx_ready_context = NULL;
#ifdef DMX_USE_SPINLOCK
  driver->spinlock = (dmx_spinlock_t)DMX_SPINLOCK_INIT;
#endif

  // Allocate mutex
  driver->mux = xSemaphoreCreateRecursiveMutex();
  const bool mux_allocated = driver->mux != NULL;

  // Allocate separate RX ready semaphores for DMX and RDM.
  driver->rx_dmx_ready =
      xSemaphoreCreateCounting(DMX_RX_POOL_BUFFER_COUNT, 0);
  driver->rx_rdm_ready =
      xSemaphoreCreateCounting(DMX_RX_POOL_BUFFER_COUNT, 0);

  driver->rx_mixed_ready = xSemaphoreCreateBinary();
  driver->rx_request_ready = xSemaphoreCreateBinary();
  driver->rx_controller_start = xSemaphoreCreateBinary();
  driver->controller_start_observed_us = 0;
  driver->controller_start_deadline_us = 0;

  const bool rx_dmx_ready_allocated = driver->rx_dmx_ready != NULL;
  const bool rx_rdm_ready_allocated = driver->rx_rdm_ready != NULL;

  if (!mux_allocated || !rx_dmx_ready_allocated ||
      !rx_rdm_ready_allocated || driver->rx_mixed_ready == NULL ||
      driver->rx_request_ready == NULL || driver->rx_controller_start == NULL) {
    // Cleanup on mutex allocation failure
    taskENTER_CRITICAL(&registry_mux);
    dmx_driver[dmx_num] = NULL;
    registry_installing[dmx_num] = false;
    registry_installer[dmx_num] = NULL;
    taskEXIT_CRITICAL(&registry_mux);
    dmx_driver_guard_t failed_install = {driver, dmx_num};
    dmx_driver_guard_release(&failed_install);
    if (driver->rx_dmx_ready != NULL) {
      vSemaphoreDelete(driver->rx_dmx_ready);
    }
    if (driver->rx_rdm_ready != NULL) {
      vSemaphoreDelete(driver->rx_rdm_ready);
    }
    if (driver->rx_mixed_ready != NULL) {
      vSemaphoreDelete(driver->rx_mixed_ready);
      driver->rx_mixed_ready = NULL;
    }
    if (driver->rx_request_ready != NULL) {
      vSemaphoreDelete(driver->rx_request_ready);
      driver->rx_request_ready = NULL;
    }
    if (driver->rx_controller_start != NULL) {
      vSemaphoreDelete(driver->rx_controller_start);
      driver->rx_controller_start = NULL;
    }
    if (driver->mux != NULL) {
      vSemaphoreDelete(driver->mux);
    }
    heap_caps_free(driver);
    DMX_CHECK(false, false, "DMX driver mutex/RX semaphore malloc error");
  }

  // Driver configuration
  driver->dmx_num = dmx_num;
  driver->uid.man_id = RDM_UID_MANUFACTURER_ID;
#if RDM_UID_DEVICE_ID == 0xffffffff
  // Set the device ID based on the device's MAC address
  uint8_t mac[8];
  esp_efuse_mac_get_default(mac);
  uint32_t mac_tail;
  memcpy(&mac_tail, mac + 2, sizeof(mac_tail));
  driver->uid.dev_id = bswap32(mac_tail);
#else
  // Set the device ID based on what the user set in the kconfig
  driver->uid.dev_id = RDM_UID_DEVICE_UID;
#endif
  *(uint8_t *)(&driver->uid.dev_id) += dmx_num;  // Increment last octect
  driver->break_len = RDM_BREAK_LEN_US;
  driver->mab_len = RDM_MAB_LEN_US;
  driver->tx_mab_len = RDM_MAB_LEN_US;

  // Initialize the root device.
  driver->device.index = NULL;
  driver->device.tail = NULL;
  driver->device.preparing_set_all = false;
  driver->device.nvs_commit_active = false;
  driver->device.value_generation = 0;
  memset(driver->device.default_language, 0, sizeof(driver->device.default_language));
  driver->device.index_capacity = 0;
  driver->device.root.num = RDM_SUB_DEVICE_ROOT;
  driver->device.root.next = NULL;
  driver->device.root.parameter_count = 0;
  driver->device.root.parameter_capacity = 0;
  driver->device.root.parameters = NULL;

  // Set the initial parameter capacities.
  driver->device.parameter_count.root = root_param_count;
  driver->device.parameter_count.sub_devices =
      config->sub_device_parameter_count;
  driver->device.parameter_count.staged = 0;

  // Reserve the initial root parameter capacity.
  if (root_param_count > 0) {
    driver->device.root.parameters =
        calloc(root_param_count, sizeof(*driver->device.root.parameters));

    if (driver->device.root.parameters == NULL) {
      vSemaphoreDelete(driver->rx_dmx_ready);
      vSemaphoreDelete(driver->rx_rdm_ready);
      if (driver->rx_mixed_ready != NULL) {
        vSemaphoreDelete(driver->rx_mixed_ready);
        driver->rx_mixed_ready = NULL;
      }
      if (driver->rx_request_ready != NULL) {
        vSemaphoreDelete(driver->rx_request_ready);
        driver->rx_request_ready = NULL;
      }
      if (driver->rx_controller_start != NULL) {
        vSemaphoreDelete(driver->rx_controller_start);
        driver->rx_controller_start = NULL;
      }
      vSemaphoreDelete(driver->mux);
      taskENTER_CRITICAL(&registry_mux);
      dmx_driver[dmx_num] = NULL;
      registry_installing[dmx_num] = false;
      registry_installer[dmx_num] = NULL;
      taskEXIT_CRITICAL(&registry_mux);
      dmx_driver_guard_t failed_install = {driver, dmx_num};
      dmx_driver_guard_release(&failed_install);
      heap_caps_free(driver);
      DMX_CHECK(false, false, "Root parameter array allocation error");
    }

    driver->device.root.parameter_capacity = root_param_count;
  }
  driver->is_controller = false;  // Assume false until dmx_send_num()
  driver->is_enabled = true;
  driver->uart_isr_active = false;

  // Synchronization state
  driver->task_waiting = NULL;

  // Data buffer
  driver->dmx.head = DMX_HEAD_WAITING_FOR_BREAK;
  driver->dmx.size = DMX_PACKET_SIZE_MAX;
  /* Initialize active and pending RDM receive state. */
  memset(&driver->rx_current_rdm_lease, 0,
         sizeof(driver->rx_current_rdm_lease));
  memset(&driver->rx_pending_rdm_lease, 0,
         sizeof(driver->rx_pending_rdm_lease));
  driver->rx_responder_snapshot = NULL;
#if CONFIG_DMX_RDM_TRACE_DEPTH > 0
  memset(&driver->trace, 0, sizeof(driver->trace));
#endif
  driver->rx_pending_rdm_owner = NULL;
  driver->rx_pending_rdm_valid = false;

  driver->controller_owner = NULL;
  driver->controller_rx_sequence_min = 0;
  driver->controller_tx_done_observed_us = 0;
  driver->discovery_owner = NULL;

  memset(driver->dmx.data, 0, sizeof(driver->dmx.data));
  driver->dmx.status = DMX_STATUS_IDLE;
  driver->dmx.progress = DMX_PROGRESS_STALE;
  driver->dmx.last_controller_pid = 0;
  driver->dmx.next_controller_break_us = 0;
  driver->dmx.controller_eop_timestamp = 0;
  driver->rx_start_observed_us = 0;
  driver->rx_request_observed_us = 0;
  driver->rx_request_sequence = 0;
  driver->dmx.last_responder_pid = 0;
  driver->dmx.responder_sent_last = false;
  driver->dmx.last_request_pid = 0;
  driver->dmx.last_request_pid_repeats = 0;

  // RX pool and snapshot state
  driver->rx_active_index = DMX_RX_POOL_INVALID_INDEX;
  driver->rx_snapshot_size = 0;
  memset(driver->rx_snapshot_data, 0,
         sizeof(driver->rx_snapshot_data));
  memset(driver->rx_staging_data, 0,
         sizeof(driver->rx_staging_data));
  // RDM responder configuration
  driver->rdm.tn = 0;
  driver->rdm.queue = NULL;
  memset(&driver->rdm.supported, 0, sizeof(driver->rdm.supported));

  // DMX sniffer configuration
  driver->sniffer.is_enabled = false;
  driver->sniffer.buffer_index = 0;
  // The driver->metadata field is left uninitialized
  driver->sniffer.last_pos_edge_ts = -1;
  driver->sniffer.last_neg_edge_ts = -1;

  // Add the personality numbers to the DMX personalities
  rdm_dmx_personality_description_t *personality_description =
      (void *)personalities;
  for (int i = 0; i < personality_count; ++i) {
    // Personalities are indexed beginning at 1
    personality_description[i].personality_num = i + 1;
  }


  // Initialize the UART peripheral
  if (!dmx_uart_init(dmx_num, driver, interrupt_flags)) {
    dmx_driver_delete(dmx_num);
    DMX_CHECK(false, false, "UART init error");
  }

  // Initialize the timer peripheral
  if (!dmx_timer_init(dmx_num, driver, interrupt_flags)) {
    dmx_driver_delete(dmx_num);
    DMX_CHECK(false, false, "timer init error");
  }

  // Register the default RDM parameters only after the hardware
  // peripherals are initialized. The installer task is allowed to
  // access the partially installed driver through the internal API.
  const char *default_device_label = "";
  bool rdm_registration_ok =
      rdm_register_disc_unique_branch(dmx_num, NULL, NULL) &&
      rdm_register_disc_mute(dmx_num, NULL, NULL) &&
      rdm_register_disc_un_mute(dmx_num, NULL, NULL) &&
      rdm_register_device_info(dmx_num, config->model_id,
                               config->product_category,
                               config->software_version_id, NULL, NULL) &&
      rdm_register_software_version_label(
          dmx_num, config->software_version_label, NULL, NULL) &&
      rdm_register_identify_device(
          dmx_num, rdm_default_identify_cb, NULL) &&
      (!uses_dmx ||
       rdm_register_dmx_start_address(dmx_num, NULL, NULL)) &&
      rdm_register_queued_message(dmx_num, config->queue_size_max, NULL, NULL) &&
      rdm_register_manufacturer_label(
          dmx_num, RDM_MANUFACTURER_LABEL, NULL, NULL) &&
      (!uses_dmx ||
       (rdm_register_dmx_personality(
            dmx_num, personality_count, NULL, NULL) &&
        rdm_register_dmx_personality_description(
            dmx_num, personality_description, personality_count,
            NULL, NULL))) &&
      rdm_register_device_label(
          dmx_num, default_device_label, NULL, NULL) &&
      rdm_register_supported_parameters(dmx_num, NULL, NULL) &&
      rdm_register_parameter_description(dmx_num, NULL, NULL);

  if (!rdm_registration_ok) {
    if (!dmx_driver_delete(dmx_num)) {
      DMX_ERR("%s", "Driver cleanup failed after RDM registration error");
    }
    DMX_CHECK(false, false, "Default RDM parameter registration error");
  }
  // Enable reading on the DMX port
  taskENTER_CRITICAL(DMX_SPINLOCK(dmx_num));
  xTaskNotifyStateClear(xTaskGetCurrentTaskHandle());
  dmx_uart_enable_interrupt(dmx_num, DMX_INTR_RX_ALL);
  dmx_uart_set_rts(dmx_num, 1);
  taskEXIT_CRITICAL(DMX_SPINLOCK(dmx_num));

  // The mutex is already available.
  taskENTER_CRITICAL(&registry_mux);
  registry_installing[dmx_num] = false;
  registry_installer[dmx_num] = NULL;
  taskEXIT_CRITICAL(&registry_mux);
  dmx_driver_guard_t completed_install = {driver, dmx_num};
  dmx_driver_guard_release(&completed_install);
  return true;
}

bool dmx_driver_delete(dmx_port_t dmx_num) {
  DMX_CHECK(dmx_num < DMX_NUM_MAX, false, "dmx_num error");

  /* Pending snapshots own no pool or registry lease. */

  taskENTER_CRITICAL(&registry_mux);
  dmx_driver_t *const driver = dmx_driver[dmx_num];

  bool installer_call =
      registry_installing[dmx_num] &&
      registry_installer[dmx_num] == xTaskGetCurrentTaskHandle();

  bool reserved = false;

  if (installer_call) {
    if (driver != NULL && !registry_deleting[dmx_num] &&
        !registry_teardown_failed[dmx_num] &&
        registry_guards[dmx_num] == 1 &&
        registry_leases[dmx_num] == 0) {
      registry_guards[dmx_num] = 0;
      registry_deleting[dmx_num] = true;
      reserved = true;
    }
  } else if (!registry_installing[dmx_num]) {
    reserved = dmx_driver_lifetime_delete_reserve(
        driver != NULL, &registry_deleting[dmx_num],
        registry_guards[dmx_num], registry_leases[dmx_num]);
  }

  if (!reserved) {
    taskEXIT_CRITICAL(&registry_mux);
    return false;
  }

  /* The reservation prevents another deleter from using this pointer. */
  taskEXIT_CRITICAL(&registry_mux);

  // Take the mutex without waiting. On failure, release the reservation.
  if (!xSemaphoreTakeRecursive(driver->mux, 0)) {
    if (installer_call) {
      dmx_driver_delete_mark_teardown_failed(dmx_num, true);
    } else {
      taskENTER_CRITICAL(&registry_mux);
      dmx_driver_lifetime_delete_cancel(&registry_deleting[dmx_num]);
      taskEXIT_CRITICAL(&registry_mux);
    }
    return false;
  }
  SemaphoreHandle_t mux = driver->mux;

  // Uninstall sniffer ISR
  if (!dmx_sniffer_disable_for_delete(dmx_num, driver)) {
    xSemaphoreGiveRecursive(driver->mux);
    dmx_driver_delete_mark_teardown_failed(dmx_num, installer_call);
    return false;
  }

  // Free hardware timer ISR. This also quiesces the UART ISR first.
  if (!dmx_timer_deinit(dmx_num)) {
    xSemaphoreGiveRecursive(mux);
    dmx_driver_delete_mark_teardown_failed(dmx_num, installer_call);
    return false;
  }

  // Disable UART module only after timer teardown succeeded.
  if (!dmx_uart_deinit(dmx_num)) {
    xSemaphoreGiveRecursive(mux);
    dmx_driver_delete_mark_teardown_failed(dmx_num, installer_call);
    return false;
  }

  // Release raw queue payloads before freeing the root parameter storage.
  rdm_queue_reset_locked(driver);
  driver->rdm.queue = NULL;

  dmx_device_destroy_contents(&driver->device.root);
  free(driver->device.index);
  free(driver->rdm.supported.sub_pids);

  // Free all sub-devices and their parameters.
  dmx_device_t *device = driver->device.root.next;

  while (device != NULL) {
    dmx_device_t *next_device = device->next;

    dmx_device_destroy_contents(device);
    free(device);

    device = next_device;
  }

  // Free RX ready semaphores
  vSemaphoreDelete(driver->rx_dmx_ready);
  vSemaphoreDelete(driver->rx_rdm_ready);
  if (driver->rx_mixed_ready != NULL) {
    vSemaphoreDelete(driver->rx_mixed_ready);
    driver->rx_mixed_ready = NULL;
  }
  if (driver->rx_request_ready != NULL) {
    vSemaphoreDelete(driver->rx_request_ready);
    driver->rx_request_ready = NULL;
  }
  if (driver->rx_controller_start != NULL) {
    vSemaphoreDelete(driver->rx_controller_start);
    driver->rx_controller_start = NULL;
  }

  // Free driver
  heap_caps_free(driver);
  taskENTER_CRITICAL(&registry_mux);
  dmx_driver[dmx_num] = NULL;
  registry_deleting[dmx_num] = false;
  registry_installing[dmx_num] = false;
  registry_installer[dmx_num] = NULL;
  registry_teardown_failed[dmx_num] = false;
  taskEXIT_CRITICAL(&registry_mux);

  // Free driver mutex
  xSemaphoreGiveRecursive(mux);
  vSemaphoreDelete(mux);

  return true;
}

bool dmx_driver_disable(dmx_port_t dmx_num) {
  DMX_DRIVER_GUARD_OR_RETURN(dmx_num, false);
  DMX_CHECK(dmx_num < DMX_NUM_MAX, false, "dmx_num error");
  DMX_CHECK(dmx_driver_is_installed(dmx_num), false, "driver is not installed");
  DMX_CHECK(dmx_driver_is_enabled(dmx_num), false,
            "driver is already disabled");

  dmx_driver_t *const driver = dmx_driver[dmx_num];

  /* Serialize disable with TX preparation and bus configuration. */
  if (!xSemaphoreTakeRecursive(driver->mux, 0)) {
    return false;
  }

  if (driver->device.preparing_set_all) {
    xSemaphoreGiveRecursive(driver->mux);
    return false;
  }

  // Disable receive interrupts
  bool ret = false;
  taskENTER_CRITICAL(DMX_SPINLOCK(dmx_num));
  if (driver->is_enabled &&
#ifdef DMX_HAS_AUTO_TX
      !driver->automatic &&
#endif
      !driver->uart_isr_active &&
      driver->controller_owner == NULL &&
      driver->discovery_owner == NULL &&
      driver->dmx.status != DMX_STATUS_SENDING &&
      dmx_timer_stop(dmx_num)) {
    dmx_uart_disable_interrupt(dmx_num, DMX_INTR_RX_ALL);
    dmx_uart_clear_interrupt(dmx_num, DMX_INTR_RX_ALL);

    /* A disable discards RX capture. Preserve a bounded TX guard if the
     * controller response window had not yet been retired. */
    if (driver->controller_rx_window && driver->controller_tx_done_observed_us > 0) {
      const int64_t done = driver->controller_tx_done_observed_us;
      const int64_t floor = done > INT64_MAX - DMX_CONTROLLER_RESPONSE_BUDGET_US
          ? INT64_MAX : done + DMX_CONTROLLER_RESPONSE_BUDGET_US;
      if (driver->dmx.next_controller_break_us < floor)
        driver->dmx.next_controller_break_us = floor;
    }
    driver->controller_rx_window = false;
    driver->controller_rx_is_discovery = false;
    driver->controller_rx_started = false;
    driver->controller_rx_complete = false;
    driver->controller_start_deadline_us = 0;
    driver->is_enabled = false;
    driver->rdm.supported.next = 0;
    driver->rdm.supported.staged = false;
    driver->rx_dmx_at_capacity = false;
    driver->rx_start_observed_us = 0;
    driver->rx_request_observed_us = 0;
    driver->rx_request_sequence = 0;
    driver->dmx.status = DMX_STATUS_IDLE;
    driver->dmx.progress = DMX_PROGRESS_STALE;
    driver->dmx.head = DMX_HEAD_WAITING_FOR_BREAK;

    /* Reclaim the incomplete frame; READY frames and leases stay valid. */
    if (driver->rx_active_index != DMX_RX_POOL_INVALID_INDEX) {
      dmx_rx_pool_abort_active(&driver->rx_pool, driver->rx_active_index);
      driver->rx_active_index = DMX_RX_POOL_INVALID_INDEX;
    }
    /* Do not execute pre-disable broadcasts after re-enable, even if a
     * READY frame or a caller-owned lease remains valid. */
    if (driver->rx_pool.next_sequence > 0) {
      driver->rx_answerless_sequence_consumed = driver->rx_pool.next_sequence - 1;
    }
    /* Pending private requests cannot survive a bus disable. */
    driver->rx_pending_rdm_valid = false;
    driver->rx_pending_rdm_owner = NULL;
    dmx_uart_rxfifo_reset(dmx_num);

    ret = true;
  }
  taskEXIT_CRITICAL(DMX_SPINLOCK(dmx_num));

  if (ret) rdm_queue_reset_locked(driver);
  xSemaphoreGiveRecursive(driver->mux);

  if (ret) {
    xSemaphoreGive(driver->rx_mixed_ready);
    xSemaphoreGive(driver->rx_request_ready);
  }

  return ret;
}

bool dmx_driver_enable(dmx_port_t dmx_num) {
  DMX_DRIVER_GUARD_OR_RETURN(dmx_num, false);
  DMX_CHECK(dmx_num < DMX_NUM_MAX, false, "dmx_num error");
  DMX_CHECK(dmx_driver_is_installed(dmx_num), false, "driver is not installed");
  DMX_CHECK(!dmx_driver_is_enabled(dmx_num), false,
            "driver is already enabled");

  dmx_driver_t *const driver = dmx_driver[dmx_num];

  if (!xSemaphoreTakeRecursive(driver->mux, 0)) {
    return false;
  }

  // Initialize driver flags and reenable interrupts
  taskENTER_CRITICAL(DMX_SPINLOCK(dmx_num));

  if (driver->is_enabled ||
      driver->controller_owner != NULL ||
      driver->discovery_owner != NULL ||
      driver->dmx.status == DMX_STATUS_SENDING) {
    taskEXIT_CRITICAL(DMX_SPINLOCK(dmx_num));
    xSemaphoreGiveRecursive(driver->mux);
    return false;
  }

  /* Start a new receive cycle only after a valid BREAK. */
  driver->dmx.head = DMX_HEAD_WAITING_FOR_BREAK;
  driver->dmx.status = DMX_STATUS_IDLE;
  driver->dmx.progress = DMX_PROGRESS_STALE;

  dmx_uart_rxfifo_reset(dmx_num);
  dmx_uart_txfifo_reset(dmx_num);
  dmx_uart_clear_interrupt(dmx_num, DMX_INTR_RX_ALL);

  driver->rx_start_observed_us = 0;
  driver->rx_request_observed_us = 0;
  driver->rx_request_sequence = 0;
  driver->rx_dmx_at_capacity = false;
  driver->is_enabled = true;
  dmx_uart_enable_interrupt(dmx_num, DMX_INTR_RX_ALL);
  taskEXIT_CRITICAL(DMX_SPINLOCK(dmx_num));

  xSemaphoreGiveRecursive(driver->mux);
  return true;
}

/* Configuration changes must not interrupt an active transmission
 * or a logical RDM controller transaction. */
static bool dmx_bus_config_lock(dmx_port_t dmx_num,
                                dmx_driver_t *driver) {
  if (!xSemaphoreTakeRecursive(driver->mux, 0)) {
    return false;
  }

  taskENTER_CRITICAL(DMX_SPINLOCK(dmx_num));

  const bool allowed =
#ifdef DMX_HAS_AUTO_TX
      !driver->automatic &&
#endif
      driver->controller_owner == NULL &&
      driver->discovery_owner == NULL &&
      driver->dmx.status != DMX_STATUS_SENDING;

  taskEXIT_CRITICAL(DMX_SPINLOCK(dmx_num));

  if (!allowed) {
    xSemaphoreGiveRecursive(driver->mux);
  }

  return allowed;
}

bool dmx_set_pin(dmx_port_t dmx_num, int tx_pin, int rx_pin, int rts_pin) {
  DMX_DRIVER_GUARD_OR_RETURN(dmx_num, false);
  DMX_CHECK(dmx_num < DMX_NUM_MAX, false, "dmx_num error");
  DMX_CHECK(dmx_tx_pin_is_valid(tx_pin), false, "tx_pin error");
  DMX_CHECK(dmx_rx_pin_is_valid(rx_pin), false, "rx_pin error");
  DMX_CHECK(dmx_rts_pin_is_valid(rts_pin), false, "rts_pin error");
  DMX_CHECK(dmx_driver_is_installed(dmx_num), false, "driver is not installed");

  dmx_driver_t *const driver = _dmx_driver_guard.driver;

  if (!dmx_bus_config_lock(dmx_num, driver)) {
    return false;
  }

  const bool result =
      dmx_uart_set_pin(dmx_num, tx_pin, rx_pin, rts_pin);

  xSemaphoreGiveRecursive(driver->mux);
  return result;
}

bool dmx_driver_is_installed(dmx_port_t dmx_num) {
  if (dmx_num >= DMX_NUM_MAX) return false;
  taskENTER_CRITICAL(&registry_mux);
  bool installed = dmx_driver[dmx_num] != NULL &&
      !registry_installing[dmx_num] &&
      !registry_deleting[dmx_num] &&
      !registry_teardown_failed[dmx_num];
  taskEXIT_CRITICAL(&registry_mux);
  return installed;
}

bool dmx_driver_is_enabled(dmx_port_t dmx_num) {
  DMX_DRIVER_GUARD_OR_RETURN(dmx_num, false);
  bool is_enabled;
  taskENTER_CRITICAL(DMX_SPINLOCK(dmx_num));
  is_enabled = _dmx_driver_guard.driver->is_enabled;
  taskEXIT_CRITICAL(DMX_SPINLOCK(dmx_num));

  return is_enabled;
}

uint32_t dmx_get_baud_rate(dmx_port_t dmx_num) {
  DMX_DRIVER_GUARD_OR_RETURN(dmx_num, 0);
  DMX_CHECK(dmx_num < DMX_NUM_MAX, 0, "dmx_num error");

  uint32_t baud_rate;
  taskENTER_CRITICAL(DMX_SPINLOCK(dmx_num));
  baud_rate = dmx_uart_get_baud_rate(dmx_num);
  taskEXIT_CRITICAL(DMX_SPINLOCK(dmx_num));

  return baud_rate;
}

uint32_t dmx_set_baud_rate(dmx_port_t dmx_num, uint32_t baud_rate) {
  DMX_DRIVER_GUARD_OR_RETURN(dmx_num, 0);
  DMX_CHECK(dmx_num < DMX_NUM_MAX, 0, "dmx_num error");

  // Clamp the baud rate to within DMX specification
  if (baud_rate < DMX_BAUD_RATE_MIN) {
    baud_rate = DMX_BAUD_RATE_MIN;
  } else if (baud_rate > DMX_BAUD_RATE_MAX) {
    baud_rate = DMX_BAUD_RATE_MAX;
  }

  dmx_driver_t *const driver = _dmx_driver_guard.driver;

  if (!dmx_bus_config_lock(dmx_num, driver)) {
    return 0;
  }

  taskENTER_CRITICAL(DMX_SPINLOCK(dmx_num));
  dmx_uart_set_baud_rate(dmx_num, baud_rate);
  taskEXIT_CRITICAL(DMX_SPINLOCK(dmx_num));

  xSemaphoreGiveRecursive(driver->mux);
  return baud_rate;
}

uint32_t dmx_get_break_len(dmx_port_t dmx_num) {
  DMX_DRIVER_GUARD_OR_RETURN(dmx_num, 0);
  DMX_CHECK(dmx_num < DMX_NUM_MAX, 0, "dmx_num error");
  DMX_CHECK(dmx_driver_is_installed(dmx_num), 0, "driver is not installed");

  uint32_t break_len;
  taskENTER_CRITICAL(DMX_SPINLOCK(dmx_num));
  break_len = dmx_driver[dmx_num]->break_len;
  taskEXIT_CRITICAL(DMX_SPINLOCK(dmx_num));

  return break_len;
}

uint32_t dmx_set_break_len(dmx_port_t dmx_num, uint32_t break_len) {
  DMX_DRIVER_GUARD_OR_RETURN(dmx_num, 0);
  DMX_CHECK(dmx_num < DMX_NUM_MAX, 0, "dmx_num error");
  DMX_CHECK(dmx_driver_is_installed(dmx_num), 0, "driver is not installed");

  // Clamp the break length to within DMX specification
  if (break_len < DMX_BREAK_LEN_MIN_US) {
    break_len = DMX_BREAK_LEN_MIN_US;
  } else if (break_len > DMX_BREAK_LEN_MAX_US) {
    break_len = DMX_BREAK_LEN_MAX_US;
  }

  dmx_driver_t *const driver = _dmx_driver_guard.driver;

  if (!dmx_bus_config_lock(dmx_num, driver)) {
    return 0;
  }

  taskENTER_CRITICAL(DMX_SPINLOCK(dmx_num));
  driver->break_len = break_len;
  taskEXIT_CRITICAL(DMX_SPINLOCK(dmx_num));

  xSemaphoreGiveRecursive(driver->mux);
  return break_len;
}

uint32_t dmx_get_mab_len(dmx_port_t dmx_num) {
  DMX_DRIVER_GUARD_OR_RETURN(dmx_num, 0);
  DMX_CHECK(dmx_num < DMX_NUM_MAX, 0, "dmx_num error");
  DMX_CHECK(dmx_driver_is_installed(dmx_num), 0, "driver is not installed");

  uint32_t mab_len;
  taskENTER_CRITICAL(DMX_SPINLOCK(dmx_num));
  mab_len = dmx_driver[dmx_num]->mab_len;
  taskEXIT_CRITICAL(DMX_SPINLOCK(dmx_num));

  return mab_len;
}

uint32_t dmx_set_mab_len(dmx_port_t dmx_num, uint32_t mab_len) {
  DMX_DRIVER_GUARD_OR_RETURN(dmx_num, 0);
  DMX_CHECK(dmx_num < DMX_NUM_MAX, 0, "dmx_num error");
  DMX_CHECK(dmx_driver_is_installed(dmx_num), 0, "driver is not installed");

  // Clamp the mark-after-break length to within DMX specification
  if (mab_len < DMX_MAB_LEN_MIN_US) {
    mab_len = DMX_MAB_LEN_MIN_US;
  } else if (mab_len > DMX_MAB_LEN_MAX_US) {
    mab_len = DMX_MAB_LEN_MAX_US;
  }

  dmx_driver_t *const driver = _dmx_driver_guard.driver;

  if (!dmx_bus_config_lock(dmx_num, driver)) {
    return 0;
  }

  taskENTER_CRITICAL(DMX_SPINLOCK(dmx_num));
  driver->mab_len = mab_len;
  taskEXIT_CRITICAL(DMX_SPINLOCK(dmx_num));

  xSemaphoreGiveRecursive(driver->mux);
  return mab_len;
}

const rdm_uid_t *rdm_uid_get(dmx_port_t dmx_num) {
  DMX_DRIVER_GUARD_OR_RETURN(dmx_num, NULL);
  return & _dmx_driver_guard.driver->uid;
}

bool rdm_uid_copy(dmx_port_t dmx_num, rdm_uid_t *uid) {
  DMX_DRIVER_GUARD_OR_RETURN(dmx_num, false);
  if (uid == NULL) return false;
  taskENTER_CRITICAL(DMX_SPINLOCK(dmx_num));
  *uid = _dmx_driver_guard.driver->uid;
  taskEXIT_CRITICAL(DMX_SPINLOCK(dmx_num));
  return true;
}
