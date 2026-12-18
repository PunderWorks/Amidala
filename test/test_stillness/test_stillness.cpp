#include <unity.h>
#include <string.h>

#include "core/stillness.h"

using stillness::Tracker;
using stillness::kSettleMs;

void setUp(void) {}
void tearDown(void) {}

static void test_still_when_nothing_ever_moved() {
  Tracker t;
  t.sample(100, false, false);
  TEST_ASSERT_NULL(t.why(100, false, false));
}

static void test_driving_blocks_until_settled() {
  Tracker t;
  t.sample(1000, true, false);
  TEST_ASSERT_NOT_NULL(strstr(t.why(1000, false, false), "driving"));
  t.sample(1500, false, false);
  TEST_ASSERT_NOT_NULL(t.why(1000 + kSettleMs - 1, false, false));
  TEST_ASSERT_NULL(t.why(1000 + kSettleMs, false, false));
}

static void test_dome_blocks_until_settled() {
  Tracker t;
  t.sample(1000, false, true);
  TEST_ASSERT_NOT_NULL(strstr(t.why(1200, false, false), "dome"));
  TEST_ASSERT_NULL(t.why(1000 + kSettleMs, false, false));
}

static void test_drive_reason_comes_first() {
  Tracker t;
  t.sample(1000, true, true);
  TEST_ASSERT_NOT_NULL(strstr(t.why(1000, false, false), "driving"));
}

static void test_locked_parts_never_block() {
  Tracker t;
  t.sample(1000, true, true);
  TEST_ASSERT_NULL(t.why(1000, true, true));                             // e-stopped
  TEST_ASSERT_NOT_NULL(strstr(t.why(1000, true, false), "dome"));       // only drive off
  TEST_ASSERT_NOT_NULL(strstr(t.why(1000, false, true), "driving"));    // only dome off
}

static void test_moving_again_restarts_the_wait() {
  Tracker t;
  t.sample(1000, true, false);
  t.sample(3500, true, false);
  TEST_ASSERT_NOT_NULL(t.why(1000 + kSettleMs + 100, false, false));
  TEST_ASSERT_NULL(t.why(3500 + kSettleMs, false, false));
}

static void test_millis_wrap() {
  Tracker t;
  t.sample(UINT32_MAX - 100, true, false);
  TEST_ASSERT_NOT_NULL(t.why(500, false, false));
  TEST_ASSERT_NULL(t.why(kSettleMs, false, false));
}

int main(int, char **) {
  UNITY_BEGIN();
  RUN_TEST(test_still_when_nothing_ever_moved);
  RUN_TEST(test_driving_blocks_until_settled);
  RUN_TEST(test_dome_blocks_until_settled);
  RUN_TEST(test_drive_reason_comes_first);
  RUN_TEST(test_locked_parts_never_block);
  RUN_TEST(test_moving_again_restarts_the_wait);
  RUN_TEST(test_millis_wrap);
  return UNITY_END();
}
