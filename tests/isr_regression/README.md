# Production ISR host regression (fix 14/15)

Adapted from the Claude review harness for fix 06 (7d40dca50cd45472cfacbd0610a576218d43828d).
The extractor copies the current production `dmx_uart_isr()` at build time;
real RX pool, capture, RDM decoder, IO, controller and responder sources are compiled.
UART, FreeRTOS and timer/registry edges are deterministic single-thread mocks.
No claim of wire timing, cache/IRAM, multicore or ESP-IDF hardware validation.

Fix 14/15 integrate Claude's independent fix-08 bus-model tests (adapted,
not the old review's XFAIL expectations). The real controller and discovery
algorithm link against real io.c receive, pool and decoder, with only TX and
wait-sent symbols replaced via GNU objcopy. A timely no-BREAK observation
with no usable response is INVALID, not a proven collision. No fictitious
DMX frame or RDM UID is created. The suite checks all single-byte corruptions,
first-byte corruption at controller level, partial replies, late and unrelated
responses, pool pressure, tree bounds and an actual transient corrupted probe.
Persistent garbage is bounded by an explicit transaction-attempt budget;
existing APIs default to 4096 attempts. Budget exhaustion returns partial
results and can be detected through the new bounded API. Physical timing,
T2 spacing and responder deferred messages remain outside this model.

From the repository root:

```sh
CC=gcc sh tests/isr_regression/run_tests.sh .
CC=clang sh tests/isr_regression/run_tests.sh .
ESPDMX_STRICT=1 sh tests/isr_regression/run_tests.sh .
```

The first two commands require all fix-07 through fix-15 assertions to pass, and exactly two
explicit deferred assertions to XFAIL (B1 twice). Unexpected
failure, XPASS, or an unexpected/missing debt ID fails the job. The last command
is expected to fail until the B1 contract is resolved; the strict mode does not
suppress build or sanitizer errors. Remove each XFAIL by changing it to CHECK
and updating the corresponding debt counts when that defect is fixed.

Fix 07 hard checks: PDL 0/1/230/231 reaches mocked TX; 232/233/255/256/300/SIZE_MAX
rejected before TX buffer access with and without asserts; partial RDM frame
published with error, not valid request; overlength DMX visible in the same FIFO
chunk at capacity is rejected without changing learned size. Fix 10 explicitly
changes the later-IRQ overlength contract, as described below.
Both DMX-only and default paths, multi-byte FIFO overflow and maximum legal
DMX frame are covered. Existing fix 05/06 checks remain.

Fix 08: recognizable malformed DUB responses during an active controller DUB
transaction are published once as error frames, with actual start code and data;
no fabricated UID or ACK. Invalid delimiter, eight preambles, mask/checksum
failure, no duplicate publication, unrelated RDM and out-of-range UID are
covered. The controller test runs real rdm_send_request and ISR/decoder/pool
with a mocked transport boundary; the RX suite separately uses real io.c.
The original B2 XFAILs are hard checks. This is not complete collision detection:
first-byte corruption outside the DUB prefix class, partial responses without
BREAK/error, pool exhaustion, and actual electrical collisions still need
separate review and hardware evidence. Full discovery tree traversal is not
exercised. B1 short-frame completion remains deferred.
The B1 tests characterize the baseline, not an idle-detection contract.

Fix 09 separates response-free state-changing broadcasts (SET, DISC_MUTE and
DISC_UN_MUTE) from response-timed requests. The receiver and real responder
use the same eligibility predicate. Dispatch claims each broadcast sequence
once, and disable invalidates pre-disable broadcasts without invalidating
caller-owned leases. DUB and unicast remain subject to current identity and
response deadlines. A pending answerless request cannot be replaced by a
second task. The owning task must still call rdm_send_response once per
receive; a new receive by that owner intentionally abandons the old request.
A false response return for a broadcast does not mean dispatch failed.
The finite pool cannot guarantee delivery of arbitrarily long bursts.
The dispatch suite uses real ISR, pool, IO and responder with mocked parameter
handlers and transport/RTOS edges; it tests order, side effects, ownership,
manufacturer targeting, stale DUB/unicast, and no response. Real hardware
MUTE/UN_MUTE handlers, contention and electrical timing require further tests.

