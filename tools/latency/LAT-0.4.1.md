# LAT 0.4.1

## Changes

- Preserve F21 and legacy parser records in mixed captures.
- Reset legacy deduplication at known F21 segment boundaries.
- Preserve incomplete LATE/LATE2 warnings at boundaries.
- Export segment statistics and accepted-record coverage.
- Export exact aggregate K14R latency percentiles.
- Support explicit capture variant metadata.

## Additional outputs

- stats_segments.csv: segment-specific statistics.
- coverage.csv: accepted records by family and segment.
- latency_totals.csv: exact nearest-rank K14R percentiles,
  grouped by capture, segment, variant and responder result.

## Explicit variant metadata

Use --metadata metadata.json with a JSON mapping such as:

    {"responder_2026-12-26.log:2": "H55B4"}

The original build label remains unchanged. Variant metadata
is operator-supplied and is not inferred from firmware labels.

## Interpretation and limitations

CTL and RDMCTL records can describe the same physical event.
Record counts are not unique request counts. Never add these
families to estimate traffic or loss.

Coverage counts accepted records, not all rejected input.
Sequence gaps are missing observations, not proof of wire loss.
Legacy captures without reliable F21 boundaries retain the
historical deduplication behavior.

Original stats.csv and legacy HTML sections may aggregate
multiple segments. Use stats_segments.csv and latency_totals.csv
for segment-specific comparisons.

Trace correlation across legacy restarts is not guaranteed.
Software timing observations do not prove physical TX timing.
YES/NO are responder outcomes, not success/loss percentages.

## Validation

Run:

    python -m unittest discover -s . -p "test*.py" -v

Historical RamsetTV validation and independent hardware
acceptance are separate from the software regression suite.
