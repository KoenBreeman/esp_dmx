# Production ISR host regression (fix 07)

Adapted from the Claude review harness for fix 06 (7d40dca50cd45472cfacbd0610a576218d43828d).
The extractor copies the current production `dmx_uart_isr()` at build time;
real RX pool, capture, RDM decoder, IO and controller sources are compiled.
UART, FreeRTOS and timer/registry edges are deterministic single-thread mocks.
No claim of wire timing, cache/IRAM, multicore or ESP-IDF hardware validation.

From the repository root:

```sh
CC=gcc sh tests/isr_regression/run_tests.sh .
CC=clang sh tests/isr_regression/run_tests.sh .
ESPDMX_STRICT=1 sh tests/isr_regression/run_tests.sh .
```

The first two commands require all fix-07 assertions to pass, and exactly six
explicit deferred assertions to XFAIL (B1 twice, B2 twice, M1 twice). Unexpected
failure, XPASS, or an unexpected/missing debt ID fails the job. The last command
is expected to fail until fixes 08-10 are complete; the strict mode does not
suppress build or sanitizer errors. Remove each XFAIL by changing it to CHECK
and updating the corresponding debt counts when that defect is fixed.

Fix 07 hard checks: PDL 0/1/230/231 reaches mocked TX; 232/233/255/256/300/SIZE_MAX
rejected before TX buffer access with and without asserts; partial RDM frame
published with error, not valid request; malformed overlength DMX never changes
learned size, never appears as a valid truncated frame, and recovers at BREAK.
Both DMX-only and default paths, multi-byte FIFO overflow and maximum legal
DMX frame are covered. Existing fix 05/06 checks remain.

B1 short-frame completion, B2 collision reporting and M1 broadcast delivery
are not fixed by this patch. The existing B1 tests are baseline characterization,
not an idle-detection contract. Expand them when designing fix 10. Full discovery
branch splitting and responder handler dispatch are not exercised by this suite.
