// test_analog_percent.cpp
// Tests for include/analog_percent.h -- a trigger streamed as
// "<prefix><percent>" commands (DM:PIEPCT / DM:WAVEPCT).

#include "controllers/analog_percent.h"
#include <unity.h>
#include <string.h>
#include <math.h>

using namespace AnalogPercent;

void setUp(void) {}
void tearDown(void) {}

// ---- mapping ---------------------------------------------------------------

void test_resting_trigger_reads_zero() {
    TEST_ASSERT_EQUAL(0, toPercent(0.0f));
    TEST_ASSERT_EQUAL(0, toPercent(0.03f));      // jitter at rest
    TEST_ASSERT_EQUAL(0, toPercent(kDeadZone));
    TEST_ASSERT_EQUAL(0, toPercent(-0.5f));
}

void test_near_full_travel_snaps_to_100() {
    TEST_ASSERT_EQUAL(100, toPercent(1.0f));
    TEST_ASSERT_EQUAL(100, toPercent(0.97f));
    TEST_ASSERT_EQUAL(100, toPercent(kFullAt));
    TEST_ASSERT_EQUAL(100, toPercent(2.0f));
}

void test_mapping_between_is_linear_and_monotonic() {
    TEST_ASSERT_EQUAL(50, toPercent(0.5f));
    TEST_ASSERT_EQUAL(25, toPercent(0.275f));
    int prev = 0;
    for (int i = 0; i <= 1000; i++) {
        int p = toPercent(i / 1000.0f);
        TEST_ASSERT_TRUE(p >= prev);
        TEST_ASSERT_TRUE(p <= 100);
        prev = p;
    }
}

void test_nan_reads_zero() {
    volatile float zero = 0.0f;
    TEST_ASSERT_EQUAL(0, toPercent(zero / zero));
}

// ---- prefixes and commands ---------------------------------------------------

void test_prefix_rules() {
    TEST_ASSERT_TRUE(validPrefix("DM:PIEPCT"));
    TEST_ASSERT_TRUE(validPrefix("DM:WAVEPCT"));
    TEST_ASSERT_TRUE(validPrefix("123456789012345"));    // 15: the most
    TEST_ASSERT_FALSE(validPrefix("1234567890123456"));  // 16
    TEST_ASSERT_FALSE(validPrefix(""));
    TEST_ASSERT_FALSE(validPrefix(nullptr));
    TEST_ASSERT_FALSE(validPrefix("DM PIE"));
    TEST_ASSERT_FALSE(validPrefix("DM,PIE"));
    TEST_ASSERT_FALSE(validPrefix("DM\"PIE"));
    TEST_ASSERT_FALSE(validPrefix("DM\\PIE"));
    TEST_ASSERT_FALSE(validPrefix("DM\rPIE"));
}

void test_set_prefix_keeps_old_value_on_a_bad_one() {
    char p[kPrefixLen] = "DM:PIEPCT";
    TEST_ASSERT_FALSE(setPrefix(p, "bad prefix"));
    TEST_ASSERT_EQUAL_STRING("DM:PIEPCT", p);
    TEST_ASSERT_TRUE(setPrefix(p, "DM:WAVEPCT"));
    TEST_ASSERT_EQUAL_STRING("DM:WAVEPCT", p);
    TEST_ASSERT_TRUE(setPrefix(p, ""));
    TEST_ASSERT_EQUAL_STRING("", p);
    TEST_ASSERT_TRUE(setPrefix(p, nullptr));
    TEST_ASSERT_EQUAL_STRING("", p);
}

void test_command_format() {
    char buf[kCommandLen];
    formatCommand(buf, sizeof(buf), "DM:PIEPCT", 0);
    TEST_ASSERT_EQUAL_STRING("DM:PIEPCT0", buf);
    formatCommand(buf, sizeof(buf), "DM:WAVEPCT", 42);
    TEST_ASSERT_EQUAL_STRING("DM:WAVEPCT42", buf);
    formatCommand(buf, sizeof(buf), "123456789012345", 100);
    TEST_ASSERT_EQUAL_STRING("123456789012345100", buf);  // longest fits
}

// ---- deadband ------------------------------------------------------------------

void test_resting_trigger_at_start_sends_nothing() {
    Stream s;
    TEST_ASSERT_EQUAL(-1, s.update(0, 1000));
    TEST_ASSERT_EQUAL(-1, s.tick(2000));
    TEST_ASSERT_EQUAL(-1, s.lastSent());
}

void test_first_press_sends_at_once() {
    Stream s;
    TEST_ASSERT_EQUAL(1, s.update(1, 1000));
    TEST_ASSERT_EQUAL(1, s.lastSent());
}

