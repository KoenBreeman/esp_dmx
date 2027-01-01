
#include "dmx/rx_pool.h"

#include "rx_pool_lock.h"

#include <string.h>

#if defined(ESP_PLATFORM) || defined(ARDUINO_ARCH_ESP32)
#include "esp_attr.h"

#if !defined(IRAM_ATTR)
#error "IRAM_ATTR must be defined by esp_attr.h in esp_dmx RX pool ISR functions"
#endif

#define DMX_RX_ISR_ATTR IRAM_ATTR

#else
#define DMX_RX_ISR_ATTR
#endif

static dmx_rx_pool_lock_t incarnation_lock = DMX_RX_POOL_LOCK_INITIALIZER;

#if (defined(DMX_RX_POOL_TEST_FIRST_INCARNATION) || \
     defined(DMX_RX_POOL_TEST_FIRST_GENERATION)) && \
    !defined(DMX_RX_POOL_HOST_TEST)
#error "RX pool test counters are only available to host tests"
#endif

#if defined(DMX_RX_POOL_TEST_FIRST_INCARNATION)
static uint64_t next_incarnation = DMX_RX_POOL_TEST_FIRST_INCARNATION;
#else
static uint64_t next_incarnation = 1;
#endif

static bool incarnation_exhausted = false;

static bool allocate_incarnation(uint64_t *incarnation) {
  dmx_rx_pool_lock(&incarnation_lock);

  bool allocated = !incarnation_exhausted;

  if (allocated) {
    *incarnation = next_incarnation;

    if (next_incarnation == UINT64_MAX) {
      incarnation_exhausted = true;
    } else {
      ++next_incarnation;
    }
  }

  dmx_rx_pool_unlock(&incarnation_lock);
  return allocated;
}

static DMX_RX_ISR_ATTR bool pool_is_initialized(
    const dmx_rx_pool_t *pool) {
  return pool != NULL && pool->incarnation != 0;
}

static DMX_RX_ISR_ATTR bool kind_is_valid(
    dmx_rx_frame_kind_t kind) {
  return kind == DMX_RX_FRAME_KIND_DMX ||
         kind == DMX_RX_FRAME_KIND_RDM;
}

static DMX_RX_ISR_ATTR bool start_code_is_rdm(uint8_t start_code) {
  /* Keep these values aligned with dmx_start_code_is_rdm() in types.h. */
  return start_code == 0xccu ||
         start_code == 0xfeu ||
         start_code == 0xaau;
}

static void free_buffer(dmx_rx_buffer_t *buffer) {
  buffer->state = DMX_RX_BUFFER_FREE;
  buffer->kind = DMX_RX_FRAME_KIND_NONE;
  memset(&buffer->metadata, 0, sizeof(buffer->metadata));
}

/* ISR-safe variant: no memset or library calls. */
static DMX_RX_ISR_ATTR void free_buffer_isr(
    dmx_rx_buffer_t *buffer) {
  buffer->state = DMX_RX_BUFFER_FREE;
  buffer->kind = DMX_RX_FRAME_KIND_NONE;
}

static DMX_RX_ISR_ATTR void count_drop(
    dmx_rx_pool_t *pool, dmx_rx_frame_kind_t kind) {
  ++pool->dropped_total;

  if (kind == DMX_RX_FRAME_KIND_RDM) {
    ++pool->dropped_rdm;
  }

  if (kind == DMX_RX_FRAME_KIND_DMX) {
    ++pool->dropped_dmx;
  }
}

static DMX_RX_ISR_ATTR bool ring_push(
    dmx_rx_ready_ring_t *ring, uint8_t index) {
  if (ring->count >= DMX_RX_POOL_BUFFER_COUNT) {
    return false;
  }

  ring->indices[ring->tail] = index;
  ring->tail =
      (uint8_t)((ring->tail + 1u) % DMX_RX_POOL_BUFFER_COUNT);
  ++ring->count;

  return true;
}

