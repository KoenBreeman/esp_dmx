#ifndef RDM_V52_OWNER_H
#define RDM_V52_OWNER_H
#include "rdm_v52_ipv4.h"
#ifdef __cplusplus
extern "C" {
#endif
#define V52_PID_BIT(pid) (UINT16_C(1)<<((pid)-0x0700u))
#define V52_MAX_INTERFACES 38u
/* Typed coherent actual interface data. Numeric addresses host-order; encoder
 * writes network order. IDs/type/labels supplied by existing network owner.
 * Availability is per PID, never inferred from mere presence of WiFi/Ethernet. */
typedef struct {const uint8_t *bytes;size_t length;} v52_text_t;
typedef struct {
  uint32_t id;
  uint16_t type,get_mask;
  v52_text_t label;
  uint8_t hardware[6];
  bool dhcp,zeroconf;
  uint32_t current,configured;
  uint8_t current_prefix,dhcp_status,configured_prefix;
} v52_interface_t;
typedef struct {
  const v52_interface_t *interfaces;
  size_t count;
  uint16_t get_mask;
  uint32_t route_id,route,dns[3];
  uint8_t dns_available;
  v52_text_t hostname,domain;
} v52_snapshot_t;
typedef enum {V52_OWNER_OK,V52_OWNER_UNSUPPORTED,V52_OWNER_BAD_REQUEST,
             V52_OWNER_BAD_SELECTOR,V52_OWNER_BAD_SNAPSHOT,V52_OWNER_BUSY,
             V52_OWNER_REJECTED,V52_OWNER_CANCELLED,V52_OWNER_ROLLED_BACK,
             V52_OWNER_AMBIGUOUS} v52_owner_result_t;
/* On failure no output publication; *written unmodified. Full snapshot only:
 * refuse >38 entries instead of truncating; future continuation explicitly open. */
v52_owner_result_t v52_snapshot_get(const v52_snapshot_t *,uint16_t pid,uint16_t sd,
    const uint8_t *request,size_t request_size,uint8_t out[231],size_t *written);

/* No network stack, retries, or configuration state duplicated here.
 * prepare reserves an owner transaction without changing live networking.
 * finish consumes ticket once. Owner owns stage/apply/persist/readback/rollback
 * and recovery. No ACK-success claim if finish returns ambiguous/rolled back.
 * No broadcast or ALL mutation by default in this adapter. */
typedef struct {
  void *ctx;
  bool (*prepare)(void *,uint16_t pid,uint16_t sd,const uint8_t *,size_t,uint64_t *ticket);
  v52_owner_result_t (*commit)(void *,uint64_t ticket);
  void (*cancel)(void *,uint64_t ticket);
  uint16_t set_mask;
  bool all_atomic;
} v52_mutation_ops_t;
typedef struct {
  v52_mutation_ops_t ops;
  uint64_t ticket;
  bool pending,enabled;
} v52_mutation_t;
bool v52_mutation_init(v52_mutation_t *,const v52_mutation_ops_t *,bool enabled);
v52_owner_result_t v52_mutation_prepare(v52_mutation_t *,uint16_t pid,uint16_t sd,
                                       const uint8_t *,size_t,bool broadcast);
v52_owner_result_t v52_mutation_finish(v52_mutation_t *,bool response_confirmed);
#ifdef __cplusplus
}
#endif
#endif
