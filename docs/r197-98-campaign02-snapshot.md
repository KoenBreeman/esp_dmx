# Campaign 02 execution ledger

r1.83-85: exposed exact network-provider removal and durable apply recovery,
firmware close and recovery status, and a standalone gateway ticket reused by
the configured ESPHome controller. See [integration](r183-85-integration.md),
[traceability](r183-85-fields.csv) and [validation](r183-85-validation.md).
Existing ESPHome product interfaces and approved-baseline gates are unchanged.

r1.80-82: completed the read-only network shutdown and owner-event handoff,
closed OTA lifecycle admission and abandoned flash ownership, and configured
a connection-correlated native API gateway read. See [traceability](r180-82-fields.csv)
and [validation and remaining dependencies](r180-82-validation.md). Writable
settings, authenticated FTC ingress and upstream RDM proxy remain gated.

r1.77-79: seeded network owner reads and tied durable work to the RDM
completion and shutdown paths; removed self-conflicting ESPHome OTA
lock acquisition; connected the configured local gateway to a bounded
read ingress. See [traceability](r177-79-fields.csv) and
[validation](r177-79-validation.md). Writable network provisioning and
authenticated FTC and upstream RDM wire ownership remain product gates.

r1.74-76: later-release work resumed independently of v5.0.0 baseline
reconciliation. The [campaign validation](r174-76-validation.md) records
the network mutation guard, OTA principal retirement and gateway
quarantine collection. The commissioned product-owner and physical gates
remain open. See [traceability](r174-76-fields.csv).

|ID and requirement|Existing path|Gap and required behavior|Contract|Test and acceptance|Dependency|State|
|---|---|---|---|---|---|---|
|A1 5.1 field rules|150 controller shapes|Validate remaining selectors and ACK fields|E1.20 and E1.37-1/5|Valid and invalid vectors per form with no state leakage|Local PDFs|IN_PROGRESS|
|A2 5.1 provenance|P15-P18 hashes|Trace renamed code and historical validation scripts|P01-P24 archive|All artifacts accounted by role|Runner sources|IMPLEMENTED|
|A3 5.1 registration|native components|Reconcile application and provider reachability|PID catalog|Each form has explicit status|Owner registration|READY|
|B1 5.2 snapshot|STA and ETH service|Reject inconsistent owner reads and lease races|ESPHome interface lifecycle|Regression using existing fixtures|V52_NETWORK|IN_PROGRESS|
|B2 5.2 writes|journal and gate|Durable manual IP, apply, restore and recovery|Network product contract|Proof across restart required|Commissioned writable config owner|EXTERNALLY_BLOCKED|
|C1 5.3 lifecycle|OTA provider and session|Terminal reporting and lock recovery|ESPHome OTA and E1.37-4|Wrong principal, replay, abort tests|Existing product gate|IN_PROGRESS|
|C2 5.3 wire enable|disabled FTC|Proof of trusted principal, image and boot|Product admission|Signed production candidate|Product trust anchors and recovery policy|EXTERNALLY_BLOCKED|
|D1 5.4 entities|inventory sensor and binding|Surface downstream terminal failures through entity lifecycle|Controller owner|Timeout, recovery and OFF|ESPHome service|VALIDATED|
|D2 5.4 leases|pinned view|Audit failed scans, stale completions and retry|Endpoint generation|No stale routing or leaked pins|Existing transaction engine|IN_PROGRESS|
|E1 host review|existing host tests|Validate touched production paths|ASan/UBSan|Both compilers and diff checks|A-D increments|IN_PROGRESS|
|E2 target|retained exporter|Bundle five profiles and verify identities|Synology|Bytewise verification and target checks|Substantial production milestone|IMPLEMENTED|

