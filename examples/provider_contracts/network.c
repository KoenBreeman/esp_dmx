#include "rdm/v52/rdm_v52_owner.h"

/* Call from the application's serialized network owner, or use the same
 * snapshot as the immutable lease behind native_network.h. */
v52_owner_result_t example_list_interfaces(const v52_interface_t *interfaces, size_t count,
                                          uint8_t out[231], size_t *written) {
  const v52_snapshot_t snapshot = {
      .interfaces = interfaces, .count = count, .get_mask = V52_PID_BIT(0x700)};
  return v52_snapshot_get(&snapshot, 0x700, 0, NULL, 0, out, written);
}
