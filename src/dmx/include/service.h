/**
 * @file dmx/include/service.h
 * @author Mitch Weisbrod (mitch@theweisbrods.com)
 * @brief This file contains the definition for the DMX driver. This file is not
 * considered part of the API and should not be included by the user.
 */
#pragma once

#include <stdint.h>

#include "dmx/include/parameter.h"
#include "dmx/include/types.h"
#include "dmx/include/driver.h"
#include "dmx/rx_pool.h"
#include "esp_check.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "rdm/responder/include/utils.h"
#include "rdm/include/uid.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Provisional TX_DONE-to-normal-response observation budget. */
#define DMX_CONTROLLER_RESPONSE_BUDGET_US 35000

/** @brief Used for argument checking at the beginning of each function.*/
/* Private responder diagnostic. Static reason strings, NULL on success. */
size_t dmx_send_num_with_reason(dmx_port_t dmx_num, size_t size,
                                const char **reason);

size_t dmx_tx_read(dmx_port_t dmx_num, size_t offset, void *destination, size_t size);

#define DMX_CHECK(a, err_code, ...) \
  ESP_RETURN_ON_FALSE(a, err_code, TAG, __VA_ARGS__)

/** @brief Logs a warning message on the terminal if the condition is not met.*/
#define DMX_ERR(...)              \
  do {                                    \
    ESP_LOGE(TAG, __VA_ARGS__); \
  } while (0);

/** @brief Logs a warning message on the terminal if the condition is not met.*/
#define DMX_WARN(...)             \
  do {                                    \
    ESP_LOGW(TAG, __VA_ARGS__); \
  } while (0);

#if defined(CONFIG_DMX_ISR_IN_IRAM)
/** @brief Place DMX ISR-related functions in IRAM when enabled via Kconfig. */
#define DMX_ISR_ATTR IRAM_ATTR
#define DMX_ISR_IN_IRAM
#else
/** @brief Empty ISR attribute when CONFIG_DMX_ISR_IN_IRAM is disabled. */
#define DMX_ISR_ATTR
#endif

/* Task-context RDM performance placement, not cache-off safety. */
#if defined(ESP_PLATFORM)
#define DMX_RDM_TASK_ATTR IRAM_ATTR
#else
#define DMX_RDM_TASK_ATTR
#endif

/** @brief Directs the DMX driver to use spinlocks in critical sections. This is
 * needed for devices which have multiple cores.*/
#define DMX_USE_SPINLOCK
#define DMX_SPINLOCK(n) (&dmx_driver[(n)]->spinlock)
typedef spinlock_t dmx_spinlock_t;
#define DMX_SPINLOCK_INIT portMUX_INITIALIZER_UNLOCKED

extern const char *TAG;  // The log tagline for the library.

enum dmx_parameter_type_t {
  DMX_PARAMETER_TYPE_NULL,
  DMX_PARAMETER_TYPE_DYNAMIC,
  DMX_PARAMETER_TYPE_NON_VOLATILE,
  DMX_PARAMETER_TYPE_STATIC,
  DMX_PARAMETER_TYPE_NON_VOLATILE_STAGED,
};

enum {
  DMX_HEAD_WAITING_FOR_BREAK = -1,  // The driver is awaiting a DMX break.

  DMX_PROGRESS_STALE = 0,  // The packet has already been received.
  DMX_PROGRESS_IN_BREAK,   // The packet is in the DMX break.
  DMX_PROGRESS_IN_MAB,     // The packet is in the DMX mark-after-break.
  DMX_PROGRESS_IN_DATA,    // Packet slot data is being sent or received.
  DMX_PROGRESS_COMPLETE,   // The packet is complete.

  DMX_STATUS_IDLE = 0,   // The DMX driver is idle.
  DMX_STATUS_RECEIVING,  // The DMX driver is receiving data.
  DMX_STATUS_SENDING,    // The DMX driver is sending data.
};

/**
 * @brief The DMX parameter type. Contains information necessary for maintaining
 * parameter information as well as RDM response information if necessary.
 */
