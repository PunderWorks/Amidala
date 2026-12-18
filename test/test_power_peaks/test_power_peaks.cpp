// test_power_peaks.cpp
// Tests for include/recent_commands.h, include/power_peaks.h and
// include/power_history.h: what was running at a peak, the session's top
// peaks, and the graph history.

#include "power/power_history.h"
#include "power/power_peaks.h"
#include "console/recent_commands.h"
#include <unity.h>

using namespace dps;

void setUp(void) {}
void tearDown(void) {}

// ---- RecentCommands --------------------------------------------------------------

void test_recent_commands_newest_first_within_the_window() {
  RecentCommands rc;
  rc.note("Leia", 1000);
  rc.note("Dome spin", 6000);
  rc.note("", 6500);       // ignored
  rc.note(nullptr, 6600);  // ignored
  uint32_t ago = 0;
  TEST_ASSERT_EQUAL_STRING("Dome spin", rc.within(0, 8000, 10000, &ago));
  TEST_ASSERT_EQUAL_UINT32(2000, ago);
  TEST_ASSERT_EQUAL_STRING("Leia", rc.within(1, 8000, 10000, &ago));
  TEST_ASSERT_EQUAL_UINT32(7000, ago);
  TEST_ASSERT_NULL(rc.within(2, 8000, 10000, &ago));
  // Leia has fallen out of the window.
  TEST_ASSERT_NOT_NULL(rc.within(0, 12000, 10000, nullptr));
  TEST_ASSERT_NULL(rc.within(1, 12000, 10000, nullptr));
}

void test_recent_commands_keeps_the_last_four_and_truncates_names() {
  RecentCommands rc;
  for (int i = 0; i < 6; i++) {
    char n[8];
    snprintf(n, sizeof(n), "c%d", i);
    rc.note(n, 100 + i);
  }
  rc.note("a-very-long-sequence-name-that-goes-on", 200);
  TEST_ASSERT_EQUAL_STRING("a-very-long-sequence-na", rc.within(0, 300, 1000, nullptr));
  TEST_ASSERT_EQUAL_STRING("c3", rc.within(3, 300, 1000, nullptr));
  TEST_ASSERT_NULL(rc.within(4, 300, 1000, nullptr));
}

// ---- PeakTracker -----------------------------------------------------------------

static PeakContext ctxWith(const char *cmd) {
  PeakContext c;
  if (cmd) {
    RecentCommands rc;
    rc.note(cmd, 0);
    c.fillCommands(rc, 500, PeakContext::kCommandWindowMs);
  }
  return c;
}

static void offer(PeakTracker &t, uint8_t circuit, int32_t ma, uint32_t now, const char *cmd = nullptr) {
  if (t.wants(circuit, ma, now)) t.record(circuit, ma, 24000, now, ctxWith(cmd));
}

void test_regen_and_zero_are_never_peaks() {
  PeakTracker t;
  TEST_ASSERT_FALSE(t.wants(1, 0, 100));
  TEST_ASSERT_FALSE(t.wants(1, -4000, 100));
  TEST_ASSERT_FALSE(t.wants(3, 4000, 100));
  TEST_ASSERT_EQUAL(0, t.count(1));
  TEST_ASSERT_NULL(t.at(1, 0));
  TEST_ASSERT_NULL(t.at(9, 0));
  TEST_ASSERT_EQUAL(0, t.count(0));
  TEST_ASSERT_EQUAL_UINT32(0, t.changes(7));
}

void test_one_surge_is_one_peak_at_its_highest() {
  PeakTracker t;
  offer(t, 1, 3000, 1000, "Leia");
  offer(t, 1, 9000, 1200, "Dome spin");
  offer(t, 1, 5000, 1400);  // lower, same surge: ignored
  TEST_ASSERT_EQUAL(1, t.count(1));
  const Peak *p = t.at(1, 0);
  TEST_ASSERT_EQUAL(9000, p->ma);
  TEST_ASSERT_EQUAL_UINT32(1200, p->atMs);
  TEST_ASSERT_EQUAL_STRING("Dome spin", p->ctx.cmd[0]);
  TEST_ASSERT_EQUAL(216000, p->mw());  // 9 A at 24 V
}

void test_separate_surges_keep_the_top_five_largest_first() {
  PeakTracker t;
  int32_t amps[] = {4000, 9000, 2000, 7000, 6000, 8000, 1000};
  for (int i = 0; i < 7; i++) offer(t, 1, amps[i], 1000 + i * PeakTracker::kSeparationMs);
  TEST_ASSERT_EQUAL(5, t.count(1));
  int32_t want[] = {9000, 8000, 7000, 6000, 4000};
  for (int i = 0; i < 5; i++) TEST_ASSERT_EQUAL(want[i], t.at(1, i)->ma);
  // Smaller than all five: not wanted.
  TEST_ASSERT_FALSE(t.wants(1, 3000, 900000));
  TEST_ASSERT_TRUE(t.wants(1, 5000, 900000));
  // Circuits are separate.
  TEST_ASSERT_EQUAL(0, t.count(2));
}

