// test_drive_center.cpp
// Tests for include/drive_center.h -- the foot drive only turns on while its
// stick is centered.

#include "drive/drive_center.h"
#include <unity.h>

using namespace drive_center;

void setUp(void) {}
void tearDown(void) {}

// ---- centered() ------------------------------------------------------------------

void test_rest_is_centered() {
    TEST_ASSERT_TRUE(centered(0, 0));
    TEST_ASSERT_TRUE(centered(-1, 0));
}

// Inside TankDrive's 0.2 dead zone is centered; outside isn't, on either axis.
void test_dead_zone_edges() {
    TEST_ASSERT_TRUE(centered(24, 0));     // axis ~0.196
    TEST_ASSERT_FALSE(centered(26, 0));    // axis ~0.212
    TEST_ASSERT_TRUE(centered(0, -25));
    TEST_ASSERT_FALSE(centered(0, -27));
    TEST_ASSERT_FALSE(centered(0, 127));
    TEST_ASSERT_FALSE(centered(-128, 0));
}

// ---- Gate --------------------------------------------------------------------------

void test_nothing_waiting_is_never_ready() {
    Gate g;
    TEST_ASSERT_FALSE(g.pending());
    TEST_ASSERT_FALSE(g.ready(true, true, 0, 0));
    TEST_ASSERT_FALSE(g.ready(false, false, 0, 0));
}

void test_centered_stick_turns_on_at_once() {
    Gate g;
    g.request();
    TEST_ASSERT_TRUE(g.ready(true, true, 0, 0));
    TEST_ASSERT_FALSE(g.pending());
    TEST_ASSERT_FALSE(g.ready(true, true, 0, 0));   // only once
}

// The reported problem: the feet moved as soon as a controller connected,
// with nobody touching it (a stick resting outside the dead zone). Now the
// drive waits until the stick has been centered.
void test_off_center_stick_waits_until_centered() {
    Gate g;
    g.request();                                       // controller connected
    TEST_ASSERT_FALSE(g.ready(true, true, 0, 60));     // resting off center
    TEST_ASSERT_FALSE(g.ready(true, true, 40, 0));
    TEST_ASSERT_TRUE(g.pending());
    TEST_ASSERT_TRUE(g.ready(true, true, 3, -2));      // centered: on
    TEST_ASSERT_FALSE(g.pending());
}

void test_no_stick_waits() {
    Gate g;
    g.request();                                       // e.g. e-stop cleared, no controller
    TEST_ASSERT_FALSE(g.ready(true, false, 0, 0));
    TEST_ASSERT_TRUE(g.ready(true, true, 0, 0));       // it connects, centered
}

void test_setting_off_turns_on_at_once() {
    Gate g;
    g.request();
    TEST_ASSERT_TRUE(g.ready(false, true, 0, 127));
    g.request();
    TEST_ASSERT_TRUE(g.ready(false, false, 0, 0));     // as before the gate existed
}

void test_cancel_drops_a_waiting_request() {
    Gate g;
    g.request();
    g.cancel();                                        // e-stop while waiting
    TEST_ASSERT_FALSE(g.pending());
    TEST_ASSERT_FALSE(g.ready(true, true, 0, 0));
}

void test_warns_once_per_request_while_off_center() {
    Gate g;
    TEST_ASSERT_FALSE(g.shouldWarn(true, true, 0, 80));   // nothing waiting
    g.request();
    TEST_ASSERT_FALSE(g.shouldWarn(true, true, 0, 0));    // centered: no notice
    TEST_ASSERT_FALSE(g.shouldWarn(true, false, 0, 80));  // no stick
    TEST_ASSERT_FALSE(g.shouldWarn(false, true, 0, 80));  // setting off
    TEST_ASSERT_TRUE(g.shouldWarn(true, true, 0, 80));
    TEST_ASSERT_FALSE(g.shouldWarn(true, true, 0, 80));   // once
    g.cancel();
    g.request();
    TEST_ASSERT_TRUE(g.shouldWarn(true, true, 0, 80));    // a new request warns again
}

int main(int, char **) {
    UNITY_BEGIN();
    RUN_TEST(test_rest_is_centered);
    RUN_TEST(test_dead_zone_edges);
    RUN_TEST(test_nothing_waiting_is_never_ready);
    RUN_TEST(test_centered_stick_turns_on_at_once);
    RUN_TEST(test_off_center_stick_waits_until_centered);
    RUN_TEST(test_no_stick_waits);
    RUN_TEST(test_setting_off_turns_on_at_once);
    RUN_TEST(test_cancel_drops_a_waiting_request);
    RUN_TEST(test_warns_once_per_request_while_off_center);
    return UNITY_END();
}
