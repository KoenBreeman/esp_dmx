#include "include/queue_status.h"

#include "dmx/include/driver.h"
#include "dmx/include/service.h"
#include "rdm/include/driver.h"
#include "rdm/lease_access.h"
#include "rdm/responder/include/utils.h"
#include "rdm/responder/include/queue_internal.h"
#ifdef ESP_DMX_V51_HIRES
#include "rdm/v51/native_session.h"
#endif
#if defined(ESP_DMX_V51_HIRES) || defined(ESP_DMX_V51_UNICODE)
#include "rdm/v51/rdm_v51_wire.h"
#endif

static uint8_t rdm_queue_count_wire(const rdm_queue_t *queue, bool pop) {
  const size_t count = queue->count - (pop && queue->count > 0);
  return count > UINT8_MAX ? UINT8_MAX : count;
}

#ifdef ESP_DMX_V51_UNICODE
/* A queued wire image is immutable until TX_DONE. Never pop or replace
 * LAST when a legacy poll cannot represent its Unicode-only payload. */
static bool v51_queue_text_compatible(const rdm_header_t *h,const rdm_queue_reply_t *r){
  size_t prefix,limit;
  if(r->cc!=RDM_CC_GET_COMMAND_RESPONSE||
      (r->type!=RDM_RESPONSE_TYPE_ACK&&r->type!=RDM_RESPONSE_TYPE_ACK_OVERFLOW))return true;
  if(r->pid==0x0651u)return rdm_v51_tag_page_text_valid(r->pd,r->pdl,(h->message_count&1u)!=0);
  if(!rdm_v51_label_layout(r->pid,&prefix,&limit))return true;
  return r->type==RDM_RESPONSE_TYPE_ACK&&
      rdm_v51_label_response(r->pid,r->pd,r->pdl,(h->message_count&1u)!=0);
}
#endif
static size_t rdm_queue_encode(dmx_port_t dmx_num, dmx_driver_t *driver,
    const rdm_header_t *request, const rdm_queue_reply_t *record, bool pop) {
  const rdm_header_t response = {
    .message_len = 24 + record->pdl,
    .dest_uid = request->src_uid,
    .src_uid = driver->uid,
    .tn = request->tn,
    .response_type = record->type,
    .message_count = rdm_queue_count_wire(driver->rdm.queue, pop),
    .sub_device = record->sub_device,
    .cc = record->cc,
    .pid = record->pid,
    .pdl = record->pdl,
  };
  return rdm_write(dmx_num, &response, record->pdl ? "b" : NULL,
                   record->pdl ? record->pd : NULL);
}

static size_t rdm_queue_stage(dmx_port_t dmx_num, dmx_driver_t *driver,
    const rdm_header_t *request, const rdm_queue_reply_t *record, bool pop) {
  rdm_queue_t *queue = driver->rdm.queue;
#ifdef ESP_DMX_V51_UNICODE
  if(!v51_queue_text_compatible(request,record))
    return rdm_write_nack_reason(dmx_num,request,RDM_NR_FORMAT_ERROR);
#endif
  const size_t written = rdm_queue_encode(dmx_num, driver, request, record, pop);
  if (written == (size_t)26 + record->pdl) {
    queue->pending = *record;
    queue->staged = true;
    queue->staged_pop = pop;
    return written;
  }
  return 0;
}

static bool rdm_queue_capture(dmx_driver_t *driver, size_t written,
    const rdm_header_t *request, rdm_pid_t expected_pid, rdm_queue_reply_t *record) {
  rdm_header_t response;
  if (written < 26 || written > 26 + RDM_PD_SIZE_MAX ||
      !rdm_read_header_from_data(driver->dmx.data, written, &response) ||
      response.pid != expected_pid || response.cc != RDM_CC_GET_COMMAND_RESPONSE ||
      response.sub_device != RDM_SUB_DEVICE_ROOT ||
      response.tn != request->tn || response.pdl > RDM_PD_SIZE_MAX ||
      written != (size_t)26 + response.pdl ||
      (response.response_type == RDM_RESPONSE_TYPE_NACK_REASON && response.pdl != 2) ||
      (response.response_type != RDM_RESPONSE_TYPE_ACK &&
       response.response_type != RDM_RESPONSE_TYPE_NACK_REASON)) return false;
  *record = (rdm_queue_reply_t){
    .pid = response.pid, .sub_device = response.sub_device, .cc = response.cc,
    .type = response.response_type, .pdl = response.pdl,
  };
  memcpy(record->pd, driver->dmx.data + 24, response.pdl);
  return true;
}