void test_deadband_drops_one_point_jitter() {
    Stream s;
    s.update(40, 0);
    TEST_ASSERT_EQUAL(-1, s.update(41, 100));
    TEST_ASSERT_EQUAL(-1, s.update(39, 200));
    TEST_ASSERT_EQUAL(-1, s.update(40, 300));
    TEST_ASSERT_EQUAL(42, s.update(42, 400));
    TEST_ASSERT_EQUAL(40, s.update(40, 500));
}

void test_ends_bypass_the_deadband() {
    Stream s;
    s.update(99, 0);
    TEST_ASSERT_EQUAL(100, s.update(100, 100));
    s.update(1, 200);
    TEST_ASSERT_EQUAL(0, s.update(0, 300));
}

void test_still_trigger_is_never_resent() {
    Stream s;
    s.update(60, 0);
    for (uint32_t t = 10; t < 5000; t += 10) {
        TEST_ASSERT_EQUAL(-1, s.update(60, t));
        TEST_ASSERT_EQUAL(-1, s.tick(t));
    }
}

// ---- rate limit -------------------------------------------------------------------

void test_rate_limit_holds_and_flushes_the_latest_value() {
    Stream s;
    TEST_ASSERT_EQUAL(10, s.update(10, 1000));
    TEST_ASSERT_EQUAL(-1, s.update(20, 1010));
    TEST_ASSERT_EQUAL(-1, s.update(30, 1020));
    TEST_ASSERT_EQUAL(-1, s.tick(1049));         // window not over
    TEST_ASSERT_EQUAL(30, s.tick(1050));         // latest, not 20
    TEST_ASSERT_EQUAL(-1, s.tick(1200));         // nothing left
    TEST_ASSERT_EQUAL(30, s.lastSent());
}

void test_rate_limit_is_at_most_one_per_window() {
    Stream s;
    int sent = 0;
    // A trigger swept steadily for one second, fed every 5 ms.
    for (uint32_t t = 0; t <= 1000; t += 5) {
        int pct = 1 + (int)(t * 98 / 1000);
        if (s.update(pct, t) >= 0) sent++;
        if (s.tick(t) >= 0) sent++;
    }
    TEST_ASSERT_TRUE(sent <= 21);  // 1000 ms / 50 ms, plus the first
    TEST_ASSERT_TRUE(sent >= 15);
    s.tick(1100);                  // the end of the last window
    TEST_ASSERT_EQUAL(99, s.lastSent());
}

void test_update_after_window_sends_directly() {
    Stream s;
    s.update(10, 1000);
    TEST_ASSERT_EQUAL(50, s.update(50, 1050));
}

void test_pending_dropped_when_value_returns_inside_deadband() {
    Stream s;
    s.update(40, 1000);
    s.update(50, 1010);                    // pending
    TEST_ASSERT_EQUAL(-1, s.update(41, 1020));  // back within the deadband
    TEST_ASSERT_EQUAL(-1, s.tick(1100));
    TEST_ASSERT_EQUAL(40, s.lastSent());
}

// ---- release ---------------------------------------------------------------------

void test_return_to_rest_sends_zero_despite_the_window() {
    Stream s;
    s.update(80, 1000);
    s.update(60, 1010);                    // pending
    TEST_ASSERT_EQUAL(0, s.update(0, 1020));    // immediately
    TEST_ASSERT_EQUAL(-1, s.tick(1100));        // the pending 60 is gone
    TEST_ASSERT_EQUAL(0, s.lastSent());
}

void test_retaking_after_rest() {
    Stream s;
    s.update(80, 0);
    s.update(0, 100);
    // A dome sequence took the panels; the next pull takes them back.
    TEST_ASSERT_EQUAL(5, s.update(5, 5000));
}

void test_release_sends_zero_only_if_open() {
    Stream s;
    TEST_ASSERT_EQUAL(-1, s.release());    // never pressed
    s.update(70, 0);
    s.update(90, 10);                      // pending
    TEST_ASSERT_EQUAL(0, s.release());
    TEST_ASSERT_EQUAL(-1, s.tick(1000));   // the pending 90 is gone
    TEST_ASSERT_EQUAL(-1, s.lastSent());
    TEST_ASSERT_EQUAL(-1, s.update(0, 2000));   // resting on reconnect: silent
    s.update(30, 3000);
    s.update(0, 3100);
    TEST_ASSERT_EQUAL(-1, s.release());    // already closed
}

// ---- independence ----------------------------------------------------------------