## Validation links
r1.45-47 controller domains, journal gate and read dispatch in tests/r138_adapters.py
and tests/r145_gate.py. r1.48 bundled export frozen. r1.49-52 changes after
that export include field semantics, lifecycle, reservation fault handling,
sensor recovery, scan leases and immutable request selector checks.
Focused GCC/Clang enabled and disabled ASan/UBSan PASS. The complete historical
source matrix remains under review. Earliest open task A1 provider field checks.

r1.55 A1 validated ten E1.37-5 field rules across eight forms. See docs/r155-fields.csv and docs/r1.55.md. A1 remains open for other forms.

r1.56 A1 validated 10/10 controller checks in six forms. Next 0641 SET PIN and 0642 GET selector. See docs/r156-fields.csv and docs/r1.56.md.

r1.57 A1 validated 10/10 independent checks in six forms. Both r1.56 executable entries closed. Two lock upper bounds require addressed state counts. 90 forms await field classification. See docs/r157-fields.csv and docs/r1.57.md.

r1.58 A1 reviewed 20 of 90 forms in matrix order. Ten new controller checks across eight forms passed. 70 unreviewed. Next 0054 20 METADATA_JSON_URL. Two lock bounds deferred. See docs/r158-fields.csv and docs/r1.58.md.

r1.59 A1 reviewed 20 of 70 forms. Ten new controller checks validated in three GET forms. 50 unreviewed. Next 00D4 20 DEVICE_INFO_OFFSTAGE. Four packed forms have follow-up work. Two lock upper bounds remain deferred. See docs/r159-fields.csv and docs/r1.59.md.

r1.60 A1 reviewed 20 of 50 forms. Ten independent contracts passed across five forms. All four r1.59 packed follow-ups addressed. 30 unreviewed. Next 0405 30 DEVICE_POWER_CYCLES. See docs/r160-fields.csv and docs/r1.60.md.

r1.61 A1 reviewed 20 of 30 forms. Ten new controller requirements passed across five forms. All three r1.60 controller follow-ups closed. 10 unreviewed. Next 1030 30 CAPTURE_PRESET. See docs/r161-fields.csv and docs/r1.61.md.

r1.62 A1 reviewed the final 10 of 150 forms. Ten controller requirements implemented and validated in seven forms including the r1.61 result enumeration follow-up. Zero unreviewed and zero open independent items in the enumerated PID follow-up queue. Both lock upper bounds remain deferred. Runtime evidence and A3 remain open. See docs/r162-fields.csv and docs/r1.62.md.

r1.63 A3 focused native responder evidence passed 10 scenarios across 14 forms. A1 closed at 150/150 reviewed. Two lock ceilings deferred. Next independent RC is ESP-DMX v5.1.0. Hold unrelated v5.2.0, v5.3.0 and v5.4.0 development until external readiness. See docs/r1.63.md and docs/r163-fields.csv.

r1.64 A3 passed 10 targeted scenarios. Eight exercise installed responders across 10 command forms. Two exercise owner rejection across three forms. Both compilers passed 1882 ON and 30 OFF assertions. Identify off/event delivery and live COMMS_STATUS still need their application owners. A1 closed. Two lock upper bounds deferred. See docs/r1.64.md and docs/r164-fields.csv.

r1.65 | ESP-DMX v5.1.0 | external validation preparation, external candidate pending

Eight targeted host requirements in two grouped production regressions. GCC and Clang
ASan/UBSan each passed 70 ON and 10 OFF checks. ESPHome DMX host 22/22 and
configuration 4/4. UART diagnostics and unit number are opt-in. Application
registration, scheduler execution and physical recovery still require target evidence.
Identify needs an application action and preflight before accepting SET. Two lock
ceilings remain deferred. Controller review stays closed at 150 forms. See
docs/r1.65.md and docs/r165-fields.csv. Preserve r1.55-r1.64 evidence.

ESP-DMX v5.1.0 r1.66 | focused host checkpoint | external validation on hold