typedef struct dmx_parameter_t {
  rdm_pid_t pid;  // The parameter ID of the parameter.
  size_t size;    // The size of the parameter in bytes.
  void *data;     // A pointer to the data pertaining to the parameter.
  uint8_t type;  // The storage type of the parameter data. Determines if the parameter is non-volatile or not.
  bool data_in_block;  // Owned payload follows this entry in the same allocation.
  const rdm_parameter_definition_t *definition;  // The RDM definition of the parameter. Is only needed for RDM responders.
  rdm_callback_t callback;  // A user callback for the parameter. Is only needed for RDM responders.
  void *context;            // Context for the user callback.
} dmx_parameter_t;

/**
 * @brief The DMX device type. Holds an array of parameters associated with the
 * device as well as a linked-list style pointer to the next DMX device.
 */
typedef struct dmx_device_t {
  dmx_device_num_t num;  // The device number.
  struct dmx_device_t *next;  // A pointer to the next device.
  size_t parameter_count;  // Number of registered parameters.
  size_t parameter_capacity;  // Allocated capacity of the parameter pointer array.
  dmx_parameter_t **parameters;  // Dynamically allocated array of parameter pointers.
} dmx_device_t;

/** @brief Selects the receive API used by a DMX port. */


/** @brief The DMX driver object used to handle reading and writing DMX data on
 * the UART port. It stores all the information needed to run and analyze DMX
 * and RDM.*/
typedef struct {
  rdm_pid_t pid;
  uint16_t devices : 15;
  uint16_t in_root : 1;  // Includes root entries without a definition.
} rdm_sub_pid_t;

