#ifndef RDM_V52_IPV4_H
#define RDM_V52_IPV4_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
typedef enum {V52_REQUEST,V52_ACK} v52_phase_t;
typedef enum {V52_OK,V52_PID,V52_CC,V52_SD,V52_LENGTH,V52_VALUE} v52_check_t;
/* Structural validation only. Caller owns actual interface existence, network
 * capabilities, staged configuration, validation/readback/rollback and transport. */
v52_check_t v52_ipv4_shape(uint16_t pid,uint8_t cc,uint16_t sd,v52_phase_t phase,size_t n);
v52_check_t v52_ipv4_check(uint16_t pid,uint8_t request_cc,uint16_t sd,
                           v52_phase_t phase,const uint8_t *pd,size_t n);
#ifdef __cplusplus
}
#endif
#endif
