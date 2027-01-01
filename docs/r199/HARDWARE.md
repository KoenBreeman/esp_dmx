# r1.99 local and RamsetTV physical acceptance

No tests in this table have been run. Compile evidence, firmware loading,
electrical captures, and human acceptance are separate. Do not load firmware
without separate authorization. Start with one controller, one responder,
a terminated line and the analyzer. Record transceiver, cable, termination,
board/revision, pinout, timebase and analyzer resolution (at most 1 us).
Use the existing ESP32/ESP32-S3 bench and checked transceiver direction
wiring. An Atom Lite result is not automatically equivalent to the
`esp32dev` fixture; S3 DevKitC-1 measurements are reusable only with
matching source, build, wiring and load.

| Step | Bench procedure and acceptance |
|---|---|
| 1. Bind evidence | Record source and firmware SHA256, matrix ID, target, sdkconfig, lock, controller UID/child, responder firmware, exact wiring and workload. Use r1.96 only as an A/B source reference; repeat with the final approved v5.0.0 lineage when available. Start with 2 children, then existing legacy 8/104 fixtures; the bundled two-child YAML is not the 104-child load. |
| 2. Discovery and inventory | Run empty bus, then one responder, then removal/reappearance. Capture discovery and independently query root `DEVICE_INFO`, child count, and each child's identity, footprint, personality and `SUPPORTED_PARAMETERS`; correlate UID, subdevice and transaction numbers. Use the archived native example or external OLA/RDM tool to perform one-off discovery and raw PID reads, recording which controller sent them. No phantom UID, duplicate child or orphaned response. |
| 3. Addressing | Read and SET root and individually addressed child `DMX_START_ADDRESS` on the standard responder. Confirm child footprint 2 and valid boundary 511; invalid 512 must not change it. Legacy ESPHome keeps custom PID/Number ownership: test byte 512, word 511, one invalid attempt above the word bound, and readback after restart. Test individual, broadcast and standard ALL_CALL separately; require no reply to broadcast and no unintended root/sibling mutation. Do not treat legacy custom ALL_CALL as a multi-child standard SET. |
| 4. Retry and timeout recovery | Compare matched retry-0/1 Wave B controllers bound to a known immediate GET. Capture 100 trials each for first loss, all losses, late response, foreign response, malformed reply, unexpected ACK_TIMER and ambiguous SET. Count original requests/retries/terminals; expect at most 1/2 attempts respectively, a fresh transaction number for a qualified retry, zero replayed SET or continuation, and one terminal result per admission. After clearing quarantine/owner reconciliation as applicable, the next request must succeed without stale completion or a stranded RX lease. Do not infer proof of no mutation after an ambiguous SET. |
| 5. Counters and lifecycle | Record admitted/actions/replies/retries/no_response/terminal[] deltas through the existing optional caller-owned stats where available; compare with wire counts. Log terminal state transitions, not as a substitute for event counters. Exercise restart, cancellation before service, and shutdown while wire execution is outstanding without forcing unbind/delete across task ownership. No stuck owner, ghost reply, or excess wire attempts. |
| 6. Streaming and physical timing | Stream a deterministic sequenced DMX payload during RDM. Use a second receiver/analyzer to count all intended frames, missing/duplicate frames, CRC/checksum/slot integrity failures and deadlines. Separate intentional RDM insertion/drop from corruption. Require zero unexplained drops/corruption and zero missed configured deadlines. Measure differential-line EOP→SOP and direction transitions; regular responder 176 us to 2 ms and controller observation window up to 2.8 ms under E1.20-2025 Tables 3-2/3-4. Use discovery-specific SOP/DUB/BREAK rules, not the regular response window. Never substitute software timestamps for line timing. |
| 7. Latency and endurance | For each matched workload, collect at least three paired runs of 10,000 consecutive samples per metric for the original latency gate. Report p50/p95/p99/p99.9/max and losses/misses. Freeze tolerances and metric definitions before capture; retain the r1.98 proposed p99 limit (one analyzer sample) unless a reviewed release policy defines otherwise. Run at least 30 minutes per load and an 8-hour worst-case soak; record unexplained drops, resets, watchdog, heap minimum/trajectory and participating stack headroom (proposed minimum 1 KiB). Review flash code/data and dedicated/shared IRAM/DRAM from the maps separately. |

**Observability boundary:** The stock preview times periodic GETs and
publishes terminal state, but it does not expose per-event counters or a
remote SET control transport. For counter/cancellation trials attach
zero-initialized lifetime-stable `v51_tx_stats_t` before start using
`DMXStaticController::set_transaction_stats()`, then sample it in the serialized
owner context. Trigger selected SETs through the existing application owner
or use the external RDM tool for responder-only SET trials. Label any
instrumented or API-enabled configuration as a separate fixture with its
own hashes; do not treat it as an unmodified matrix image. Missing hooks or
fault injection equipment leave the corresponding rows NOT RUN.

**Execution boundary:** Application submission and transaction tickets
are asynchronous. Issued native wire actions are synchronous in today's
driver, including turnaround, TX completion and response observation.
Do not report enqueue latency as end-to-end wire latency, infer concurrency
from API return, or try to detach the driver's task-bound lease.

## Results and historic gates

Use `bench-results.csv` as an index, not as input to `latency_gate.py`.
Return raw analyzer captures, firmware and config hashes, workload recipe,
paired per-trial CSVs, logs, counter deltas, and any instrumentation
overlay/pinout. The paired CSV header is:

```text
workload,run,metric,sequence,latency_us,lost,deadline_miss
```

Keep complete sequences and include lost/missed trials without moving
the thresholds. Reuse LAT tooling to correlate raw runs, not to replace
the existing gate. The original CLI is:

```sh
python3 gates/06/tools/latency_gate.py BASELINE.csv CANDIDATE.csv APPROVED_POLICY.json > latency-gate.json
```

The bundled `latency-policy.example.json` shows the historical schema, not
approved r1.99 thresholds. Final release checking remains on HOLD: the
original `gates/05/tools/release_check.py` requires clean isolated v5.1.0
branches and an approved tag/commit, as well as reviewed G00–G13 evidence.
Do not invent gate PASS records or use preliminary tree overlays with it.
See its `--help` and `gates/05/release/evidence-template.json`.

The external RamsetTV package is source plus procedure only. It embeds the
exact controller ZIP, both references, these gate inputs and the same runner.
Use `verify --group priority` and the applicable board jobs. Treat all
published-in-history H56/H57/LAT results as controls/methodology subject to
matching inputs; no requester concept or capture has been assumed received.
