/* Private responder queue. All accesses are serialized by driver->mux.
 * The queue object is owned by the root QUEUED_MESSAGE dynamic parameter;
 * entries own only their exact raw PD allocations. */
#pragma once
#include <stdlib.h>
#include <string.h>
#include "dmx/include/service.h"
#ifdef ESP_DMX_V51_STATUS
#include "rdm/v51/native_status.h"
#endif

typedef struct {
  rdm_pid_t pid;
  rdm_sub_device_t sub_device;
  rdm_cc_t cc;             /* zero denotes the legacy PID-only entry */
  rdm_response_type_t type;
  uint8_t priority, pdl;
  uint8_t *pd;
} rdm_queue_entry_t;

typedef struct {
  rdm_pid_t pid;
  rdm_sub_device_t sub_device;
  rdm_cc_t cc;
  rdm_response_type_t type;
  uint8_t pdl;
  uint8_t pd[RDM_PD_SIZE_MAX];
} rdm_queue_reply_t;

typedef struct rdm_deferred {
  struct rdm_deferred *next;
  uint64_t token;
  rdm_queue_entry_t entry;
#ifdef ESP_DMX_V51_CONTROLS
  rdm_sub_device_t owner_sub_device; // May differ from the wire ALL address.
#endif
} rdm_deferred_t;

static inline rdm_sub_device_t rdm_deferred_owner(const rdm_deferred_t *item) {
#ifdef ESP_DMX_V51_CONTROLS
  return item->owner_sub_device;
#else
  return item->entry.sub_device;
#endif
}

typedef struct rdm_queue_t {
  const rdm_header_t *active_request;
  rdm_deferred_t *provisional, *waiting;
  uint16_t reserved;
  uint8_t timer_frame[28];
  uint16_t tail, max_size, count;
  rdm_pid_t previous;
  bool busy, staged, staged_pop, last_valid;
  rdm_queue_reply_t last, pending;
  rdm_queue_entry_t data[];
} rdm_queue_t;

static inline uint16_t rdm_queue_index(const rdm_queue_t *queue, size_t offset) {
  return (queue->tail + offset) % queue->max_size;
}
/* Stable priority order: higher values first, FIFO within equal priority.
 * Shift only when inserting, never when responding to a queue poll. */
static inline bool rdm_queue_insert(rdm_queue_t *queue, rdm_queue_entry_t entry) {
  if (queue->count + queue->reserved >= queue->max_size || queue->busy) return false;
  size_t offset = queue->count;
  while (offset > 0) {
    size_t prev = rdm_queue_index(queue, offset - 1);
    if (queue->data[prev].priority >= entry.priority) break;
    queue->data[rdm_queue_index(queue, offset)] = queue->data[prev];
    --offset;
  }
  queue->data[rdm_queue_index(queue, offset)] = entry;
  ++queue->count;
  return true;
}

static inline bool rdm_publish_locked(rdm_queue_t *q, rdm_deferred_t **link,
                               rdm_response_type_t type, const void *pd, size_t pdl) {
  rdm_deferred_t *item = *link;
  if (pdl) memcpy(item->entry.pd, pd, pdl);
  item->entry.pdl = (uint8_t)pdl;
  item->entry.type = type;
  --q->reserved;
  if (!rdm_queue_insert(q, item->entry)) {
    ++q->reserved;
    return false;
  }
  *link = item->next;
  free(item); // ready queue owns the preallocated PD
  return true;
}

/* Under driver->mux, close only unfinished requests for this device.
 * The reserved slot and PD guarantee admission even at full capacity.
 * Never remove an active handler's target or disturb a staged queue poll. */
static inline bool rdm_queue_device_removed_locked(rdm_queue_t *q,
                                                    rdm_sub_device_t sd) {
  if (!q) return true;
  if ((q->active_request && q->active_request->sub_device == sd) ||
      (q->provisional && rdm_deferred_owner(q->provisional) == sd)) return false;
  const uint8_t reason[] = {0, RDM_NR_SUB_DEVICE_OUT_OF_RANGE};
  rdm_deferred_t **link = &q->waiting;
  while (*link) {
    if (rdm_deferred_owner(*link) != sd) {
      link = &(*link)->next;
      continue;
    }
    if (q->busy || !rdm_publish_locked(q, link, RDM_RESPONSE_TYPE_NACK_REASON,
                                      reason, sizeof(reason))) return false;
  }
  return true;
}

static inline void rdm_queue_remove_head(rdm_queue_t *queue) {
  if (!queue->count) return;
  rdm_queue_entry_t *entry = &queue->data[queue->tail];
  queue->previous = entry->pid;
  free(entry->pd);
  memset(entry, 0, sizeof(*entry));
  queue->tail = rdm_queue_index(queue, 1);
  --queue->count;
}

static inline void rdm_discard_deferred(rdm_deferred_t *item) {
  free(item->entry.pd);
  free(item);
}

static inline void rdm_timer_finish_locked(rdm_queue_t *q, bool sent) {
  rdm_deferred_t *item = q->provisional;
  if (!item) return;
  q->provisional = NULL;
  if (sent) {
    item->next = q->waiting;
    q->waiting = item;
  } else {
    --q->reserved;
    rdm_discard_deferred(item);
  }
}

/* Commit only the staged response that was successfully transmitted. The
 * caller owns mux and calls this before any application callback. */
static inline void rdm_queue_finish_locked(dmx_driver_t *driver, bool sent) {
  rdm_queue_t *queue = driver->rdm.queue;
  if (!queue) return;
  if (sent && queue->staged) {
    if (queue->staged_pop) rdm_queue_remove_head(queue);
    queue->last = queue->pending;
    queue->last_valid = true;
  }
  queue->busy = queue->staged = queue->staged_pop = false;
}

/* Caller holds mux; never call inside a port spinlock. Root parameter storage
 * itself is still freed by the driver parameter teardown. */
static inline void rdm_queue_reset_locked(dmx_driver_t *driver) {
  rdm_queue_t *queue = driver->rdm.queue;
  if (!queue) return;
#ifdef ESP_DMX_V51_STATUS
  rdm_v51_status_reset_locked(driver);
#endif
  queue->active_request = NULL;
  rdm_timer_finish_locked(queue, false);
  while (queue->waiting) {
    rdm_deferred_t *item = queue->waiting;
    queue->waiting = item->next;
    rdm_discard_deferred(item);
  }
  queue->reserved = 0;
  while (queue->count) rdm_queue_remove_head(queue);
  queue->tail = queue->previous = 0;
  queue->last_valid = queue->busy = queue->staged = queue->staged_pop = false;
}
