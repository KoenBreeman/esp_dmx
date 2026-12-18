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
        for name in ("rx_dmx_ready", "rx_rdm_ready"):
            self.assertIn(f"const bool {name}_allocated = driver->{name} != NULL", body)
            self.assertIn(f"!{name}_allocated", body)
        for name in ("rx_mixed_ready", "rx_request_ready", "rx_controller_start"):
            self.assertIn(f"driver->{name} == NULL", body)

    def test_partial_allocation_cleanup_order(self):
        source = (ROOT / "src/dmx/driver.c").read_text(encoding="utf-8")
        body = source.split("if (!mux_allocated || !rx_dmx_ready_allocated ||", 1)[1]
        body = body.split("// Driver configuration", 1)[0]

        steps = [
            "dmx_driver[dmx_num] = NULL",
            "registry_installing[dmx_num] = false",
            "dmx_driver_guard_release(&failed_install)",
            "if (driver->rx_dmx_ready != NULL)",
            "vSemaphoreDelete(driver->rx_dmx_ready)",
            "if (driver->rx_rdm_ready != NULL)",
            "vSemaphoreDelete(driver->rx_rdm_ready)",
            "if (driver->rx_mixed_ready != NULL)",
            "vSemaphoreDelete(driver->rx_mixed_ready)",
            "if (driver->rx_request_ready != NULL)",
            "vSemaphoreDelete(driver->rx_request_ready)",
            "if (driver->rx_controller_start != NULL)",
            "vSemaphoreDelete(driver->rx_controller_start)",
            "if (driver->mux != NULL)",
            "vSemaphoreDelete(driver->mux)",
            "heap_caps_free(driver)",
        ]
        positions = [body.index(step) for step in steps]
        self.assertEqual(positions, sorted(positions))

    def test_each_semaphore_is_deleted_only_when_allocated(self):
        source = (ROOT / "src/dmx/driver.c").read_text(encoding="utf-8")
        body = source.split("if (!mux_allocated || !rx_dmx_ready_allocated ||", 1)[1]
        body = body.split("// Driver configuration", 1)[0]

        for name in ("mux", "rx_dmx_ready", "rx_rdm_ready", "rx_mixed_ready",
                     "rx_request_ready", "rx_controller_start"):
            self.assertIn(f"if (driver->{name} != NULL)", body)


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

        self.assertIn("rdm_read_pd_with_lease(", handler)
        self.assertIn("RDM_NR_FORMAT_ERROR", handler)
        self.assertIn("RDM_NR_DATA_OUT_OF_RANGE", handler)
        self.assertNotIn("rdm_queue_pop(", handler)
        self.assertNotIn("rdm_queue_remove_head(", handler)
        self.assertIn("header->pdl != 1", handler)
        self.assertIn("rdm_queue_stage(dmx_num, driver, header, &reply, true)", handler)
        internal = (ROOT / "src/rdm/responder/include/queue_internal.h").read_text(encoding="utf-8")
        self.assertIn("if (sent && queue->staged)", internal)
        self.assertIn("if (queue->staged_pop) rdm_queue_remove_head(queue)", internal)
        dispatch = (ROOT / "src/rdm/responder.c").read_text(encoding="utf-8")
        self.assertLess(dispatch.index("response_sent = dmx_wait_sent("),
                        dispatch.index("rdm_queue_finish_locked(driver, response_sent)"))
        self.assertIn("RDM_PID_STATUS_MESSAGE", handler)

    def test_queued_message_checks_missing_definition_and_handler(self):
        source = (ROOT / "src/rdm/responder/queue_status.c").read_text(
            encoding="utf-8"
        )
        handler = source.split("static size_t rdm_rhd_get_queued_message(", 1)[1]
        handler = handler.split("\n}", 1)[0]

        self.assertIn("legacy && legacy->get.handler", handler)
        self.assertIn("status && status->get.handler", handler)
        self.assertIn("RDM_NR_HARDWARE_FAULT", handler)


class PersonalityDescriptionRegressionTests(unittest.TestCase):
    def test_personality_description_getter_checks_output_pointer(self):
        source = (ROOT / "src/rdm/responder/dmx_setup.c").read_text(
            encoding="utf-8"
        )
        getter = source.split(
            "size_t rdm_get_dmx_personality_description(", 1
        )[1]
        getter = getter.split("\n}", 1)[0]

        self.assertIn(
            "DMX_CHECK(personality_description != NULL, 0,",
            getter,
        )
        self.assertLess(
            getter.index("DMX_CHECK(personality_description != NULL"),
            getter.index("memcpy(personality_description"),
        )


if __name__ == "__main__":
    unittest.main()