static bool ring_pop(dmx_rx_ready_ring_t *ring, uint8_t *index) {
  if (ring->count == 0) {
    return false;
  }

  *index = ring->indices[ring->head];
  ring->head =
      (uint8_t)((ring->head + 1u) % DMX_RX_POOL_BUFFER_COUNT);
  --ring->count;

  return true;
}

bool dmx_rx_pool_init(dmx_rx_pool_t *pool, uint64_t epoch) {
  if (pool == NULL) {
    return false;
  }

  memset(pool, 0, sizeof(*pool));

  if (!allocate_incarnation(&pool->incarnation)) {
    return false;
  }

  pool->epoch = epoch;

#if defined(DMX_RX_POOL_TEST_FIRST_GENERATION)
  pool->next_generation = DMX_RX_POOL_TEST_FIRST_GENERATION;
#else
  pool->next_generation = 1;
#endif

  pool->next_sequence = 1;
  return true;
}

static DMX_RX_ISR_ATTR bool reserve_index(
    dmx_rx_pool_t *pool, uint8_t index,
    dmx_rx_frame_kind_t kind) {
  dmx_rx_buffer_t *buffer = &pool->buffers[index];

  if (buffer->state != DMX_RX_BUFFER_FREE ||
      pool->next_generation == 0) {
    return false;
  }

  /* Sequence counter exhaustion: fail safely without blocking. */
  if (pool->next_sequence == UINT64_MAX) {
    return false;
  }

  buffer->state = DMX_RX_BUFFER_ACTIVE;
  buffer->kind = kind;
  buffer->generation = pool->next_generation;

  if (pool->next_generation == UINT64_MAX) {
    pool->next_generation = 0;
  } else {
    ++pool->next_generation;
  }

  buffer->metadata.sequence = pool->next_sequence++;

  return true;
}

uint8_t dmx_rx_pool_reserve(
    dmx_rx_pool_t *pool, dmx_rx_frame_kind_t kind) {
  if (!pool_is_initialized(pool) || !kind_is_valid(kind)) {
    return DMX_RX_POOL_INVALID_INDEX;
  }

  if (pool->dmx_only && kind == DMX_RX_FRAME_KIND_RDM) {
    return DMX_RX_POOL_INVALID_INDEX;
  }

  if ((kind == DMX_RX_FRAME_KIND_RDM || pool->dmx_only) &&
      reserve_index(pool, 0, kind)) {
    return 0;
  }

  for (uint8_t index = 1;
       index < DMX_RX_POOL_BUFFER_COUNT;
       ++index) {
    if (reserve_index(pool, index, kind)) {
      return index;
    }
  }

  count_drop(pool, kind);
  return DMX_RX_POOL_INVALID_INDEX;
}

/* ISR-context variant.
 * Caller must hold the owning driver's portMUX.
 */
DMX_RX_ISR_ATTR uint8_t dmx_rx_pool_reserve_isr(
    dmx_rx_pool_t *pool, dmx_rx_frame_kind_t kind) {
  if (!pool_is_initialized(pool) || !kind_is_valid(kind)) {
    return DMX_RX_POOL_INVALID_INDEX;
  }

  if (pool->dmx_only && kind == DMX_RX_FRAME_KIND_RDM) {
    return DMX_RX_POOL_INVALID_INDEX;
  }

  if ((kind == DMX_RX_FRAME_KIND_RDM || pool->dmx_only) &&
      reserve_index(pool, 0, kind)) {
    return 0;
  }

  for (uint8_t index = 1;
       index < DMX_RX_POOL_BUFFER_COUNT;
       ++index) {
    if (reserve_index(pool, index, kind)) {
      return index;
    }
  }

  count_drop(pool, kind);
  return DMX_RX_POOL_INVALID_INDEX;
}