Fix 10 publishes a BREAK-armed non-RDM frame at exactly 513 bytes, including
start code, without waiting for the next BREAK. A later extra byte is discarded
and counted once in the internal saturating rx_dmx_trailing_overlength counter;
it cannot retroactively invalidate a delivered immutable frame. An overflow
already visible in the same FIFO read still rejects the frame. The distinction
is intentional, and therefore depends on the UART observation boundary. There
is no new buffer, timer, task, or polling. Short frames still require BREAK;
the two B1 short-frame XFAILs remain. Tests cover both RX modes, full-length
consumer delivery, pool exhaustion, late extra bytes while leased, recovery at
BREAK and no duplicate publication. Hardware timing remains unverified.

Fix 11: the independent DMX consumer probes bus direction and ownership
under the spinlock before attempting the driver mutex on an empty queue.
It revalidates under both locks before a physical TX-to-RX turnaround.
The production broadcast-dispatch harness injects a responder attempt at
the mutex-acquisition edge; the old empty RX poll suppresses dispatch.
The RX runtime test also checks 1000 empty polls, legitimate turnaround,
owner/TX exclusions, busy mutex, timeout and injected state changes between
probe and acquisition. This does not model actual multicore scheduling or
prove all sources of responder mutex contention are eliminated.

Fix 12: reject a non-RDM prefix in the controller's no-BREAK DUB capture
before any DMX pool reservation. Keep the start/activity observation, but
never manufacture a DMX frame or a discovery UID from these bytes. Arbitrary
noise is not proof of collision; a controller can still report NONE for such
an invalid prefix. Standard RDM prefix handling and BREAK-armed DMX are
unchanged. This is intentionally not a new collision-detection policy.
The real ISR/IO suite exercises wrong prefixes (including after ownership
ends), normal BREAK recovery, both DMX slots occupied, all slots occupied
with an RDM lease held, single-drop accounting, immutable queued/leased data,
and partial DUB recovery at BREAK or the next DUB TX_DONE. Incomplete DUB
capture can remain ACTIVE until a boundary; immediate timeout cleanup,
complete discovery traversal and physical collision handling remain open.
The runtime suite also injects disable after an RDM token take and registry
failure for both controller and non-controller acquisition, plus an orphaned
RDM token with no READY frame. These synthetic
state changes test defensive accounting, not real concurrent disable.
The two B1 short-frame XFAILs are unchanged.

Fix 13: normal RDM and queued-response controller tests inject complete wire
frames through the production ISR and use the real request and queue APIs.
They exercise ACK_TIMER (100 ms units), invalid timer PDL, NACK, overflow
chunk data, actual queued PID/CC/sub-device and raw payload, empty STATUS
ACK, wrong TN/UID and rejection of a wrong PID for ordinary GET. They do
not test deferred responder scheduling, exact last-message replay or
complete multi-packet assembly. Those require additional implementation.


Fix 16 adds generic SUPPORTED_PARAMETERS pagination with the production registry,
handler, dispatcher, encoder and receive path. The TX edges are simulated.
Tests cover 0/1/104/115/116/230/231/512 reportable PIDs, excluded entries,
local getter byte-count/copy contract, other PID/source/port/sub-device,
malformed requests, ALL GET, registry append, real extracted disable/enable,
encode and TX failure, TN wrap,
and 231-byte ACK/ACK_OVERFLOW versus oversize rejection (also NDEBUG).
The cursor only advances after confirmed TX completion. If a response was
physically delivered but completion was not confirmed, the controller must
restart the transfer; the protocol does not provide an explicit page index.
Registry append preserves the original prefix until the final ACK; appended
PIDs appear in the next enumeration. Removal of the addressed sub-device
invalidates continuation. Generic lists still describe the addressed registry;
application-specific identical sub-device capability lists and full 2025
conformance are separate work. ACK_TIMER/QUEUED_MESSAGE are unchanged.