typedef struct dmx_driver_t {
#ifdef DMX_HAS_AUTO_TX
  struct dmx_auto_state *automatic;
  uint64_t alarm_epoch;
#endif
  // Driver configuration
  dmx_port_t dmx_num;  // The driver's DMX port number.
  rdm_uid_t uid;       // The driver's UID.
  uint32_t tx_mab_len;  // Effective MAB for the active transmission.
  uint32_t break_len;  // Length in microseconds of the transmitted break.
  uint32_t mab_len;  // Length in microseconds of the transmitted mark-after-break.

  bool is_enabled;  // True if the DMX driver is enabled.
  bool tx_failed;  // Protected by the port spinlock.
  bool uart_isr_active;  // Protected by the port spinlock.
  bool is_controller;  // True if the DMX driver is the controller on the DMX bus.

  // Synchronization state
  /* Logical RDM controller ownership, protected by the spinlock.
   * Remains set while the general mutex is released for response waits.
   * Non-owner tasks must not transmit, modify TX data or consume RDM frames. */
  TaskHandle_t controller_owner;
  int64_t controller_tx_done_observed_us; /* Protected by port spinlock. */
  uint64_t controller_rx_sequence_min; /* Protected by port spinlock. */
  bool controller_rx_window; /* Survives task ownership and RX classification. */
  bool controller_rx_is_discovery; /* Identity of the outstanding RX window. */
  bool controller_rx_started; /* Activity persists after malformed capture reset. */
  bool controller_rx_complete; /* Current RX boundary recognized under lock. */

  /* Discovery session ownership, protected by the spinlock. */
  TaskHandle_t discovery_owner;
  SemaphoreHandle_t mux;      // The handle to the driver mutex which allows multi-threaded driver function calls.
  SemaphoreHandle_t rx_dmx_ready;  // Counting semaphore for READY DMX frames.
  dmx_rx_ready_callback_t rx_ready_callback;
  void *rx_ready_context;
  SemaphoreHandle_t rx_rdm_ready;  // Counting semaphore for READY RDM frames.
  SemaphoreHandle_t rx_mixed_ready;  // Binary wake hint for mixed RX.
  SemaphoreHandle_t rx_request_ready;  // Independent responder wake hint.
  SemaphoreHandle_t rx_controller_start;  // Binary controller activity hint.
  int64_t controller_start_observed_us;  // Protected by port spinlock.
  /* First no-BREAK byte in this owned DUB response window. Independent
   * of pool allocation and cleared at the next controller TX/TX_DONE. */
  int64_t controller_dub_start_observed_us;
  int64_t controller_start_deadline_us;  // Zero when timer not owned by start phase.
  TaskHandle_t task_waiting;  // The handle to a task that is waiting for data to be sent or received.
#ifdef DMX_USE_SPINLOCK
  dmx_spinlock_t spinlock;  // The spinlock used for critical sections.
#endif
  // RX frame pool
  dmx_rx_pool_t rx_pool;
  uint8_t rx_active_index;  // Tracks active buffer during ISR frame reception (0-2 or 0xFF sentinel)
  /* Full DMX RX completed at the protocol capacity, before the next BREAK.
   * Both fields protected by the port spinlock; no new pool buffers. */
  bool rx_dmx_at_capacity;
  uint32_t rx_dmx_trailing_overlength; /* Saturating count, once per frame. */
  int64_t rx_start_observed_us; /* Protected by port spinlock. */
  int64_t rx_request_observed_us; /* Protected by port spinlock. */
  uint64_t rx_request_sequence; /* Published request identity; zero means none. */
  /* Highest answerless broadcast sequence consumed or invalidated. Protected
   * by the recursive driver mutex; never reset by an ordinary BREAK. */
  uint64_t rx_answerless_sequence_consumed;
  dmx_rx_lease_t rx_current_rdm_lease;

  /* Pending RDM request for the legacy receive/response API.
   * Access must be serialized by the driver mutex.
   * A pending lease must be released before driver teardown.
   */
  /* Private snapshot storage; not a pool slot or registry lease. */
  uint8_t rx_pending_rdm_data[DMX_PACKET_SIZE_MAX];
  const dmx_rx_lease_t *rx_responder_snapshot;
#if CONFIG_DMX_RDM_TRACE_DEPTH > 0
  /* Pending timestamp follows the snapshot under the recursive mutex.
   * The port spinlock protects TX observations and completed records. */
  struct {
    rdm_response_trace_t records[CONFIG_DMX_RDM_TRACE_DEPTH];
    int64_t pending_us, tx_commit_us, tx_done_us;
    int64_t previous_tx_begin_us, previous_tx_end_us;
    int64_t timer_entry_us, driver_try_us, driver_taken_us;
    uint64_t snapshot_seq, published_seq;
    int64_t published_us;
  int64_t rx_try_us, rx_taken_us, ready_us, publication_us, started_us;
  int64_t timer_arm_us, timer_isr_us, timer_resume_us, gate_us;
    uint8_t deadline_gate;
    uint32_t overwritten;
    uint8_t head, count;
  } trace;
#endif
  dmx_rx_lease_t rx_pending_rdm_lease;
  TaskHandle_t rx_pending_rdm_owner;
  bool rx_pending_rdm_valid;
  uint8_t rx_staging_data[DMX_PACKET_SIZE_MAX];
  uint8_t rx_snapshot_data[DMX_PACKET_SIZE_MAX];
  size_t rx_snapshot_size;
  // Holds the most recently acquired RDM lease for safe task-context processing

  // Data buffer
  struct dmx_driver_dmx_t {
    int head;  // The index of the slot being transmitted or received.
    uint8_t data[DMX_PACKET_SIZE_MAX];  // The buffer that stores the DMX packet.
    int size;  // The expected size of the incoming/outgoing packet.
    int status;  // The status of the DMX port.
    int progress;  // The progress of the current packet.
    dmx_err_t err;  // Error associated with the most recently received frame.
    rdm_pid_t last_controller_pid;  // The PID of the last controller-generated packet.
    int64_t next_controller_break_us;  // Local TX floor, independent of RX and EOP.
    int64_t controller_eop_timestamp;  // The timestamp (in microseconds since boot) of the end-of-packet of the last controller-generated packet.
    rdm_pid_t last_responder_pid;  // The PID of the last responder-generated packet.
    bool responder_sent_last;  // True if the last packet was a responder-generated packet.
    rdm_pid_t last_request_pid;  // The PID of the last packet which targeted this device. Is only used when this device is a DMX responder.
    uint8_t last_request_pid_repeats;  // The number of times the last request targeting this device repeated its PID. Used for PIDs which can generate ACK overflow responses. Is only used when this device is a DMX responder.
    bool last_request_was_broadcast;  // True if the last request was a broadcast. Is only used when this device is a DMX controller.
  } dmx;

  // RDM driver information
  struct dmx_driver_rdm_t {
    union {
      uint8_t tn;  // The current RDM transaction number. Is incremented with every RDM request sent.
      bool boot_loader;  // The RDM responder boot-loader flag. True when when the device is incapable of normal operation until receiving a firmware upload.
    };
    /* Generic SUPPORTED_PARAMETERS continuation; protected by mux.
     * Zero next means no active transfer. Stage until TX_DONE. */
    struct {
      rdm_uid_t source;
      rdm_uid_t destination;
      uint8_t port_id;
      rdm_pid_t pid;
      rdm_sub_device_t sub_device;
      size_t next;
      size_t limit; /* Stable registry-prefix length for this transfer. */
      size_t staged_next;
      size_t staged_limit;
      /* Inclusive manufacturer range. Zero keeps per-device enumeration. */
      rdm_pid_t shared_first;
      rdm_pid_t shared_last;
      bool staged;
      rdm_sub_pid_t *sub_pids;
      size_t sub_count;
      size_t sub_capacity;
    } supported;
    struct rdm_queue_t *queue;  /* Owned by root QUEUED_MESSAGE parameter. */
  } rdm;

  // DMX sniffer configuration
  struct dmx_driver_sniffer_t {
    bool is_enabled;
    int buffer_index;
    dmx_metadata_t metadata[2];  // The metadata received by the DMX sniffer.
    int64_t last_pos_edge_ts;  // Timestamp of the last positive edge on the sniffer pin.
    int64_t last_neg_edge_ts;  // Timestamp of the last negative edge on the sniffer pin.
  } sniffer;

  // DMX device information
  struct dmx_driver_device_t {
    /* Registry, transaction state and copied parameter values use mux. */
    bool preparing_set_all;
    bool nvs_commit_active;
    uint64_t value_generation;
    uint64_t registration_generation;
    char default_language[2];
    struct dmx_driver_parameter_count_t {
      unsigned int root;  // The number of parameters supported by the root device.
      unsigned int sub_devices;  // The number of parameters supported by sub-devices.
      unsigned int staged;  // The number of non-volatile parameters waiting to be committed to non-volatile storage.
    } parameter_count;  // Parameter counts for various purposes.
    // Non-owning index of addresses 1..index_capacity, protected by mux.
    dmx_device_t **index;
    size_t index_capacity;
    dmx_device_t *tail;  // NULL when no sub-devices are registered.
    dmx_device_t root;  // The root device of the RDM driver.
  } device;
} dmx_driver_t;

