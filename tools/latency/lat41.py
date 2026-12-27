"""LAT 0.4.1 aggregate statistics and capture metadata."""

import json
from collections import Counter, defaultdict

METRICS = (
    "task_us", "mutex_at_us", "wait_us", "start_us",
    "dispatch_us", "handler_us", "ready_us", "return_us",
    "without_handler_us", "back_us",
)

HEADER = [
    "source", "segment", "legacy_epoch", "build",
    "variant", "result", "metric", "n",
    "P50", "P95", "P99", "max",
]


def histogram_stats(histogram):
    n = sum(histogram.values())
    if not n:
        return [0, "", "", "", ""]

    ranks = [(n*p+99)//100 for p in (50, 95, 99, 100)]
    values = []
    cumulative = 0

    for value, count in sorted(histogram.items()):
        cumulative += count
        while len(values) < 4 and cumulative >= ranks[len(values)]:
            values.append(value)

    return [n, *values]


def totals(events):
    groups = defaultdict(Counter)

    for row in events:
        if row["kind"] != "K14R" or row.get("invalid"):
            continue

        key = tuple(row.get(k, "") for k in (
            "source", "segment", "legacy_epoch",
            "build", "variant", "result",
        ))

        for metric in METRICS:
            value = row.get(metric)
            if value is not None and value != "":
                groups[key + (metric,)][int(value)] += 1

    return [
        [*key, *histogram_stats(histogram)]
        for key, histogram in groups.items()
    ]


def apply_metadata(events, metadata_path):
    if metadata_path is None:
        return

    mapping = json.loads(
        metadata_path.read_text(encoding="utf-8")
    )

    if not isinstance(mapping, dict):
        raise ValueError("Metadata must be a JSON object")

    for key, value in mapping.items():
        if not isinstance(value, str) or not value.strip():
            raise ValueError("Invalid variant metadata: " + key)

    matched = set()

    for row in events:
        key = (
            row["source"] + ":" +
            str(row.get("segment", ""))
        )

        if key in mapping:
            row["variant"] = mapping[key]
            matched.add(key)

    unused = set(mapping) - matched

    if unused:
        raise ValueError(
            "Unmatched metadata: " + ", ".join(sorted(unused))
        )