void test_two_streams_keep_their_own_state() {
    Stream pies, wave;
    TEST_ASSERT_EQUAL(50, pies.update(50, 1000));
    TEST_ASSERT_EQUAL(20, wave.update(20, 1010));   // not limited by pies
    TEST_ASSERT_EQUAL(-1, pies.update(51, 1020));   // pies' deadband only
    TEST_ASSERT_EQUAL(22, wave.update(22, 1070));
    TEST_ASSERT_EQUAL(-1, pies.update(70, 1040));   // pies' window
    TEST_ASSERT_EQUAL(70, pies.tick(1050));
    TEST_ASSERT_EQUAL(-1, wave.tick(1050));
    TEST_ASSERT_EQUAL(0, wave.update(0, 1080));
    TEST_ASSERT_EQUAL(70, pies.lastSent());
    TEST_ASSERT_EQUAL(0, pies.release());
    TEST_ASSERT_EQUAL(-1, wave.release());
}

// ---- PrefixedStream (BT gamepad triggers) ------------------------------------------

void test_prefixed_stream_off_without_a_prefix() {
    PrefixedStream p;
    char cmd[kCommandLen];
    TEST_ASSERT_FALSE(p.step("", true, 0.8f, 0, cmd));
    TEST_ASSERT_FALSE(p.step(nullptr, true, 0.8f, 10, cmd));
    TEST_ASSERT_FALSE(p.step("bad prefix", true, 0.8f, 20, cmd));  // invalid: off
}

void test_prefixed_stream_sends_and_flushes() {
    PrefixedStream p;
    char cmd[kCommandLen];
    TEST_ASSERT_FALSE(p.step("DM:PIEPCT", true, 0.0f, 0, cmd));    // resting
    TEST_ASSERT_TRUE(p.step("DM:PIEPCT", true, 1.0f, 100, cmd));
    TEST_ASSERT_EQUAL_STRING("DM:PIEPCT100", cmd);
    TEST_ASSERT_FALSE(p.step("DM:PIEPCT", true, 0.5f, 110, cmd));  // window
    TEST_ASSERT_FALSE(p.step("DM:PIEPCT", true, 0.5f, 140, cmd));
    TEST_ASSERT_TRUE(p.step("DM:PIEPCT", true, 0.5f, 150, cmd));   // flushed
    TEST_ASSERT_EQUAL_STRING("DM:PIEPCT50", cmd);
    TEST_ASSERT_FALSE(p.step("DM:PIEPCT", true, 0.5f, 500, cmd));  // still
    TEST_ASSERT_TRUE(p.step("DM:PIEPCT", true, 0.0f, 510, cmd));   // at once
    TEST_ASSERT_EQUAL_STRING("DM:PIEPCT0", cmd);
}

void test_prefixed_stream_closes_on_disconnect() {
    PrefixedStream p;
    char cmd[kCommandLen];
    p.step("DM:WAVEPCT", true, 0.7f, 0, cmd);
    TEST_ASSERT_TRUE(p.step("DM:WAVEPCT", false, 0.7f, 10, cmd));
    TEST_ASSERT_EQUAL_STRING("DM:WAVEPCT0", cmd);
    TEST_ASSERT_FALSE(p.step("DM:WAVEPCT", false, 0.7f, 20, cmd));  // once
    TEST_ASSERT_FALSE(p.step("DM:WAVEPCT", true, 0.0f, 30, cmd));   // back, resting
}

void test_prefixed_stream_closes_the_old_command_on_a_change() {
    PrefixedStream p;
    char cmd[kCommandLen];
    p.step("DM:PIEPCT", true, 0.7f, 0, cmd);
    TEST_ASSERT_TRUE(p.step("DM:WAVEPCT", true, 0.7f, 100, cmd));
    TEST_ASSERT_EQUAL_STRING("DM:PIEPCT0", cmd);     // the old one closes
    TEST_ASSERT_TRUE(p.step("DM:WAVEPCT", true, 0.7f, 110, cmd));
    TEST_ASSERT_EQUAL_STRING("DM:WAVEPCT72", cmd);   // then the new one opens
    TEST_ASSERT_TRUE(p.step("", true, 0.7f, 200, cmd));
    TEST_ASSERT_EQUAL_STRING("DM:WAVEPCT0", cmd);    // cleared: closes
    TEST_ASSERT_FALSE(p.step("", true, 0.9f, 300, cmd));
    TEST_ASSERT_TRUE(p.step("DM:PIEPCT", true, 0.9f, 400, cmd));  // closed one: no 0 first
    TEST_ASSERT_EQUAL_STRING("DM:PIEPCT94", cmd);
}

// ---- Smoother ------------------------------------------------------------------