N29-N38 cover ten host contracts in four native fixture cases and one ESPHome integration case.
GCC and Clang ASan/UBSan each passed ON 53 and OFF 25. ESPHome DMX passed
23/23 linked and 22/22 default. Four configuration expectations passed.
The real interval retried the latest staged value. IDENTIFY_TIMEOUT remains
disabled. Keep the two lock ceilings deferred. The 150-form field review stays closed.
See docs/r1.66.md and docs/r166-fields.csv. Preserve r1.55-r1.65 evidence.

## Independent r1.66 review and baseline reconciliation

The consolidated review and BR-01 through BR-11 reconciliation ledger are in
[r1.66-independent-optimization-review.md](r1.66-independent-optimization-review.md).
They record candidate identity, evidence, affected paths, acceptance and approval
status. Reconcile the final approved v5.0.0 baseline before cumulative v5.1.0
validation; preserve validated optimizations and reuse candidate corrections
rather than independently reimplementing them. No final baseline or integration
approval is implied.

|Task|Required behavior and acceptance|State|
|---|---|---|
|R66-BASE|Resolve BR-01 through BR-11 against the approved v5.0.0 baseline; freeze identities, flags and matched evidence before cumulative validation.|BLOCKED: baseline approval pending|
|R66-RX|Preserve BREAK-driven short-DMX completion and both B1 XFAILs; withdraw the proposed inactivity interrupt. Assess incomplete RDM diagnostics separately from DMX completion.|IN_PROGRESS: requirement and target evidence pending|
|R66-PERF|Preserve r1.65 alignment and r1.66 extra-byte accounting. Measure diagnostic checksum scan with feature compiled out, runtime off and runtime on; retain ownership and timing contracts.|IN_PROGRESS: matched target evidence pending|
|R66-IDENTIFY|Bind real application action with pre-mutation admission, existing clock/scheduler, explicit callback ownership and deferred event retry; validate failure, reentry and teardown.|IN_PROGRESS|
|R66-PERSIST|Validate multiple dirty PIDs, failures, retries, latest-value preservation, ordering, restart and readback using existing fixtures and APIs.|IN_PROGRESS|
|R66-ISOLATION|Prove standalone v5.1 source, flags and link closure while preserving all v5.2-v5.4 implementation and evidence. Treat package metadata as an authorized release-step concern.|IN_PROGRESS|

The review records a confirmed DISC_MUTE reserved-bit defect, inherited timing
counterexamples, missing unapproved candidate corrections, potential
performance regressions and unverified hardware behavior separately. Historical
checkpoints and manifests remain unchanged; no builds or tests were run for
this documentation update.

## r1.67b Identify integration

The [r1.67b checkpoint](r1.67b.md) records the authorized asynchronous
application-action architecture and its current incomplete status. The
[requirement matrix](r167b-fields.csv) remains pending. In particular, the
existing unicast deferred queue and synchronous timeout callback do not by
themselves establish safe action, response and lifecycle ownership.
No Identify implementation or r1.67b-specific validation is complete.
Do not enable IDENTIFY_TIMEOUT or claim release readiness on this evidence.

## r1.67b.1 Identify operation ownership

The [continuation checkpoint](r1.67b.1.md) records a bounded, externally
serialized Identify operation owner and focused sanitizer tests. The owner
is not yet connected to responder dispatch, ESPHome actions, deferred
responses, timeout execution or lifecycle hooks. These integration
requirements remain open; IDENTIFY_TIMEOUT must not be enabled on this
partial evidence.

## r1.67b.2 Identify deferred completion continuation

The [checkpoint](r1.67b.2.md) and [matrix](r167b2-fields.csv) record
guarded unicast start and completion primitives and focused sanitizer
evidence. Admission in the test is fixture-only: production Identify
dispatch, application actions, broadcast/ALL, timeout and lifecycle
integration remain open. IDENTIFY_TIMEOUT must not be enabled on this
partial evidence. Preserve the baseline reconciliation ledger and all
protected optimization and B1 contracts.

