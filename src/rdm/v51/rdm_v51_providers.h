#ifndef RDM_V51_PROVIDERS_H
#define RDM_V51_PROVIDERS_H
#include "rdm_v51_responder.h"
/* Optional provider storage belongs to existing registry; no parallel registry.
 * caller owns mutex, ACK staging, generation, persistence and callbacks. */
typedef struct {uint8_t len,data[32];} v51_tag_t;
typedef struct {v51_tag_t *tags;size_t count,capacity;} v51_tags_t;
typedef enum {V51_TAG_ADD,V51_TAG_REMOVE,V51_TAG_CLEAR} v51_tag_op_t;
typedef struct {v51_tag_op_t op;size_t index;v51_tag_t value;bool changed;} v51_tag_delta_t;
v51_r_result_t v51_tag_prepare(const v51_tags_t *,v51_tag_op_t,const uint8_t *,size_t,v51_tag_delta_t *);
void v51_tag_commit(v51_tags_t *,const v51_tag_delta_t *);
bool v51_tag_check(const v51_tags_t *,const uint8_t *,size_t,bool *);
bool v51_tag_page(const v51_tags_t *,size_t cursor,uint8_t out[231],size_t *pdl,size_t *next,bool *final);
/* Count work in task context from verified complete observation, not RX leases
 * or ISR pool delivery count. Enable only fields physically supported. */
typedef struct {uint32_t checksum,count,errors;uint16_t last,min,max;uint8_t supported;bool seen;} v51_nsc_t;
bool v51_nsc_init(v51_nsc_t *,uint8_t supported);
void v51_nsc_observe(v51_nsc_t *,bool valid_start,uint32_t checksum,uint32_t slots,bool error);
void v51_nsc_reset(v51_nsc_t *);
void v51_nsc_encode(const v51_nsc_t *,uint8_t out[19]);
/* Actual sensor owner passes already encoded 9 byte SENSOR_VALUE payload.
 * Publish into existing queue, not a new queue. No silent loss: failure returned;
 * application may retry using its current sensor snapshot. No auto retry of SET. */
typedef bool (*v51_sensor_push_fn)(void *,uint16_t sd,const uint8_t pd[9]);
typedef enum {V51_SENSOR_SKIPPED,V51_SENSOR_QUEUED,V51_SENSOR_BACKPRESSURE,V51_SENSOR_INVALID} v51_sensor_event_t;
v51_sensor_event_t v51_sensor_event(const uint8_t mask[32],uint8_t count,uint16_t sd,
    const uint8_t pd[9],bool changed,v51_sensor_push_fn,void *);
#endif