#ifdef ESP_DMX_V51_STATUS
#include "rdm/v51/status_native.inc"
#endif

static size_t rdm_rhd_get_queued_message(
    dmx_port_t dmx_num, const rdm_parameter_definition_t *definition,
    const rdm_header_t *header, const dmx_rx_lease_t *lease) {
  if (header->sub_device != RDM_SUB_DEVICE_ROOT) {
    return rdm_write_nack_reason(dmx_num, header, RDM_NR_SUB_DEVICE_OUT_OF_RANGE);
  }
  uint8_t status_type;
  if (header->pdl != 1 || !rdm_read_pd_with_lease(dmx_num, lease,
      definition->get.request.format, &status_type, sizeof(status_type))) {
    return rdm_write_nack_reason(dmx_num, header, RDM_NR_FORMAT_ERROR);
  }
  if (status_type > RDM_STATUS_ERROR) {
    return rdm_write_nack_reason(dmx_num, header, RDM_NR_DATA_OUT_OF_RANGE);
  }

  /* Dispatcher owns mux through TX_DONE; busy also blocks reentrant mutation
   * by a legacy application handler on this same task. */
  dmx_driver_t *driver = dmx_driver[dmx_num];
  rdm_queue_t *queue = driver->rdm.queue;
  if (!queue) {
    rdm_header_t status_request = *header;
    status_request.pid = RDM_PID_STATUS_MESSAGE;
    return rdm_write_ack(dmx_num, &status_request, NULL, NULL, 0);
  }
  if (queue->busy) return rdm_write_nack_reason(dmx_num, header, RDM_NR_HARDWARE_FAULT);
#ifdef ESP_DMX_V51_STATUS
  v51_native_status_t *status_owner = v51_status_owner(driver);
  if (status_owner) {
    if (!v51_status_current(dmx_num, driver, header, lease) ||
        !v51_status_confirm_previous(&status_owner->status, status_type))
      return SIZE_MAX;
  }
#endif
  queue->busy = true;
  queue->staged = queue->staged_pop = false;

  if (status_type == RDM_STATUS_GET_LAST_MESSAGE && queue->last_valid) {
#ifdef ESP_DMX_V51_UNICODE
    if(!v51_queue_text_compatible(header,&queue->last))
      return rdm_write_nack_reason(dmx_num,header,RDM_NR_FORMAT_ERROR);
#endif
#ifdef ESP_DMX_V51_STATUS
    if (status_owner) {
      size_t n = v51_status_replay(dmx_num, driver, header, &queue->last);
      status_owner->queued_replay = n != SIZE_MAX;
      return n;
    }
#endif
    return rdm_queue_encode(dmx_num, driver, header, &queue->last, false);
  }
  rdm_queue_reply_t reply = {.pid = RDM_PID_STATUS_MESSAGE,
      .cc = RDM_CC_GET_COMMAND_RESPONSE, .type = RDM_RESPONSE_TYPE_ACK};

  if (status_type == RDM_STATUS_GET_LAST_MESSAGE) {
    // No prior response: report no status, without consuming a queue item.
    return rdm_queue_stage(dmx_num, driver, header, &reply, false);
  }
  if (!queue->count) {
#ifdef ESP_DMX_V51_STATUS
    if (status_owner)
      return v51_status_stage_page(dmx_num, driver, header, status_owner, status_type, false);
#endif
    if (status_type == RDM_STATUS_NONE)
      return rdm_queue_stage(dmx_num, driver, header, &reply, false);
    const rdm_parameter_definition_t *status = rdm_definition_get(
        dmx_num, RDM_SUB_DEVICE_ROOT, RDM_PID_STATUS_MESSAGE);
    if (status && status->get.handler) {
      rdm_header_t request = *header;
      request.pid = RDM_PID_STATUS_MESSAGE;
      size_t written = status->get.handler(dmx_num, status, &request, lease);
      if (!rdm_queue_capture(driver, written, header, request.pid, &reply)) return 0;
    }
    return rdm_queue_stage(dmx_num, driver, header, &reply, false);
  }

#ifdef ESP_DMX_V51_STATUS
  if (status_owner) driver->rdm.supported.next = 0;
#endif
  const rdm_queue_entry_t *entry = &queue->data[queue->tail];
  if (entry->cc != 0) {
    reply = (rdm_queue_reply_t){.pid = entry->pid, .sub_device = entry->sub_device,
        .cc = entry->cc, .type = entry->type, .pdl = entry->pdl};
    if (entry->pdl) memcpy(reply.pd, entry->pd, entry->pdl);
    return rdm_queue_stage(dmx_num, driver, header, &reply, true);
  }

  // Legacy PID notification: evaluate only a no-input root GET, never feed
  // the status request lease to an unrelated parameter handler.
  const rdm_parameter_definition_t *legacy = rdm_definition_get(
      dmx_num, RDM_SUB_DEVICE_ROOT, entry->pid);
  if (legacy && legacy->get.handler &&
      (!legacy->get.request.format || !legacy->get.request.format[0]) &&
      entry->pid != RDM_PID_QUEUED_MESSAGE &&
      entry->pid != RDM_PID_SUPPORTED_PARAMETERS &&
      entry->pid != RDM_PID_SUPPORTED_PARAMETERS_ENHANCED &&
      entry->pid != RDM_PID_STATUS_MESSAGE) {
    rdm_header_t request = *header;
    request.pid = entry->pid;
    request.pdl = 0;
    request.message_len = 24;
    size_t written = legacy->get.handler(dmx_num, legacy, &request, NULL);
    if (!rdm_queue_capture(driver, written, header, entry->pid, &reply)) return 0;
#ifdef ESP_DMX_V51_UNICODE
    size_t prefix,limit;
    if(!(header->message_count&1u)&&reply.type==RDM_RESPONSE_TYPE_NACK_REASON&&
        reply.pdl==2&&reply.pd[0]==0&&reply.pd[1]==RDM_NR_FORMAT_ERROR&&
        rdm_v51_label_layout(reply.pid,&prefix,&limit))
      return written; /* Keep notification for Unicode-capable poll. */
#endif
    return rdm_queue_stage(dmx_num, driver, header, &reply, true);
  }

  // Invalid legacy entry: explicitly report hardware fault, remove only if
  // that NACK is transmitted, so the queue cannot be wedged forever.
  reply.pid = RDM_PID_QUEUED_MESSAGE;
  reply.type = RDM_RESPONSE_TYPE_NACK_REASON;
  reply.pdl = 2;
  reply.pd[0] = RDM_NR_HARDWARE_FAULT >> 8;
  reply.pd[1] = RDM_NR_HARDWARE_FAULT & 0xFF;
  return rdm_queue_stage(dmx_num, driver, header, &reply, true);
}

