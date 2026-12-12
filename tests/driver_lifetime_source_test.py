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
    "rdm_read_header_isr", "dmx_sniffer_disable_for_delete",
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
        self.assertIn("registry_guards[dmx_num]", body)
        self.assertIn("registry_leases[dmx_num]", body)
        self.assertIn("xSemaphoreTakeRecursive(driver->mux, 0)", body)
        self.assertIn("dmx_driver_lifetime_delete_reserve(", body)
        self.assertLess(body.index("dmx_driver_lifetime_delete_reserve("),
                        body.index("xSemaphoreTakeRecursive(driver->mux, 0)"))
        self.assertIn("dmx_driver_lifetime_delete_cancel(", body)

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

    def test_lease_release_serializes_before_reading_lease_fields(self):
        source = (ROOT / "src/dmx/io.c").read_text(encoding="utf-8")
        body = source.split("bool dmx_pool_release_lease(", 1)[1]
        body = body.split("size_t dmx_send_num(", 1)[0]
        self.assertLess(body.index("xSemaphoreTakeRecursive(driver->mux, 0)"),
                        body.index("dmx_rx_pool_release("))
        self.assertIn("if (released) dmx_driver_lease_released(dmx_num)", body)
        self.assertNotIn("lease->valid", body)

    def test_rdm_read_rejects_stale_or_foreign_lease(self):
        source = (ROOT / "src/dmx/rx_pool.c").read_text(encoding="utf-8")
        validator = source.split("bool dmx_rx_pool_lease_is_valid(", 1)[1]
        validator = validator.split("bool dmx_rx_pool_release(", 1)[0]
        for token in ("lease->owner != pool", "lease->incarnation != pool->incarnation",
                      "buffer->generation == lease->generation",
                      "lease->data == buffer->data"):
            self.assertIn(token, validator)

    def test_concurrent_delete_and_guard_gate(self):
        source = (ROOT / "src/dmx/driver.c").read_text(encoding="utf-8")
        body = source.split("bool dmx_driver_delete(", 1)[1]
        body = body.split("bool dmx_driver_disable(", 1)[0]
        reserve = body.index("dmx_driver_lifetime_delete_reserve(")
        take = body.index("xSemaphoreTakeRecursive(driver->mux, 0)")
        self.assertLess(reserve, take)
        self.assertIn("installer_call", body)
        self.assertIn("else if (!registry_installing[dmx_num])", body)
        self.assertIn("registry_installer[dmx_num] == xTaskGetCurrentTaskHandle()", body)
        self.assertIn("registry_guards[dmx_num]", body)

        gate_test = (ROOT / "tests/driver_delete_gate_test.c").read_text(
            encoding="utf-8")
        self.assertIn("assert(successes == 1)", gate_test)
        self.assertIn("&deleting, 1, 0", gate_test)
        self.assertIn("&deleting, 0, 1", gate_test)

    def test_release_race_and_alias_runtime_test_is_registered(self):
        source = (ROOT / "tests/driver_lease_concurrency_test.c").read_text(
            encoding="utf-8")
        self.assertIn("pthread_create(&first", source)
        self.assertIn("pthread_create(&second", source)
        self.assertIn("assert(successes == 1)", source)
        self.assertIn("assert(!dmx_rx_pool_lease_is_valid(&pool, &alias))", source)

    def test_isr_entrypoint_is_not_publicly_declared(self):
        public_header = (ROOT / "src/rdm/include/driver.h").read_text(
            encoding="utf-8")
        uart_source = (ROOT / "src/dmx/hal/uart.c").read_text(
            encoding="utf-8")
        self.assertNotIn("rdm_read_header_isr", public_header)
        self.assertIn("extern bool rdm_read_header_isr", uart_source)

    def test_semaphore_allocation_failures_clean_up_partial_state(self):
        source = (ROOT / "src/dmx/driver.c").read_text(encoding="utf-8")
        body = source.split("// Allocate mutex", 1)[1]
        body = body.split("// Driver configuration", 1)[0]

        self.assertIn("xSemaphoreCreateRecursiveMutex()", body)
        self.assertIn(
            "xSemaphoreCreateCounting(DMX_RX_POOL_BUFFER_COUNT, 0)", body
        )
        self.assertIn("if (!mux_allocated || !rx_ready_allocated)", body)

        # Either semaphore may have been created successfully.
        self.assertIn("if (driver->rx_ready != NULL)", body)
        self.assertIn("vSemaphoreDelete(driver->rx_ready)", body)
        self.assertIn("if (driver->mux != NULL)", body)
        self.assertIn("vSemaphoreDelete(driver->mux)", body)

        # Remove registry visibility and release the guard before freeing.
        self.assertLess(
            body.index("dmx_driver[dmx_num] = NULL"),
            body.index("heap_caps_free(driver)")
        )
        self.assertLess(
            body.index("dmx_driver_guard_release(&failed_install)"),
            body.index("heap_caps_free(driver)")
        )

        # Both partial allocations are cleaned before the driver is freed.
        self.assertLess(
            body.index("vSemaphoreDelete(driver->rx_ready)"),
            body.index("heap_caps_free(driver)")
        )
        self.assertLess(
            body.index("vSemaphoreDelete(driver->mux)"),
            body.index("heap_caps_free(driver)")
        )

    def test_external_leases_are_counted_on_acquire(self):
        source = (ROOT / "src/dmx/io.c").read_text(encoding="utf-8")
        body = source.split("bool dmx_receive_pool_next(", 1)[1]
        body = body.split("bool dmx_pool_release_lease(", 1)[0]
        self.assertEqual(body.count("dmx_driver_lease_acquired(dmx_num)"), 1)
        self.assertLess(
            body.index("dmx_rx_pool_acquire_next("),
            body.index("dmx_driver_lease_acquired(dmx_num)")
        )
        self.assertIn("dmx_rx_pool_acquire_next(&driver->rx_pool, lease)", body)


if __name__ == "__main__":
    unittest.main()
