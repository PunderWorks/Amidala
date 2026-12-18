#include <unity.h>
#include <string.h>

#include "core/reset_reason.h"

void setUp() {}
void tearDown() {}

static void test_names() {
  TEST_ASSERT_EQUAL_STRING("power on", reset_reason::name(reset_reason::kPowerOn));
  TEST_ASSERT_EQUAL_STRING("reset button", reset_reason::name(reset_reason::kExternal));
  TEST_ASSERT_EQUAL_STRING("restart", reset_reason::name(reset_reason::kSoftware));
  TEST_ASSERT_EQUAL_STRING("crash", reset_reason::name(reset_reason::kPanic));
  TEST_ASSERT_EQUAL_STRING("watchdog", reset_reason::name(reset_reason::kTaskWatchdog));
  TEST_ASSERT_EQUAL_STRING("brownout", reset_reason::name(reset_reason::kBrownout));
}

static void test_every_code_has_a_name() {
  for (int code = reset_reason::kPowerOn; code <= reset_reason::kCpuLockup; code++) {
    TEST_ASSERT_NOT_EQUAL(0, strcmp("unknown", reset_reason::name(code)));
  }
}

static void test_unknown_codes() {
  TEST_ASSERT_EQUAL_STRING("unknown", reset_reason::name(reset_reason::kUnknown));
  TEST_ASSERT_EQUAL_STRING("unknown", reset_reason::name(99));
  TEST_ASSERT_EQUAL_STRING("unknown", reset_reason::name(-1));
}

static void test_unexpected() {
  TEST_ASSERT_TRUE(reset_reason::unexpected(reset_reason::kTaskWatchdog));
  TEST_ASSERT_TRUE(reset_reason::unexpected(reset_reason::kIntWatchdog));
  TEST_ASSERT_TRUE(reset_reason::unexpected(reset_reason::kOtherWatchdog));
  TEST_ASSERT_TRUE(reset_reason::unexpected(reset_reason::kPanic));
  TEST_ASSERT_TRUE(reset_reason::unexpected(reset_reason::kBrownout));
  TEST_ASSERT_TRUE(reset_reason::unexpected(reset_reason::kPowerGlitch));
  TEST_ASSERT_TRUE(reset_reason::unexpected(reset_reason::kCpuLockup));
  TEST_ASSERT_FALSE(reset_reason::unexpected(reset_reason::kPowerOn));
  TEST_ASSERT_FALSE(reset_reason::unexpected(reset_reason::kExternal));
  TEST_ASSERT_FALSE(reset_reason::unexpected(reset_reason::kSoftware));
  TEST_ASSERT_FALSE(reset_reason::unexpected(reset_reason::kUsb));
  TEST_ASSERT_FALSE(reset_reason::unexpected(reset_reason::kUnknown));
}

int main() {
  UNITY_BEGIN();
  RUN_TEST(test_names);
  RUN_TEST(test_every_code_has_a_name);
  RUN_TEST(test_unknown_codes);
  RUN_TEST(test_unexpected);
  return UNITY_END();
}