bool rdm_register_queued_message(dmx_port_t dmx_num, uint32_t max_count,
                                 rdm_callback_t cb, void *context) {
  DMX_DRIVER_GUARD_OR_RETURN(dmx_num, false);
  DMX_CHECK(dmx_num < DMX_NUM_MAX, false, "dmx_num error");
  DMX_CHECK(dmx_driver_is_accessible(dmx_num), false, "driver is not installed");

  // Ensure max_count fits in uint16_t (queue->max_size is uint16_t)
  DMX_CHECK(max_count <= UINT16_MAX, false, "max_count exceeds uint16_t range");

  const rdm_pid_t pid = RDM_PID_QUEUED_MESSAGE;

  /* Serialize registration, including repeated registration. Parameter add
   * returns success for an existing PID without resizing its storage. */
  dmx_driver_t *const driver = _dmx_driver_guard.driver;
  if (!xSemaphoreTakeRecursive(driver->mux, portMAX_DELAY)) return false;
  rdm_queue_t *queue = driver->rdm.queue;
  if (queue == NULL && max_count == 0) {
    if (!dmx_parameter_add(dmx_num, RDM_SUB_DEVICE_ROOT, pid,
                           DMX_PARAMETER_TYPE_NULL, NULL, 0)) {
      xSemaphoreGiveRecursive(driver->mux);
      return false;
    }
  } else if (queue == NULL) {
    const size_t size = sizeof(rdm_queue_t) + sizeof(rdm_queue_entry_t) * max_count;
    if (!dmx_parameter_add(dmx_num, RDM_SUB_DEVICE_ROOT, pid,
                           DMX_PARAMETER_TYPE_DYNAMIC, NULL, size)) {
      xSemaphoreGiveRecursive(driver->mux);
      return false;
    }
    queue = dmx_parameter_get_data(dmx_num, RDM_SUB_DEVICE_ROOT, pid);
    if (queue == NULL) {
      xSemaphoreGiveRecursive(driver->mux);
      return false;
    }
    queue->max_size = (uint16_t)max_count;
    driver->rdm.queue = queue;
  } else if (queue->max_size != max_count) {
    xSemaphoreGiveRecursive(driver->mux);
    return false;
  }

  // Define the parameter
  static const rdm_parameter_definition_t definition = {
      .pid_cc = RDM_CC_GET,
      .ds = RDM_DS_NOT_DEFINED,
      .get = {.handler = rdm_rhd_get_queued_message,
              .request.format = "b$",
              .response.format = "b$"},
      .set = {.handler = NULL, .request.format = NULL, .response.format = NULL},
      .pdl_size = sizeof(uint8_t),
      .max_value = RDM_STATUS_ERROR,
      .min_value = RDM_STATUS_GET_LAST_MESSAGE,
      .units = RDM_UNITS_NONE,
      .prefix = RDM_PREFIX_NONE,
      .description = NULL};
  const bool success =
      rdm_definition_set(dmx_num, RDM_SUB_DEVICE_ROOT, pid, &definition) &&
      rdm_callback_set(dmx_num, RDM_SUB_DEVICE_ROOT, pid, cb, context);
  xSemaphoreGiveRecursive(driver->mux);
  return success;
}

