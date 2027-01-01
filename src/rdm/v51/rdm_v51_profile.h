/* Stateless semantic candidates. Reuse existing driver codecs and registry.
 * No allocations, global state, device callbacks or wire transport. */
#ifndef RDM_V51_PROFILE_H
#define RDM_V51_PROFILE_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
bool rdm_v51_start_address_valid(uint16_t address, uint16_t footprint, bool set);
bool rdm_v51_sensor_selector_valid(uint8_t selector, uint8_t sensor_count, bool set);
bool rdm_v51_sensor_all_ack_valid(uint8_t requested, uint16_t sd, const uint8_t *pd, size_t pdl);
bool rdm_v51_metadata_pid_valid(uint16_t pid);
/* Compose actual profile flags; advertised union membership is decided by registry.
 * No support for packing by virtue of presence alone. Packing bits are provided
 * independently by the profile; root packed-SUB can refer to other targets. */
uint16_t rdm_v51_enhanced_flags(bool root, bool g, bool s, bool sub_g,
    bool sub_s, bool index_g, bool index_s, bool nonidentical, bool json);
/* Receiver ignores reserved bits and non-identical bit when SD != 0. */
uint16_t rdm_v51_enhanced_read_flags(uint16_t flags, uint16_t sd);
/* Length/selector only: full PML document validation is caller's job.
 * On failure leave output cursor unchanged. Continuations don't repeat PID. */
bool rdm_v51_pml_fragment(uint16_t requested, bool first, const uint8_t *pd,
    size_t pdl, const uint8_t **text, size_t *length);
#endif
