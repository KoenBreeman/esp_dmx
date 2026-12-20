/* Compile the public contract without supplying a fake implementation. */
#include <stdio.h>
#include "rdm/controller/include/queue.h"

typedef size_t (*queue_fn)(dmx_port_t, const rdm_uid_t *, uint8_t,
                           rdm_queued_message_t *, rdm_ack_t *);

_Static_assert(_Generic(&rdm_get_queued_message, queue_fn: 1, default: 0),
               "queued GET signature");
_Static_assert(sizeof(((rdm_queued_message_t *)0)->pd) == RDM_PD_SIZE_MAX,
               "one complete raw response must fit");
_Static_assert(sizeof(((rdm_queued_message_t *)0)->pid) == sizeof(rdm_pid_t),
               "response PID width");
_Static_assert(sizeof(((rdm_queued_message_t *)0)->status_type) == 1,
               "request status width");

_Static_assert(RDM_STATUS_NONE == 0x00 && RDM_STATUS_GET_LAST_MESSAGE == 0x01,
               "NONE and GET_LAST_MESSAGE status values");
_Static_assert(RDM_STATUS_ADVISORY == 0x02 && RDM_STATUS_WARNING == 0x03 &&
               RDM_STATUS_ERROR == 0x04, "queue polling status values");

int main(void) {
  puts("Controller queue API contract passed");
  return 0;
}
