#ifndef ESP_DMX_V51_NATIVE_SESSION_H
#define ESP_DMX_V51_NATIVE_SESSION_H
#ifdef ESP_DMX_V51_SESSION
#include "dmx/include/types.h"
#ifdef __cplusplus
extern "C" {
#endif
#include "rdm_v51_discovery.h"
#include "rdm_v51_transaction.h"
#include "rdm_v51_responder.h"
#include "rdm_v51_cap_probe.h"
/* Caller owns the existing task, port-local inventory and 49 ranges.
 * wait_window may yield to autonomous DMX until a safe window or cancellation.
 * It must be bounded by deadline, not reenter RDM or uninstall the port.
 * clock_us is monotonic. wire_cost includes all native waits and spacing;
 * hardware evidence mandatory, admission is NOT a hard transport deadline. */
typedef struct {
 void *ctx;
 uint64_t (*clock_us)(void *);
 bool (*wait_window)(void *,uint64_t deadline,uint64_t *slack,uint64_t *wire_cost);
} v51_native_disc_ops_t;
typedef struct {v51_disc_state_t state;size_t found,attempts;} v51_native_disc_report_t;
v51_native_disc_report_t rdm_v51_discover(dmx_port_t,v51_range_t *,size_t,
    v51_disc_inventory_t,bool full,uint64_t deadline,size_t budget,const v51_native_disc_ops_t *);
/* Single action using the existing discovery transport. Only the single port
 * owner may use this between calls; no interleaved other discovery/controller.
 * Costs and deadline are measured owner inputs, not a hard transport timeout. */
bool rdm_v51_discover_step(dmx_port_t,v51_discovery_t *,uint64_t slack,uint64_t cost,
                           uint64_t (*clock_us)(void *),void *);
/* Default capability profile remains zero. Register HiRes instead,
 * after queue setup, before processing requests. Never upgrade in flight. */
bool rdm_v51_register_flag_support(dmx_port_t);
#ifdef ESP_DMX_V51_HIRES
bool rdm_v51_register_hires_support(dmx_port_t);
#endif
#if defined(ESP_DMX_V51_HIRES) || defined(ESP_DMX_V51_UNICODE)
struct dmx_driver_t;
uint8_t rdm_v51_flags_locked(struct dmx_driver_t *);
#endif
#ifdef ESP_DMX_V51_UNICODE
/* Call instead of other flag registration, only after queue setup and
 * application audit of every custom text/JSON/URI provider. ASCII-only
 * text is valid UTF-8; Unicode-only labels return FORMAT_ERROR to legacy
 * requests. No automatic registration or upgrade. */
bool rdm_v51_register_unicode_support(dmx_port_t,bool hires);
#endif
#ifdef __cplusplus
}
#endif
#endif
#endif
