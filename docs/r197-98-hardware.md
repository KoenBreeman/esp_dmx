# r1.98 - Bench acceptance plan

Use one controller, one addressable responder at a time for fault cases, a
terminated DMX line and a differential analyser (record resolution at most
1 us). Connect controller and responder direction signals if possible.
Repeat on ESP32 and ESP32-S3 with identical UART pins per board, transceivers,
baud, payload, driver features, TX interval and instrumentation. Treat
r1.96 and H56/H57 as preliminary controls, not final baseline approval.

| Stage | Procedure and pass criteria |
|---|---|
| Host | Record compiler, sanitizer results, YAML positive/negative outcomes and all source-selection profiles. No additional failed assertions, sanitizer findings or changed B1 XFAIL policy. |
| Compiler/target | Build each authorised matrix row separately. Capture source and lock digests, ELF/map, relocations and flash/IRAM/DRAM totals. Require zero undefined or unexpected feature symbols; no newly flash-resident code/data reachable from an IRAM ISR while cache is off. No unexplained increase in disabled-feature RAM/flash. Record every retained enabled-feature delta before proceeding. |
| Enumeration/interoperability | At 8 and 104 legacy child loads, compare exact discovered UID and contiguous child inventory and required PID/readback against configured fixtures. Test normal and empty discovery, removal/reinsert and standalone personality/count/footprint/address consistency. Run strict byte 512/word 511 edges; root and siblings must not change on a single-child SET; valid standard ALL-call must not mutate root. Broadcasts must be silent. |
| Loss and lifecycle | At least 100 runs per fault: no response on first/all attempts, late/foreign/malformed reply, unexpected ACK_TIMER, ambiguous SET, cancel before service/during native operation, shutdown/restart. With retries 0 send once at most. With retries 1 send at most twice and only for proven loss, with fresh TN; never send a SET, queue poll or continuation as a retry. Expect exactly one terminal result, no stale publication, no leaked leases or route pins and no automatic SET reissue. |
| Streaming and timing | Capture at least 10,000 normal exchanges per target and load. Require zero CRC/checksum/slot integrity failures on unmodified frames, zero unexpected frame loss or missed configured TX deadlines. Measure RDM EOP to SOP at the correct port: responder 176 us to 2 ms and controller acceptance up to 2.8 ms under E1.20-2025 Tables 3-2/3-4. Use appropriate DUB SOP, BREAK/MAB and direction/turnaround measurements; software timestamp or wakeup data alone is not wire proof. |
| Latency and soak | Measure p50/p95/p99/max and raw event counts for DMX inter-frame interval, service and response latency, with the same sample size and load for A/B. Proposed promotion gate: no matched baseline p99 increase above one analyser sample and zero deadline violations. Run at least 30 minutes per load and an 8-hour worst-case soak, with no reset, watchdog event, monotonic loss of free heap, stuck owner/ticket or stack overflow. Record task stack high-water and minimum free heap at boot, after negotiation, and after stress/teardown; leave at least 1 KiB of stack headroom on participating tasks as a proposed bench gate. |

Keep intentional drops separate from unexplained losses. Compare resource
and timing results only for like-for-like target, compiler, config, payload
and workload. The last approved baseline, if different, requires matched
replay. Reuse historical H56/H57 build receipts and raw electrical captures
only where those exact inputs match. LAT releases and K-series logs give
analysis/measurement methodology, not proof of the new source's timing.
The named `release_check.py` and `latency_gate.py` were not located in the
checkout or inspected Synology package. Use the available LAT tooling under
`tools/latency` with recorded versions and keep the raw CSV/trace input and
gate output; do not claim those two convenience scripts were executed.