bool dmx_rx_pool_publish(
    dmx_rx_pool_t *pool, uint8_t index,
    const dmx_rx_frame_metadata_t *metadata) {
  if (!pool_is_initialized(pool) ||
      index >= DMX_RX_POOL_BUFFER_COUNT) {
    return false;
  }

  dmx_rx_buffer_t *buffer = &pool->buffers[index];

  if (buffer->state != DMX_RX_BUFFER_ACTIVE) {
    return false;
  }

  dmx_rx_frame_kind_t kind = buffer->kind;

  if (!kind_is_valid(kind)) {
    ++pool->dropped_total;
    free_buffer(buffer);
    return false;
  }

  if (metadata == NULL ||
      metadata->size == 0 ||
      metadata->size > DMX_RX_POOL_BUFFER_SIZE ||
      (kind == DMX_RX_FRAME_KIND_RDM) !=
          start_code_is_rdm(metadata->start_code)) {
    count_drop(pool, kind);
    free_buffer(buffer);
    return false;
  }

  dmx_rx_ready_ring_t *ring =
      kind == DMX_RX_FRAME_KIND_RDM
          ? &pool->rdm_ready
          : &pool->dmx_ready;

  if (!ring_push(ring, index)) {
    count_drop(pool, kind);
    free_buffer(buffer);
    return false;
  }

  uint64_t generation = buffer->generation;
  uint64_t sequence = buffer->metadata.sequence;

  buffer->metadata = *metadata;
  buffer->metadata.sequence = sequence;
  buffer->generation = generation;
  buffer->state = DMX_RX_BUFFER_READY;

  return true;
}

/* ISR-context variant.
 * Caller must hold the owning driver's portMUX.
 */
DMX_RX_ISR_ATTR bool dmx_rx_pool_publish_isr(
    dmx_rx_pool_t *pool, uint8_t index,
    const dmx_rx_frame_metadata_t *metadata) {
  if (!pool_is_initialized(pool) ||
      index >= DMX_RX_POOL_BUFFER_COUNT) {
    return false;
  }

  dmx_rx_buffer_t *buffer = &pool->buffers[index];

  if (buffer->state != DMX_RX_BUFFER_ACTIVE) {
    return false;
  }

  dmx_rx_frame_kind_t kind = buffer->kind;

  if (!kind_is_valid(kind)) {
    ++pool->dropped_total;
    free_buffer_isr(buffer);
    return false;
  }

  if (metadata == NULL ||
      metadata->size == 0 ||
      metadata->size > DMX_RX_POOL_BUFFER_SIZE ||
      (kind == DMX_RX_FRAME_KIND_RDM) !=
          start_code_is_rdm(metadata->start_code)) {
    count_drop(pool, kind);
    free_buffer_isr(buffer);
    return false;
  }

  dmx_rx_ready_ring_t *ring =
      kind == DMX_RX_FRAME_KIND_RDM
          ? &pool->rdm_ready
          : &pool->dmx_ready;

  if (!ring_push(ring, index)) {
    count_drop(pool, kind);
    free_buffer_isr(buffer);
    return false;
  }

  /* Explicit field assignments avoid a structure-copy helper. */
  buffer->metadata.size = metadata->size;
  buffer->metadata.start_code = metadata->start_code;
  buffer->metadata.error = metadata->error;
  buffer->metadata.start_observed_us = metadata->start_observed_us;
  buffer->metadata.completion_observed_us = metadata->completion_observed_us;
  buffer->metadata.dropped_before = metadata->dropped_before;

  buffer->state = DMX_RX_BUFFER_READY;

  return true;
}

bool dmx_rx_pool_abort_active(
    dmx_rx_pool_t *pool, uint8_t index) {
  if (!pool_is_initialized(pool) ||
      index >= DMX_RX_POOL_BUFFER_COUNT) {
    return false;
  }

  dmx_rx_buffer_t *buffer = &pool->buffers[index];

  if (buffer->state != DMX_RX_BUFFER_ACTIVE ||
      !kind_is_valid(buffer->kind)) {
    return false;
  }

  count_drop(pool, buffer->kind);
  free_buffer(buffer);

  return true;
}

