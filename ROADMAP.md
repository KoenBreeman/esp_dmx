# ESP-DMX v5 development roadmap

This is the development roadmap for `feature/v5-next`, not a release announcement. Development checkpoints are not release tags. Release scopes are reviewed independently; host results do not establish physical acceptance.

## Release overview

| Release | Scope | Current status |
| --- | --- | --- |
| v5.0.0 | Lossless RX, frame ownership, timing and lifecycle | Separate frozen release candidate; final release gates remain applicable |
| v5.1.0 | RDM session and owner contracts, controller transactions, discovery, responder controls and subdevices | Development preview; target and hardware validation pending |
| v5.2.0 | Owner-backed network configuration and transaction boundaries | Development preview; durable owner and target validation pending |
| v5.3.0 | Generic File Transfer codecs and transfer ownership | Development preview; wire activation remains disabled |
| v5.4.0 | Inventory, endpoints, properties and routing ownership | Development preview; target scale and retirement validation pending |

## v5.1.0 — RDM core, controller and subdevices

- Preserve frame leases, snapshots, timing and existing UART ownership.
- Use one controller engine: asynchronous submission does not imply asynchronous physical wire transactions.
- Bounded immediate GET retry is opt-in and disabled by default; no automatic SET replay.
- Keep standalone standard responder addressing separate from ESPHome legacy custom-PID/Number ownership and its 104-channel contract.
- Validate discovery, timeout, cancellation, correlation, addressing, streaming integrity and resource parity on ESP32 and ESP32-S3.
- Resolve full-inventory replacement and reconcile common baseline discovery/lifecycle corrections. Live address readback is not proof of restart persistence.

## v5.2.0 — Network configuration

Use native providers and explicit transaction boundaries with the necessary v5.1 session/owner prerequisite. Writable configuration requires an exclusive durable product owner. Stock ESPHome writable network configuration is not claimed. Validate capability selection, rollback, persistence, interface identity and event ordering.

## v5.3.0 — File Transfer

Keep portable codecs and transfer/abort contracts independently selectable. Target OTA adapters require reviewed durable authorization and shared backend ownership. No wire activation or unsupported ingress is claimed. Validate recovery, SDK abort and boot-state settlement separately.

## v5.4.0 — Inventory and routing

Use bounded inventory, properties, policy and controller ownership interfaces. Declare only required v5.1 dependencies. Validate generation handling, replacement, continuation, terminal delivery, route retirement and per-port timing. API routing is not transparent wire forwarding.

## Validation and release process

Historical GCC/Clang, sanitizer and host fixture evidence exists. Target linkage, consumed dependency provenance, physical timing, cache-off behavior, resource parity and endurance require separate evidence. Preserve known expected failures as such. Each release needs a scoped source diff, feature selection, dependency receipt and applicable acceptance gates. Combined profiles supplement rather than replace independent release validation.

ESP-DMX owns protocol and generic adapters; ESPHome retains product networking, OTA, entity state, persistence and scheduling. ESPHome integration is reviewed separately. No release date or hardware pass is implied by this roadmap.
