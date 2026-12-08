/**
 * @file tests/assert.h
 * @brief Mock assert.h header for host-side testing
 *
 * This header provides assert implementation for host-side testing.
 */

#ifndef TESTS_ASSERT_H_
#define TESTS_ASSERT_H_

#ifdef __cplusplus
extern "C" {
#endif

#include <stdio.h>
#include <stdlib.h>

/** Mock assert implementation (prints and exits on failure) */
#define assert(condition) do { \
  if (!(condition)) { \
    fprintf(stderr, "Assertion failed: %s at %s:%d\n", #condition, __FILE__, __LINE__); \
    exit(1); \
  } \
} while(0)

#ifdef __cplusplus
}
#endif

#endif  // TESTS_ASSERT_H_
