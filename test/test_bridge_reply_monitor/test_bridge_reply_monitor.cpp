// Tests for showing DroidCANBridge replies in the Serial Monitor
// (bridge_reply_monitor.h).
#include <string.h>

#include "arduino_mock.h"
#define MONITOR_BUF_OWNER
#include "console/monitor_buf.h"
#include "can/bridge_reply_monitor.h"
#include <unity.h>

static void resetBuf() {
  memset(sMonBuf, 0, sizeof(MonLine) * MON_LINES);
  sMonHead = 0;
  sMonCount = 0;
  sMonSeq = 0;
}

void setUp() { resetBuf(); }
void tearDown() {}

// The n-th line written (0 = the first).
static const MonLine &line(uint16_t n) {
  uint16_t first = (uint16_t)((sMonHead + MON_LINES - sMonCount) % MON_LINES);
  return sMonBuf[(first + n) % MON_LINES];
}

static void feed(BridgeReplyMonitor &m, uint8_t id, const char *label, const char *text, uint32_t now) {
  m.feed(id, label, (const uint8_t *)text, (uint8_t)strlen(text), now);
}

void test_a_reply_is_one_line_under_the_bridge_label() {
  BridgeReplyMonitor m;
  feed(m, 74, "hcr", "HCR ", 100);
  feed(m, 74, "hcr", "v1.2\r\n", 110);
  TEST_ASSERT_EQUAL(1, sMonCount);
  TEST_ASSERT_EQUAL_STRING("hcr: HCR v1.2", line(0).text);
  TEST_ASSERT_EQUAL('r', line(0).cls);  // an RX line: the monitor's RX toggle hides it
}

void test_a_bridge_without_a_label_is_named_by_its_id() {
  BridgeReplyMonitor m;
  feed(m, 72, "", "OK\r", 100);
  feed(m, 73, nullptr, "OK\r", 100);
  TEST_ASSERT_EQUAL_STRING("CAN 72: OK", line(0).text);
  TEST_ASSERT_EQUAL_STRING("CAN 73: OK", line(1).text);
}

void test_a_long_label_is_cut() {
  BridgeReplyMonitor m;
  feed(m, 80, "a-very-long-bridge-label-indeed-32", "OK\r", 100);
  TEST_ASSERT_EQUAL_STRING("a-very-long-bridge: OK", line(0).text);
  TEST_ASSERT_TRUE(strlen(line(0).text) - 2 <= BridgeReplyMonitor::kMaxPrefix);
}

void test_bridges_replying_at_once_keep_their_own_lines() {
  BridgeReplyMonitor m;
  feed(m, 72, "front", "fr", 100);
  feed(m, 73, "rear", "re", 100);
  feed(m, 72, "front", "ont\r", 105);
  feed(m, 73, "rear", "ar\r", 105);
  TEST_ASSERT_EQUAL(2, sMonCount);
  TEST_ASSERT_EQUAL_STRING("front: front", line(0).text);
  TEST_ASSERT_EQUAL_STRING("rear: rear", line(1).text);
}

void test_a_reply_without_a_line_ending_shows_after_a_pause() {
  BridgeReplyMonitor m;
  feed(m, 72, "psi", "done", 1000);
  m.tick(1050);
  TEST_ASSERT_EQUAL(0, sMonCount);
  m.tick(1101);
  TEST_ASSERT_EQUAL(1, sMonCount);
  TEST_ASSERT_EQUAL_STRING("psi: done", line(0).text);
  m.tick(5000);  // nothing more to flush
  TEST_ASSERT_EQUAL(1, sMonCount);
}

void test_the_pause_is_measured_across_millis_rollover() {
  BridgeReplyMonitor m;
  feed(m, 72, "psi", "x", 0xFFFFFFC0u);
  m.tick(0x00000010u);  // 80 ms later
  TEST_ASSERT_EQUAL(0, sMonCount);
  m.tick(0x00000030u);  // 112 ms later
  TEST_ASSERT_EQUAL(1, sMonCount);
}

void test_a_relabelled_bridge_uses_its_new_name_from_the_next_line() {
  BridgeReplyMonitor m;
  feed(m, 72, "old", "a", 100);
  feed(m, 72, "new", "b\r", 100);  // the line began under the old name
  feed(m, 72, "new", "c\r", 100);
  TEST_ASSERT_EQUAL_STRING("old: ab", line(0).text);
  TEST_ASSERT_EQUAL_STRING("new: c", line(1).text);
}

void test_binary_bytes_and_blank_lines_show_nothing() {
  BridgeReplyMonitor m;
  const uint8_t bin[] = {0x00, 0x84, '\r', '\n', 0x07};
  m.feed(75, "maestro", bin, sizeof(bin), 100);
  m.tick(1000);
  TEST_ASSERT_EQUAL(0, sMonCount);
}

void test_vocalizer_can_replies_get_their_own_line() {
  BridgeReplyMonitor m;
  feed(m, 50, "vocalizer", "HC", 100);
  feed(m, 99, "psi", "OK\r", 100);
  feed(m, 50, "vocalizer", "R\r", 105);
  TEST_ASSERT_EQUAL(2, sMonCount);
  TEST_ASSERT_EQUAL_STRING("psi: OK", line(0).text);
  TEST_ASSERT_EQUAL_STRING("vocalizer: HCR", line(1).text);
}

void test_a_maestrocan_reply_shows_under_its_label() {
  BridgeReplyMonitor m;
  feed(m, 119, "maestro24-7F3A", "ok\r", 100);
  TEST_ASSERT_EQUAL(1, sMonCount);
  TEST_ASSERT_EQUAL_STRING("maestro24-7F3A: ok", line(0).text);
}

void test_ids_outside_the_bridge_block_are_ignored() {
  BridgeReplyMonitor m;
  feed(m, 10, "amidala", "x\r", 100);
  feed(m, 49, "x", "x\r", 100);
  feed(m, 51, "x", "x\r", 100);
  feed(m, 69, "x", "x\r", 100);
  feed(m, 120, "x", "x\r", 100);
  m.feed(72, "psi", nullptr, 3, 100);
  TEST_ASSERT_EQUAL(0, sMonCount);
}

int main() {
  UNITY_BEGIN();
  RUN_TEST(test_a_reply_is_one_line_under_the_bridge_label);
  RUN_TEST(test_a_bridge_without_a_label_is_named_by_its_id);
  RUN_TEST(test_a_long_label_is_cut);
  RUN_TEST(test_bridges_replying_at_once_keep_their_own_lines);
  RUN_TEST(test_a_reply_without_a_line_ending_shows_after_a_pause);
  RUN_TEST(test_the_pause_is_measured_across_millis_rollover);
  RUN_TEST(test_a_relabelled_bridge_uses_its_new_name_from_the_next_line);
  RUN_TEST(test_binary_bytes_and_blank_lines_show_nothing);
  RUN_TEST(test_vocalizer_can_replies_get_their_own_line);
  RUN_TEST(test_a_maestrocan_reply_shows_under_its_label);
  RUN_TEST(test_ids_outside_the_bridge_block_are_ignored);
  return UNITY_END();
}
