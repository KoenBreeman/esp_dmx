from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[1] / "src/rdm/responder.c"
CODE = SOURCE.read_text(encoding="utf-8")


class ResponderLeaseSourceTests(unittest.TestCase):
    def test_null_lease_requires_previously_received_request(self):
        pending = CODE.split("if (lease == NULL) {", 1)[1].split(
            "/* Explicit lease: validate ownership", 1)[0]
        self.assertIn("if (driver->rx_pending_rdm_valid)", pending)
        self.assertIn("driver->rx_pending_rdm_owner", pending)
        self.assertIn("xTaskGetCurrentTaskHandle()", pending)
        self.assertIn("No matching receive", pending)
        self.assertIn("return false", pending)
        self.assertNotIn("dmx_rx_pool_acquire", pending)
        self.assertNotIn("xSemaphoreTake(driver->rx_", pending)

    def test_pending_request_uses_private_data(self):
        self.assertIn("local_lease = driver->rx_pending_rdm_lease", CODE)
        self.assertIn("local_lease.data != driver->rx_pending_rdm_data", CODE)
        self.assertIn("driver->rx_responder_snapshot = &local_lease", CODE)
        self.assertIn("dmx_pending_rdm_release(dmx_num, driver)", CODE)

    def test_pending_request_releases_pool_before_dispatch(self):
        io = (SOURCE.parents[1] / "dmx/io.c").read_text(encoding="utf-8")
        store = io.split("static bool dmx_pending_rdm_store(", 2)[-1].split("\n}", 1)[0]
        self.assertIn("memcpy(driver->rx_pending_rdm_data, view.data, size)", store)
        self.assertLess(store.index("dmx_pool_release_lease(port, lease)"),
                        store.index("driver->rx_pending_rdm_valid = true"))
        self.assertIn("view.owner = NULL", store)

    def test_explicit_lease_checks_rdm_frame_kind(self):
        self.assertIn(
            "lease->kind == DMX_RX_FRAME_KIND_RDM",
            CODE,
        )

    def test_explicit_lease_is_validated_against_pool(self):
        self.assertIn(
            "dmx_rx_pool_lease_is_valid(&driver->rx_pool, lease)",
            CODE,
        )

    def test_explicit_lease_validation_is_protected_by_port_mux(self):
        explicit = CODE.split(
            "/* Explicit lease: validate ownership", 1
        )[1].split("// Get the RDM header", 1)[0]

        self.assertIn("taskENTER_CRITICAL(DMX_SPINLOCK(dmx_num))", explicit)
        self.assertIn("taskEXIT_CRITICAL(DMX_SPINLOCK(dmx_num))", explicit)

    def test_invalid_explicit_lease_is_rejected(self):
        explicit = CODE.split(
            "/* Explicit lease: validate ownership", 1
        )[1].split("// Get the RDM header", 1)[0]

        self.assertIn("if (!lease_valid)", explicit)
        self.assertIn("xSemaphoreGiveRecursive(driver->mux)", explicit)
        self.assertIn("return false", explicit)

    def test_explicit_lease_does_not_acquire_or_release_pool_lease(self):
        explicit = CODE.split(
            "/* Explicit lease: validate ownership", 1
        )[1].split("// Get the RDM header", 1)[0]

        self.assertNotIn("dmx_rx_pool_acquire", explicit)
        self.assertNotIn("dmx_rx_pool_release", explicit)
        self.assertIn("should_release = false", explicit)

    def test_request_identity_is_rechecked_before_dispatch(self):
        self.assertIn("dmx_rdm_request_is_current_locked(driver, current_lease)", CODE)
        self.assertIn("rdm_read_header_with_lease(dmx_num, current_lease, &header)", CODE)
        self.assertLess(CODE.index("dmx_rdm_request_is_current_locked(driver, current_lease)"),
                        CODE.index("rdm_read_header_with_lease(dmx_num, current_lease, &header)"))

    def test_current_lease_is_cleared(self):
        self.assertIn(
            "memset(&driver->rx_current_rdm_lease, 0",
            CODE,
        )

    def test_legacy_api_uses_null_lease(self):
        self.assertIn(
            "return rdm_send_response_with_lease(dmx_num, NULL)",
            CODE,
        )

    def test_fake_placeholder_test_is_not_used(self):
        self.assertNotIn("TEST_ASSERT(1,", CODE)


if __name__ == "__main__":
    unittest.main(verbosity=2)