/* Each port serializes its own sequence with the driver mutex. Keep it
 * across reinstall. A nonzero low byte identifies the port. */
static uint64_t timer_sequence[DMX_NUM_MAX];

size_t rdm_defer_response(dmx_port_t dmx_num, const rdm_header_t *header,
                          uint32_t delay_ms, uint64_t *token) {
  if (!token) return 0;
  *token = 0;
  DMX_DRIVER_GUARD_OR_RETURN(dmx_num, 0);
  if (!header || !delay_ms || delay_ms > 6553500u) return 0;
  dmx_driver_t *driver = _dmx_driver_guard.driver;
  if (!xSemaphoreTakeRecursive(driver->mux, portMAX_DELAY)) return 0;
  rdm_queue_t *q = driver->rdm.queue;
  size_t written = 0;
#ifdef ESP_DMX_V51_HIRES
  rdm_v51_timer_wire_t wire;
  if (!rdm_v51_timer_encode(delay_ms,header->message_count,
                             rdm_v51_flags_locked(driver),&wire)) {
    xSemaphoreGiveRecursive(driver->mux);
    return 0;
  }
#endif
  if (q && driver->is_enabled && !q->busy && !q->provisional &&
      q->active_request == header && header->pid &&
      header->pid != RDM_PID_QUEUED_MESSAGE && header->pid != RDM_PID_STATUS_MESSAGE &&
      timer_sequence[dmx_num] < (UINT64_MAX >> 8)) {
    if (q->count + q->reserved < q->max_size) {
      rdm_deferred_t *item = calloc(1, sizeof(*item));
      if (item && (item->entry.pd = malloc(RDM_PD_SIZE_MAX)) != NULL) {
#ifndef ESP_DMX_V51_HIRES
        const uint16_t units = (delay_ms + 99u) / 100u;
#endif
        item->entry.pid = header->pid;
        item->entry.cc = header->cc | 1;
        item->entry.sub_device = header->sub_device;
#ifdef ESP_DMX_V51_CONTROLS
        item->owner_sub_device = header->sub_device;
#endif
        item->entry.priority = UINT8_MAX;
        item->token = (++timer_sequence[dmx_num] << 8) | (dmx_num + 1u);
        q->provisional = item;
        ++q->reserved;
        const rdm_queue_reply_t timer = {
          .pid = header->pid, .cc = item->entry.cc, .sub_device = header->sub_device,
#ifdef ESP_DMX_V51_HIRES
          .type = wire.response_type, .pdl = 2,
          .pd = {wire.pd[0],wire.pd[1]}
#else
          .type = RDM_RESPONSE_TYPE_ACK_TIMER, .pdl = 2,
          .pd = {(uint8_t)(units >> 8), (uint8_t)units}
#endif
        };
        if (rdm_queue_encode(dmx_num, driver, header, &timer, false) == sizeof(q->timer_frame)) {
          written = sizeof(q->timer_frame);
          memcpy(q->timer_frame, driver->dmx.data, written);
          *token = item->token;
        } else {
          rdm_timer_finish_locked(q, false);
        }
      } else {
        free(item);
      }
    }
  }
  xSemaphoreGiveRecursive(driver->mux);
  return written;
}

