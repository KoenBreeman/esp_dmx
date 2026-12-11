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
        self.assertIn(
            "if (!has_rdm_in_pool)", CODE
        )
        self.assertIn("xSemaphoreGive(driver->rx_ready)", CODE)

    def test_explicit_lease_does_not_acquire_pool_lease(self):
        explicit = CODE.split("} else {", 1)[1].split(
            "// Get the RDM header", 1
        )[0]
        self.assertIn("driver->rx_current_rdm_lease = *lease", explicit)
        self.assertIn("should_release = false", explicit)
        self.assertNotIn("dmx_rx_pool_acquire", explicit)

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
