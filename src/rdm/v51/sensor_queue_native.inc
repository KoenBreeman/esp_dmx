/* Intended in existing responder sensor_parameter.c, task context, while the
 * actual sensor provider and driver mux are pinned. Not a new queue.
 * pd is encoded by existing rdm_format_encode, via an internal wrapper
 * exported in the native driver; no second SENSOR_VALUE wire codec. */
#include "rdm_v51_providers.h"
#include "rdm/responder/include/queue_status.h"
typedef struct {dmx_port_t port;uint8_t priority;} v51_native_sensor_queue_t;
static bool v51_native_sensor_push(void *opaque,uint16_t sd,const uint8_t pd[9]) {
  const v51_native_sensor_queue_t *c = opaque;
  return rdm_queue_push_response(c->port,RDM_PID_SENSOR_VALUE,sd,
      RDM_CC_GET_COMMAND_RESPONSE,RDM_RESPONSE_TYPE_ACK,c->priority,pd,9);
}
/* No independent pending-event storage: propagate BACKPRESSURE to producer.
 * Do not claim successful queueing on allocation/queue-full failure. */
static v51_sensor_event_t v51_native_sensor_publish(dmx_port_t port,uint16_t sd,
    const uint8_t mask[32],uint8_t count,const uint8_t encoded[9],bool changed,uint8_t priority) {
  v51_native_sensor_queue_t c = {port,priority};
  return v51_sensor_event(mask,count,sd,encoded,changed,v51_native_sensor_push,&c);
}
