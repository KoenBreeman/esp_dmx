# Standalone applications and ESPHome integration

Start with the [provider integration contracts](r183-85-integration.md) for
feature flags, registration, and lifecycle. The C examples below use the
public API without ESPHome. They do not provision a network manager, OTA
backend, persistence service, UART, scheduler, or transport.

| Release | Example | Application owner |
|---|---|---|
| v5.2 | [List interfaces from an owner snapshot](../examples/provider_contracts/network.c) | Supply stable interface IDs and the same immutable snapshot through `rdm_v52_register_network` for wire GETs. Register only PIDs the owner can answer. |
| v5.3 | [Admit a firmware transfer and reconcile an abort](../examples/provider_contracts/firmware.c) | Initialize once with positive boot proof. Authenticate the transport and pass exact epoch, principal and monotonic transfer ID. The owner performs reservation, flash writes, image verification and local activation. |
| v5.4 | [Admit and collect a routed read](../examples/provider_contracts/gateway.c) | Use the existing controller and its published scan. Retain the upstream call identity and result buffer until the ticket is consumed; cancellation alone does not collect. |

### Network shutdown with commissioned SET

Use the existing application gate to stop mutations first. Cancel unexecuted
work, or account for the durable outcome of any operation already started.
Publish the terminal result with `rdm_complete_response` while its exact token
is pending. Retry publication, not mutation. If the driver invalidated the
token (for example during disable), account for the lost reply explicitly.
Remove the provider with the exact original ops after provisional and waiting
network replies are drained or invalidated. Already queued completed responses
own their bytes and remain collectible after provider removal. Do not free the
owner context until removal succeeds or driver teardown has completed.

`LIST_INTERFACES` is a single ACK of six-byte records (maximum 38); do not
silently truncate or paginate. A structurally valid but out-of-range GET
selector is not a format error. For current IP settings, ESPHome remains
read-only and uses its selected-interface snapshot from network owner events.
Do not enable `ESP_DMX_ENABLE_V52_NETWORK_SET` for a product without a durable
exclusive settings owner (including active/staged readback, rollback and
restart recovery).

### Firmware recovery

`v53_product_status` is local. `v53_product_progress` requires the exact
authenticated identity. The optional `v53_product_recover_abort` is likewise a
local-owner API, but not a remote operation. Call it only after the owner has
reconciled the exact epoch and transfer ID. Its proof runs on the original
provider context and must attest to durable cleanup, released update exclusion,
and unchanged boot selection; a mere status bit or an RDM UID is not proof.
The library does not replay `abort`, resume flash writes or release a backend
lock. It retires the principal, preserves the transfer ID high-water mark, and
never reopens a closed product. Committed or uncertain activation cannot be
cleared by this API.

ESPHome retains its reboot-parked exclusion on ambiguous reservations and
failed cleanup; it does not call the recovery API. The ordinary OTA backend,
verification and boot policy are unchanged. Firmware wire activation remains
off: no authenticated FTC ingress and response-before-activation execution
boundary is configured.

### Gateway response ownership

Admission uses the controller scan that produced the published inventory, not
the view generation. An admitted ticket keeps that view pinned. A busy sink
retains the ticket; uncertain downstream outcomes additionally need exact-slot
proof that late replies cannot attach to another request. A sink must only
return success once it has consumed the result. Do not drive the controller
from the sink or proof callback.

The [ESPHome per-call API example](../../ESPHome_fork_v5-next/tests/components/dmx/r182-api-response.yaml)
uses its native response-only action and original call identity. It is not the
older shared-sensor example. Upstream wire proxy remains off: that transport
must own the original request, endpoint mapping, reply lifetime and
downstream reconciliation. A route ticket cannot confer UART ownership.

See the [remaining requirements and compatibility matrix](r186-89-validation.md).
