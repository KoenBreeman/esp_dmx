#include "include/discovery.h"

#include <string.h>

#include "dmx/include/driver.h"
#include "dmx/include/service.h"
#include "rdm/controller/include/utils.h"
#include "rdm/include/driver.h"
#include "rdm/include/uid.h"

bool rdm_send_disc_unique_branch(dmx_port_t dmx_num,
                                 const rdm_disc_unique_branch_t *branch,
                                 rdm_ack_t *ack) {
  DMX_DRIVER_GUARD_OR_RETURN(dmx_num, false);
  DMX_CHECK(dmx_num < DMX_NUM_MAX, 0, "dmx_num error");
  DMX_CHECK(branch != NULL, 0, "branch is null");
  DMX_CHECK(dmx_driver_is_installed(dmx_num), 0, "driver is not installed");

  const rdm_request_t request = {.dest_uid = &RDM_UID_BROADCAST_ALL,
                                 .sub_device = RDM_SUB_DEVICE_ROOT,
                                 .cc = RDM_CC_DISC_COMMAND,
                                 .pid = RDM_PID_DISC_UNIQUE_BRANCH,
                                 .format = "uu$",
                                 .pd = branch,
                                 .pdl = sizeof(*branch)};

  return rdm_send_request(dmx_num, &request, NULL, NULL, 0, ack);
}

bool rdm_send_disc_mute(dmx_port_t dmx_num, const rdm_uid_t *dest_uid,
                        rdm_disc_mute_t *mute, rdm_ack_t *ack) {
  DMX_DRIVER_GUARD_OR_RETURN(dmx_num, false);
  DMX_CHECK(dmx_num < DMX_NUM_MAX, 0, "dmx_num error");
  DMX_CHECK(dest_uid != NULL, 0, "dest_uid is null");
  DMX_CHECK(dmx_driver_is_installed(dmx_num), 0, "driver is not installed");

  const rdm_request_t request = {.dest_uid = dest_uid,
                                 .sub_device = RDM_SUB_DEVICE_ROOT,
                                 .cc = RDM_CC_DISC_COMMAND,
                                 .pid = RDM_PID_DISC_MUTE};

  const char *format = "wv";
  return rdm_send_request(dmx_num, &request, format, mute, sizeof(*mute), ack);
}

bool rdm_send_disc_un_mute(dmx_port_t dmx_num, const rdm_uid_t *dest_uid,
                           rdm_disc_mute_t *mute, rdm_ack_t *ack) {
  DMX_DRIVER_GUARD_OR_RETURN(dmx_num, false);
  DMX_CHECK(dmx_num < DMX_NUM_MAX, 0, "dmx_num error");
  DMX_CHECK(dest_uid != NULL, 0, "dest_uid is null");
  DMX_CHECK(dmx_driver_is_installed(dmx_num), 0, "driver is not installed");

  const rdm_request_t request = {.dest_uid = dest_uid,
                                 .sub_device = RDM_SUB_DEVICE_ROOT,
                                 .cc = RDM_CC_DISC_COMMAND,
                                 .pid = RDM_PID_DISC_UN_MUTE};

  const char *format = "wv";
  return rdm_send_request(dmx_num, &request, format, mute, sizeof(*mute), ack);
}

#ifdef ESP_DMX_V51_SESSION
/* Shared native ownership for legacy and paced discovery when enabled. */
static bool v51_discovery_claim(dmx_port_t dmx_num,dmx_driver_t *driver) {
  if (!xSemaphoreTakeRecursive(driver->mux, 0)) {
    return false;
  }

  taskENTER_CRITICAL(DMX_SPINLOCK(dmx_num));

  const bool claimed =
      driver->is_enabled &&
      driver->discovery_owner == NULL &&
      driver->controller_owner == NULL &&
#ifdef DMX_HAS_AUTO_TX
      (driver->automatic || driver->dmx.status != DMX_STATUS_SENDING);
#else
      driver->dmx.status != DMX_STATUS_SENDING;
#endif

  if (claimed) {
    driver->discovery_owner = xTaskGetCurrentTaskHandle();
  }

  taskEXIT_CRITICAL(DMX_SPINLOCK(dmx_num));
  xSemaphoreGiveRecursive(driver->mux);

  if (!claimed) {
    return false;
  }
  return true;
}
static void v51_discovery_release(dmx_port_t dmx_num,dmx_driver_t *driver) {
  taskENTER_CRITICAL(DMX_SPINLOCK(dmx_num));
  driver->discovery_owner = NULL;
  taskEXIT_CRITICAL(DMX_SPINLOCK(dmx_num));
  xSemaphoreGive(driver->rx_mixed_ready);
  xSemaphoreGive(driver->rx_request_ready);
}
#endif

