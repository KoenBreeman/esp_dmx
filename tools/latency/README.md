# ESP-DMX Latency Analysis Toolkit 0.3.1

Offline host tool for Python 3.9+. No pip packages, firmware changes, hardware or network required. From the repository root in PowerShell, use the following commands. Replace py -3 with python3 on Linux.

~~~powershell
py -3 -B tools/latency/test_lat.py
py -3 -B tools/latency/lat.py --demo --out "$env:TEMP\lat-demo"
Start-Process "$env:TEMP\lat-demo\report.html"
py -3 -B tools/latency/lat.py .\fix11_08.txt .\candidate_08.txt --out "$env:TEMP\lat-compare"
~~~

Use a fresh output directory. Reports replace existing files of the same name there. Exit 2 means invalid input, no recognized records or an I/O failure. Check checks.csv even on success. Use one UTF-8 capture per file and unique filenames including firmware, board, load and run. Split captures at restarts. Memory usage grows with record count. Do not feed Markdown, diffs or mixed runs. Keep raw logs private. events.csv contains original recognized lines.

## Reading the results

- report.html compares distributions without pooling files. stats.csv groups by filename, log family, PID, command class, destination class, result, reason and K14/K15 subdevice scope. Percentiles use nearest rank ceil(p*n); P99 equals max for n < 100 and P95 equals max for n < 20. Small samples and selected slow events cannot describe the whole run.
- events.csv retains subdevice and request identifiers where available. CTL NONE is an observation on the controller. NACK counts as a reply. Do not infer a missing warning from a partial capture. No cross-board time matching is attempted. Discovery and broadcasts may legitimately be silent.
- MESS LATE2 merges only with a preceding LATE of matching request number and consecutive sequence. Its raw line is available in the original input. Repeated sequence numbers are excluded and flagged. Sequence discontinuities can indicate excerpt boundaries. SETALL and LATE can overlap. Do not sum families. Unknown measurement formats are flagged.
- task_us, mutex_at_us, start_us, ready_us and back_us are cumulative offsets. wait_us = mutex_at_us minus task_us. handler_us = ready_us minus start_us. Negative sentinel times are omitted. run_us is the reported handler duration. back_us includes transmission work. No wire timing is inferred.
- WARN time and 20A request_age_us are separate error metrics. RDM through RDM4 are summary rows in events.csv, never individual samples. max_task, max_mutex, max_ready, max_send and max_back are microseconds. Only selected counters are decoded. Compare matching configurations and distinguish total requests from directed traffic. Review unmatched formats before drawing conclusions.

## Source and limitations

Selected published lines by RamsetTV from KoenBreeman/ESPHome_fork PR 5, in publication order.

