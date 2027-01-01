#ifndef RDM_V51_DISCOVERY_H
#define RDM_V51_DISCOVERY_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
/* Replace/generalize the existing 49-entry discovery instruction stack.
 * One physical action at a time; transport provides matched/validated replies.
 * No inventory allocation, UART or parallel discovery owner. */
typedef struct {uint64_t lo,hi;} v51_range_t;
typedef enum {V51_DISC_UNMUTE,V51_DISC_DUB,V51_DISC_MUTE} v51_disc_kind_t;
typedef enum {V51_DISC_SILENT,V51_DISC_COLLISION,V51_DISC_UID,V51_DISC_ACK,V51_DISC_ERROR} v51_disc_reply_t;
typedef enum {V51_DISC_RUNNING,V51_DISC_DONE,V51_DISC_PARTIAL,V51_DISC_CANCELLED} v51_disc_state_t;
typedef struct {v51_disc_kind_t kind;uint64_t ticket,lo,hi,uid;} v51_disc_action_t;
typedef struct {
    void *ctx;
    /* existing inventory: check seen in this scan generation, not all history */
    bool (*seen)(void *,uint64_t);
    /* Copy verified mute payload and mark generation; no callback under bus lock.
       false means inventory exhausted or failed, never silently drop. */
    bool (*found)(void *,uint64_t,const uint8_t *,size_t);
} v51_disc_inventory_t;
typedef struct {
    v51_range_t *stack;size_t depth,capacity;
    v51_disc_inventory_t inventory;
    uint64_t deadline,last_now,ticket,uid;
    size_t remaining,found;uint8_t attempts;
    v51_disc_kind_t next;
    v51_disc_state_t state;
    bool flight,cancel,uncertain;
} v51_discovery_t;
bool v51_disc_init(v51_discovery_t *,v51_range_t *,size_t,v51_disc_inventory_t,
    bool full,uint64_t now,uint64_t deadline,size_t budget);
/* slack and cost include all transport spacing/timeout, supplied by owner. */
bool v51_disc_take(v51_discovery_t *,uint64_t now,uint64_t slack,uint64_t cost,v51_disc_action_t *);
bool v51_disc_complete(v51_discovery_t *,uint64_t ticket,uint64_t now,v51_disc_reply_t,
    uint64_t uid,const uint8_t *mute,size_t pdl);
void v51_disc_cancel(v51_discovery_t *);
#endif