bool rdm_response_pending(dmx_port_t dmx_num, uint64_t token) {
  DMX_DRIVER_GUARD_OR_RETURN(dmx_num, false);
  if (!token) return false;
  dmx_driver_t *driver = _dmx_driver_guard.driver;
  if (!xSemaphoreTakeRecursive(driver->mux, portMAX_DELAY)) return false;
  const rdm_queue_t *q = driver->rdm.queue;
  const rdm_deferred_t *item = q && driver->is_enabled ? q->waiting : NULL;
  while (item && item->token != token) item = item->next;
  const bool pending = item != NULL;
  xSemaphoreGiveRecursive(driver->mux);
  return pending;
}

bool rdm_complete_response(dmx_port_t dmx_num, uint64_t token,
                           rdm_response_type_t type, const void *pd, size_t pdl) {
  DMX_DRIVER_GUARD_OR_RETURN(dmx_num, false);
  if (!token || pdl > RDM_PD_SIZE_MAX || (pdl && !pd) ||
      (type != RDM_RESPONSE_TYPE_ACK && !(type == RDM_RESPONSE_TYPE_NACK_REASON && pdl == 2)))
    return false;
  dmx_driver_t *driver = _dmx_driver_guard.driver;
  if (!xSemaphoreTakeRecursive(driver->mux, portMAX_DELAY)) return false;
  rdm_queue_t *q = driver->rdm.queue;
  bool ok = false;
  if (q && !q->busy && driver->is_enabled) {
    rdm_deferred_t **link = &q->waiting;
    while (*link && (*link)->token != token) link = &(*link)->next;
    if (*link) ok = rdm_publish_locked(q, link, type, pd, pdl);
  }
  xSemaphoreGiveRecursive(driver->mux);
  return ok;
}

bool rdm_queue_push(dmx_port_t dmx_num, rdm_pid_t pid) {
  DMX_DRIVER_GUARD_OR_RETURN(dmx_num, false);
  if (!pid) return false;
  dmx_driver_t *driver = _dmx_driver_guard.driver;
  if (!xSemaphoreTakeRecursive(driver->mux, portMAX_DELAY)) return false;
  rdm_queue_t *queue = driver->rdm.queue;
  bool success = false;
  if (queue && !queue->busy && driver->is_enabled) {
    for (size_t i = 0; i < queue->count; ++i) {
      const rdm_queue_entry_t *entry = &queue->data[rdm_queue_index(queue, i)];
      if (entry->cc == 0 && entry->pid == pid) { success = true; break; }
    }
    if (!success) success = rdm_queue_insert(queue, (rdm_queue_entry_t){.pid = pid});
  }
  xSemaphoreGiveRecursive(driver->mux);
  return success;
}