Fix 17A adds a bounded responder queue for complete ACK/NACK responses.
The production dispatcher, queue handler, codec and simulated TX_DONE
exercise copied raw data, PID/CC/sub-device identity, priority and FIFO
ordering, duplicates, full capacity, last-message replay, empty status,
TX failure, lifecycle reset and port isolation. Legacy PID-only requests
remain supported for root GET handlers without input parameters.
Fix 17B adds explicit deferred completion. Neither host tests nor simulated
TX_DONE constitute physical timing validation.

In a unicast GET/SET handler, call rdm_defer_response(port, header, ms, &token)
using the original header. Return its nonzero encoded size directly. If it
returns zero, send an appropriate NACK (e.g. BUFFER_FULL for capacity).
Keep a separate token per operation and copy required input before returning.
After rdm_send_response succeeds, check rdm_response_pending(port, token)
before starting work. A replacement NACK can also be sent successfully.
The check is a snapshot. The application owns the work and must handle
invalidation even after a successful check. Finish every accepted operation
with rdm_complete_response(port, token, type, raw_pd, pdl) in task context.
Use an explicit two-byte NACK_REASON on failure. Completion publishes once
at priority 255. No driver worker or timer is added.

Fix 17C treats the rounded 100 ms units as an estimate. A poll at 120 ms
after a 100 ms estimate can still return an empty status. Completion at
150 ms publishes the real response, which remains available for replay
after dequeue. Only ready responses contribute to Message Count.
There is no automatic timeout. Applications must implement their own
watchdog if needed. Abandoned work holds a slot and memory until completion,
target removal, disable or delete. Each outstanding operation allocates
metadata and 231 PD bytes before encoding. The payload is retained through
dequeue or reset. Only one reservation per port is provisional during TX.
Multiple confirmed tokens can wait and finish in any order.

Local removal policy: pending requests for the removed sub-device become
queued NACKs with NR_SUB_DEVICE_OUT_OF_RANGE (0x0009). This is a driver
policy for target removal after ACK_TIMER. It does not claim that E1.20
explicitly mandates this particular sequence. Previously published replies
stay immutable. Re-registering the same number does not revive old tokens.
Reentrant removal of the active target is refused. Tests also cover a full
queue, unrelated tokens, failed TX, replaced responses and disable/enable.
STATUS_NONE handling is unchanged.

Fix 18 uses the production dmx_send_num and extracted UART TX_DONE path.
The host supplies deterministic timer wakeups, completion times and a mock
UART inversion edge. Check short and full frames, both DMX/RDM directions,
discovery with and without BREAK, the longer controller waits, disable/enable,
timeouts and early notifications. Controller BREAKs use a 1204 us minimum
plus one microsecond of quantization margin. The first send after installation
has no previous local BREAK. A fresh installation does not inherit timing
from a deleted instance. Responder timing stays request-relative.
Verify actual BREAK edges on a logic analyzer using repeated short frames
and mixed traffic. Host time does not measure electrical timing or ISR jitter.

### Fix 20A — responder TX diagnostics

The spacing test checks per-call rejection reasons, cleanup, and a successful
retry with no residual reason. A newer live EOP cannot move the snapshot
deadline. The warning reports request age at failure observation, including
any scheduling delay. It does not measure wire latency or establish its cause.
Normal polls and response-free broadcasts produce no TX failure warning.

### Fix 20B — optional responder timing

In a separate diagnostic build set CONFIG_DMX_RDM_TRACE_DEPTH in the DMX/RDM
menu (1–64 records per installed port). Default 0 compiles the feature out.
Use the same value in every translation unit and rebuild the entire component.
Budget depth times sizeof(rdm_response_trace_t) plus per-port bookkeeping,
one local record on the responder stack, timer reads and extra spinlock time.
The ISR reuses its existing time sample. No additional task or log is created.

Read from one task per port, preferably after a short measurement burst.
Keep draining bounded during live operation. Store or print outside the
responder path. Each successful pop consumes one record.