void test_smoother_first_value_passes_through() {
    Smoother s;
    TEST_ASSERT_EQUAL_FLOAT(0.5f, s.update(0.5f, 1000));
}

void test_smoother_rest_and_full_travel_pass_straight_through() {
    Smoother s;
    s.update(0.5f, 0);
    TEST_ASSERT_EQUAL_FLOAT(0.0f, s.update(0.0f, 10));   // let go: closes at once
    s.update(0.5f, 20);
    TEST_ASSERT_EQUAL_FLOAT(1.0f, s.update(1.0f, 30));   // full pull: opens at once
    TEST_ASSERT_EQUAL_FLOAT(0.0f, s.update(NAN, 40));
}

void test_smoother_step_follows_its_time_constant() {
    Smoother s;
    s.update(0.2f, 0);
    float v = 0;
    for (uint32_t t = 1; t <= (uint32_t)kSmoothingMs; t++) v = s.update(0.8f, t);
    // ~63 % of the way after one time constant.
    TEST_ASSERT_FLOAT_WITHIN(0.03f, 0.2f + 0.6f * 0.63f, v);
    for (uint32_t t = (uint32_t)kSmoothingMs + 1; t <= 5 * (uint32_t)kSmoothingMs; t++) v = s.update(0.8f, t);
    TEST_ASSERT_FLOAT_WITHIN(0.01f, 0.8f, v);
}

void test_smoother_same_result_fed_often_or_rarely() {
    Smoother often, rarely;
    often.update(0.2f, 0);
    rarely.update(0.2f, 0);
    float a = 0, b = 0;
    for (uint32_t t = 1; t <= 200; t++) a = often.update(0.8f, t);     // every loop
    for (uint32_t t = 20; t <= 200; t += 20) b = rarely.update(0.8f, t);  // per uplink
    TEST_ASSERT_FLOAT_WITHIN(0.05f, a, b);
}

void test_smoother_no_time_passed_holds() {
    Smoother s;
    s.update(0.3f, 100);
    TEST_ASSERT_EQUAL_FLOAT(0.3f, s.update(0.9f * 0.9f, 100));
}

// The reported problem: a trigger held still but reading noisily made the
// panels twitch. Readings jumping +-4 % every uplink now send nothing past
// the first value.
void test_prefixed_stream_ignores_a_noisy_still_trigger() {
    PrefixedStream p;
    char cmd[kCommandLen];
    TEST_ASSERT_TRUE(p.step("DM:PIEPCT", true, 0.50f, 0, cmd));
    int sends = 0;
    for (uint32_t t = 20; t <= 2000; t += 20) {
        float v = ((t / 20) % 2) ? 0.54f : 0.46f;
        if (p.step("DM:PIEPCT", true, v, t, cmd)) sends++;
        if (p.tick(t + 1, cmd)) sends++;
    }
    TEST_ASSERT_EQUAL(0, sends);
}

void test_prefixed_stream_release_to_rest_sends_zero_at_once() {
    PrefixedStream p;
    char cmd[kCommandLen];
    p.step("DM:PIEPCT", true, 0.6f, 0, cmd);
    TEST_ASSERT_TRUE(p.step("DM:PIEPCT", true, 0.0f, 10, cmd));
    TEST_ASSERT_EQUAL_STRING("DM:PIEPCT0", cmd);
}

void test_choose_prefix() {
    TEST_ASSERT_EQUAL_STRING("DM:PIEPCT", choosePrefix("DM:PIEPCT", "DM:WAVEPCT", false));
    TEST_ASSERT_EQUAL_STRING("DM:WAVEPCT", choosePrefix("DM:PIEPCT", "DM:WAVEPCT", true));
    TEST_ASSERT_EQUAL_STRING("DM:PIEPCT", choosePrefix("DM:PIEPCT", "", true));
    TEST_ASSERT_EQUAL_STRING("DM:PIEPCT", choosePrefix("DM:PIEPCT", nullptr, true));
    TEST_ASSERT_EQUAL_STRING("", choosePrefix(nullptr, nullptr, false));
}

