"""No firmware commands: use synthetic tool receipts and configured job trees."""

import hashlib
import json
import os
from pathlib import Path
import subprocess
import tempfile
import unittest
from unittest.mock import patch

import runner


ORIGINAL = Path(os.environ["R1101_TEST_ORIGINAL"])


class RunnerTest(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)
        self.old = runner.source_runner(ORIGINAL)
        self.job = next(j for j in self.old.matrix() if j["wave"] == "B")
        self.identity = {"job": self.job, "receipt": "fixture", "bench": {"responder_sd": "5"}}
        self.sdk = self.root / "sdk"
        self.sdk.mkdir()
        self.attempt = self.root / "resolve" / self.job["id"] / "attempt-0001"
        self.generated = self.attempt / "generated/r194-controller"
        self.library = self.attempt / "source/esp_dmx"
        self.build = self.generated / "build"
        self.evidence = self.attempt / "evidence"

    def prepare_resolution(self):
        for directory in (self.build / "CMakeFiles", self.library, self.evidence):
            directory.mkdir(parents=True)
        for path in (self.attempt / "bench.yaml", self.library / "input.c",
                     *(self.build / f for f in ("CMakeCache.txt", "build.ninja", "CMakeFiles/rules.ninja",
                                               "compile_commands.json", "project_description.json")),
                     self.generated / "dependencies.lock", self.evidence / "dependencies.lock"):
            path.write_text("fixture\n")
        self.old.dump(self.evidence / "status.json", {"state": "ok"})
        self.old.dump(self.evidence / "resolution.json", {"identity": self.identity, "name": self.generated.name,
                      "generated": str(self.generated), "library": str(self.library),
                      "files": runner.snapshot(self.attempt, self.generated)})
        self.old.seal(self.evidence)
        return runner.sha(self.evidence / "SHA256SUMS.txt")

    def test_matrix_has_separate_groups(self):
        rows = self.old.matrix()
        for group, subtotal, waves in (("priority", 12, {"A", "B"}), ("release", 10, {"A"}),
                                        ("compat", 6, {"C"})):
            jobs = [job for job in rows if job["group"] == group]
            self.assertEqual(len(jobs), subtotal)
            self.assertEqual({job["wave"] for job in jobs}, waves)

    def test_state_cannot_touch_active_esphome_data_or_original_package(self):
        config = self.root / "config"
        original = config / "r199-synology-r1"
        for path in (config, original, original / "attempt", config / ".esphome" / "build"):
            with self.assertRaisesRegex(ValueError, "separate r1.101 state"):
                runner.separate_state(path, original)
        runner.separate_state(config / "r1101-local", original)

    def test_stock_and_idf_interpreters_are_separate_and_pin_is_strict(self):
        stock = self.root / "stock"
        stock.write_text("python")
        entry = self.root / "esphome"
        entry.write_text("cli")
        packages = b"esphome==2026.12.3\n"
        mirror = self.root / "mirror"
        (mirror / "components").mkdir(parents=True)
        expected = {"image_id": "sha256:" + "f" * 64, "local_component_storage": str(mirror),
                    "esphome_entry_point": {"path": str(entry), "version": "2026.12.3", "sha256": runner.sha(entry)},
                    "esphome_runtime": {"path": str(stock), "sha256": runner.sha(stock),
                                        "esphome": {"version": "2026.12.3"},
                                        "python_packages_sha256": hashlib.sha256(packages).hexdigest()}}
        idf = self.root / "idf-python"
        def sdk_environment(job, *_):
            self.assertEqual(job["wave"], "A")
            return self.sdk, idf, {"IDF_COMPONENT_MANAGER": "0"}, b"", {}

        with patch.object(self.old, "environment", side_effect=sdk_environment), \
                patch.object(subprocess, "check_output", return_value=packages) as command:
            _, python, cli, env, _ = runner.environment(self.old, self.job, None, expected)
            self.assertEqual((python, cli), (idf, stock))
            self.assertEqual(command.call_args.args[0][0], stock)
            self.assertNotIn("IDF_COMPONENT_MANAGER", env)
            expected["esphome_runtime"]["esphome"]["version"] = "2026.12.2"
            with self.assertRaisesRegex(ValueError, "Live ESPHome"):
                runner.environment(self.old, self.job, None, expected)

    def test_first_resolution_never_requires_a_lock(self):
        self.evidence.mkdir(parents=True)
        library, product = self.library, self.attempt / "source/product"
        yaml = self.attempt / "bench.yaml"
        yaml.write_text("bench")
        def fake_configure(args, *_):
            self.assertIn(runner.HERE / "configure.py", args)
            self.assertFalse((self.generated / "dependencies.lock").exists())
            (self.generated / "src").mkdir(parents=True)
            (self.generated / "src/idf_component.yml").write_text(f"path: {library}")
            (self.generated / "dependencies.lock").write_text(
                f"manifest_hash: {'f' * 64}\ntarget: {self.job['target']}\n")
            (self.generated / "sdkconfig").touch()
            (self.build / "CMakeFiles").mkdir(parents=True)
            for name in ("CMakeCache.txt", "build.ninja", "CMakeFiles/rules.ninja",
                         "compile_commands.json", "project_description.json"):
                (self.build / name).touch()
        with patch.object(self.old, "stage", return_value=(library, product, yaml)), \
                patch.object(self.old, "check_call", side_effect=fake_configure) as call, \
                patch.object(runner, "check_graph", return_value=self.generated / "sdkconfig"):
            runner.resolve(self.old, self.job, None, self.attempt, self.identity, {},
                           (self.sdk, Path("/idf-python"), Path("/stock-python"), {}, {}), None)
            call.assert_called_once()
        self.assertIn("generated/r194-controller/dependencies.lock",
                      json.loads((self.evidence / "resolution.json").read_text())["files"])

    def test_missing_wrong_and_drifted_approvals_fail_before_ninja(self):
        pin = self.prepare_resolution()
        env_info = (self.sdk, None, None, {}, {})
        with patch.object(self.old, "check_call") as command:
            for identity, approved, message in ((self.identity, None, "No approved"),
                                                  (self.identity, "ab" * 32, "unique resolution"),
                                                  ({**self.identity, "bench": {}}, pin, "Wrong job")):
                with self.assertRaisesRegex(ValueError, message):
                    runner.locked_build(self.old, self.root, self.job, identity, approved, None, env_info, None)
            (self.generated / "dependencies.lock").write_text("different\n")
            with self.assertRaisesRegex(ValueError, "drifted"):
                runner.locked_build(self.old, self.root, self.job, self.identity, pin, None, env_info, None)
            command.assert_not_called()

    def test_detects_lock_mutation_at_build_boundary(self):
        pin = self.prepare_resolution()
        out = self.root / "build-evidence"
        out.mkdir()
        calls = []
        def fake_ninja(args, cwd, env, *_):
            self.assertEqual(cwd, self.build)
            self.assertEqual(env["IDF_COMPONENT_MANAGER"], "0")
            calls.append(args)
            if "-n" not in args:
                (self.generated / "dependencies.lock").write_text("unexpected rewrite\n")
        with patch.object(runner, "check_graph"), patch.object(self.old, "check_call", side_effect=fake_ninja):
            with self.assertRaisesRegex(ValueError, "drifted"):
                runner.locked_build(self.old, self.root, self.job, self.identity, pin, out,
                                    (self.sdk, None, None, {}, {"tools": {"ninja": {"path": "ninja"}}}), None)
        self.assertEqual(calls, [["ninja", "-n", "all", "size"], ["ninja", "all", "size"]])

    def test_interrupted_or_mutated_evidence_never_admitted(self):
        pin = self.prepare_resolution()
        self.assertEqual(runner.admission(self.old, self.root, self.job, self.identity, pin)[0], self.attempt)
        self.old.dump(self.evidence / "status.json", {"state": "running"})
        with self.assertRaisesRegex(ValueError, "Digest mismatch"):
            runner.admission(self.old, self.root, self.job, self.identity, pin)
        self.old.seal(self.evidence)
        with self.assertRaisesRegex(ValueError, "did not complete"):
            runner.admission(self.old, self.root, self.job, self.identity, runner.sha(self.evidence / "SHA256SUMS.txt"))


if __name__ == "__main__":
    unittest.main()
