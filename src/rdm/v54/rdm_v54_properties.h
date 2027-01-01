#ifndef RDM_V54_PROPERTIES_H
#define RDM_V54_PROPERTIES_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
/* E1.37-7-2019 6.3-6.11 and 6.14-6.16.
 * Status is either an RDM NACK reason or V54_PROPERTY_OK.
 * Owner determines actual endpoint existence, mode and available settings. */
enum {
  V54_PROPERTY_OK=0xffff, V54_PROPERTY_UNKNOWN=0,
  V54_PROPERTY_FORMAT=1, V54_PROPERTY_FAULT=2,
  V54_PROPERTY_WRITE_PROTECT=4, V54_PROPERTY_CLASS=5,
  V54_PROPERTY_RANGE=6, V54_PROPERTY_BUSY=7,
  V54_PROPERTY_SD=9, V54_PROPERTY_ACTION=11,
  V54_PROPERTY_ENDPOINT=12, V54_PROPERTY_MODE=13,
  V54_PROPERTY_UID=14, V54_PROPERTY_ALL_FAIL=32
};
#define V54_PROPERTY_PD_MAX 34u
#define V54_ENDPOINT_ALL UINT16_C(0xffff)
#define V54_PROPERTY_BIT(pid) (UINT16_C(1)<<((pid)-0x0900u))
#define V54_PROPERTY_ROOT_MASK UINT16_C(0x27fc)
#define V54_PROPERTY_SET_MASK UINT16_C(0x03fc)
/* Required standard policy settings are not the raw STATUS_TYPE values. */
bool v54_policy_standard_status(uint8_t policy,uint8_t *status);
bool v54_policy_standard_description(uint8_t policy,uint8_t *out,size_t cap,size_t *written);
bool v54_property_known(uint16_t pid);
bool v54_property_writable(uint16_t pid);
uint16_t v54_property_shape(uint16_t pid,uint8_t cc,uint16_t sd,bool ack,size_t n);
uint16_t v54_property_request(uint16_t pid,uint8_t cc,uint16_t sd,
                              const uint8_t *pd,size_t n,size_t *canonical);
bool v54_property_ack(uint16_t pid,uint8_t cc,uint16_t sd,
                      const uint8_t *request,size_t request_n,
                      const uint8_t *reply,size_t reply_n,bool incoming);
#ifdef __cplusplus
}
#endif
#endif
