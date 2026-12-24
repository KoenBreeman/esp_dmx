# Changelog

This changelog starts with the receive-architecture development series of the ESPHome fork. For earlier history, see the [repository commits](https://github.com/KoenBreeman/esp_dmx/commits/feature/lossless-rx-frames). Entries describe the implemented changes, not a claim that every target or protocol case has been validated on hardware.

## Unreleased — planned 5.0.0

Functional baseline: [`791f135ff056286979f97c5ecdae488588de55e5`](https://github.com/KoenBreeman/esp_dmx/commit/791f135ff056286979f97c5ecdae488588de55e5) (2026-12-24). The library still identifies itself as 4.1.0. No 5.0.0 release or tag is implied.

### Added

- Experimental autonomous DMX transmission using the GPTimer
  backend, disabled by default. Runtime capability checks and
  target-specific SDK requirements apply.
- Extend host validation for autonomous TX state transitions,
  timer failures, ownership and recovery.
- Extend target build coverage for the updated UART and GPTimer
  implementations.


- Add enhanced RDM supported-parameter discovery, controller fallback to classic, and coherent parameter snapshots with a write generation (Fix22U). See [RDM transaction and integration contract](docs/Fix22U-RDM-contract.md).
- Validate ALL SET before committing its subdevice values, exclude the root and retain committed state when the ACK is lost. Register subdevices contiguously, decouple local storage from wire addresses, and echo the requested address in out-of-range NACKs.
- Restore LANGUAGE to the registered default on a wire SET of `0x0000`. Advertise the configured language capabilities and use the addressed values for DEVICE_INFO.

- Exercise 104, 256 and 512 ESPHome-shaped sub-device registries, indexed and list-only, with requested-allocation accounting, duplicate registration, removal and recreation. Extend shared PID wire-page tests to 256 and 512 channels (22N). Host allocation counts exclude target allocator overhead, application objects and wire timing; no production defaults or channel limits are changed.

- Cover ESPHome-style shared SUPPORTED_PARAMETERS lists for 1–104 sub-devices, registration order, delayed root prototypes and duplicate registration with and without the index (22M).

- Test the production QUEUED_MESSAGE controller wrapper across raw ACK and ACK_OVERFLOW payload lengths, including transport errors and empty replies. Extend host ISR coverage for queue response identity, ACK_TIMER, NACK and sub-device boundaries.

- Optional per-port sub-device index via `dmx_sub_device_set_index_capacity(port, highest)` in `dmx/include/parameter.h`. Zero keeps list-only lookup. Allocation failure preserves the current lookup mode. Device ownership and enumeration order are unchanged.

- Add opt-in shared manufacturer PID enumeration for the built-in SUPPORTED_PARAMETERS responder (fix 22A). The root hides shared prototypes, and sub-devices page through them in registration order. Per-device enumeration remains the default.

- Exercise responder trace wraparound at depths 1, 2, 32 and 64 on host. Verify ESP-IDF trace linkage, per-port sizes and UART ISR placement at default depth, 1, 32 and 64 (fix 20C).

- Optional per-port RDM responder timing FIFO (fix 20B). Set CONFIG_DMX_RDM_TRACE_DEPTH to 1–64 for a diagnostic build. Default 0 removes the trace API, storage and sampling. See tests/isr_regression/README.md for interpretation.

- RDM responder TX failures now report a per-call reason and request age at observation from the original receive snapshot. Timing limits are unchanged.

- Independent DMX and RDM receive paths: `dmx_receive_dmx()`, `rdm_receive_request()` and the existing same-task `rdm_send_response()` dispatch API.
- ISR-safe DMX-ready notification registration with `dmx_set_rx_ready_callback()`, for event-driven application scheduling.
- Installation-time `dmx_config_t.rx_dmx_only` policy. Default is false; enabling it ignores RDM receive traffic and allows DMX to use all three pool slots.
- A fixed three-slot RX pool with separate DMX/RDM READY FIFOs, validated leases, sequence identities, internal drop accounting and driver-owned snapshots.
- Deterministic host regressions covering the extracted production UART ISR and real receive, pool, RDM decoder, controller and responder paths, with mocked hardware/RTOS boundaries.

### Changed

- Raise the minimum supported ESP-IDF version to 5.4.3.
  Remove the legacy ESP-IDF 4.x timer backend.
- Preserve receive and responder ownership contracts while
  refining timer and transmission handling.
- Streamline RDM response header serialization. The optimized
  implementation was compared against the previous encoder
  using more than two million host comparisons across GCC
  and Clang.
- Refine UART compatibility for newer ESP-IDF targets,
  including ESP32-P4, ESP32-C5 and ESP32-C61.


- Store dynamic sub-device values of 1–4 bytes in the parameter allocation when possible. Keep separate storage as a fallback and retain existing root, static and non-volatile ownership rules.

- Reserve RX storage using the actual first received start code; BREAK alone does not reserve a pool slot. Do not retry allocation repeatedly for later chunks of a dropped frame.
- `dmx_receive_num()` limits the snapshot copy size rather than completing a frame at an application-requested slot count. `dmx_receive()` requests the full 513-byte maximum. Legacy mixed reception remains available with a single consumer.
- Publish completed, BREAK-armed, non-RDM DMX universes at 513 bytes without waiting for the following BREAK (fix 10). Short frames still normally complete at BREAK; no learned-length or idle-gap assumption.
- RDM request identity and completion observation are separate from subsequent DMX traffic. Controller transactions own their response stream and release the bus mutex while waiting; stale or unrelated responses are filtered.
- Preserve eligible response-free UID broadcasts across subsequent DMX frames or RDM requests (fix 09). Targeted SET, DISC_MUTE and DISC_UN_MUTE may be dispatched once without a response. Unicast and DUB remain subject to current request identity and timing.

### Fixed

- Restore transmit direction state during autonomous BREAK/MAB
  timer failures and timer-arm failures.
- Tighten autonomous TX capability checks using effective
  GPTimer and DMX ISR configuration values.
- Preserve synchronization and teardown barriers during
  updated timer and UART handling.
- Correct target-specific UART clock, baud-rate and configuration
  synchronization handling.


- Fix22Q/S/R/T: tighten responder request validation, ownership and transaction handling; retain existing synchronization and lifetime protections.
- Fix22W: serialize RX/TX state transitions, recheck ownership after decode, and preserve TX progress during RX and sniffer handling. Notifications occur outside the port spinlock.
- Fix22V: reject invalid address writes without changing stored values; validate LANGUAGE, RESET_DEVICE and discovery mute storage outcomes before acknowledging success.

- Reject changes to an already registered RDM sensor count before writing to the original sensor array. Same-count registration preserves readings and can refresh the callback context (22K).

- Publish an implicitly created sub-device only after its first parameter succeeds. Failed registration frees the unpublished device and leaves existing devices intact (22I).

- Read the MAC-derived RDM device ID without an unaligned 32-bit load during driver installation.

- RX buffer ownership, first-byte capture, lifetime and cleanup races addressed in the receive-architecture series.
- DMX starvation from unconsumed RDM frames on receive-only ports when DMX-only mode is selected (fix 06).
- Reject RDM parameter-data lengths above 231 before narrowing or transmission; flag truncated RDM at BREAK and prevent invalid overlength DMX from updating learned size (fix 07, subject to the fix 10 publication contract below).
- Preserve recognizable malformed DUB data during an expected controller discovery response as error-marked activity, rather than treating it as silence or a valid UID (fix 08).
- Reject replay of consumed answerless broadcast sequences and protect pending requests from replacement by another task (fix 09).
- Ignore excess bytes after an already published full DMX frame and record a separate internal trailing-overlength count; do not mutate a delivered frame or publish a duplicate (fix 10). Overlength detected before publication is still rejected.
- Host harness controller-task ownership and missing mocks corrected after fixes 08/09.
- Avoid the bus mutex on an empty independent DMX receive when no physical turnaround is needed (fix 11). Recheck ownership and direction before any actual turnaround.
- Reject non-RDM prefixes in the no-BREAK controller DUB capture before reserving a DMX slot (fix 12). Preserve the activity observation without claiming that arbitrary noise is a valid discovery response or proof of collision.

- Correct controller ACK_TIMER conversion to 100 ms units (fix 13). Accept a different response PID/command class/sub-device for GET QUEUED_MESSAGE while retaining transaction number and both UID checks. Retrieve the actual raw parameter data, including an empty STATUS_MESSAGE ACK, instead of treating it as a PID word.

- Preserve timely no-BREAK DUB activity independently of buffer reservation (fix 14). Report INVALID when a corrupted, incomplete or dropped reply leaves no usable frame. Silence, late-only traffic and decoded unrelated/out-of-range replies remain distinct. No extra frame storage or synthetic UID is introduced.
- Bound the iterative discovery search by attempted transactions, including retries, initial UN_MUTE and MUTE (fix 15). Existing APIs default to 4096 attempts and warn on budget exhaustion; the bounded callback API reports the budget stop separately. Results may be partial. Skip manufacturer broadcast UIDs at singleton MUTE leaves and report devices only after a successful MUTE ACK with valid parameter length.

- Paginate the generic SUPPORTED_PARAMETERS response (fix 16): up to 115 reported PIDs per page, intermediate ACK_OVERFLOW, final ACK; excluded minimum PIDs do not consume page space. Continuation advances only after TX completion. Reject oversize ACK input before narrowing and accept PDL 231. The local getter reports required bytes and copies only whole PIDs that fit.

- Responder QUEUED_MESSAGE ready-response storage (fix 17A): preserve PID, command class, sub-device, response type and raw parameter data; priority ordering with FIFO ties, TX-confirmed dequeue and last-response replay. Legacy PID notifications remain supported for root GET handlers without input data. Deferred ACK_TIMER reservation/completion is not included.

- Add opt-in responder ACK_TIMER reservations (fix 17B). Commit only on confirmed transmission, then complete by token through QUEUED_MESSAGE. The original expiry policy is superseded by fix 17C. Update source regression checks for the TX-confirmed dequeue introduced in 17A.

- Enforce controller BREAK spacing on short DMX packets and transitions to RDM requests (fix 18). Use the later of the existing turnaround limit and 1204 us plus one microsecond of clock margin since the previous local controller BREAK. Preserve responder timing and no-BREAK discovery responses.
- Explicit internal timer ownership for turnaround, BREAK, MAB and controller response-start observation (fix 19). Cancel only the matching phase; retain absolute alarm guards and reset timer ownership on disable.

- Treat ACK_TIMER as an estimate (fix 17C). Add rdm_response_pending() to check confirmed tokens. Applications must explicitly complete work, including failures. Removing a target sub-device queues SUB_DEVICE_OUT_OF_RANGE for its unfinished requests and invalidates their tokens.

### Compatibility and migration

- Existing `dmx_receive()` / `dmx_receive_num()` and `rdm_send_response()` remain public; the timing and size semantics of receive have changed. The new APIs are not interchangeable with mixed reception on the same port.
- `dmx_config_t` has an additional field and internal driver layout has changed: rebuild from source against the matching headers.
- Custom RDM handlers should read the supplied lease with `rdm_read_pd_with_lease()`. Use the public `rdm_send_response()` wrapper, not the internal lease dispatch routine.
- `rdm_ack_t` now exposes the actual response command class and sub-device. `rdm_queued_message_t` contains the response metadata and raw PD (up to 231 bytes); rebuild callers and use its PDL, not the return value, to distinguish a zero-length ACK. Classic and enhanced supported-parameter continuation and deferred responder queue support are available; consult the transaction contract and the individual API contracts for capacity, completion and fallback rules.
- See [Migration guide](MIGRATION.md) for examples, task ownership, event notification, shutdown and frame-error semantics.

### Current verification

- All seven ESP-DMX workflows passed at commit `791f135f`.
- The current validation series includes 27 CTest tests per
  compiler, ISR regression tests and targeted timer,
  autonomous TX and RDM serialization checks.
- Physical timing and extended hardware reliability remain
  separate release requirements.
- The compact IRAM optimization is not integrated into this
  baseline. Independent A/B hardware validation is pending.

### Historical verification at Fix22U

- Fix22U local validation: GCC and Clang each passed 24/24 CTest tests in regular and ASan/UBSan builds; 169 targeted checks per compiler; 17 ISR binaries with 16,131,049 passing assertions per compiler, exactly two known B1-XFAILs and no XPASS. The 104/256/512 sub-device matrix passed with leak checking. These are host results, not target timing or heap measurements.
- The preceding combined Fix22Q/S/R/T/W/V commit `7b0da7e2` passed all seven workflows, including the latency toolkit. Check [Fix22U Actions](https://github.com/KoenBreeman/esp_dmx/actions?query=branch%3Afeature%2Flossless-rx-frames) for the exact candidate's target results.
- Historical validation follows; it does not certify the current candidate.

- All six [GitHub Actions workflows](https://github.com/KoenBreeman/esp_dmx/actions) passed: RX Pool, RDM Lease, RDM Sub-device, RDM Controller Queue, ISR regression (GCC/Clang), ESP-IDF Build.
- ESP-IDF 5.3.2 build matrix: ESP32, ESP32-S3, ESP32-C3, ESP32-C6, ESP32-H2 passed. A target build does not prove operation of every UART peripheral.
- Separate ESPHome integration using this exact ESP-DMX SHA: ESPHome 2026.12.0-dev / ESP-IDF 6.1.1 configuration and compilation passed for ESP32, ESP32-S3, ESP32-C3. ESPHome test fixtures are not a complete RDM/hardware validation matrix.
- The subsequent fix 11 commit `64c9c0965e6bfce83f8f5c7268d4f441f3965ca8` also passed all six workflows. Fix 12 is a separate development change; validation of the earlier hardware candidate is not validation of fix 12.
- Fix 12 (`4333d7a23dcd57265d99caa483c478392519e331`) passed all six workflows. Fix 13 adds controller-side response regressions; this was an intermediate development milestone.
- Two expected short-frame (B1) assertions remain in the host harness; strict mode intentionally reports unresolved debt. See [regression harness](tests/isr_regression/README.md).

### Before release

- Complete independent final review and hardware testing, including receive latency, CPU usage, pool saturation, RDM response timing, simultaneous DMX/RDM activity, LP-UART and flash/cache-disabled ISR behavior.
- Investigate safe short-frame completion, additional malformed/partial discovery-response cases, mutex contention and full RDM queued-message/ACK_TIMER/ACK_OVERFLOW integration coverage.
- Decide whether any remaining limitations are acceptable and document them; update version metadata, publish a tag and roll out only after release approval.

## Earlier releases

Version 4.1.0 remains the version reported by the development tree at the baseline above. This file does not reconstruct historical release dates or claim a separately published fork release. Consult the commit/tag history and the [original ESP-DMX project](https://github.com/someweisguy/esp_dmx) for earlier releases.