bool dmx_rx_pool_abort_active_refinement(dmx_rx_pool_t *pool, uint8_t index)
{
    if (!pool_is_initialized(pool) || index >= DMX_RX_POOL_BUFFER_COUNT) {
        return false;
    }

    dmx_rx_buffer_t *buffer = &pool->buffers[index];

    if (buffer->state != DMX_RX_BUFFER_ACTIVE) {
        return false;
    }

    free_buffer(buffer);
    return true;
}

/* ISR-context variant.
 * Caller must hold the owning driver's portMUX.
 */
DMX_RX_ISR_ATTR bool dmx_rx_pool_abort_active_isr(
    dmx_rx_pool_t *pool, uint8_t index) {
  if (!pool_is_initialized(pool) ||
      index >= DMX_RX_POOL_BUFFER_COUNT) {
    return false;
  }

  dmx_rx_buffer_t *buffer = &pool->buffers[index];

  if (buffer->state != DMX_RX_BUFFER_ACTIVE ||
      !kind_is_valid(buffer->kind)) {
    return false;
  }

  count_drop(pool, buffer->kind);
  free_buffer_isr(buffer);

  return true;
}

DMX_RX_ISR_ATTR bool dmx_rx_pool_abort_active_refinement_isr(
    dmx_rx_pool_t *pool, uint8_t index)
{
    if (!pool_is_initialized(pool) || index >= DMX_RX_POOL_BUFFER_COUNT) {
        return false;
    }

    dmx_rx_buffer_t *buffer = &pool->buffers[index];

    if (buffer->state != DMX_RX_BUFFER_ACTIVE) {
        return false;
    }

    free_buffer_isr(buffer);
    return true;
}

bool dmx_rx_pool_acquire(
    dmx_rx_pool_t *pool, dmx_rx_frame_kind_t kind,
    dmx_rx_lease_t *lease) {
  if (lease == NULL) {
    return false;
  }

  memset(lease, 0, sizeof(*lease));

  if (!pool_is_initialized(pool) || !kind_is_valid(kind)) {
    return false;
  }

  dmx_rx_ready_ring_t *ring =
      kind == DMX_RX_FRAME_KIND_RDM
          ? &pool->rdm_ready
          : &pool->dmx_ready;

  uint8_t index;

  while (ring_pop(ring, &index)) {
    if (index >= DMX_RX_POOL_BUFFER_COUNT) {
      continue;
    }

    dmx_rx_buffer_t *buffer = &pool->buffers[index];

    if (buffer->state != DMX_RX_BUFFER_READY ||
        buffer->kind != kind) {
      continue;
    }

    buffer->state = DMX_RX_BUFFER_LEASED;

    lease->owner = pool;
    lease->data = buffer->data;
    lease->metadata = buffer->metadata;
    lease->epoch = pool->epoch;
    lease->incarnation = pool->incarnation;
    lease->generation = buffer->generation;
    lease->index = index;
    lease->kind = kind;
    lease->valid = true;

    return true;
  }

  return false;
}

