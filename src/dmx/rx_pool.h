#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Fixed RX frame buffers per port.
 * Task-context operations require serialization with the owning port's
 * portMUX. ISR variants require the caller to hold that same portMUX
 * using taskENTER_CRITICAL_ISR().
 * Initialization must be exclusive with all other operations.
 *
 * IMPORTANT: On ESP32 targets, the pool and all caller-provided metadata
 * accessed during ISR execution must reside in internal DRAM. This ensures
 * the data remains accessible when flash cache is disabled during ISR
 * handling. The RX pool functions are marked IRAM_ATTR; the caller must
 * ensure the pool structure and metadata parameters are in DRAM.
 */
#ifndef DMX_RX_POOL_BUFFER_COUNT
#define DMX_RX_POOL_BUFFER_COUNT 4
#endif

/* One reserved RDM slot and at least two shared slots. Index 255 is invalid. */
#if DMX_RX_POOL_BUFFER_COUNT < 3 || DMX_RX_POOL_BUFFER_COUNT > 255
#error "DMX_RX_POOL_BUFFER_COUNT must be between 3 and 255"
#endif

enum {
  DMX_RX_POOL_BUFFER_SIZE = 513,
  DMX_RX_POOL_INVALID_INDEX = 0xff,
};

typedef enum {
  DMX_RX_BUFFER_FREE = 0,
  DMX_RX_BUFFER_ACTIVE,
  DMX_RX_BUFFER_READY,
  DMX_RX_BUFFER_LEASED,
} dmx_rx_buffer_state_t;

typedef enum {
  DMX_RX_FRAME_KIND_NONE = 0,
  DMX_RX_FRAME_KIND_DMX,
  DMX_RX_FRAME_KIND_RDM,
} dmx_rx_frame_kind_t;

typedef struct {
  size_t size; /* Captured bytes, including the start code. */
  uint8_t start_code;
  int32_t error; /* Integer representation of a dmx_err_t value. */
  uint64_t sequence;
  int64_t start_observed_us; /* BREAK or first discovery data ISR; 0 unknown. */
  int64_t completion_observed_us; /* 0 when completion time is unknown. */
  uint32_t dropped_before; /* Supplied by the RX producer; preserved by pool. */
} dmx_rx_frame_metadata_t;

typedef struct {
  uint8_t data[DMX_RX_POOL_BUFFER_SIZE];
  dmx_rx_buffer_state_t state;
  dmx_rx_frame_kind_t kind;
  uint64_t generation;
  dmx_rx_frame_metadata_t metadata;
} dmx_rx_buffer_t;

typedef struct {
  uint8_t indices[DMX_RX_POOL_BUFFER_COUNT];
  uint8_t head;
  uint8_t tail;
  uint8_t count;
} dmx_rx_ready_ring_t;

typedef struct dmx_rx_pool_t {
  dmx_rx_buffer_t buffers[DMX_RX_POOL_BUFFER_COUNT];
  dmx_rx_ready_ring_t dmx_ready;
  dmx_rx_ready_ring_t rdm_ready;
  uint64_t epoch;
  uint64_t incarnation;
  uint64_t next_generation; /* Zero means generation tokens are exhausted. */
  uint64_t next_sequence; /* Sequence counter: assigned under pool's portMUX.
                            * Exhaustion (UINT64_MAX) causes reserve to fail safely. */
  uint32_t dropped_total;
  uint32_t dropped_dmx;
  uint32_t dropped_rdm;
  bool dmx_only; /* Set only during exclusive initialization, before RX. */
} dmx_rx_pool_t;

typedef struct {
  const dmx_rx_pool_t *owner;
  /* Borrowed pool memory. Valid only while this lease is actively owned and
   * before release; struct copies do not extend the buffer lifetime. Access
   * requires a valid lease and serialized release. */
  const uint8_t *data;
  dmx_rx_frame_metadata_t metadata;
  uint64_t epoch;
  uint64_t incarnation;
  uint64_t generation;
  uint8_t index;
  dmx_rx_frame_kind_t kind;
  /* Snapshot for callers; copied leases must be checked against the pool with
   * dmx_rx_pool_lease_is_valid(), since release invalidates the shared slot. */
  bool valid;
} dmx_rx_lease_t;

