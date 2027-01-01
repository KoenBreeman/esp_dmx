/* Channel PML specialization using one existing immutable channel definition.
 * No general-purpose JSON parser, per-channel string or runtime allocation. */
#ifndef RDM_V51_PML_H
#define RDM_V51_PML_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
typedef struct {
    uint16_t manufacturer,owner,version;
    bool dynamic,all_call;
    bool word; /* coarse/fine adjacent slots; address range 1..511 */
} v51_pml_channel_t;
/* Caller handles query scope, registry owner/union lookup, assigned
 * manufacturer ID, version ledger and generation through existing registry.
 * owner 1..512, PID is 0x8000+owner. all_call only if actual SET ALL support. */
bool v51_pml_version(const v51_pml_channel_t *,uint16_t requested,uint8_t out[4]);
size_t v51_pml_length(const v51_pml_channel_t *);
bool v51_pml_emit(const v51_pml_channel_t *,uint16_t requested,size_t cursor,
    uint8_t out[231],size_t *pdl,size_t *next,bool *final);
#endif