void test_a_surge_raised_moves_up_the_list() {
  PeakTracker t;
  offer(t, 2, 5000, 0);
  offer(t, 2, 3000, 20000);
  offer(t, 2, 8000, 25000);  // same surge as 3000 (within 10 s): now the biggest
  TEST_ASSERT_EQUAL(2, t.count(2));
  TEST_ASSERT_EQUAL(8000, t.at(2, 0)->ma);
  TEST_ASSERT_EQUAL(5000, t.at(2, 1)->ma);
  uint32_t before = t.changes(2);
  t.reset();
  TEST_ASSERT_EQUAL(0, t.count(2));
  TEST_ASSERT_EQUAL_UINT32(before, t.changes(2));  // reset doesn't rewind the counter
}

void test_peak_context_takes_commands_in_the_window_newest_first() {
  RecentCommands rc;
  rc.note("Old", 0);
  rc.note("Wave", 15000);
  rc.note("Scream", 18000);
  PeakContext c;
  c.fillCommands(rc, 20000, PeakContext::kCommandWindowMs);
  TEST_ASSERT_EQUAL(2, c.cmdCount);
  TEST_ASSERT_EQUAL_STRING("Scream", c.cmd[0]);
  TEST_ASSERT_EQUAL_UINT32(2000, c.cmdAgoMs[0]);
  TEST_ASSERT_EQUAL_STRING("Wave", c.cmd[1]);
}

void test_stick_deflection_has_a_dead_band() {
  TEST_ASSERT_FALSE(stickDeflected(0, 0));
  TEST_ASSERT_FALSE(stickDeflected(12, -12));
  TEST_ASSERT_TRUE(stickDeflected(13, 0));
  TEST_ASSERT_TRUE(stickDeflected(0, -128));
  TEST_ASSERT_TRUE(stickDeflected(-40, 5));
  TEST_ASSERT_FALSE(stickDeflected(30, 0, 40));
}

// ---- PowerHistory ----------------------------------------------------------------

static Reading status(uint8_t circuit, int32_t ma, int32_t vbat = 24000, int32_t soc = 60) {
  Reading r;
  r.circuit = circuit;
  r.currentMa = ma;
  r.vbatMv = vbat;
  r.socPct = soc;
  return r;
}

void test_history_buckets_keep_min_avg_max() {
  PowerHistory h;
  h.add(status(1, 1000), 0);
  h.add(status(1, 9000), 200);
  h.add(status(1, -2000, 23900, 59), 400);
  h.tick(4999);
  TEST_ASSERT_EQUAL(0, h.count(1));  // bucket not over yet
  h.tick(5000);
  TEST_ASSERT_EQUAL(1, h.count(1));
  const HistoryPoint *p = h.at(1, 0);
  TEST_ASSERT_EQUAL(-2000, p->minMa);
  TEST_ASSERT_EQUAL(2666, p->avgMa);
  TEST_ASSERT_EQUAL(9000, p->maxMa);
  TEST_ASSERT_EQUAL(23900, p->vbatMv);
  TEST_ASSERT_EQUAL(59, p->socPct);
  TEST_ASSERT_EQUAL_UINT32(5000, p->endMs);
}

void test_history_has_a_gap_while_offline_and_ignores_currentless_readings() {
  PowerHistory h;
  h.add(status(2, 500), 0);
  h.tick(5000);
  h.tick(60000);  // nothing arrived: no point
  Reading detail;  // battery detail: no current
  detail.circuit = 2;
  detail.vbatMv = 23000;
  h.add(detail, 61000);
  h.tick(70000);
  TEST_ASSERT_EQUAL(1, h.count(2));
  h.add(status(2, 700, kAbsent, kAbsent), 71000);
  h.tick(76000);
  TEST_ASSERT_EQUAL(2, h.count(2));
  TEST_ASSERT_EQUAL(23000, h.at(2, 1)->vbatMv);  // kept from the detail line
  TEST_ASSERT_NULL(h.at(2, 2));
  TEST_ASSERT_NULL(h.at(3, 0));
  TEST_ASSERT_EQUAL(0, h.count(0));
  h.add(status(5, 1), 0);  // ignored
}

void test_history_keeps_the_last_thirty_minutes() {
  PowerHistory h;
  uint32_t t = 0;
  for (int i = 0; i < PowerHistory::kPoints + 10; i++) {
    h.add(status(1, i), t);
    t += PowerHistory::kBucketMs;
    h.tick(t);
  }
  TEST_ASSERT_EQUAL(PowerHistory::kPoints, h.count(1));
  TEST_ASSERT_EQUAL(10, h.at(1, 0)->avgMa);  // the oldest ten fell off
  TEST_ASSERT_EQUAL(PowerHistory::kPoints + 9, h.at(1, PowerHistory::kPoints - 1)->avgMa);
}

int main(int, char **) {
  UNITY_BEGIN();
  RUN_TEST(test_recent_commands_newest_first_within_the_window);
  RUN_TEST(test_recent_commands_keeps_the_last_four_and_truncates_names);
  RUN_TEST(test_regen_and_zero_are_never_peaks);
  RUN_TEST(test_one_surge_is_one_peak_at_its_highest);
  RUN_TEST(test_separate_surges_keep_the_top_five_largest_first);
  RUN_TEST(test_a_surge_raised_moves_up_the_list);
  RUN_TEST(test_peak_context_takes_commands_in_the_window_newest_first);
  RUN_TEST(test_stick_deflection_has_a_dead_band);
  RUN_TEST(test_history_buckets_keep_min_avg_max);
  RUN_TEST(test_history_has_a_gap_while_offline_and_ignores_currentless_readings);
  RUN_TEST(test_history_keeps_the_last_thirty_minutes);
  return UNITY_END();
}