```c
#include "rdm/responder.h"
#if CONFIG_DMX_RDM_TRACE_DEPTH > 0
rdm_response_trace_t sample;
uint32_t overwritten = 0;
if (rdm_response_trace_pop(port, &sample, &overwritten)) {
  /* Copy into application storage for later analysis. */
}
#endif
```

The FIFO overwrites its oldest entry when full. Check the cumulative loss
counter (saturates at UINT32_MAX) before comparing distributions. Disable and
enable retain history. Reinstall resets it. Sequence, PID, CC, sub-device and
transaction number identify a request. All times are software observations
in microseconds since boot. Only subtract present, ordered timestamps.

| Interval | Interpretation |
|---|---|
| request_us to pending_us | RX completion observation to private snapshot |
| pending_us to dispatch_us | Delay until the responder has acquired the snapshot |
| handler_begin_us to handler_end_us | Handler including any preemption |
| attempt_us to tx_commit_us | TX checks and any minimum turnaround wait |
| tx_commit_us to tx_done_us | Final TX authorization to UART ISR observation |
| tx_done_us to result_us | Delay before the task records completion |

Zero means unavailable. Explicit leases have no pending_us. A missing handler
is possible for a generated NACK. The outcome is sent, answerless, no-tx,
stale-request, response-deadline or a fix 20A failure reason. A late interrupt
does not update an already published record. No record is made for absent,
malformed or foreign requests, pre-dispatch contention or requests discarded
by the receive path. These samples alone cannot prove scheduler preemption,
electrical timings, or the absence of lost requests. Compare trace-on/off
runs using external measurements before tuning the driver.

The depth-two regression drives the real extracted UART ISR and responder
with a simulated clock. It checks delayed task wakeup after TX_DONE, stale
and late requests, unconfirmed TX, answerless dispatch and FIFO overwrite.

### Fix 20C — trace validation

The host runner keeps the default build and exercises depths 1, 2, 32 and
64 with the production responder and extracted UART ISR. Each enabled run
writes more than twice the capacity, checking loss counts, FIFO order and
cleanup. The timer regression also tries cancelling TURNAROUND during BREAK.

The ESP-IDF workflow builds each target at the unchanged default (expected 0)
and depths 1, 32 and 64. The ELF probe retains driver install, responder and
UART ISR paths and checks the public trace reader against the selected depth.
Compare the same target's driver size at each depth with depth zero. The
reported trace storage is part of the driver, not an additional allocation.
These sizes exclude allocator overhead, task stack and application buffers.
IRAM symbol placement is not a cache-off execution test.

For hardware comparisons keep firmware, target, workload and logging fixed.
Use external timing for all variants, including depth zero. Count missing
responses separately and compare request-end to response-start percentiles
for matched requests. Do not infer this distribution from failure warnings
or TX_DONE. Record buffer overwrites and check trace overhead before tuning.

### Fix 22A — optional common SUPPORTED_PARAMETERS list

For a responder with the same manufacturer PID list on every sub-device,
register the prototype PIDs on root, retain the built-in root definition and
assign that definition to SUPPORTED_PARAMETERS on each participating
sub-device. During setup, before serving requests, check the return value of
`rdm_set_shared_subdevice_pid_range(port, 0x8001, 0x8200)`. This inclusive
range covers 512 channel IDs. Only registered entries are listed. The root
GET and local root getter omit those prototypes. Sub-device GETs use only
the matching root entries. Individual parameter handlers and address
validation remain the application's responsibility. Do not select this mode
when sub-devices require additional, different PID lists. A custom handler
does not automatically acquire this behavior.

The default (0, 0) keeps per-device enumeration. Changing either bound
resets any continuation. Reapplying the same bounds preserves it. Disable
and enable retain the selection. The shared list uses the existing 115-word
page buffer and TX-confirmed cursor. No per-sub-device copy is allocated.
The two PID bounds add four bytes of fields per port before alignment.

