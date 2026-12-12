from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[1] / "src/rdm/responder.c"
CODE = SOURCE.read_text(encoding="utf-8")


class ResponderLeaseSourceTests(unittest.TestCase):
    def test_null_lease_checks_rx_semaphore(self):
        self.assertIn("xSemaphoreTake(driver->rx_ready, 0)", CODE)

    def test_null_lease_acquires_rdm_frame(self):
        self.assertIn(
            "dmx_rx_pool_acquire(&driver->rx_pool, DMX_RX_FRAME_KIND_RDM",
            CODE,
        )

    def test_failed_pool_acquire_returns_rx_token(self):
        self.assertIn("if (!has_rdm_in_pool)", CODE)
        self.assertIn("xSemaphoreGive(driver->rx_ready)", CODE)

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

    def test_owned_lease_is_released(self):
        self.assertIn(
            "dmx_rx_pool_release(&driver->rx_pool, &local_lease)",
            CODE,
        )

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
