from pathlib import Path
import unittest

ROOT = Path(__file__).resolve().parents[1]


class DriverAllocationRegressionTests(unittest.TestCase):
    def test_both_semaphore_allocations_are_checked(self):
        source = (ROOT / "src/dmx/driver.c").read_text(encoding="utf-8")
        body = source.split("// Allocate mutex", 1)[1]
        body = body.split("// Driver configuration", 1)[0]

        self.assertIn("xSemaphoreCreateRecursiveMutex()", body)
        self.assertIn("xSemaphoreCreateCounting(", body)
        self.assertIn("const bool mux_allocated = driver->mux != NULL", body)
        self.assertIn("const bool rx_ready_allocated = driver->rx_ready != NULL", body)
        self.assertIn("if (!mux_allocated || !rx_ready_allocated)", body)

    def test_partial_allocation_cleanup_order(self):
        source = (ROOT / "src/dmx/driver.c").read_text(encoding="utf-8")
        body = source.split("if (!mux_allocated || !rx_ready_allocated)", 1)[1]
        body = body.split("// Driver configuration", 1)[0]

        steps = [
            "dmx_driver[dmx_num] = NULL",
            "registry_installing[dmx_num] = false",
            "dmx_driver_guard_release(&failed_install)",
            "if (driver->rx_ready != NULL)",
            "vSemaphoreDelete(driver->rx_ready)",
            "if (driver->mux != NULL)",
            "vSemaphoreDelete(driver->mux)",
            "heap_caps_free(driver)",
        ]
        positions = [body.index(step) for step in steps]
        self.assertEqual(positions, sorted(positions))

    def test_each_semaphore_is_deleted_only_when_allocated(self):
        source = (ROOT / "src/dmx/driver.c").read_text(encoding="utf-8")
        body = source.split("if (!mux_allocated || !rx_ready_allocated)", 1)[1]
        body = body.split("// Driver configuration", 1)[0]

        self.assertIn("if (driver->rx_ready != NULL)", body)
        self.assertIn("if (driver->mux != NULL)", body)


class QueuedMessageRegressionTests(unittest.TestCase):
    def test_queued_message_uses_explicit_request_and_response_formats(self):
        source = (ROOT / "src/rdm/responder/queue_status.c").read_text(
            encoding="utf-8"
        )
        registration = source.split("rdm_register_queued_message(", 1)[1]

        self.assertIn('.request.format = "b$"', registration)
        self.assertIn('.response.format = "b$"', registration)

    def test_queued_message_handler_validates_request_data(self):
        source = (ROOT / "src/rdm/responder/queue_status.c").read_text(
            encoding="utf-8"
        )
        handler = source.split("static size_t rdm_rhd_get_queued_message(", 1)[1]
        handler = handler.split("\n}", 1)[0]

        self.assertIn("rdm_read_pd(", handler)
        self.assertIn("RDM_NR_FORMAT_ERROR", handler)
        self.assertIn("RDM_NR_DATA_OUT_OF_RANGE", handler)
        self.assertIn("rdm_queue_pop(dmx_num)", handler)
        self.assertIn("RDM_PID_STATUS_MESSAGE", handler)


if __name__ == "__main__":
    unittest.main()