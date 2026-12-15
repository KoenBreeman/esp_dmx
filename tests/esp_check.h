/**
 * @file tests/esp_check.h
 * @brief Mock esp_check.h header for host-side testing
 *
 * This header provides mock ESP-IDF error checking macros for host compilation.
 */

#ifndef TESTS_ESP_CHECK_H_
#define TESTS_ESP_CHECK_H_

#ifdef __cplusplus
extern "C" {
#endif

/** Mock error code type */
typedef int esp_err_t;

/** Mock result codes */
#define ESP_OK 0
#define ESP_FAIL -1

/* The host has no ESP-IDF logger. Explicit logging mocks can override it. */
#ifndef ESP_LOGE
#define ESP_LOGE(...) ((void)0)
#endif

/** Mock error checking macros (no-op for host tests) */
#define ESP_RETURN_ON_ERROR(x, tag, ...) do { \
  esp_err_t _err_code = (x); \
  if (_err_code != ESP_OK) return _err_code; \
} while(0)

#define ESP_RETURN_ON_FALSE(cond, err, tag, ...) do { \
  if (!(cond)) return (err); \
} while(0)

#define ESP_GOTO_ON_ERROR(x, label, tag, ...) do { \
  esp_err_t _err_code = (x); \
  if (_err_code != ESP_OK) goto label; \
} while(0)

#ifdef __cplusplus
}
#endif

#endif  // TESTS_ESP_CHECK_H_
