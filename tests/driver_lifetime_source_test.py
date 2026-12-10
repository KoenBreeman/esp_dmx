"""Source-contract regressions for driver lifetime and RX lease handling.

These checks run without compiling ESP-IDF code. They ensure all task-context
public APIs remain guarded and deletion/release keep their lifetime gates.
"""
from pathlib import Path
import re
import unittest

ROOT = Path(__file__).resolve().parents[1]
SOURCES = [*Path(ROOT / "src/dmx").glob("*.c"),
           *Path(ROOT / "src/rdm").rglob("*.c")]
FUNCTION = re.compile(
    r"(?m)^([A-Za-z_][\w\s\*]*?)\s+([A-Za-z_]\w*)\s*"
    r"\(([^{};]*)\)\s*\{"
)
ALLOWED_UNGUARDED = {
    "dmx_driver_install", "dmx_driver_delete", "dmx_driver_is_installed",
    "rdm_read_header_isr",
}


class DriverLifetimeSourceTests(unittest.TestCase):
    def test_public_task_apis_pin_driver(self):
        missing = []
        for path in SOURCES:
            if path.name == "rx_pool.c" or "hal" in path.parts:
                continue
            source = path.read_text(encoding="utf-8")
            for match in FUNCTION.finditer(source):
                if "dmx_num" not in match.group(3):
                    continue
                if match.group(1).lstrip().startswith("static"):
                    continue
                name = match.group(2)
                if name in ALLOWED_UNGUARDED:
                    continue
                body = source[match.end():]
                first_close = body.find("\n}")
                body = body[:first_close] if first_close >= 0 else body
                if "DMX_DRIVER_GUARD_OR_RETURN" not in body:
                    missing.append(f"{path.relative_to(ROOT)}:{name}")
        self.assertEqual([], missing)

    def test_delete_is_nonblocking_and_checks_both_counts(self):
        source = (ROOT / "src/dmx/driver.c").read_text(encoding="utf-8")
        body = source.split("bool dmx_driver_delete(", 1)[1]
        body = body.split("bool dmx_driver_disable(", 1)[0]
        self.assertIn("registry_guards[dmx_num] != 0", body)
        self.assertIn("registry_leases[dmx_num] != 0", body)
        self.assertIn("xSemaphoreTakeRecursive(driver->mux, 0)", body)
        self.assertIn("registry_deleting[dmx_num] = true", body)

    def test_concurrent_api_guards_share_registry_counter(self):
        source = (ROOT / "src/dmx/driver.c").read_text(encoding="utf-8")
        acquire = source.split("bool dmx_driver_guard_acquire(", 1)[1]
        acquire = acquire.split("void dmx_driver_guard_release(", 1)[0]
        release = source.split("void dmx_driver_guard_release(", 1)[1]
        release = release.split("bool dmx_driver_lease_acquired(", 1)[0]
        self.assertIn("taskENTER_CRITICAL(&registry_mux)", acquire)
        self.assertIn("++registry_guards[port]", acquire)
        self.assertIn("taskENTER_CRITICAL(&registry_mux)", release)
        self.assertIn("--registry_guards[guard->port]", release)

    def test_lease_release_validates_before_pool_access(self):
        source = (ROOT / "src/dmx/io.c").read_text(encoding="utf-8")
        body = source.split("bool dmx_pool_release_lease(", 1)[1]
        body = body.split("size_t dmx_send_num(", 1)[0]
        self.assertLess(body.index("lease->owner != &driver->rx_pool"),
                        body.index("dmx_rx_pool_release("))
        self.assertIn("if (released) dmx_driver_lease_released(dmx_num)", body)
        self.assertIn("if (!lease->valid", body)

    def test_rdm_read_rejects_stale_or_foreign_lease(self):
        source = (ROOT / "src/rdm/driver.c").read_text(encoding="utf-8")
        validator = source.split("static bool rdm_rx_lease_matches(", 1)[1]
        validator = validator.split("static size_t rdm_format_encode", 1)[0]
        for token in ("lease->owner != &driver->rx_pool",
                      "lease->incarnation == driver->rx_pool.incarnation",
                      "buffer->generation == lease->generation",
                      "lease->data == buffer->data"):
            self.assertIn(token, validator)

    def test_external_leases_are_counted_on_acquire(self):
        source = (ROOT / "src/dmx/io.c").read_text(encoding="utf-8")
        body = source.split("bool dmx_receive_pool_next(", 1)[1]
        body = body.split("bool dmx_pool_release_lease(", 1)[0]
        self.assertGreaterEqual(body.count("dmx_driver_lease_acquired(dmx_num)"), 2)
        self.assertIn("dmx_rx_pool_acquire_next(&driver->rx_pool, lease)", body)


if __name__ == "__main__":
    unittest.main()
