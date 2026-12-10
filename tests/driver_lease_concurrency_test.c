#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#include <pthread.h>
#include <stdint.h>
#include <string.h>

#include "dmx/rx_pool.h"

typedef struct {
  pthread_mutex_t *mutex;
  dmx_rx_pool_t *pool;
  dmx_rx_lease_t *lease;
  int *successes;
} release_job_t;

static void *release_thread(void *arg) {
  release_job_t *job = arg;
  pthread_mutex_lock(job->mutex);
  if (dmx_rx_pool_release(job->pool, job->lease)) ++*job->successes;
  pthread_mutex_unlock(job->mutex);
  return NULL;
}

int main(void) {
  dmx_rx_pool_t pool;
  assert(dmx_rx_pool_init(&pool, 71));
  uint8_t index = dmx_rx_pool_reserve(&pool, DMX_RX_FRAME_KIND_DMX);
  assert(index != DMX_RX_POOL_INVALID_INDEX);
  pool.buffers[index].data[0] = 0x5a;
  const dmx_rx_frame_metadata_t metadata = {
      .size = 1, .start_code = 0, .error = 0,
      .sequence = 0, .dropped_before = 0,
  };
  assert(dmx_rx_pool_publish(&pool, index, &metadata));

  dmx_rx_lease_t lease;
  assert(dmx_rx_pool_acquire(&pool, DMX_RX_FRAME_KIND_DMX, &lease));
  dmx_rx_lease_t alias = lease;
  assert(dmx_rx_pool_lease_is_valid(&pool, &alias));

  pthread_mutex_t mutex = PTHREAD_MUTEX_INITIALIZER;
  int successes = 0;
  release_job_t job = {&mutex, &pool, &lease, &successes};
  pthread_t first, second;
  assert(pthread_create(&first, NULL, release_thread, &job) == 0);
  assert(pthread_create(&second, NULL, release_thread, &job) == 0);
  assert(pthread_join(first, NULL) == 0);
  assert(pthread_join(second, NULL) == 0);

  assert(successes == 1);
  assert(!dmx_rx_pool_lease_is_valid(&pool, &alias));
  pthread_mutex_lock(&mutex);
  assert(!dmx_rx_pool_release(&pool, &alias));
  pthread_mutex_unlock(&mutex);
  assert(pool.buffers[index].state == DMX_RX_BUFFER_FREE);
  pthread_mutex_destroy(&mutex);
  return 0;
}
