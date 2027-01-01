/* Candidate for a single shared read-only RDM validator. Not a registry. */
#ifndef RDM_V51_SHAPES_H
#define RDM_V51_SHAPES_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
typedef enum {
    RDM_V51_SHAPE_OK,           /* length and header SD scope only */
    RDM_V51_SHAPE_CONTEXT,      /* special transaction path required */
    RDM_V51_SHAPE_UNKNOWN_PID,  /* includes manufacturer-specific; existing registry decides */
    RDM_V51_SHAPE_BAD_CC,
    RDM_V51_SHAPE_BAD_SD,
    RDM_V51_SHAPE_BAD_LENGTH,
    RDM_V51_SHAPE_BAD_PHASE
} rdm_v51_shape_result_t;
typedef enum {RDM_V51_PHASE_REQUEST, RDM_V51_PHASE_ACK_FIRST, RDM_V51_PHASE_ACK_NEXT} rdm_v51_phase_t;
/* cc is the initiating REQUEST CC (0x10/20/30), not the response CC.
 * sd is the initiating header subdevice. The transaction layer validates echo,
 * UID/TN/PID/CC, response type, port/flags, NACK/timer and broadcast policy.
 * This never asserts that a PID is implemented or allowed by current profile.
 * Normal ACK and ACK_OVERFLOW must be differentiated by the caller.
 */
rdm_v51_shape_result_t rdm_v51_shape_check(uint16_t pid, uint8_t cc,
                       uint16_t sd, rdm_v51_phase_t phase, size_t pdl);
bool rdm_v51_shape_can_continue(uint16_t pid, uint8_t cc);
size_t rdm_v51_shape_command_count(void);
#endif
