/* Adapted from Claude's deterministic host test harness.
 * Only B1/B2/M1 remain deferred after fix 07. Exact per-suite counts are
 * mandatory; a new failure, missing expected check or XPASS fails the job.
 * ESPDMX_STRICT=1 also fails on the six known deferred assertions.
 */
#pragma once
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static int tf_fail, tf_xfail, tf_xpass, tf_pass;
static int tf_b1, tf_b2, tf_m1;
static const char *tf_test = "";
#define TF_RUN(fn) do { tf_test = #fn; fn(); } while (0)
#define CHECK(c) do { if (c) ++tf_pass; else { ++tf_fail; \
  printf("FAIL [%s] %s:%d %s\n", tf_test, __FILE__, __LINE__, #c); } } while (0)
static void tf_expected(const char *id, int ok, const char *expr) {
  if (strcmp(id, "B1") == 0) ++tf_b1;
  else if (strcmp(id, "B2") == 0) ++tf_b2;
  else if (strcmp(id, "M1") == 0) ++tf_m1;
  else { ++tf_fail; printf("FAIL: unauthorized XFAIL %s\n", id); return; }
  if (ok) { ++tf_xpass; printf("XPASS [%s] %s: %s\n", tf_test, id, expr); }
  else { ++tf_xfail; printf("XFAIL [%s] %s: %s\n", tf_test, id, expr); }
}
#define REQUIRE_FIXED(id, c) tf_expected((id), !!(c), #c)
#define INFO_VAL(fmt, ...) printf("INFO [%s] " fmt "\n", tf_test, __VA_ARGS__)
static int tf_finish(int b1, int b2, int m1) {
  const char *strict = getenv("ESPDMX_STRICT");
  const int sf = strict && strict[0] == '1';
  if (tf_b1 != b1 || tf_b2 != b2 || tf_m1 != m1) {
    ++tf_fail;
    printf("FAIL: expected debt B1=%d B2=%d M1=%d; saw %d/%d/%d\n",
           b1, b2, m1, tf_b1, tf_b2, tf_m1);
  }
  printf("SUMMARY pass=%d fail=%d xfail=%d xpass=%d%s\n", tf_pass, tf_fail,
         tf_xfail, tf_xpass, sf ? " (strict)" : "");
  return (tf_fail || tf_xpass || (sf && tf_xfail)) ? 1 : 0;
}