bool dmx_rx_pool_acquire_next(dmx_rx_pool_t *pool,
                               dmx_rx_lease_t *lease) {
  if (lease == NULL) {
    return false;
  }

  memset(lease, 0, sizeof(*lease));

  if (!pool_is_initialized(pool)) {
    return false;
  }

  /* Loop: peek both rings, compare sequences, pop oldest, revalidate */
  while (true) {
    uint8_t dmx_index = DMX_RX_POOL_INVALID_INDEX;
    uint8_t rdm_index = DMX_RX_POOL_INVALID_INDEX;
    uint64_t dmx_seq = UINT64_MAX;
    uint64_t rdm_seq = UINT64_MAX;

    /* Step 1: Peek both ring heads (non-destructive) */
    if (pool->dmx_ready.count > 0) {
      dmx_index = pool->dmx_ready.indices[pool->dmx_ready.head];
    }

    if (pool->rdm_ready.count > 0) {
      rdm_index = pool->rdm_ready.indices[pool->rdm_ready.head];
    }

    /* Step 2: Validate indices and extract sequences */
    if (dmx_index < DMX_RX_POOL_BUFFER_COUNT) {
      dmx_rx_buffer_t *buf = &pool->buffers[dmx_index];
      if (buf->state == DMX_RX_BUFFER_READY &&
          buf->kind == DMX_RX_FRAME_KIND_DMX) {
        dmx_seq = buf->metadata.sequence;
      }
    }

    if (rdm_index < DMX_RX_POOL_BUFFER_COUNT) {
      dmx_rx_buffer_t *buf = &pool->buffers[rdm_index];
      if (buf->state == DMX_RX_BUFFER_READY &&
          buf->kind == DMX_RX_FRAME_KIND_RDM) {
        rdm_seq = buf->metadata.sequence;
      }
    }

    /* Step 3: Select oldest by sequence */
    dmx_rx_frame_kind_t selected_kind;
    dmx_rx_ready_ring_t *selected_ring;

    if (dmx_seq < rdm_seq) {
      selected_kind = DMX_RX_FRAME_KIND_DMX;
      selected_ring = &pool->dmx_ready;
    } else if (rdm_seq < dmx_seq) {
      selected_kind = DMX_RX_FRAME_KIND_RDM;
      selected_ring = &pool->rdm_ready;
    } else {
      /* Both empty or invalid */
      return false;
    }

    /* Step 4: Pop destructively */
    uint8_t popped_index;
    if (!ring_pop(selected_ring, &popped_index)) {
      /* Ring pop failed; should not happen, but bail */
      return false;
    }

    /* Step 5: Revalidate after pop (corruption check) */
    if (popped_index >= DMX_RX_POOL_BUFFER_COUNT) {
      /* Invalid index after pop; treat as corruption, skip and retry */
      count_drop(pool, selected_kind);
      continue;
    }

    dmx_rx_buffer_t *buffer = &pool->buffers[popped_index];

    if (buffer->state != DMX_RX_BUFFER_READY ||
        buffer->kind != selected_kind) {
      /* Corruption: state or kind mismatch; skip and retry */
      count_drop(pool, selected_kind);
      continue;
    }

    /* Step 6: Transition READY -> LEASED */
    buffer->state = DMX_RX_BUFFER_LEASED;

    /* Step 7: Populate lease */
    lease->owner = pool;
    lease->data = buffer->data;
    lease->metadata = buffer->metadata;
    lease->epoch = pool->epoch;
    lease->incarnation = pool->incarnation;
    lease->generation = buffer->generation;
    lease->index = popped_index;
    lease->kind = selected_kind;
    lease->valid = true;

    return true;
  }

  return false;
}

bool dmx_rx_pool_lease_is_valid(const dmx_rx_pool_t *pool,
                                const dmx_rx_lease_t *lease) {
  if (!pool_is_initialized(pool) || lease == NULL || !lease->valid ||
      lease->owner != pool || lease->epoch != pool->epoch ||
      lease->incarnation != pool->incarnation ||
      lease->index >= DMX_RX_POOL_BUFFER_COUNT ||
      !kind_is_valid(lease->kind)) {
    return false;
  }

  const dmx_rx_buffer_t *buffer = &pool->buffers[lease->index];
  return buffer->state == DMX_RX_BUFFER_LEASED &&
      buffer->kind == lease->kind &&
      buffer->generation == lease->generation &&
      lease->data == buffer->data;
}

bool dmx_rx_pool_release(
    dmx_rx_pool_t *pool, dmx_rx_lease_t *lease) {
  if (!dmx_rx_pool_lease_is_valid(pool, lease)) return false;

  dmx_rx_buffer_t *buffer = &pool->buffers[lease->index];

  free_buffer(buffer);

  lease->valid = false;
  lease->data = NULL;
  lease->owner = NULL;

  return true;
}
