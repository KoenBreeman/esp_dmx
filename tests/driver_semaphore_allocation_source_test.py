"""Source-contract regressions for driver semaphore allocation failures."""
from pathlib import Path
import unittest

ROOT = Path(__file__).resolve().parents[1]
SOURCE = (ROOT / "src/dmx/driver.c").read_text(encoding="utf-8")


def allocation_failure_block():
    start = SOURCE.index("const bool mux_allocated")
    end = SOURCE.index("// Driver configuration", start)
    return SOURCE[start:end]


class DriverSemaphoreAllocationTests(unittest.TestCase):
    def test_both_semaphores_are_allocated_and_checked(self):
        block = allocation_failure_block()
        self.assertIn("xSemaphoreCreateRecursiveMutex()", block)
        self.assertIn("xSemaphoreCreateCounting(DMX_RX_POOL_BUFFER_COUNT, 0)", block)
        self.assertIn("const bool mux_allocated", block)
        self.assertIn("const bool rx_ready_allocated", block)
        self.assertIn("if (!mux_allocated || !rx_ready_allocated)", block)

    def test_registry_is_cleared_on_allocation_failure(self):
        block = allocation_failure_block()
        self.assertIn("dmx_driver[dmx_num] = NULL", block)
        self.assertIn("registry_installing[dmx_num] = false", block)
        self.assertIn("registry_installer[dmx_num] = NULL", block)

    def test_partial_rx_semaphore_allocation_is_cleaned_up(self):
        block = allocation_failure_block()
        self.assertIn(
            "if (driver->rx_ready != NULL) {\n"
            "      vSemaphoreDelete(driver->rx_ready);",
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
        self.assertLess(block.index("vSemaphoreDelete(driver->rx_ready)"), free_driver)
        self.assertLess(block.index("vSemaphoreDelete(driver->mux)"), free_driver)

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