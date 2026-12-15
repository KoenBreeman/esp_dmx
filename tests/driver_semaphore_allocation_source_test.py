"""Source-contract regressions for driver semaphore allocation failures."""
from pathlib import Path
import unittest

ROOT = Path(__file__).resolve().parents[1]
SOURCE = (ROOT / "src/dmx/driver.c").read_text(encoding="utf-8")


def allocation_failure_block():
    start = SOURCE.index("// Allocate mutex")
    end = SOURCE.index("// Driver configuration", start)
    return SOURCE[start:end]


class DriverSemaphoreAllocationTests(unittest.TestCase):
    def test_all_six_sync_objects_are_allocated_and_checked(self):
        block = allocation_failure_block()
        self.assertIn("xSemaphoreCreateRecursiveMutex()", block)
        self.assertEqual(block.count("xSemaphoreCreateCounting(DMX_RX_POOL_BUFFER_COUNT, 0)"), 2)
        self.assertEqual(block.count("xSemaphoreCreateBinary()"), 3)
        for name in ("mux", "rx_dmx_ready", "rx_rdm_ready"):
            self.assertIn(f"const bool {name}_allocated = driver->{name} != NULL", block)
            self.assertIn(f"!{name}_allocated", block)
        for name in ("rx_mixed_ready", "rx_request_ready", "rx_controller_start"):
            self.assertIn(f"driver->{name} == NULL", block)

    def test_registry_is_cleared_on_allocation_failure(self):
        block = allocation_failure_block()
        self.assertIn("dmx_driver[dmx_num] = NULL", block)
        self.assertIn("registry_installing[dmx_num] = false", block)
        self.assertIn("registry_installer[dmx_num] = NULL", block)

    def test_partial_rx_semaphore_allocation_is_cleaned_up(self):
        block = allocation_failure_block()
        for name in ("rx_dmx_ready", "rx_rdm_ready", "rx_mixed_ready",
                     "rx_request_ready", "rx_controller_start"):
            self.assertIn(
                f"if (driver->{name} != NULL) {{\n"
                f"      vSemaphoreDelete(driver->{name});",
                block,
            )

    def test_partial_mutex_allocation_is_cleaned_up(self):
        block = allocation_failure_block()
        self.assertIn(
            "if (driver->mux != NULL) {\n"
            "      vSemaphoreDelete(driver->mux);",
            block,
        )

    def test_guard_is_released_before_driver_memory(self):
        block = allocation_failure_block()
        self.assertLess(
            block.index("dmx_driver_guard_release(&failed_install)"),
            block.index("heap_caps_free(driver)"),
        )

    def test_semaphores_are_deleted_before_driver_memory(self):
        block = allocation_failure_block()
        free_driver = block.index("heap_caps_free(driver)")
        for name in ("mux", "rx_dmx_ready", "rx_rdm_ready", "rx_mixed_ready",
                     "rx_request_ready", "rx_controller_start"):
            self.assertLess(block.index(f"vSemaphoreDelete(driver->{name})"), free_driver)

    def test_no_driver_access_after_driver_memory_is_freed(self):
        block = allocation_failure_block()
        free_driver = block.index("heap_caps_free(driver)")
        self.assertNotIn("driver->", block[free_driver:])

    def test_failure_returns_false(self):
        block = allocation_failure_block()
        self.assertIn(
            'DMX_CHECK(false, false, "DMX driver mutex/RX semaphore malloc error")',
            block,
        )


if __name__ == "__main__":
    unittest.main()