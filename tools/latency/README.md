# ESP-DMX Latency Analysis Toolkit 0.1.0

Offline host tool for Python 3.9+. No pip packages, firmware changes, hardware or network required. From the repository root in PowerShell, use the following commands. Replace py -3 with python3 on Linux.

~~~powershell
py -3 -B tools/latency/test_lat.py
py -3 -B tools/latency/lat.py --demo --out "$env:TEMP\lat-demo"
Start-Process "$env:TEMP\lat-demo\report.html"
py -3 -B tools/latency/lat.py .\fix11_08.txt .\candidate_08.txt --out "$env:TEMP\lat-compare"
~~~

Use a fresh output directory. Reports replace existing files of the same name there. Exit 2 means invalid input, no recognized records or an I/O failure. Check checks.csv even on success. Use one UTF-8 capture per file and unique filenames including firmware, board, load and run. Split captures at restarts. Memory usage grows with record count. Do not feed Markdown, diffs or mixed runs. Keep raw logs private. events.csv contains original recognized lines.

## Reading the results

- report.html compares distributions without pooling files. stats.csv groups by filename, log family, PID, command class, destination class, result and reason. Percentiles use nearest rank ceil(p*n). Small samples and selected slow events cannot describe the whole run.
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