bool rdm_queue_push_response(dmx_port_t dmx_num, rdm_pid_t pid,
    rdm_sub_device_t sub_device, rdm_cc_t cc, rdm_response_type_t type,
    uint8_t priority, const void *pd, size_t pdl) {
  DMX_DRIVER_GUARD_OR_RETURN(dmx_num, false);
  if (!pid || pid == RDM_PID_QUEUED_MESSAGE || pid == RDM_PID_STATUS_MESSAGE ||
      (cc != RDM_CC_GET_COMMAND_RESPONSE && cc != RDM_CC_SET_COMMAND_RESPONSE) ||
      (sub_device > RDM_SUB_DEVICE_WIRE_MAX &&
       !(sub_device == RDM_SUB_DEVICE_ALL && cc == RDM_CC_SET_COMMAND_RESPONSE)) ||
      (type != RDM_RESPONSE_TYPE_ACK && type != RDM_RESPONSE_TYPE_NACK_REASON) ||
      (type == RDM_RESPONSE_TYPE_NACK_REASON && pdl != 2) ||
      pdl > RDM_PD_SIZE_MAX || (pdl && !pd)) return false;
  dmx_driver_t *driver = _dmx_driver_guard.driver;
  if (!xSemaphoreTakeRecursive(driver->mux, portMAX_DELAY)) return false;
  rdm_queue_t *queue = driver->rdm.queue;
  bool success = false;
  if (queue && !queue->busy && driver->is_enabled && queue->count + queue->reserved < queue->max_size) {
    uint8_t *copy = pdl ? malloc(pdl) : NULL;
    if (!pdl || copy) {
      if (pdl) memcpy(copy, pd, pdl);
      success = rdm_queue_insert(queue, (rdm_queue_entry_t){
          .pid = pid, .sub_device = sub_device, .cc = cc, .type = type,
          .priority = priority, .pdl = (uint8_t)pdl, .pd = copy});
      if (!success) free(copy);
    }
  }
  xSemaphoreGiveRecursive(driver->mux);
  return success;
}

rdm_pid_t rdm_queue_pop(dmx_port_t dmx_num) {
  DMX_DRIVER_GUARD_OR_RETURN(dmx_num, 0);
  dmx_driver_t *driver = _dmx_driver_guard.driver;
  if (!xSemaphoreTakeRecursive(driver->mux, portMAX_DELAY)) return 0;
  rdm_queue_t *queue = driver->rdm.queue;
  rdm_pid_t pid = 0;
  if (queue && !queue->busy && queue->count && queue->data[queue->tail].cc == 0) {
    pid = queue->data[queue->tail].pid;
    rdm_queue_remove_head(queue);
  }
  xSemaphoreGiveRecursive(driver->mux);
  return pid;
}

uint8_t rdm_queue_size(dmx_port_t dmx_num) {
  DMX_DRIVER_GUARD_OR_RETURN(dmx_num, 0);
  dmx_driver_t *driver = _dmx_driver_guard.driver;
  if (!xSemaphoreTakeRecursive(driver->mux, portMAX_DELAY)) return 0;
  rdm_queue_t *queue = driver->rdm.queue;
  uint8_t count = queue ? rdm_queue_count_wire(queue, false) : 0;
  xSemaphoreGiveRecursive(driver->mux);
  return count;
}

rdm_pid_t rdm_queue_previous(dmx_port_t dmx_num) {
  DMX_DRIVER_GUARD_OR_RETURN(dmx_num, 0);
  dmx_driver_t *driver = _dmx_driver_guard.driver;
  if (!xSemaphoreTakeRecursive(driver->mux, portMAX_DELAY)) return 0;
  rdm_queue_t *queue = driver->rdm.queue;
  rdm_pid_t pid = queue ? queue->previous : 0;
  xSemaphoreGiveRecursive(driver->mux);
  return pid;
}
