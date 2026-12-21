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
    def test_uart_shared_registers_use_real_rcc_lock(self):
        source = (ROOT / "src/dmx/hal/uart.c").read_text(encoding="utf-8")
        # A local declaration satisfies the LL marker but acquires no lock.
        self.assertNotIn("__DECLARE_RCC_ATOMIC_ENV", source)
        calls = r"\b(?:lp_uart_ll_(?:enable_bus_clock|reset_register|set_source_clk)|uart_ll_(?:enable_bus_clock|reset_register))\("
        blocks = re.findall(r"PERIPH_RCC_ATOMIC\(\)\s*\{([^{}]*)\}", source)
        self.assertTrue(blocks)
        for block in blocks:
            self.assertNotRegex(block, r"\b(?:return|break|goto|esp_clk_tree_enable_src)\b")
        protected = re.findall(calls, "\n".join(blocks))
        self.assertTrue(protected)
        self.assertCountEqual(re.findall(calls, source), protected)

    def test_dmx_only_install_and_uart_filter_order(self):
        driver = (ROOT / "src/dmx/driver.c").read_text(encoding="utf-8")
        uart = (ROOT / "src/dmx/hal/uart.c").read_text(encoding="utf-8")
        mode = driver.index("driver->rx_pool.dmx_only = config->rx_dmx_only;")
        self.assertLess(driver.index("dmx_rx_pool_init(&driver->rx_pool"), mode)
        self.assertLess(mode, driver.index("dmx_uart_init(dmx_num, driver"))
        config = (ROOT / "src/dmx/include/types.h").read_text(encoding="utf-8")
        default = (ROOT / "src/esp_dmx.h").read_text(encoding="utf-8")
        self.assertIn("bool rx_dmx_only;", config)
        self.assertRegex(default, r"false,\s*/\*rx_dmx_only\*/")
        filt = uart.index("dmx_rx_capture_ignores_start_code(")
        capture = uart.index("dmx_rx_capture_chunk_isr(")
        self.assertLess(filt, capture)
        block = uart[filt:capture]
        for token in ("DMX_STATUS_IDLE", "DMX_PROGRESS_STALE", "DMX_HEAD_WAITING_FOR_BREAK",
                      "dmx_uart_clear_interrupt", "taskEXIT_CRITICAL_ISR", "continue;"):
            self.assertIn(token, block)
        self.assertIn("dmx_head == 0 && read_len > 0", uart[filt - 160:filt])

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
        body = body.split("\n}", 1)[0]
        enter = body.index("taskENTER_CRITICAL(DMX_SPINLOCK(dmx_num))")
        release = body.index("dmx_rx_pool_release(&driver->rx_pool, lease)")
        leave = body.index("taskEXIT_CRITICAL(DMX_SPINLOCK(dmx_num))")
        registry = body.index("if (released) dmx_driver_lease_released(dmx_num)")
        self.assertLess(enter, release)
        self.assertLess(release, leave)
        self.assertLess(leave, registry)
        self.assertNotIn("xSemaphoreTakeRecursive", body)
        self.assertNotIn("lease->", body)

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

    def test_gpio_sniffer_does_not_change_tx_progress(self):
        source = (ROOT / "src/dmx/hal/gpio.c").read_text(encoding="utf-8")
        isr = source.split("static void DMX_ISR_ATTR dmx_gpio_isr(", 1)[1]
        isr = isr.split("\n}", 1)[0]
        locked = isr.split("taskENTER_CRITICAL_ISR", 1)[1]
        locked, unlocked = locked.split("taskEXIT_CRITICAL_ISR", 1)
        self.assertIn("driver->dmx.status != DMX_STATUS_SENDING", locked)
        for progress in ("IN_BREAK", "IN_MAB"):
            self.assertIn(f"receiving && driver->dmx.progress == DMX_PROGRESS_{progress}", locked)
        self.assertEqual(locked.count("driver->dmx.progress = DMX_"), 2)
        self.assertNotIn("driver->dmx.progress", unlocked)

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
        allocation, cleanup = body.split("// Cleanup on mutex allocation failure", 1)
        self.assertIn("driver->mux = xSemaphoreCreateRecursiveMutex()", allocation)
        for name in ("rx_dmx_ready", "rx_rdm_ready"):
            self.assertRegex(allocation, rf"driver->{name}\s*=\s*xSemaphoreCreateCounting\(DMX_RX_POOL_BUFFER_COUNT, 0\)")
        for name in ("rx_mixed_ready", "rx_request_ready", "rx_controller_start"):
            self.assertIn(f"driver->{name} = xSemaphoreCreateBinary()", allocation)
        condition = allocation.split("if (!mux_allocated", 1)[1]
        for name in ("rx_dmx_ready", "rx_rdm_ready"):
            self.assertIn(f"const bool {name}_allocated = driver->{name} != NULL", allocation)
            self.assertIn(f"!{name}_allocated", condition)
        self.assertIn("const bool mux_allocated = driver->mux != NULL", allocation)
        for name in ("rx_mixed_ready", "rx_request_ready", "rx_controller_start"):
            self.assertIn(f"driver->{name} == NULL", condition)
        free = cleanup.index("heap_caps_free(driver)")
        for marker in ("dmx_driver[dmx_num] = NULL", "registry_installing[dmx_num] = false",
                       "registry_installer[dmx_num] = NULL", "dmx_driver_guard_release(&failed_install)"):
            self.assertLess(cleanup.index(marker), free)
        for name in ("mux", "rx_dmx_ready", "rx_rdm_ready", "rx_mixed_ready", "rx_request_ready", "rx_controller_start"):
            self.assertRegex(cleanup, rf"if \(driver->{name} != NULL\) \{{\s*vSemaphoreDelete\(driver->{name}\);")
            self.assertLess(cleanup.index(f"vSemaphoreDelete(driver->{name})"), free)
        self.assertNotIn("driver->", cleanup[free:])

    def test_external_leases_are_counted_on_acquire(self):
        source = (ROOT / "src/dmx/io.c").read_text(encoding="utf-8")
        # Match definitions, not the forward declaration of the DMX helper.
        for name, kind in (("dmx_receive_pool_next", "DMX"),
                           ("dmx_rdm_pool_acquire", "RDM")):
            with self.subTest(path=name):
                match = re.search(rf"(?m)^(?:static )?bool {name}\([^;{{}}]+\)\s*\{{", source)
                self.assertIsNotNone(match)
                body = source[match.end():].split("\n}", 1)[0]
                self.assertEqual(body.count("dmx_driver_lease_acquired(dmx_num)"), 1)
                pool = re.search(rf"dmx_rx_pool_acquire\(&driver->rx_pool,\s*DMX_RX_FRAME_KIND_{kind}, lease\)", body)
                self.assertIsNotNone(pool)
                count = body.index("dmx_driver_lease_acquired(dmx_num)")
                self.assertLess(pool.start(), count)
                self.assertLess(body.index("if (!acquired)", pool.end()), count)
                failure = body.split("if (!dmx_driver_lease_acquired(dmx_num))", 1)[1]
                self.assertRegex(failure, r"taskENTER_CRITICAL\(DMX_SPINLOCK\(dmx_num\)\);\s*dmx_rx_pool_release\(&driver->rx_pool, lease\);\s*taskEXIT_CRITICAL\(DMX_SPINLOCK\(dmx_num\)\);")
                self.assertIn("return false;", failure)

if __name__ == "__main__":
    unittest.main()
