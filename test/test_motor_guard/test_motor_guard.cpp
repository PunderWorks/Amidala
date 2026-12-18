#include <unity.h>

#include "core/motor_guard.h"

using motor_guard::FreezeGuard;
using motor_guard::TimeoutRefresh;

void setUp(void) {}
void tearDown(void) {}

static void test_stop_pulse_is_the_midpoint() {
  TEST_ASSERT_EQUAL_UINT16(1500, motor_guard::stopPulseUs(1000, 2000));
  TEST_ASSERT_EQUAL_UINT16(1500, motor_guard::stopPulseUs(2000, 1000));  // reversed range
  TEST_ASSERT_EQUAL_UINT16(1450, motor_guard::stopPulseUs(900, 2000));
}

static void test_pulse_to_duty() {
  // 14-bit (ESP32-S3): 1500 us of 20000 us is 1228.8 of 16384.
  TEST_ASSERT_EQUAL_UINT32(1228, motor_guard::pulseToDuty(1500, 14));
  TEST_ASSERT_EQUAL_UINT32(819, motor_guard::pulseToDuty(1000, 14));
  TEST_ASSERT_EQUAL_UINT32(1638, motor_guard::pulseToDuty(2000, 14));
  // 16-bit (classic ESP32).
  TEST_ASSERT_EQUAL_UINT32(4915, motor_guard::pulseToDuty(1500, 16));
}

static void test_freeze_not_armed_before_loop_runs() {
  FreezeGuard g(1000);
  TEST_ASSERT_FALSE(g.check(50000));
}

static void test_freeze_trips_once_per_stall() {
  FreezeGuard g(1000);
  g.alive(100);
  TEST_ASSERT_FALSE(g.check(900));
  TEST_ASSERT_FALSE(g.check(1100));  // exactly the timeout: not yet
  TEST_ASSERT_TRUE(g.check(1101));
  TEST_ASSERT_FALSE(g.check(1300));  // same stall: once only
  TEST_ASSERT_FALSE(g.check(9000));
}

static void test_freeze_rearms_and_reports_the_stall() {
  FreezeGuard g(1000);
  g.alive(100);
  TEST_ASSERT_TRUE(g.check(1200));
  TEST_ASSERT_EQUAL_UINT32(2900, g.alive(3000));  // loop came back: report it
  TEST_ASSERT_EQUAL_UINT32(0, g.alive(3010));     // reported once
  TEST_ASSERT_FALSE(g.check(3500));
  TEST_ASSERT_TRUE(g.check(4011));                // a new stall trips again
}

static void test_freeze_quiet_loop_reports_nothing() {
  FreezeGuard g(1000);
  g.alive(100);
  TEST_ASSERT_EQUAL_UINT32(0, g.alive(5000));  // slow, but nobody acted on it
}

static void test_freeze_handles_millis_wrap() {
  FreezeGuard g(1000);
  g.alive(UINT32_MAX - 200);
  TEST_ASSERT_FALSE(g.check(500));  // 701 ms later
  TEST_ASSERT_TRUE(g.check(900));   // 1101 ms later
}

static void test_refresh_first_send_is_immediate() {
  TimeoutRefresh r(2000);
  TEST_ASSERT_TRUE(r.due(0));
  r.sent(0, true);
  TEST_ASSERT_FALSE(r.due(1999));
  TEST_ASSERT_TRUE(r.due(2000));
}

static void test_refresh_gives_up_when_first_request_refused() {
  TimeoutRefresh r(2000);
  r.sent(0, false);
  TEST_ASSERT_FALSE(r.supported());
  TEST_ASSERT_FALSE(r.due(10000));
}

static void test_refresh_keeps_trying_after_an_ack() {
  TimeoutRefresh r(2000);
  r.sent(0, true);
  r.sent(2000, false);  // controller's power is off
  TEST_ASSERT_TRUE(r.supported());
  TEST_ASSERT_TRUE(r.due(4000));
  r.sent(4000, true);   // power back: setting restored
  TEST_ASSERT_TRUE(r.supported());
}

static void test_refresh_without_acks_always_runs() {
  // Sabertooth never answers: Amidala reports every send as acknowledged.
  TimeoutRefresh r(2000);
  for (uint32_t t = 0; t < 10000; t += 2000) {
    TEST_ASSERT_TRUE(r.due(t));
    r.sent(t, true);
  }
}

int main(int, char **) {
  UNITY_BEGIN();
  RUN_TEST(test_stop_pulse_is_the_midpoint);
  RUN_TEST(test_pulse_to_duty);
  RUN_TEST(test_freeze_not_armed_before_loop_runs);
  RUN_TEST(test_freeze_trips_once_per_stall);
  RUN_TEST(test_freeze_rearms_and_reports_the_stall);
  RUN_TEST(test_freeze_quiet_loop_reports_nothing);
  RUN_TEST(test_freeze_handles_millis_wrap);
  RUN_TEST(test_refresh_first_send_is_immediate);
  RUN_TEST(test_refresh_gives_up_when_first_request_refused);
  RUN_TEST(test_refresh_keeps_trying_after_an_ack);
  RUN_TEST(test_refresh_without_acks_always_runs);
  return UNITY_END();
}