#ifdef DMX_HAS_AUTO_TX
// Checked one-shot operations on the port's existing timer. A cancelled
// generation must never be reported as a new one by the backend.
bool dmx_auto_alarm_arm(dmx_port_t port, uint64_t epoch, uint32_t delay_us);
bool dmx_auto_alarm_cancel(dmx_port_t port);
void dmx_auto_alarm_locked(dmx_driver_t *driver, uint64_t epoch, int64_t now);
void dmx_auto_timer_fault_locked(dmx_driver_t *driver);
void dmx_auto_done_locked(dmx_driver_t *driver, int64_t now);
bool dmx_auto_reserve(dmx_driver_t *driver, TickType_t *prior_ticks);
void dmx_auto_resume_locked(dmx_driver_t *driver);
bool dmx_auto_granted_locked(const dmx_driver_t *driver);
#endif

static inline bool rdm_parameter_applies(
    const rdm_parameter_definition_t *def, uint8_t personality) {
  return def && (!def->personalities ||
      (def->personalities[personality / 8] & (1u << (personality % 8))));
}

/* Roll back an unpublished root registration while holding mux. */
void dmx_parameter_discard_last_root_locked(dmx_driver_t *driver, rdm_pid_t pid);

/* Catalog entries are sorted by PID. Caller owns mux. */
// Caller holds the recursive driver mutex. The list owns all devices.
static inline dmx_device_t *dmx_device_find(dmx_driver_t *driver,
                                    dmx_device_num_t device_num) {
  if (device_num > 0 && device_num <= driver->device.index_capacity) {
    return driver->device.index[device_num - 1];
  }
  dmx_device_t *device = &driver->device.root;

  while (device != NULL && device->num < device_num) {
    device = device->next;
  }

  return device != NULL && device->num == device_num ? device : NULL;
}