void test_prefixed_stream_tick_and_release() {
    PrefixedStream p;
    char cmd[kCommandLen];
    TEST_ASSERT_FALSE(p.tick(0, cmd));       // nothing set up
    TEST_ASSERT_FALSE(p.release(cmd));
    p.step("DM:PIEPCT", true, 0.3f, 1000, cmd);
    p.step("DM:PIEPCT", true, 0.6f, 1010, cmd);   // inside the window
    TEST_ASSERT_FALSE(p.tick(1040, cmd));
    TEST_ASSERT_TRUE(p.tick(1050, cmd));
    // The latest (smoothed) value from 1010.
    Smoother ref;
    ref.update(0.3f, 1000);
    char want[kCommandLen];
    formatCommand(want, sizeof(want), "DM:PIEPCT", toPercent(ref.update(0.6f, 1010)));
    TEST_ASSERT_EQUAL_STRING(want, cmd);
    TEST_ASSERT_TRUE(p.release(cmd));
    TEST_ASSERT_EQUAL_STRING("DM:PIEPCT0", cmd);
    TEST_ASSERT_FALSE(p.release(cmd));
    TEST_ASSERT_FALSE(p.step("DM:PIEPCT", true, 0.0f, 2000, cmd));  // fresh, resting
}

void test_command_for_and_clashes() {
    TEST_ASSERT_EQUAL_STRING("DM:WAVEPCT", commandFor("DM:PIEPCT", "DM:WAVEPCT", true, true));
    TEST_ASSERT_EQUAL_STRING("", commandFor("", "DM:WAVEPCT", true, true));     // a button: no alt
    TEST_ASSERT_EQUAL_STRING("DM:WAVEPCT", commandFor("", "DM:WAVEPCT", true, false));
    TEST_ASSERT_EQUAL_STRING("DM:PIEPCT", clashingCommand("DM:PIEPCT", "", "DM:PIEPCT", "", true));
    TEST_ASSERT_EQUAL_STRING("DM:PIEPCT", clashingCommand("DM:PIEPCT", "", "DM:WAVEPCT", "DM:PIEPCT", true));  // Alt held
    TEST_ASSERT_NULL(clashingCommand("DM:PIEPCT", "DM:WAVEPCT", "DM:WAVEPCT", "DM:PIEPCT", true));
    TEST_ASSERT_NULL(clashingCommand("", "", "", "", true));
    TEST_ASSERT_NULL(clashingCommand("", "DM:PIEPCT", "DM:WAVEPCT", "DM:PIEPCT", true));  // a button's alt is unused
    TEST_ASSERT_EQUAL_STRING("DM:PIEPCT", clashingCommand("", "DM:PIEPCT", "DM:WAVEPCT", "DM:PIEPCT", false));
}

int main(int, char **) {
    UNITY_BEGIN();
    RUN_TEST(test_resting_trigger_reads_zero);
    RUN_TEST(test_near_full_travel_snaps_to_100);
    RUN_TEST(test_mapping_between_is_linear_and_monotonic);
    RUN_TEST(test_nan_reads_zero);
    RUN_TEST(test_prefix_rules);
    RUN_TEST(test_set_prefix_keeps_old_value_on_a_bad_one);
    RUN_TEST(test_command_format);
    RUN_TEST(test_resting_trigger_at_start_sends_nothing);
    RUN_TEST(test_first_press_sends_at_once);
    RUN_TEST(test_deadband_drops_one_point_jitter);
    RUN_TEST(test_ends_bypass_the_deadband);
    RUN_TEST(test_still_trigger_is_never_resent);
    RUN_TEST(test_rate_limit_holds_and_flushes_the_latest_value);
    RUN_TEST(test_rate_limit_is_at_most_one_per_window);
    RUN_TEST(test_update_after_window_sends_directly);
    RUN_TEST(test_pending_dropped_when_value_returns_inside_deadband);
    RUN_TEST(test_return_to_rest_sends_zero_despite_the_window);
    RUN_TEST(test_retaking_after_rest);
    RUN_TEST(test_release_sends_zero_only_if_open);
    RUN_TEST(test_two_streams_keep_their_own_state);
    RUN_TEST(test_prefixed_stream_off_without_a_prefix);
    RUN_TEST(test_prefixed_stream_sends_and_flushes);
    RUN_TEST(test_prefixed_stream_closes_on_disconnect);
    RUN_TEST(test_prefixed_stream_closes_the_old_command_on_a_change);
    RUN_TEST(test_smoother_first_value_passes_through);
    RUN_TEST(test_smoother_rest_and_full_travel_pass_straight_through);
    RUN_TEST(test_smoother_step_follows_its_time_constant);
    RUN_TEST(test_smoother_same_result_fed_often_or_rarely);
    RUN_TEST(test_smoother_no_time_passed_holds);
    RUN_TEST(test_prefixed_stream_ignores_a_noisy_still_trigger);
    RUN_TEST(test_prefixed_stream_release_to_rest_sends_zero_at_once);
    RUN_TEST(test_choose_prefix);
    RUN_TEST(test_prefixed_stream_tick_and_release);
    RUN_TEST(test_command_for_and_clashes);
    return UNITY_END();
}
