#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>

#include "dmx/driver_lifetime_gate.h"

typedef struct {
  pthread_mutex_t *mutex;
  bool *deleting;
  int *successes;
} delete_job_t;

static void *delete_thread(void *arg) {
  delete_job_t *job = arg;
  pthread_mutex_lock(job->mutex);
  if (dmx_driver_lifetime_delete_reserve(true, job->deleting, 0, 0))
    ++*job->successes;
  pthread_mutex_unlock(job->mutex);
  return NULL;
}

int main(void) {
  bool deleting = false;
  assert(!dmx_driver_lifetime_delete_reserve(true, &deleting, 1, 0));
  assert(!deleting);
  assert(!dmx_driver_lifetime_delete_reserve(true, &deleting, 0, 1));
  assert(!deleting);
  assert(!dmx_driver_lifetime_delete_reserve(false, &deleting, 0, 0));

  pthread_mutex_t mutex = PTHREAD_MUTEX_INITIALIZER;
  int successes = 0;
  delete_job_t job = {&mutex, &deleting, &successes};
  pthread_t first, second;
  assert(pthread_create(&first, NULL, delete_thread, &job) == 0);
  assert(pthread_create(&second, NULL, delete_thread, &job) == 0);
  assert(pthread_join(first, NULL) == 0);
  assert(pthread_join(second, NULL) == 0);
  assert(successes == 1);
  assert(deleting);

  pthread_mutex_lock(&mutex);
  dmx_driver_lifetime_delete_cancel(&deleting);
  pthread_mutex_unlock(&mutex);
  assert(!deleting);
  pthread_mutex_destroy(&mutex);
  return 0;
}
