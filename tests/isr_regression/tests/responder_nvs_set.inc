/* Shared existing failure switch from the overflow fixture. */
static bool fail_nvs;
#ifdef DMX_TEST_COMMIT_INTERVAL
static unsigned commit_attempts;
static uint32_t commit_value;
#endif
bool dmx_nvs_set(dmx_port_t p, rdm_sub_device_t s, rdm_pid_t pid,
                 const void *data, size_t n) {
#ifdef DMX_TEST_COMMIT_INTERVAL
  assert(p == 0 && s == 0 && pid == 0x0656 && n == 4);
  ++commit_attempts;
  memcpy(&commit_value, data, n);
#endif
  (void)p; (void)s; (void)pid; (void)data; (void)n; return !fail_nvs;
}