int rdm_discover_with_callback(dmx_port_t dmx_num, rdm_disc_cb_t cb,
                               void *context) {
  DMX_DRIVER_GUARD_OR_RETURN(dmx_num, 0);
  return rdm_discover_with_callback_bounded(dmx_num, cb, context,
                                            RDM_DISCOVERY_REQUEST_BUDGET, NULL);
}

int rdm_discover_with_callback_bounded(dmx_port_t dmx_num, rdm_disc_cb_t cb,
                                      void *context, size_t max_requests,
                                      bool *budget_exhausted) {
  if (budget_exhausted != NULL) *budget_exhausted = false;
  DMX_DRIVER_GUARD_OR_RETURN(dmx_num, 0);
  DMX_CHECK(dmx_num < DMX_NUM_MAX, 0, "dmx_num error");
  DMX_CHECK(cb != NULL, 0, "cb is null");
  DMX_CHECK(dmx_driver_is_installed(dmx_num), 0, "driver is not installed");

  dmx_driver_t *const driver = _dmx_driver_guard.driver;

#ifdef ESP_DMX_V51_SESSION
  if (!v51_discovery_claim(dmx_num,driver)) return 0;
#else
  if (!xSemaphoreTakeRecursive(driver->mux, 0)) {
    return 0;
  }

  taskENTER_CRITICAL(DMX_SPINLOCK(dmx_num));

  const bool claimed =
      driver->is_enabled &&
      driver->discovery_owner == NULL &&
      driver->controller_owner == NULL &&
#ifdef DMX_HAS_AUTO_TX
      (driver->automatic || driver->dmx.status != DMX_STATUS_SENDING);
#else
      driver->dmx.status != DMX_STATUS_SENDING;
#endif

  if (claimed) {
    driver->discovery_owner = xTaskGetCurrentTaskHandle();
  }

  taskEXIT_CRITICAL(DMX_SPINLOCK(dmx_num));
  xSemaphoreGiveRecursive(driver->mux);

  if (!claimed) {
    return 0;
  }

#endif

  // Allocate the instruction stack. The max binary tree depth is 49.
#ifdef CONFIG_RDM_STATIC_DISCOVERY_INSTRUCTIONS
  static rdm_disc_unique_branch_t stacks[DMX_NUM_MAX][49];
  rdm_disc_unique_branch_t *stack = stacks[dmx_num];
#else
  rdm_disc_unique_branch_t *stack;
  stack = malloc(sizeof(rdm_disc_unique_branch_t) * 49);
  if (stack == NULL) {
#ifdef ESP_DMX_V51_SESSION
    v51_discovery_release(dmx_num,driver);
#else
    taskENTER_CRITICAL(DMX_SPINLOCK(dmx_num));
    driver->discovery_owner = NULL;
    taskEXIT_CRITICAL(DMX_SPINLOCK(dmx_num));
    xSemaphoreGive(driver->rx_mixed_ready);
    xSemaphoreGive(driver->rx_request_ready);
#endif
    return 0;
  }
#endif

  // Initialize the stack with the initial branch instruction
  int stack_size = 1;
  stack[0].lower_bound = (rdm_uid_t){0, 0};
  stack[0].upper_bound = RDM_UID_MAX;

  rdm_uid_t dest_uid;
  rdm_disc_mute_t mute;  // Mute parameters returned from devices.
  rdm_ack_t ack;         // Request response information.
  int num_found = 0;

  // Count every attempted transaction, including initial UN_MUTE and retries.
  size_t remaining_requests = max_requests;
  if (remaining_requests == 0) goto budget_limit;
  --remaining_requests;
  dest_uid = RDM_UID_BROADCAST_ALL;
  rdm_send_disc_un_mute(dmx_num, &dest_uid, NULL, NULL);

  while (stack_size > 0) {
    // Pop a DISC_UNIQUE_BRANCH instruction parameter from the stack
    const rdm_disc_unique_branch_t *branch = &stack[--stack_size];

    size_t attempts = 0;
    if (rdm_uid_is_eq(&branch->lower_bound, &branch->upper_bound)) {
      // Can't branch further so attempt to mute the device
      dest_uid = branch->lower_bound;
      /* A manufacturer's broadcast UID is not an individual device. */
      if (rdm_uid_is_broadcast(&dest_uid)) continue;
      bool muted_ok;
      do {
        if (remaining_requests == 0) goto budget_limit;
        --remaining_requests;
        memset(&mute, 0, sizeof(mute));
        muted_ok = rdm_send_disc_mute(dmx_num, &dest_uid, &mute, &ack) &&
            ack.err == DMX_OK && ack.type == RDM_RESPONSE_TYPE_ACK &&
            (ack.pdl == 2 || ack.pdl == sizeof(mute));
      } while (!muted_ok && ++attempts < 3);

      // Report only a successful, well-formed MUTE response.
      if (muted_ok) {
        cb(dmx_num, ack.src_uid, num_found, &mute, context);
        ++num_found;
      }
    } else {
      // Search the current branch in the RDM address space
      do {
        if (remaining_requests == 0) goto budget_limit;
        --remaining_requests;
        rdm_send_disc_unique_branch(dmx_num, branch, &ack);
      } while (ack.type == RDM_RESPONSE_TYPE_NONE && ++attempts < 3);
      if (ack.type != RDM_RESPONSE_TYPE_NONE) {
        /* Keep the established iterative binary split. A future direct-MUTE
         * optimization needs its own tests for failed MUTE and repeated UID. */
        {
          const rdm_uid_t first_lbound = branch->lower_bound;
          uint64_t mid = ((((uint64_t)branch->lower_bound.man_id << 32) |
                           branch->lower_bound.dev_id) +
                          (((uint64_t)branch->upper_bound.man_id << 32) |
                           branch->upper_bound.dev_id)) /
                         2;

          // Add the upper branch so that it gets handled second
          stack[stack_size].lower_bound.man_id = (mid + 1) >> 32;
          stack[stack_size].lower_bound.dev_id = mid + 1;
          // Reuse the upper_bound that is currently on the stack
          ++stack_size;

          // Add the lower branch so it gets handled first
          stack[stack_size].lower_bound = first_lbound;
          stack[stack_size].upper_bound.man_id = mid >> 32;
          stack[stack_size].upper_bound.dev_id = mid;

          ++stack_size;
        }
      }
    }
  }

  goto finish;

budget_limit:
  if (budget_exhausted != NULL) *budget_exhausted = true;
  ESP_LOGW(TAG, "RDM discovery request budget exhausted; results may be partial");
finish:
#ifndef CONFIG_RDM_STATIC_DISCOVERY_INSTRUCTIONS
  free(stack);
#endif

#ifdef ESP_DMX_V51_SESSION
  v51_discovery_release(dmx_num,driver);
#else
  taskENTER_CRITICAL(DMX_SPINLOCK(dmx_num));
  driver->discovery_owner = NULL;
  taskEXIT_CRITICAL(DMX_SPINLOCK(dmx_num));

  xSemaphoreGive(driver->rx_mixed_ready);
  xSemaphoreGive(driver->rx_request_ready);

#endif

  return num_found;
}

struct rdm_disc_default_ctx {
  unsigned int num;
  rdm_uid_t *uids;
};

static void rdm_disc_cb(dmx_port_t dmx_num, rdm_uid_t uid, int num_found,
                        const rdm_disc_mute_t *mute, void *context) {
  struct rdm_disc_default_ctx *c = (struct rdm_disc_default_ctx *)context;
  if (num_found < c->num && c->uids != NULL) {
    c->uids[num_found] = uid;
  }
}

int rdm_discover_devices_simple(dmx_port_t dmx_num, rdm_uid_t *uids,
                                unsigned int num) {
  DMX_DRIVER_GUARD_OR_RETURN(dmx_num, 0);
  DMX_CHECK(dmx_num < DMX_NUM_MAX, 0, "dmx_num error");
  DMX_CHECK(dmx_driver_is_installed(dmx_num), 0, "driver is not installed");

  struct rdm_disc_default_ctx context = {.num = num, .uids = uids};
  int found = rdm_discover_with_callback(dmx_num, &rdm_disc_cb, &context);

  return found;
}

#ifdef ESP_DMX_V51_SESSION
#include "rdm/v51/discovery_native.inc"
#endif
