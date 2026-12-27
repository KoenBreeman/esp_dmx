import csv
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

import lat
import lat41


class LAT41Tests(unittest.TestCase):

    def test_histogram(self):
        self.assertEqual(
            lat41.histogram_stats({10: 95, 20: 4, 30: 1}),
            [100, 10, 10, 20, 30],
        )

    def test_empty_histogram(self):
        self.assertEqual(
            lat41.histogram_stats({}),
            [0, "", "", "", ""],
        )

    def test_separate_segments(self):
        rows = [
            dict(source="x", kind="K14R", segment=1,
                 result="YES", ready_us=100),
            dict(source="x", kind="K14R", segment=2,
                 result="YES", ready_us=200),
            dict(source="x", kind="K14R", segment=2,
                 result="YES", ready_us=999, invalid=1),
        ]

        result = lat41.totals(rows)
        self.assertEqual(len(result), 2)
        self.assertEqual([r[-1] for r in result], [100, 200])

    def test_metadata(self):
        with tempfile.TemporaryDirectory() as tmp:
            p = Path(tmp) / "metadata.json"
            p.write_text(
                '{"x.log:2":"H55B4"}', encoding="utf-8"
            )
            rows = [
                dict(source="x.log", segment=1),
                dict(source="x.log", segment=2, build="H50B"),
            ]
            lat41.apply_metadata(rows, p)
            self.assertNotIn("variant", rows[0])
            self.assertEqual(rows[1]["variant"], "H55B4")
            self.assertEqual(rows[1]["build"], "H50B")

    def test_unmatched_metadata(self):
        with tempfile.TemporaryDirectory() as tmp:
            p = Path(tmp) / "metadata.json"
            p.write_text(
                '{"missing:2":"B4"}', encoding="utf-8"
            )
            with self.assertRaises(ValueError):
                lat41.apply_metadata([], p)

    def test_restart_deduplication(self):
        with tempfile.TemporaryDirectory() as tmp:
            p = Path(tmp) / "mixed.log"
            p.write_bytes(
                b"meter\nrecord\nrecord\nmeter\nrecord\n"
            )

            meters = [
                dict(line=1, kind="F21", segment=1,
                     run="A", build="B2", cfg="x", phase="C"),
                dict(line=4, kind="F21", segment=2,
                     run="B", build="B4", cfg="x", phase="C"),
            ]

            def parse(line):
                if line == "record":
                    return dict(kind="MESS", seq=1, req=1)
                return None

            with patch.object(lat, "parse", side_effect=parse), \
                 patch.object(lat.k14, "check"):
                rows, notes, ignored = lat.read(p, meters)

            self.assertEqual(len(rows), 2)
            self.assertEqual(
                [r["segment"] for r in rows], [1, 2]
            )
            self.assertTrue(
                any("duplicate" in n for n in notes)
            )

    def test_mixed_capture(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            p = root / "mixed.log"
            p.write_bytes(b"")

            legacy = [
                dict(source=p.name, line=2,
                     kind="WARN", warning_us=1800)
            ]

            own = [
                dict(line=1, kind="F21", segment=1,
                     run="test", build="B4", cfg="x",
                     phase="C", target=60, seq=1,
                     up_s=1, heap=100000, min_heap=99000)
            ]

            with patch.object(
                lat, "read",
                return_value=(legacy, ["legacy check"], 0)
            ), patch.object(
                lat.f21, "read",
                return_value=(own, [(1, "F21 check")], "test")
            ):
                self.assertTrue(lat.analyze([p], root / "out"))

            with (root / "out/events.csv").open(
                encoding="utf-8-sig", newline=""
            ) as f:
                rows = list(csv.DictReader(f))

            self.assertEqual(
                [r["kind"] for r in rows], ["F21", "WARN"]
            )

            checks = (root / "out/checks.csv").read_text(
                encoding="utf-8-sig"
            )

            self.assertIn("legacy check", checks)
            self.assertIn("F21 check", checks)
            self.assertTrue(
                (root / "out/latency_totals.csv").is_file()
            )


if __name__ == "__main__":
    unittest.main()
