/**
 * @file tests/stdbool.h
 * @brief Mock stdbool.h header for host-side testing
 *
 * This header provides mock bool type for host compilation.
 */

#ifndef TESTS_STDBOOL_H_
#define TESTS_STDBOOL_H_

#ifdef __cplusplus
extern "C" {
#endif

/** Mock bool type */
#ifndef bool
#define bool _Bool
#endif

#ifndef true
#define true 1
#endif

#ifndef false
#define false 0
#endif

#ifdef __cplusplus
}
#endif

#endif  // TESTS_STDBOOL_H_
