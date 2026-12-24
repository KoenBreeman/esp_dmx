# ESP-DMX v5.0.0 development migration

## Raised minimum SDK
- ESP-IDF **5.4.3** or newer (5.5.x and 6.1.1 included)
- Arduino-ESP32 core packages: **compatibility with IDF 5.4.3 unverified** (3.2.0=IDF 5.4.1, 3.2.1=IDF 5.4.2). First cores with IDF >= 5.4.3 are **3.3.x (IDF 5.5.x)**. Prefer ESP-IDF component mode for strict 5.4.3.

## Removed
- ESP-IDF 4.x support and its legacy component dependency; the multicore IPC synchronization barrier is retained
- Legacy `timer_group` / `timer_idx` backend in `src/dmx/hal/timer.c`
- Dead preprocessor arm `ESP_IDF_VERSION_MAJOR < 5` in `service.h`
- Version-dependent `abort()` / `__unreachable()` split in `rdm/driver.c`

## Unchanged behaviour
- DMX / RDM protocol timing and deadlines
- UART FIFO thresholds, RX-pool ownership, mutexes and spinlocks
- ISR synchronization model
- Autonomous TX remains disabled by default
- Existing ISR placement policy under `CONFIG_DMX_ISR_IN_IRAM`

## Experimental transmission backend

The autonomous TX backend remains opt-in and disabled by default.
Existing applications should retain the legacy TX backend unless
deliberately testing the experimental implementation.

The backend requires compatible target hardware and effective
GPTimer cache-safe interrupt and IRAM control settings.
Successful compilation alone does not establish its timing
or cache-disabled safety.

`CONFIG_DMX_ISR_IN_IRAM` is an interrupt placement policy,
not a guarantee that the complete driver, SDK call paths
and application callbacks can execute with flash cache disabled.

The compact task-context RDM IRAM candidate is being validated
separately. No migration to that candidate is required for
the current functional baseline.

---

# Migrating to the new ESP-DMX receive architecture