// Caller pins the driver and holds mux. Re-lookup after any user callback.
static inline dmx_parameter_t *dmx_entry_locked(const dmx_device_t *device,
                                                 rdm_pid_t pid) {
  if (device != NULL) {
    for (size_t i = 0; i < device->parameter_count; ++i) {
      if (device->parameters[i]->pid == pid) return device->parameters[i];
    }
  }
  return NULL;
}

static inline size_t rdm_sub_pid_lower_bound(const dmx_driver_t *driver,
                                            rdm_pid_t pid) {
  size_t lo = 0, hi = driver->rdm.supported.sub_count;
  while (lo < hi) {
    const size_t mid = lo + (hi - lo) / 2;
    if (driver->rdm.supported.sub_pids[mid].pid < pid) lo = mid + 1;
    else hi = mid;
  }
  return lo;
}

/* Responder coordinator entry; caller owns mux and an RX snapshot. */
size_t rdm_set_all_locked(dmx_port_t port, dmx_driver_t *driver,
                          const rdm_header_t *header,
                          const dmx_rx_lease_t *lease, bool answerless);

extern dmx_driver_t *dmx_driver[DMX_NUM_MAX];

// Internal teardown. Caller owns the device or holds the driver mutex.
void dmx_device_destroy_contents(dmx_device_t *device);

/* Guards pin the allocation while an API operation runs; external leases pin
 * it across API calls. Registry critical sections are always released before
 * an API waits for the driver mutex. Deletion rechecks the registry after
 * acquiring that mutex and never waits while holding the registry lock. */
typedef struct { dmx_driver_t *driver; dmx_port_t port; } dmx_driver_guard_t;
bool dmx_driver_guard_acquire(dmx_port_t port, dmx_driver_guard_t *guard);
void dmx_driver_guard_release(dmx_driver_guard_t *guard);

/* True for the installed driver, or for the task currently installing it. */
bool dmx_driver_is_accessible(dmx_port_t port);
bool dmx_driver_lease_acquired(dmx_port_t port);
void dmx_driver_lease_released(dmx_port_t port);

/* Internal RDM RX lease operations. */
bool dmx_rdm_pool_acquire(dmx_port_t port, dmx_rx_lease_t *lease,
                          TickType_t wait_ticks);
bool dmx_pool_release_lease(dmx_port_t port, dmx_rx_lease_t *lease);

/* Release an unconsumed legacy RDM request.
 * Caller must hold a driver guard and the recursive driver mutex.
 */
bool dmx_pending_rdm_release(dmx_port_t port, dmx_driver_t *driver);
/* Caller holds the port spinlock. Identity is independent of request age. */
static inline bool dmx_rdm_request_is_current_locked(
    const dmx_driver_t *driver, const dmx_rx_lease_t *lease) {
  return driver->is_enabled && lease != NULL && lease->valid &&
      lease->kind == DMX_RX_FRAME_KIND_RDM &&
      lease->metadata.sequence != 0 &&
      lease->metadata.sequence == driver->rx_request_sequence &&
      lease->metadata.completion_observed_us > 0 &&
      lease->metadata.completion_observed_us == driver->rx_request_observed_us;
}
/* Only state-changing, response-free broadcast requests bypass freshness.
 * ALL subdevices is not a broadcast UID; DUB must remain response-timed. */
static inline bool dmx_rdm_is_answerless_broadcast(const rdm_header_t *header) {
  return rdm_uid_is_broadcast(&header->dest_uid) &&
      header->pid != RDM_PID_DISC_UNIQUE_BRANCH &&
      (header->cc == RDM_CC_SET_COMMAND ||
       (header->cc == RDM_CC_DISC_COMMAND &&
        (header->pid == RDM_PID_DISC_MUTE ||
         header->pid == RDM_PID_DISC_UN_MUTE)));
}

/* Caller holds the driver mutex and has validated the header and lease.
 * A sequence is reserved monotonically for the lifetime of the RX pool.
 * The single responder consumer dispatches requests in FIFO order. */
