#include "rdm/v51/native_channel.h"
#include "rdm/lease_access.h"

size_t rdm_v51_channel_set(dmx_port_t port, const rdm_parameter_definition_t *def,
                           const rdm_header_t *h, const dmx_rx_lease_t *lease) {
  if (!h || !def || !lease || port >= DMX_NUM_MAX) return SIZE_MAX;
  dmx_driver_t *d = dmx_driver[port];
  if (!d || d->rx_responder_snapshot != lease || d->device.preparing_set_all) return SIZE_MAX;
  if (h->sub_device == RDM_SUB_DEVICE_ALL)
    return rdm_write_nack_reason(port, h, RDM_NR_ALL_CALL_SET_FAIL);
  if (!h->sub_device || h->sub_device > 512 || h->pid != 0x8000u + h->sub_device ||
      !d->rdm.supported.shared_first || h->pid < d->rdm.supported.shared_first ||
      h->pid > d->rdm.supported.shared_last)
    return rdm_write_nack_reason(port, h, RDM_NR_UNKNOWN_PID);
  if (h->cc != RDM_CC_SET_COMMAND || def->pid_cc != RDM_CC_GET_SET)
    return rdm_write_nack_reason(port, h, RDM_NR_UNSUPPORTED_COMMAND_CLASS);
  if (h->pdl != 2) return rdm_write_nack_reason(port, h, RDM_NR_FORMAT_ERROR);
  dmx_parameter_t *entry = dmx_entry_locked(dmx_device_find(d, h->sub_device), h->pid);
  if (!entry || entry->definition != def)
    return rdm_write_nack_reason(port, h, RDM_NR_UNKNOWN_PID);
  if (entry->type != DMX_PARAMETER_TYPE_DYNAMIC || entry->size != 2 || !entry->data ||
      entry->callback || def->apply_all || def->validate_all || def->personalities ||
      def->ds != RDM_DS_UNSIGNED_WORD || def->min_value != 1 ||
      (def->max_value != 512 && def->max_value != 511))
    return rdm_write_nack_reason(port, h, RDM_NR_HARDWARE_FAULT);
  uint16_t address = 0;
  if (rdm_read_pd_with_lease(port, lease, "w", &address, 2) != 2)
    return rdm_write_nack_reason(port, h, RDM_NR_FORMAT_ERROR);
  if (address < 1 || address > def->max_value)
    return rdm_write_nack_reason(port, h, RDM_NR_DATA_OUT_OF_RANGE);
  /* The dispatcher already checked answerless eligibility exactly once. */
  const bool broadcast = rdm_uid_is_broadcast(&h->dest_uid);
  size_t written = 0;
  if (!broadcast) {
    written = rdm_write_ack(port, h, NULL, NULL, 0);
    if (written != 26 || !dmx_rdm_request_is_recent(lease)) return SIZE_MAX;
  }
  taskENTER_CRITICAL(DMX_SPINLOCK(port));
  const bool current = broadcast || dmx_rdm_request_is_current_locked(d, lease);
  if (current) rdm_commit_owned_under_spin(d, entry, &address, sizeof(address));
  taskEXIT_CRITICAL(DMX_SPINLOCK(port));
  if (!current) return SIZE_MAX;
  ++d->device.value_generation;
  return written;
}