The host regression registers 512 sub-devices with a dynamic address each,
checks root exclusions and a trailing unrelated PID, then retrieves all
512 prototypes on sub-device 512 in five pages. It covers interrupted TX,
sub-device changes, range changes, invalid bounds and default restoration.
Host stubs do not establish device heap limits or response timing.

### Fix 22M — shared PID registration order

The responder suite also models the 11 baseline root PIDs and 1–104
channel prototypes used by the ESPHome component. It checks every root and
sub-device response with forward, reverse and odd-before-even registration,
and with one root prototype absent then added twice. The fixture supplies
the expected PID order independently. Both list-only and indexed lookup
are exercised, including the NDEBUG codec build. This adds 55,640 simulated
requests per overflow test invocation, with response metadata, payload,
checksum and lease cleanup checks. The test needs no ESPHome checkout.
The delayed registration case models the resulting register state; it
does not simulate a failed allocation or concurrent registrations.
Physical timing and complete ESPHome integration remain separate tests.

Fix 22N extends the Fix 22M shared manufacturer-PID registration-order matrix
from every count 1–104 to also cover 256 and 512 channels. Each sub-device's
complete list is read by repeated GETs, checking every page's PID order, ACK
versus ACK_OVERFLOW, header, PDL and checksum. Both index modes, four
registration orders and the delayed/duplicate prototype case remain covered.
The matrix executes 88,940 requests per responder test binary. The separate
RDM sub-device registry test reports host requested bytes and blocks at
104/256/512 devices for the 8-slot and 4-slot reserves. These figures are
not ESP32 heap measurements and exclude allocator metadata, driver/RTOS
objects, root payloads and ESPHome entities. Neither test establishes
hardware deadlines or enables more channels in ESPHome.

Fix22P: when BREAK and RX FIFO overflow are observed in the same IRQ,
a buffered short DMX prefix is delivered once with DMX_ERR_UART_OVERFLOW.
Its size is not learned. The BREAK still arms the next packet. Tests cover
both RX modes, pending FIFO data, pool pressure, an outstanding lease,
consumer error reporting and truncated RDM recovery. Already published
frames remain immutable. The two B1 expectations are unchanged.

### Fix22P conditional review and negative control

The consumer test inspects the RDM ready entry before rejection. ISR tests
cover overlength, empty and partial discovery capture, empty BREAK, and
the actual task notification arguments. The mock can inject one further flag at interrupt clear. It cannot establish physical flag order, FIFO contents at BREAK,
or real task scheduling. The isolated MSVC probe checks classification only.

Only the push from 77360720a81f8e2d25afcf52382a096550f21a23 on
feature/lossless-rx-frames runs the negative control. For each matrix compiler,
tools/check_fix22p_red.py extracts the Fix22N UART ISR into a temporary
directory and builds the two affected binaries with the candidate tests.
The checkout is never replaced. Reproduce from a checkout containing the
pinned Git object with CC=gcc or CC=clang and the following commands.

    python3 tests/isr_regression/tools/check_fix22p_red.py
    sh tests/isr_regression/run_tests.sh .

Source inspection predicts 18 failed ISR checks (16 buffered and two under
pool pressure), two failed consumer checks and one exact B1 XFAIL per binary.
The helper requires these identities and multiplicities, exit status 1 from
each binary and clean stderr. CI must confirm the prediction. The full
candidate suite remains mandatory, even if the negative control fails.

## Fix22Q + Fix22S | RX boundaries and interrupt ordering