- [Fix 10](https://github.com/KoenBreeman/ESPHome_fork/pull/5#issuecomment-7838107718) at 9d942587, board logs and measurement excerpts.
- [Fix 11](https://github.com/KoenBreeman/ESPHome_fork/pull/5#issuecomment-7866894430) at 64c9c096, including separately instrumented builds. The 8-device excerpt jumps from #70 to #9 because an earlier summary follows a later example.
- The 20A parser follows src/rdm/responder.c at 1b101d01 and has a synthetic test. No production capture for this format was available.

No automatic attribution to scheduler, driver, ESPHome or hardware. No decoding of binary trace FIFOs. A complete capture of fast and slow requests with stable identifiers and synchronized timestamps is needed for latency diagnosis across boards.

## K14 support in 0.2.0

Source: [RamsetTV, K14a and K14b, PR 5](https://github.com/KoenBreeman/ESPHome_fork/pull/5#issuecomment-7876571076).
K14a measures the default task configuration. K14b sets the task affinity to core 1. Both use ESPHome 5a08b0b2 and driver 64c9c096.
Keep configuration, board and run in the filename. A core sample of 1 alone cannot identify K14b.

~~~powershell
py -3 -B tools/latency/lat.py .\K14a_104_A.txt .\K14b_104_A.txt --out "$env:TEMP\lat-k14"
~~~

Input is one UTF-8 text file per boot and per device, with one complete record per line. Capture the closing summary after the last round. Keep board B in its own file for new measurements. Output CSV fields should be read by column name. stats.csv adds scope (root, sub or ALL) for K14 requests. events.csv includes the original line and request number, PID, CC, subdevice and transaction number where present.

| Input | Interpretation |
|---|---|
| K14W | Number of wrapped definitions, failures, wrapping time in microseconds, reported core affinity, priority, subdevice count and ring capacity |
| K14R | One request. sent becomes result YES or NO. buffer_rsp describes the TX buffer. nack is meaningful for NACK. hc=2 means multiple calls, with timing for the last invocation. |
| K14L | A recorded long loop. Duration and sections are in microseconds. The HTML publication share uses sum(pub) / sum(total) for recorded loops. |
| K14S | Batch count, first and last request numbers, batch and section maxima, cumulative ring overflow, long loops and lost loop observations. Do not sum cumulative counters. |
| K14a / K14b loss table | Selected failures only. Split by run and device count. Only these input rows explicitly distinguish silent and lost. |

For K14R, dst=A indicates this device, B broadcast, O another UID. A '-' denotes an invalid request. A DUB response obligation needs more information than the destination field. The tool does not calculate an overall loss rate. Core digits represent RX return, before send call, handler entry and after send call. A dash means no handler sample. A core transition cannot locate a preemption.

The task, mutex, handler start, ready and back offsets correspond to rx, mx, he, hr and dn. The tool derives wait_us (mx-rx, including instrumentation), dispatch_us (he-mx), handler_us (hr-he), return_us (dn-hr, including possible TX) and without_handler_us (dn-mx if no handler was observed). Missing offsets stay blank. Invalid timing is excluded from distributions. A 2000 us marker in the loss table helps inspect fix 11 timing. It is not a measured rejection reason.

K14R completion and K14L start times use the same device clock truncated to milliseconds. The HTML uses recorded intervals, independent of printing order. 'inside' requires overlap even allowing for truncation, 'boundary' is ambiguous and 'unobserved' may include missing loops. Use captures shorter than one 32-bit millisecond wrap. Split at a wrap or restart. Repeated K14 sequence numbers and repeated request IDs within the same capture are flagged and skipped. A gap alone does not establish a dropped DMX frame.

The demo includes all 60 selected failures and two excerpts (four K14R records and one K14L, with accompanying controller and warning lines). The excerpts deliberately overlap the failure list. The individual records and failure list are analyzed separately. Sequence gaps and a missing final K14S are expected for these excerpts. K14W and K14S tests use synthetic examples derived from the author's format strings.

## K15 support in 0.3.0

Source: [RamsetTV, K15a and K15z, PR 5](https://github.com/KoenBreeman/ESPHome_fork/pull/5#issuecomment-7888280092). K15a retains the K14 formats; K15z adds `ex=<number>` to K14R and independent K15Z cumulative counter lines. LAT exports the numeric exit_code and the decoded reason according to the test patch's enum. The published K15a, K15z and K15zmax loss rows are accepted as K15-loss (including bare '-' handler timestamps). Preserve the build/configuration in the filename.

K15Z totals are checked against the sum of exit counters, and decreases are flagged (restart or wrap). Only the latest observed counter snapshot per file is shown in HTML; all snapshots remain in events.csv. Counter values include earlier traffic since boot and can precede delayed printed request records. Never sum them or add them to the individual records or selected loss rows. The selected loss list has no due-request denominator. no_response may be expected silence; send_failed does not identify a specific failure branch inside dmx_send_num(). No automatic loss rate, statistical significance or causal attribution is attempted.

The original demo is unchanged. Regression tests use selected published K15 loss rows plus synthetic K14R ex/K15Z lines based on the test patch. All 75 published loss rows were checked separately; full raw K15 logs have not been validated. K15 exit reasons are specific to RamsetTV's K15z instrumentation, not a generic driver enum.

## K16 support in 0.3.1

K14R accepts the K16 compound `ex=responder.send` code and eleven additional
fields. K16N snapshots are checked separately from K15Z. Raw send exits and
cumulative counters are not loss rates. Missing records remain flagged.

Review: K14R statistics separate buffer response, exit reason and multi-handler samples; LATE statistics separate root/sub/ALL. HTML shows at most 100 checks; checks.csv retains all. Clock wrap or restart warnings require splitting captures before interpreting loop matches.

## 0.4.0-rc1 — combined validation candidate

F21 daily captures: use `--official-window START END` with local HH:MM:SS or
ISO local date/time; end exclusive. Keep independent boards separate. K17
trace records are inventoried and retained, not decoded into task timelines.
K17HEAP reports sampled minima. K18DMX reports first-to-last counter deltas
per monotonic segment. Its lost/unclear labels describe main-loop observation,
not physical or driver loss; driver drops remain unknown. No causal inference.
Run `python -B -m unittest test_lat test_f21 test_k18` from tools/latency.

Validation: 38 unit tests passed; K16 four captures produced identical stats.csv
against 0.3.1 (11,046 records each). K17/K18 captures: 40,516 records, 4,985
checks flagged; own two F21 captures: 1,631 records, 2 checks flagged. Checks
have not all been adjudicated. K17 trace reconstruction and independent K18
counter reconciliation remain open; this is a release candidate, not final.

### 0.4.0-rc2 validation

Auxiliary RDMCTL records are retained by category, not counted as directed replies.
K17 trace.csv decodes snapshot words in per-core capture order; cycle deltas are
modulo 2^32, not elapsed microseconds. Missing headers, offsets and word counts
are flagged. No cross-core synchronization, task residency or causal attribution
is claimed. K18 lost and unclear are separate main-loop observation categories;
actual driver drops remain unmeasured. K16 stats.csv matches 0.3.1 byte for byte;
checks.csv intentionally changes due to newly recognized controller records.

## 0.4.0 — final validation

K17 exports calibrated trace.csv, task_intervals.csv, interrupt_intervals.csv
and combined_intervals.csv. The clock assumes 240 MHz; nearest K17C calibration
provides estimated device time, not a proven cross-core uncertainty bound.
Task spans include interrupts; combined spans subtract the union of observed
interrupts only where boundaries are usable. Missing boundaries leave net time
blank. These are snapshot-local observations, not whole-run CPU utilization.

Final regression run: 46 tests passed. K16: 12,259 records, 17 checks; stats.csv
byte-identical to 0.3.1 (11,046 records). Additional controller records explain
why record counts need not match. K17/K18: 45,454 records, 54 checks, including
missing trace words, sequence/request gaps, incomplete batches and two captures
without recognized records. These checks are retained, not treated as hardware
failures or silently repaired. Own F21 logs: 1,631 records, two legacy-exclusion
notices. Demo: 110 records, five checks. No claim of complete trace coverage,
physical wire timing or driver loss from main-loop gaps.
