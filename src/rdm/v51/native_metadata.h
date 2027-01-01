#pragma once
#ifdef ESP_DMX_V51_METADATA
#include "rdm/responder/include/product_info.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Explicit owner data only. Metadata is immutable until driver teardown.
 * No generated product details, boot identity or fixture slots. Register
 * before bus service, only against an existing root or sub-device.
 * The detail list is copied; slot profiles and strings are borrowed and
 * must remain valid, immutable and personality-specific for port lifetime.
 * Do not modify these native registry entries through raw parameter APIs. */
#define V51_METADATA_DETAIL_MAX 512u

typedef struct {
  uint16_t offset;
  uint8_t type;
  uint16_t label_or_primary;
  uint8_t default_value;
  const uint8_t *ascii;
  uint8_t ascii_length;
  const uint8_t *utf8;
  uint8_t utf8_length;
} v51_metadata_slot_t;

typedef struct {
  uint16_t footprint;
  uint16_t count;
  const v51_metadata_slot_t *slots;
} v51_metadata_personality_t;

bool rdm_v51_register_product_details(dmx_port_t port, rdm_sub_device_t sd,
                                     const uint16_t *ids, size_t count);
bool rdm_v51_register_boot_identity(dmx_port_t port, rdm_sub_device_t sd,
                                   uint32_t version, const uint8_t *ascii,
                                   size_t ascii_length, const uint8_t *utf8,
                                   size_t utf8_length);
/* profiles[0] is personality 1; profiles must cover every real personality.
 * SLOT_INFO, SLOT_DESCRIPTION and DEFAULT_SLOT_VALUE registered atomically. */
bool rdm_v51_register_slot_metadata(dmx_port_t port, rdm_sub_device_t sd,
                                   const v51_metadata_personality_t *profiles,
                                   size_t count);
/* Entries follow the existing personality numbering (1..count). */
typedef struct { uint16_t major, minor; } v51_metadata_personality_id_t;
bool rdm_v51_register_personality_ids(dmx_port_t port, rdm_sub_device_t sd,
    const v51_metadata_personality_id_t *ids, size_t count);

#ifdef ESP_DMX_V52_FIXTURE
/* All four existing metadata PIDs are installed or none. Complete slot
 * coverage is mandatory. No change to existing personality or address. */
bool rdm_v52_register_fixture(dmx_port_t port,rdm_sub_device_t sd,
    const v51_metadata_personality_t *profiles,const v51_metadata_personality_id_t *ids,size_t count);
#endif

/* Explicit manufacturer-defined lookup, sorted by code 0x80..0xff.
 * Borrowed immutable labels; type and unit have separate registrations. */
typedef struct {
  uint8_t code;
  const uint8_t *ascii;
  uint8_t ascii_length;
  const uint8_t *utf8;
  uint8_t utf8_length;
} v51_metadata_sensor_label_t;
bool rdm_v51_register_custom_sensor_labels(dmx_port_t port, rdm_sub_device_t sd,
    bool unit, const v51_metadata_sensor_label_t *labels, size_t count);

/* Real offstage topology owner is mandatory. Callback must not mutate active
 * personality, wait, allocate, reenter driver or expose transient pointers.
 * Return 0 on success, DATA_OUT_OF_RANGE for unsupported personality,
 * SUB_DEVICE_OUT_OF_RANGE for missing SD; other errors map to HARDWARE_FAULT. */
typedef uint16_t (*v51_offstage_lookup_t)(void *ctx, uint8_t root_personality,
    uint16_t sub_device, uint8_t sub_personality, rdm_device_info_t *info);
bool rdm_v51_register_offstage(dmx_port_t port, v51_offstage_lookup_t lookup, void *ctx);

#ifdef __cplusplus
}
#endif
#endif