[ANSI E1.11-2024](https://tsp.esta.org/tsp/documents/docs/ANSI%20E1.11%20-%202024.pdf),
sections 8.7-8.10, tables 6-7 and sections 9.1-9.3 allow variable packet
lengths and MARK between slots. A receiver must tolerate gaps below one
second within the packet timing limits. The driver uses these rules:

* A BREAK arms reception. A BREAK alone publishes nothing. A staged DMX
  start code with zero to 511 data slots is delimited by the next BREAK.
  At 512 data slots a valid frame is complete immediately. Another BREAK
  cannot publish it again. Error frames and RDM have separate rules.
* A previous size is descriptive. It cannot end a subsequent packet.
  No receive wait or arbitrary idle interval finalizes a short frame.
  Both historical B1 XFAILs still ask for delivery without a delimiter.
  They remain unchanged. The new hard checks exercise the safe contract.
* A caller timeout only means no available result. Signal loss concerns
  absence of a new reset sequence within the 1.25 s receiver window.
  The driver has no autonomous line-loss notification. It retains a short
  prefix until a delimiter or explicit disable. A prefix released on
  resumption can be old. Its BREAK observation is not the previous wire EOP.
  Applications must define output behaviour at boot, loss and recovery.
* F5. During ordinary RX, acknowledge sampled flags. At BREAK, sample errors
  again for the closing frame, then reset the FIFO and acknowledge its error
  latches before arming the new capture. A late overflow visible in the
  second snapshot keeps its existing error priority and prevents DMX length
  learning. Unsampled BREAK and DATA bits are left pending. Errors appearing
  after this clear use the ordinary error path, including with the first
  byte of a DMX or RDM frame. The mock injects events on both sides of the
  clear. FIFO reset and interrupt clear are separate UART operations.
  An error in that interval cannot be tied to a wire frame with the status
  bits alone. Repeated edges on a latched bit can still coalesce.
* During TX, receive IRQs drain the RX FIFO and acknowledge sampled RX
  flags without changing TX state. TX interrupts remain pending. A
  BREAK while SENDING cannot arm a receive frame or change the TX cursor.
* F6. The mock proves that bytes pending at the FIFO observation on BREAK
  are discarded, the staged prefix is delivered once, and that observation
  prevents length learning. DMX_OK describes the staged prefix in this path.
  It does not certify a complete wire frame. Whether discarded bytes were
  an old tail or a subsequent start code remains a hardware question.
  Verify this with a wire trace and ISR/FIFO observations before changing
  byte attribution. No new timer or ISR logging is used.
* Check the 1205 us controller floor (1204 us plus one tick of the us clock),
  the responder minimum of 176 us and the strict request age below 2000 us
  for a leased response. These are software observations. Validate direction,
  turnaround and timing on the bus. The host clock cannot establish jitter.

The lifecycle tests preserve a held lease while discarding active RX at
successful disable. The ISR-active gate rejects concurrent disable. The RCC
source test checks that shared UART clock/reset operations use the IDF lock.
It does not exercise registers, cross-core ordering or clock acquisition.

## Fix21 development validation

The subsequent Fix21 development series updates the timer backend,
target compatibility, transmission ownership and fault recovery.

The minimum supported ESP-IDF version is now 5.4.3.
The legacy ESP-IDF 4.x timer backend is no longer supported.

The experimental autonomous TX backend remains disabled by default.
Its validation includes timer ownership, BREAK/MAB state transitions,
timer-arm failures, direction restoration and recovery. Host tests
exercise deterministic state transitions and injected failure paths;
they do not reproduce physical UART timing or multicore scheduling.

Effective GPTimer cache-safe interrupt and IRAM control settings,
together with DMX ISR placement, are required for autonomous TX
capability. These settings alone do not prove complete cache-disabled
execution safety.

The RDM response header serialization optimization was checked
against the previous implementation using 1,012,290 comparisons
per compiler across GCC and Clang, with sanitizer coverage.
This is differential software evidence, not an exhaustive proof
of every possible header or physical response timing.

The functional baseline 791f135ff056286979f97c5ecdae488588de55e5
passed all seven ESP-DMX GitHub Actions workflows.

The two historical B1 short-frame expected failures remain.
Their presence does not change the documented BREAK-delimited
short-frame receive contract.

The compact task-context RDM IRAM optimization is a separate
candidate. Its instrumented A/B builds have passed compilation
and ELF placement checks, but independent hardware performance
validation remains pending.

Keep software regressions, target compilation, ELF placement,
hardware reliability and electrical protocol timing as separate
categories of evidence. A successful result in one category does
not establish the others.

See the repository README and CHANGELOG for the current
development status and remaining release requirements.
