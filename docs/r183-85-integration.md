# Standalone provider integration (v5.2-v5.4 development)

Use an ESP-IDF component build pinned to the intended source revision. The
feature switches below are CMake options; include the listed headers directly.
None depends on ESPHome. Keep each provider and its context alive until it
is removed or its driver/owner has finished. Do not call application-owner
APIs from an ISR, install a second owner for the same resources, or enable
an option merely to advertise unimplemented functionality.

## v5.2: Network owner (ANSI E1.37-2)

- With `ESP_DMX_ENABLE_V51_SESSION` and `ESP_DMX_ENABLE_V52_NETWORK`, use
  [`native_network.h`](../src/rdm/v52/native_network.h) and
  [`rdm_v52_owner.h`](../src/rdm/v52/rdm_v52_owner.h). Install the driver and
  register `v52_network_ops_t` with an explicit PID mask and stable root
  interface identities. The driver copies the ops table, not the context.
  Supply a coherent immutable snapshot through `acquire`/`release`; no
  networking I/O, blocking, or driver reentry in those callbacks. Report
  only facts the owner can verify; a default route cannot identify the
  selected interface or distinguish staged from active configuration.
- To opt into SET, also select `ESP_DMX_ENABLE_V52_NETWORK_SET` and register
  the existing queued-message service. Reserve an application slot without
  mutating networking; record the exact token on `arm`, release the slot on
  `abort`, and use the existing `rdm_send_response` completion boundary.
  Only schedule work when `rdm_response_pending` proves the token reached
  the waiting queue. Serializing the owner, auth changes and teardown
  with application mutation is the application's responsibility.
- In the application task use the bounded
  [`v52_apply_job_t`](../src/rdm/v52/rdm_v52_apply.h), zero-initialized before
  first use. Rebind only when empty and the previous owner is quiesced.
  Check authorization before admitting work. Use `v52_apply_run_guarded` to
  recheck authorization, live token, interface identity and connectivity
  immediately before `execute`, after `begin` reserves. `begin` must not
  change networking. False means it proved no outstanding reservation;
  true with zero ticket means uncertainty and cannot execute.
  The owner must verify the requested staged or active state and verify
  rollback separately. For fallible durable finalization initialize via
  `v52_apply_init_durable` with `finish` instead of the legacy, infallible
  `ops.end`. Only report success for a verified,
  durably finalized outcome. Use `v52_apply_cancel` before execution, and
  retry `rdm_complete_response` only, not the owner operation, if publication
  is temporarily busy. Account for a vanished token explicitly.
- After accounting for the result, release the job with the exact token;
  an ambiguous result stays quarantined. `v52_apply_recover` requires
  the same token and positive owner proof of recovery, and never replays
  mutation. Reconcile retained durable state before initializing on boot.
  Stop application admission and drain or account for owned jobs before
  calling `rdm_v52_unregister_network` with the original ops. Removal fails
  for an unrecognized provider or a reserved/waiting network response.
  Completed responses own their bytes and remain available. On successful
  removal there are no driver callbacks referring to the removed contexts.

ESPHome retains its existing read-only configuration. Writable settings
there still need an exclusive durable settings owner rather than a second
network manager or raw netif calls.

## v5.3: Firmware lifecycle owner (ANSI E1.37-4)

`ESP_DMX_ENABLE_V53_TRANSFER_CORE` selects
[`rdm_v53_transfer.h`](../src/rdm/v53/rdm_v53_transfer.h). No dependency on
v5.2 or on a responder PID registry. Use the `v53_product_*` interface from
one serialized owner, with authenticated principal, restart epoch, monotonic
transfer ID, bounded offset and positive boot proof. Never use an RDM UID as
an authenticated identity. The owner supplies authorization, durable flash
reservation, writes, image verification, local activation permission and
abort proof. The digest metadata is not itself proof of trust.

`v53_product_progress` requires the exact authenticated identity;
`v53_product_status` is for the local owner and reports whether an abort or
activation outcome remains uncertain, or activation committed. Do not expose
the local status as an unauthenticated service. On shutdown call
`v53_product_close`; only reversible transfers are aborted, and no new transfer
can enter. An uncertain final outcome is not permission to retry; reconcile
actual persistent state and the boot target before starting another lifetime.

ESPHome reuses the ordinary ESP32 OTA backend and its single update lock.
Ordinary non-DMX OTA is unchanged. Ambiguous DMX reservations and activation
outcomes retain update exclusion until reboot; neither the library's status
query nor cleanup releases that exclusion. FTC wire activation is disabled
without a commissioned authenticated ingress, durable journal and image policy.

## v5.4: Gateway transport owner (ANSI E1.37-7)

Use `ESP_DMX_ENABLE_V54_INVENTORY_CORE`, the v5.1 session and owner options,
and [`rdm_v54_route.h`](../src/rdm/v54/rdm_v54_route.h). Select
`ESP_DMX_ENABLE_V54_CONTROLLER_INVENTORY` when parsing downstream
endpoint-inventory replies. The header-only route ticket provisions no
second engine, task, queue or transport.

On the existing controller task, bind one `v54_pinned_t` inventory to the
proper downstream controller and endpoint before admitting traffic. Publish
validated sorted UID storage with `v54_publish_inventory`; keep endpoint
and controller bindings fixed while tickets exist. Pass the downstream scan
generation recorded at publication (not the inventory view generation);
admission rejects a stale scan. Reserve one caller-owned zero-initialized
`v54_route_ticket_t` per bounded continuation. `v54_admit_route` pins the view
and admits the existing controller transaction; any rejection rolls back
its pin. The upstream owner holds the request identity and the result buffer
until `v54_collect_route` consumes the result. A busy sink retains both slot
and pin; `v54_cancel_route` requests cancellation but does not collect.
An uncertain downstream result needs exact-slot proof excluding late
replies before it can retire. During the sink/proof callbacks do not
directly mutate the engine, inventory, ticket or caller buffer; a callback's
reentrant collect/cancel of the same ticket is rejected.

The [ESPHome per-call API example](../../ESPHome_fork_v5-next/tests/components/dmx/r182-api-response.yaml)
uses its existing action context and the same controller ticket. This is
not the older shared result sensor example, and not upstream RDM proxying.
A wire transport owner must retain the original upstream addressing,
operation and continuation identity, map the exact endpoint, own response
publication and prove downstream reconciliation. Use the existing DMX/RDM
scheduler and timing budget; this contract does not confer UART ownership.

See [implementation and validation](r183-85-validation.md) and the project's
[standards inventory](standards138.json).