static inline bool dmx_rdm_answerless_is_eligible(
    const dmx_driver_t *driver, const dmx_rx_lease_t *lease,
    const rdm_header_t *header) {
  return driver->is_enabled && lease != NULL && lease->valid &&
      lease->kind == DMX_RX_FRAME_KIND_RDM &&
      lease->metadata.error == DMX_OK &&
      lease->metadata.completion_observed_us > 0 &&
      lease->metadata.sequence > driver->rx_answerless_sequence_consumed &&
      dmx_rdm_is_answerless_broadcast(header) &&
      rdm_uid_is_target(&driver->uid, &header->dest_uid);
}

/* Response transmission window, using ISR observation time, not wire EOP. */
bool dmx_rdm_request_is_recent(const dmx_rx_lease_t *lease);
bool dmx_sniffer_disable_for_delete(dmx_port_t port, dmx_driver_t *driver);

/* GCC's cleanup attribute is supported by the ESP-IDF toolchains. Keeping the
 * guard in the function scope makes every early return release its pin. */
static inline void dmx_driver_guard_cleanup(dmx_driver_guard_t *guard) {
  dmx_driver_guard_release(guard);
}
#define DMX_DRIVER_GUARD_OR_RETURN(port, failure)                         \
  dmx_driver_guard_t _dmx_driver_guard                               \
      __attribute__((cleanup(dmx_driver_guard_cleanup))) = {0};       \
  if (!dmx_driver_guard_acquire((port), &_dmx_driver_guard)) return (failure)
#define DMX_DRIVER_GUARD_OR_RETURN_VOID(port)                              \
  dmx_driver_guard_t _dmx_driver_guard                                \
      __attribute__((cleanup(dmx_driver_guard_cleanup))) = {0};        \
  if (!dmx_driver_guard_acquire((port), &_dmx_driver_guard)) return

/**
 * @brief Adds an empty sub-device to the DMX driver.
 *
 * @param dmx_num The DMX port number.
 * @param device_num The sub-device number.
 * @return true on success.
 * @return false if the device already exists or allocation fails.
 */
bool dmx_device_add(dmx_port_t dmx_num, dmx_device_num_t device_num);

/**
 * @brief Removes a sub-device and releases its allocated resources.
 *
 * @param dmx_num The DMX port number.
 * @param device_num The sub-device number.
 * @return true on success.
 * @return false if the device does not exist.
 */
bool dmx_device_remove(dmx_port_t dmx_num, dmx_device_num_t device_num);

/**
 * @brief Gets a pointer to the desired device, if it exists.
 *
 * @param dmx_num The DMX port number.
 * @param device_num The sub-device number.
 * @return A pointer to the device, or NULL on failure.
 * The returned pointer remains valid until the device or driver is deleted.
 * The caller must prevent concurrent removal/deletion while using it.
 * Growing the parameter array does not invalidate this pointer.
 */
dmx_device_t *dmx_device_get(dmx_port_t dmx_num, dmx_device_num_t device_num);

/**
 * @brief Adds a parameter if the device does not already have that PID.
 * @note With a valid input type an existing PID returns true and keeps its
 * storage type, size and value. Callers that depend on a specific layout
 * must check the existing entry before writing to its data.
 *
 * @param dmx_num The DMX port number.
 * @param device_num The sub-device number.
 * @param pid The parameter ID.
 * @param type The type of the parameter, one of enum dmx_parameter_type_t.
 * @param data A pointer to the initial value of the data, or the data itself,
 * in the case of DMX_PARAMETER_TYPE_STATIC.
 * @param size The size of the data.
 * @return true on success.
 * @return false on failure.
 */
bool dmx_parameter_add(dmx_port_t dmx_num, dmx_device_num_t device_num,
                       rdm_pid_t pid, int type, void *data, size_t size);

/**
 * @brief Gets a pointer to the desired parameter, if it exists.
 *
 * @param dmx_num The DMX port number.
 * @param device_num The sub-device number.
 * @param pid The parameter ID.
 * @return A pointer to the parameter, or NULL on failure.
 * The returned pointer remains valid until the device or driver is deleted.
 * The caller must prevent concurrent removal/deletion while using it. Prefer
 * dmx_parameter_copy() for data that must outlive the call.
 * Growing the parameter pointer array does not invalidate this pointer.
 */
dmx_parameter_t *dmx_parameter_get_entry(dmx_port_t dmx_num,
                                         dmx_device_num_t device_num,
                                         rdm_pid_t pid);



#ifdef __cplusplus
}
#endif
