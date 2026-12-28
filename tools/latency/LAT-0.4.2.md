# LAT 0.4.2 candidate

Adds separate observed responder and controller outcome tables, failure categories and deadline observations. Existing exports remain unchanged. K14R inconsistent outcomes are excluded; invalid timing alone does not invalidate the response flag. Controller records parsed by both families at the same source line are counted once in the new table. NONE and NO are observations, not proof of wire loss. Deadline rows from published loss tables and raw captures may overlap; do not sum them. Interrupted captures identified by filename or variant are excluded from new comparison tables only. PID 0x0050 identifies SUPPORTED_PARAMETERS; command class and PID remain separate. Raw K21 correlation and RDMFKT parser support remain pending.

Validation: 57 unit tests passed (53 existing, 4 new); demo 110 records, 5 existing-format checks flagged. No hardware runs or Git changes.

## Candidate r2

Adds loss_latency.csv (observed NO, Wilson 95% intervals, conditional YES ready percentiles), deadline_correlation.csv (raw observations and unlinked published rows), capture_completeness.csv (cumulative snapshots), and functional_results.csv (provisional RDMFKT parser). No automatic cross-capture matching or pooling. Explicit variant metadata remains required. Interrupted captures are excluded from new tables only. Raw K21 functional recordings and 18-event correlation are not validated; synthetic tests are not measurement evidence. NO includes potentially response-ineligible traffic. A/B2/B4 comparison is per capture, not a pooled causal estimate.

## LAT 0.4.2 r3 — K21 raw recording validation

Both supplied ZIPs have identical SHA256 369fa93a1d522e8daf574b00855741eaef9309976f9cd6fffbeb1b5f099daaaa. Analyzed once: 26 primary board recordings, 48,088 parsed records. All ten controller capture totals match K21 statistics: A 83/10224, B2 17/10236; instrumented A 25/2554, B2 9/2564. Interrupted capture excluded from new comparison tables only. Functional logs recognize PASS/FAIL/SUMMARY/INFO/MAPWIN/SYNC, pass/fail fields and expected broadcast silence. Three functional FAIL lines in fkt_r retained. K21 deadline observations: A 38 (4 expired, 33 deadline, 1 final_expired), B2 10 (3 expired, 7 deadline). B2 has five missing K14R records (4408 vs 4413 calls), three checks flagged. Do not equate responder deadline counts with controller losses. Historical 18-event correlation is not validated by K21; requires original corresponding K15/K16 capture. No B4 raw results supplied. 64 unit tests passed. No branch or release changes.

## Historical WSL validation — 2026-12-29

Candidate r3, unchanged production Python sources. Seven input archive hashes matched. 64/64 unit tests passed. All 184 recordings completed with exit code 0: 276,567 records, 124 diagnostic checks, no missing event tables or CSV schema mismatches.

| Series | Captures | Records | Checks | Deadline observations | Functional records |
|---|---:|---:|---:|---:|---:|
| K16 | 6 | 12259 | 17 | 64 | 0 |
| K18 | 16 | 18467 | 0 | 73 | 456 |
| K19 | 30 | 58281 | 83 | 202 | 638 |
| K20 | 96 | 139472 | 21 | 57 | 559 |
| K21 | 36 | 48088 | 3 | 48 | 361 |

All 444 deadline rows are raw observations with one same-capture request candidate each: 374 deadline, 42 final_expired, 28 expired. This is not cross-board transaction correlation. The separate historical 18-event series remains unverified. Functional records include 986 PASS and three FAIL lines (K21 fkt_r START VALUES); remaining rows are MAPWIN, SYNC, INFO and SUMMARY. Interrupted K21 recordings (84 + 1052 records) are excluded from new comparison tables, not deleted. Diagnostic checks are not unit-test failures. Responder NO is not equivalent to controller loss; expected silence and successful-response latency must remain separate. No B4 measurement or H57 acceptance is inferred.

Evidence: LAT-0.4.2-historical-evidence-20261229-000636.zip, SHA256 757b2df0983fb43caaa6feb549dcb8d98237f39566be0125f2959ab1e57e12b4. All 81 internal review manifest entries independently verified. Historical execution accepted; branch integration pending explicit target verification. No source changes, tests rerun, commit, push or release in this review.
