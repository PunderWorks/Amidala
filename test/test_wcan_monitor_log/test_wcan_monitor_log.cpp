// Tests for WirelessCAN monitor lines and their throttle (wcan_monitor_log.h).
#include <string.h>

#include "can/wcan_monitor_log.h"
#include <unity.h>

using wcan::HeardFrame;
using wcan::MonitorThrottle;

void setUp() {}
void tearDown() {}

static HeardFrame dronecan() {
  HeardFrame f;
  f.id = 0x1A2B3C4D;
  f.extended = true;
  f.dlc = 8;
  for (uint8_t i = 0; i < 8; i++) f.data[i] = i + 1;
  f.peerNode = 42;
  f.rssi = -58;
  return f;
}

void test_an_extended_frame_from_a_known_board() {
  char line[96];
  size_t n = wcan::formatHeard(dronecan(), line, sizeof line);
  TEST_ASSERT_EQUAL_STRING("AIR n42 -58dBm 1A2B3C4D [8] 01 02 03 04 05 06 07 08", line);
  TEST_ASSERT_EQUAL(strlen(line), n);
}

void test_a_standard_frame_from_a_board_not_yet_named() {
  HeardFrame f;
  f.id = 0x123;
  f.dlc = 2;
  f.data[0] = 0xAB;
  f.data[1] = 0x0C;
  f.peerMacTail[0] = 0x01;
  f.peerMacTail[1] = 0xC4;
  f.rssi = -90;
  char line[96];
  wcan::formatHeard(f, line, sizeof line);
  TEST_ASSERT_EQUAL_STRING("AIR ?01:C4 -90dBm 123 [2] AB 0C", line);
}

void test_a_remote_frame_shows_no_data() {
  HeardFrame f = dronecan();
  f.remote = true;
  f.dlc = 4;
  char line[96];
  wcan::formatHeard(f, line, sizeof line);
  TEST_ASSERT_EQUAL_STRING("AIR n42 -58dBm 1A2B3C4D [4] R", line);
}

void test_a_bad_length_shows_at_most_8_bytes() {
  HeardFrame f = dronecan();
  f.dlc = 15;
  char line[96];
  wcan::formatHeard(f, line, sizeof line);
  TEST_ASSERT_EQUAL_STRING("AIR n42 -58dBm 1A2B3C4D [15] 01 02 03 04 05 06 07 08", line);
}

void test_a_short_buffer_is_cut_but_terminated() {
  char line[20];
  memset(line, 'x', sizeof line);
  size_t n = wcan::formatHeard(dronecan(), line, sizeof line);
  TEST_ASSERT_EQUAL('\0', line[sizeof line - 1]);
  TEST_ASSERT_EQUAL(strlen(line), n);
  TEST_ASSERT_TRUE(n < sizeof line);
  TEST_ASSERT_EQUAL(0, wcan::formatHeard(dronecan(), nullptr, 10));
  char none[1] = {'x'};
  TEST_ASSERT_EQUAL(0, wcan::formatHeard(dronecan(), none, 0));
  TEST_ASSERT_EQUAL('x', none[0]);
}

void test_throttle_shows_the_first_few_each_second_and_counts_the_rest() {
  MonitorThrottle t(3);
  uint32_t now = 5000;
  int shown = 0;
  for (int i = 0; i < 10; i++) shown += t.allow(now + i) ? 1 : 0;
  TEST_ASSERT_EQUAL(3, shown);
  TEST_ASSERT_EQUAL(0, t.takeNotShown());  // the window hasn't ended
  t.roll(now + 999);
  TEST_ASSERT_EQUAL(0, t.takeNotShown());
  t.roll(now + 1000);
  TEST_ASSERT_EQUAL(7, t.takeNotShown());
  TEST_ASSERT_EQUAL(0, t.takeNotShown());  // only once
  // A new window shows three again.
  TEST_ASSERT_TRUE(t.allow(now + 1001));
  TEST_ASSERT_TRUE(t.allow(now + 1002));
  TEST_ASSERT_TRUE(t.allow(now + 1003));
  TEST_ASSERT_FALSE(t.allow(now + 1004));
}

void test_throttle_survives_millis_rollover() {
  MonitorThrottle t(1);
  uint32_t now = 0xFFFFFE00u;
  TEST_ASSERT_TRUE(t.allow(now));
  TEST_ASSERT_FALSE(t.allow(now + 100));
  TEST_ASSERT_FALSE(t.allow(0xFFFFFFFFu));
  // 0x200 + 0x2E8 = 1000 ms after the window began, past the wrap.
  TEST_ASSERT_TRUE(t.allow(now + 1000));  // wraps to 0x000001E8
  TEST_ASSERT_EQUAL(2, t.takeNotShown());
}

void test_throttle_reset_forgets_counts() {
  MonitorThrottle t(1);
  t.allow(10);
  t.allow(11);
  t.reset();
  t.roll(2000);
  TEST_ASSERT_EQUAL(0, t.takeNotShown());
  TEST_ASSERT_TRUE(t.allow(2001));
}

int main() {
  UNITY_BEGIN();
  RUN_TEST(test_an_extended_frame_from_a_known_board);
  RUN_TEST(test_a_standard_frame_from_a_board_not_yet_named);
  RUN_TEST(test_a_remote_frame_shows_no_data);
  RUN_TEST(test_a_bad_length_shows_at_most_8_bytes);
  RUN_TEST(test_a_short_buffer_is_cut_but_terminated);
  RUN_TEST(test_throttle_shows_the_first_few_each_second_and_counts_the_rest);
  RUN_TEST(test_throttle_survives_millis_rollover);
  RUN_TEST(test_throttle_reset_forgets_counts);
  return UNITY_END();
}