/* epoch is caller context and may be zero or reused. An internal incarnation
 * distinguishes pool initializations when validating leases. Initialization
 * must be exclusive with all other operations on the pool. */
/* Returns false for a NULL pool or after the global incarnation token space is
 * exhausted. On failure, the pool is left uninitialized and all operations
 * reject it. */
bool dmx_rx_pool_init(dmx_rx_pool_t *pool, uint64_t epoch);

/* RDM prefers reserved buffer 0, then falls back to the shared buffers.
 * Ordinary DMX can reserve only shared buffers by default. In DMX-only mode,
 * all slots are available to DMX and RDM reservations are ignored, not counted
 * as drops. Buffer or generation-token exhaustion increments drops;
 * generation exhaustion lasts until reinit. */
uint8_t dmx_rx_pool_reserve(dmx_rx_pool_t *pool,
                            dmx_rx_frame_kind_t kind);

/* Publish an active buffer into its type-specific ready ring. The start code
 * must agree with the kind: the three codes recognized by
 * dmx_start_code_is_rdm() require RDM; other start codes require DMX.
 * The RX producer supplies dropped_before; the pool preserves it and does not
 * calculate UART frame loss.
 *
 * If index identifies an ACTIVE buffer, every failed publish consumes it,
 * returns it to FREE and counts a drop; the caller must not abort it. Invalid
 * pool/index/state arguments do not consume a buffer. */
bool dmx_rx_pool_publish(dmx_rx_pool_t *pool, uint8_t index,
                         const dmx_rx_frame_metadata_t *metadata);

/* Abort/discard an active buffer and update the drop counters. */
bool dmx_rx_pool_abort_active(dmx_rx_pool_t *pool, uint8_t index);

/* ISR-context variants.
 * Caller must hold the owning driver's portMUX using
 * portENTER_CRITICAL_ISR() and portEXIT_CRITICAL_ISR().
 *
 * These functions must not block, allocate memory, log, or call
 * task-context-only functions.
 */
uint8_t dmx_rx_pool_reserve_isr(dmx_rx_pool_t *pool,
                                dmx_rx_frame_kind_t kind);

bool dmx_rx_pool_publish_isr(
    dmx_rx_pool_t *pool, uint8_t index,
    const dmx_rx_frame_metadata_t *metadata);

bool dmx_rx_pool_abort_active_refinement(
    dmx_rx_pool_t *pool, uint8_t index);

bool dmx_rx_pool_abort_active_refinement_isr(
    dmx_rx_pool_t *pool, uint8_t index);

bool dmx_rx_pool_abort_active_isr(dmx_rx_pool_t *pool,
                                  uint8_t index);

/* Pop the requested ring and atomically transition READY -> LEASED. A
 * non-NULL output lease is cleared on every failed call. */
bool dmx_rx_pool_acquire(dmx_rx_pool_t *pool, dmx_rx_frame_kind_t kind,
                         dmx_rx_lease_t *lease);

/* Acquire oldest READY frame from either DMX or RDM ring by sequence.
 * Caller must hold owning port's portMUX. Transitions READY -> LEASED.
 * A non-NULL output lease is cleared on every failed call. */
bool dmx_rx_pool_acquire_next(dmx_rx_pool_t *pool, dmx_rx_lease_t *lease);

/* Validate a lease against the current LEASED slot without changing either.
 * Task callers must hold the owning driver's portMUX. Copies of a lease stop
 * validating as soon as the original lease is released or the slot is reused. */
bool dmx_rx_pool_lease_is_valid(const dmx_rx_pool_t *pool,
                                const dmx_rx_lease_t *lease);

/* Validate owner, epoch, index, state, generation, kind and payload pointer;
 * on success transition LEASED -> FREE and invalidate this lease value. */
bool dmx_rx_pool_release(dmx_rx_pool_t *pool, dmx_rx_lease_t *lease);

#ifdef __cplusplus
}
#endif