**Development preview (planned v5.0.0, not released).** This guide describes the fork at driver commit [`791f135f`](https://github.com/KoenBreeman/esp_dmx/commit/791f135ff056286979f97c5ecdae488588de55e5). The version macros still report 4.1.0. Rebuild applications against the matching headers and library; do not mix binaries or internal driver structures from older versions.

## 1. Choose one receive model per port

| Application | Receive model | Configuration |
| --- | --- | --- |
| DMX receiver without RDM | `dmx_receive_dmx()` | `rx_dmx_only = true` |
| DMX receiver and RDM responder | `dmx_receive_dmx()` plus `rdm_receive_request()` / `rdm_send_response()` | `rx_dmx_only = false` (default) |
| Existing single-task DMX/RDM responder | `dmx_receive()` or `dmx_receive_num()` plus `rdm_send_response()` | `rx_dmx_only = false` |
| RDM controller | High-level RDM controller/discovery functions | `rx_dmx_only = false` |

Use a single DMX consumer and a single RDM request consumer per port. Never combine mixed reception (`dmx_receive()` / `dmx_receive_num()`) with independent consumers on the same port. Use the high-level controller API for controller transactions; do not consume its RDM responses from another task.

## 2. Install a DMX-only receiver

Set the policy **before** installation. This is a receive policy, not a way to turn an RDM controller or responder on and off at runtime. Disable/delete the existing driver safely and reinstall to change it.

```c
#include "esp_dmx.h"

bool install_dmx_receiver(dmx_port_t port, int tx, int rx, int rts) {
  dmx_config_t config = DMX_CONFIG_DEFAULT;
  config.rx_dmx_only = true;
  if (!dmx_driver_install(port, &config, NULL, 0)) {
    return false;
  }
  if (!dmx_set_pin(port, tx, rx, rts)) {
    // No receiver task or callback has been started yet.
    dmx_driver_delete(port);
    return false;
  }
  return true;
}
```

With RDM enabled, ordinary DMX can reserve two of the three 513-byte pool slots; RDM prefers slot 0 and may use either remaining free slot. With `rx_dmx_only = true`, all three slots can be used for DMX, and RDM start codes are ignored before reservation. Do not use any RDM controller or responder operations on a DMX-only port. This does not imply that every non-null start code is application DMX channel data: check the received start code.

## 3. Replace slot-count-driven reception with completed-frame reception

The `size` argument of `dmx_receive_dmx()` or `dmx_receive_num()` is a maximum snapshot copy length, **including the start code**, not an early-completion threshold. The receive call consumes a queued frame, even when requesting only part of its contents. Use `DMX_PACKET_SIZE_MAX` (513) to avoid truncating the snapshot. Do not pass zero as a copy limit. A return of zero does not necessarily mean a disconnected cable (for example, a zero-wait call may simply find no queued frame).

```c
#include "esp_dmx.h"

// Call from the application's single DMX consumer task.
bool read_channel(dmx_port_t port, unsigned channel, uint8_t *value) {
  if (channel < 1 || channel > 512 || value == NULL) {
    return false;
  }
  dmx_packet_t packet;
  size_t n = dmx_receive_dmx(port, &packet, DMX_PACKET_SIZE_MAX, 0);
  if (n <= channel || packet.err != DMX_OK || packet.sc != 0) {
    return false;
  }
  return dmx_read_offset(port, channel, value, 1) == 1;
}
```

The snapshot stays available for `dmx_read()`, `dmx_read_offset()` and `dmx_read_slot()` until replaced by another successful snapshot update or the driver is torn down. It is not a pointer to a live UART buffer. A separate `rdm_receive_request()` does not replace it. A short frame is not an error merely because it contains fewer than 512 data slots; never read absent channels as if they were fresh. Choose whether your application holds the previous value or marks an absent channel unavailable.

### Frame completion

- A BREAK-armed, error-free non-RDM frame at exactly 513 bytes can be published during the receive ISR without waiting for another BREAK.
- Short DMX frames normally become READY at the following BREAK. There is no learned-length or short-idle heuristic. A final short frame on an idle bus may not be delivered.
- An overlong frame detected before publication (including excess bytes in the same FIFO read) is rejected. Trailing bytes detected after a full-frame publication are discarded and counted internally once for that frame; previously delivered data cannot be retracted. No second frame is published for the trailing bytes.
- UART receive errors can produce error-marked frames. Always check `packet.err`. A malformed frame can also be discarded without a receive result.
- RDM uses its own length/checksum and discovery handling. A standard RDM message has a maximum of 231 parameter-data bytes (257 bytes total including checksum); a DUB response has a different format.

Publication and notification times are software ISR observations, not exact electrical end-of-packet measurements. FIFO thresholds, UART timeouts, scheduling and application processing all affect observed latency.

## 4. Event-driven reception without a polling loop

Register `dmx_set_rx_ready_callback()` in task context. A successful callback is a notification that DMX may be ready, not a lease, frame count or permission to access the ISR's buffers. Notifications can coalesce. Drain the queue, not the notification counter.

For example, the following FreeRTOS task uses a direct-to-task notification solely as its application wake hint. Install/configure the driver before starting the task. This task must not share the same notification slot with unrelated notification users; adapt the wake mechanism if necessary.

```c
#include "esp_dmx.h"
#include "esp_attr.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static void IRAM_ATTR on_dmx_ready(dmx_port_t port, void *context,
                                   BaseType_t *task_awoken) {
  (void)port;
  BaseType_t woke = pdFALSE;
  vTaskNotifyGiveFromISR((TaskHandle_t)context, &woke);
  if (woke == pdTRUE) {
    *task_awoken = pdTRUE;
  }
}

// Called by the DMX consumer task after installation.
// This example keeps the consumer and driver alive for the application lifetime.
void run_dmx_receiver(dmx_port_t port) {
  uint8_t frame[DMX_PACKET_SIZE_MAX];
  TaskHandle_t consumer = xTaskGetCurrentTaskHandle();
  while (!dmx_set_rx_ready_callback(port, on_dmx_ready, consumer)) {
    // Registration can fail while an ISR is active. Retry in task context.
    // In production, abort the startup if the driver becomes unavailable.
    vTaskDelay(1);
  }

  for (;;) {
    // Initial drain also finds frames queued before callback registration.
    dmx_packet_t packet;
    size_t n;
    while ((n = dmx_receive_dmx(port, &packet, sizeof frame, 0)) != 0) {
      if (packet.err == DMX_OK && packet.sc == 0 &&
          dmx_read(port, frame, n) == n) {
        // Process frame[1..n-1] in task context. Keep processing bounded.
      }
    }
    // A notification arriving between the empty check and this wait is retained.
    ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
  }
}
```

The ISR callback must be nonblocking and ISR-safe; when using IRAM interrupts, the entire callback call path and accessed data must be safe while flash cache is disabled. `IRAM_ATTR` alone does not establish that property. Do not call driver functions, allocate memory, log or block in the callback. The ISR handles yielding using `task_awoken`; the callback must not clear that flag. Use a valid callback context until unregistration succeeds. If the callback is used by a cooperative event loop instead of a dedicated task, limit the number of frames processed per invocation and arrange another wake if the budget is exhausted. For example, ESPHome uses its ISR-safe loop wake mechanism and a bounded drain rather than a dedicated DMX RX task.

For shutdown, arrange for the consumer to stop, unregister the callback (`dmx_set_rx_ready_callback(port, NULL, NULL)`, retry a failed call while the driver remains valid), wake any application wait, and wait for driver calls to finish before destroying the callback context or deleting the driver. Do not assume disabling/deleting the driver will wake an application notification wait. Do not tear down a driver with outstanding leases or active calls.

## 5. Run a separate RDM responder consumer

Install with the default `rx_dmx_only = false`. After RDM parameters have been registered, run the following in a single RDM task; it may coexist with the independent DMX consumer above (using the RDM-enabled configuration instead).

```c
#include "esp_dmx.h"
#include "rdm/responder.h"

void run_rdm_responder(dmx_port_t port) {
  for (;;) {
    if (rdm_receive_request(port, DMX_TIMEOUT_TICK)) {
      // Same task; process promptly, before the next receive.
      (void)rdm_send_response(port);
    }
  }
}
```

The receive call retains a private pending request; it releases the pool slot before dispatch. The same task must call `rdm_send_response()` before receiving again. The next receive by that task abandons the previous pending request. A false response result means **no response was sent**, not necessarily that the request was not processed. In particular, response-free broadcast SET, DISC_MUTE and DISC_UN_MUTE may perform state changes without transmitting. Do not blindly retry `rdm_send_response()` on false. Stale unicast and DUB requests are still subject to request identity and response timing checks; a new BREAK must not authorize a late response. A unicast UID with `RDM_SUB_DEVICE_ALL` is not a UID broadcast; preserve its response semantics.

Keep handlers short and avoid slow application work before dispatch. The driver enforces a response timing limit based on its observation of request completion, not a guarantee of exact wire timing. The current development version discards or rejects requests that cannot safely be processed; it does not guarantee delivery of every RDM request during contention or bursts.

Custom parameter handlers that receive a request lease should use `rdm_read_pd_with_lease(port, lease, format, destination, size)` from `rdm/include/driver.h`. The lease is borrowed during the handler; never store the pointer, release it yourself or use it after dispatch. `rdm_send_response_with_lease()` is an internal implementation detail in this revision, not a public application API.

## 6. Before replacing a working installation

- Rebuild using matching headers and a pinned fork commit. `DMX_CONFIG_DEFAULT` leaves the new flag false; aggregate initializers should initialize it explicitly.
- Use one consumer model per port, and remove old application buffer-sharing and slot-count completion assumptions.
- Check frame size, start code and error status before publishing sensor values. Track signal loss with an application-level timeout since the last valid frame; an empty zero-wait receive is normal.
- Measure latency from the last slot to application processing on real hardware. Test full and short frames, mixed DMX/RDM, discovery, broadcasts, unicast GET/SET, `RDM_SUB_DEVICE_ALL`, bus disconnect/reconnect, pool saturation, and sustained traffic under load.
- Verify memory/stack use and RDM timing under contention. Review malformed and partial DUB behavior and LP-UART targets separately. Retain the previous firmware as a rollback option.

The host regression suite and firmware builds are software evidence, not proof of hardware reliability. See [README](README.md#testing-and-verification) and [CHANGELOG](CHANGELOG.md) for the current verification state.

## 7. Migrate RDM sub-device registration and transactions

Register sub-devices contiguously from 1 and remove them in reverse order. Install actual parameter definitions on implementing devices; a root prototype or a supported PID list is not a handler. The local 512-device cap is distinct from controller wire addressing. The optional index changes lookup only, not ownership or ordering.

ALL SET excludes root. Validation must complete before any participating value changes. Custom `validate_all` and `apply_all` hooks require non-mutating validation and infallible apply under the port mutex. Do not perform flash access, wait for another task or acquire fallible resources during apply. A lost ACK does not undo committed RAM values; flash persistence is separate.

Use `dmx_parameter_copy_snapshot` for coherent owned values and their generation. Integrations must use the same source for channel assignment and RDM GET, retain pending publication generations, and guarantee the existing loop wakes after commit. A delayed wake must publish the latest generation. Do not add a polling task merely to compensate for an unproven wake path.

LANGUAGE 0x0000 restores the registered default. Explicitly register any additional supported language codes using `rdm_register_language_with_capabilities`. Enhanced discovery supports whole-record paging; controller callers must provide sufficient capacity and inspect both the return value and ACK.

See the [RDM transaction and integration contract](docs/Fix22U-RDM-contract.md) for details. Verify physical timing, target memory and application integration separately before release.
