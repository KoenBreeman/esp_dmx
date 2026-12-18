/* Private responder queue. All accesses are serialized by driver->mux.
 * The queue object is owned by the root QUEUED_MESSAGE dynamic parameter;
 * entries own only their exact raw PD allocations. */
#pragma once
#include <stdlib.h>
#include <string.h>
#include "dmx/include/service.h"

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

typedef struct rdm_queue_t {
  uint16_t tail, max_size, count;
  rdm_pid_t previous;
  bool busy, staged, staged_pop, last_valid;
  rdm_queue_reply_t last, pending;
  rdm_queue_entry_t data[];
} rdm_queue_t;

static inline uint16_t rdm_queue_index(const rdm_queue_t *queue, size_t offset) {
  return (queue->tail + offset) % queue->max_size;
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
  while (queue->count) rdm_queue_remove_head(queue);
  queue->tail = queue->previous = 0;
  queue->last_valid = queue->busy = queue->staged = queue->staged_pop = false;
}