## r1.67b.3 Registered Identify integration

The [implementation checkpoint](r1.67b.3.md), [matrix](r167b3-fields.csv)
and [validation record](r1.67b.3-validation.md) cover registered Identify
unicast and answerless broadcast admission, committed GET and deferred
responses, cancellation, and an opt-in ESPHome C++ action and timeout
binding. Unicast ALL with independently bound subdevices is explicitly
rejected rather than claiming atomic application execution. No new YAML
option, dependency ref, firmware build, physical output or wire timing
evidence. Preserve the previous immutable snapshots and keep baseline
reconciliation, the two B1 XFAILs, and target validation open.

## r1.67b.4 Local Identify automation

See the [technical checkpoint](r1.67b.4.md), [matrix](r167b4-fields.csv)
and [validation record](r1.67b.4-validation.md). YAML is opt-in and uses
explicit confirmation. Timeout requires inline YAML confirmation.
Bound multi-target Identify ALL fails closed; native timeout ALL is
tested separately. Keep baseline reconciliation and hardware validation
open. Do not reuse the live ledger as evidence; use the versioned snapshot.

## r1.67c COMMS_STATUS

The [software checkpoint](r1.67c.md) closes the redundant diagnostic
checksum traversal in BR-10; malformed-PDL diagnostic compatibility,
BREAK-driven RX, tail accounting and both B1 XFAILs are protected.
Matched target performance and approved-baseline reconciliation remain open.

## r1.67d Release isolation and Identify follow-up

The [software checkpoint](r1.67d.md), [isolation matrix](r167d-isolation.csv)
and [combined validation](r1.67cd-validation.md) record the standalone profile,
answerable singleton Identify ALL_CALL and optional controller lock bounds.
Keep independent multi-target Identify fail-closed. No baseline approval,
firmware validation, or physical action proof was obtained.

## r1.86–89 Standalone and cross-release follow-up

[r1.86](r1.86.md) corrects network selector responses and records provider
shutdown ordering. [r1.87](r1.87.md) allows exact abort recovery by a locally
proven owner, without changing ESPHome quarantine. [r1.88](r1.88.md) preserves
gateway ticket ownership and removes duplicate inventory validation.
[r1.89](r1.89.md) records independent and combined selection and the
optimization boundary. See [traceability](r186-89-fields.csv),
[application examples](r186-89-integration.md), and
[validation and remaining requirements](r186-89-validation.md).

## r1.90–93 Original roadmap reconciliation

[r1.90](r1.90.md) adds hostname validation on the existing controller and
native responder paths. [r1.91](r1.91.md) extends standalone FTC codecs
without changing OTA or enabling firmware wire activation. [r1.92](r1.92.md)
adds endpoint change counters without changing responder inventory pinning or
the route ticket. [r1.93](r1.93.md) links the [original roadmap matrix](r190-93-closure.csv),
[PID detail](r190-93-protocol.csv) and [acceptance evidence](r190-93-validation.md).

## r1.94–96 Controller and subdevice preview

[r1.94](r1.94.md) adds opt-in loss retries for known immediate GETs and
owner-side transaction counters. [r1.95](r1.95.md) aligns standard child
start-address handling with DEVICE_INFO without changing ESPHome's legacy
channel model. [r1.96](r1.96.md) records the local bench preview and the
separately selectable FTC codecs. See the [requirement matrix](r194-96-fields.csv)
and [validation record](r194-96-validation.md).

## r1.97–98 Technical closure and Synology source candidates

[r1.97](r1.97.md) exposes the immediate GET retry policy in ESPHome,
closes the incidental ACK_TIMER poll path for opted-in reads, and adds
the portable FTC INITIATE SET decoder. [r1.98](r1.98.md) records the six
preliminary packages and proposed r1.99 build matrix. See the
[requirement delta](r197-98-fields.csv), [validation record](r197-98-validation.md)
and [physical gates](r197-98-hardware.md).
