// test_dome_flick.cpp
// Tests for include/dome_flick.h -- turning the dome with a flick of a
// Snips controller, coasting to a stop like momentum scrolling.

#include "arduino_mock.h"
#include "dome_flick.h"
#include "dome_position_math.h"
#include <unity.h>

using namespace DomeFlick;

void setUp(void) {}
void tearDown(void) {}

static Config cfg() { return Config(); }  // start 120, full 600 deg/s, glide 1.5 s

// A flick: rate rising to `peak` and falling back, 10 ms apart, from `t`.
// Returns the time of the last reading.
static uint32_t flick(Coaster &c, float peak, bool alt, uint32_t t, const Config &config = cfg()) {
    const float shape[] = {0.3f, 0.7f, 1.0f, 0.6f, 0.2f, 0.0f};
    for (float f : shape) {
        c.feed(peak * f, alt, t, config);
        t += 10;
    }
    return t - 10;
}

// ---- launching ------------------------------------------------------------------

void test_flick_without_alt_does_nothing() {
    Coaster c;
    uint32_t t = flick(c, 600, false, 1000);
    TEST_ASSERT_FALSE(c.active());
    TEST_ASSERT_EQUAL_FLOAT(0, c.speed(t, cfg()));
}

void test_flick_with_alt_launches_at_its_peak() {
    Coaster c;
    uint32_t t = flick(c, 300, true, 1000);
    // Launched when the rate fell below half its peak (the 0.2 reading at
    // t = 1040); 300 deg/s of a 600 full-speed flick is half speed.
    TEST_ASSERT_TRUE(c.active());
    TEST_ASSERT_FLOAT_WITHIN(0.02f, 0.5f, c.speed(1040, cfg()));
    TEST_ASSERT_TRUE(c.speed(t, cfg()) > 0.45f);
}

void test_launch_speed_caps_at_full() {
    Coaster c;
    flick(c, 2000, true, 1000);
    TEST_ASSERT_EQUAL_FLOAT(1.0f, c.speed(1040, cfg()));
}

void test_slow_turns_arent_flicks() {
    Coaster c;
    for (uint32_t t = 0; t < 1000; t += 10) c.feed(100, true, t, cfg());  // under 120
    TEST_ASSERT_FALSE(c.active());
}

void test_direction_follows_the_flick() {
    Coaster c;
    flick(c, -400, true, 1000);
    TEST_ASSERT_TRUE(c.speed(1040, cfg()) < 0);
}

void test_letting_go_of_alt_mid_flick_launches_it() {
    Coaster c;
    c.feed(0, true, 990, cfg());
    c.feed(300, true, 1000, cfg());
    c.feed(400, false, 1010, cfg());   // Alt let go: launched at the 300 peak so far
    TEST_ASSERT_FLOAT_WITHIN(0.02f, 0.5f, c.speed(1010, cfg()));
}

// ---- coasting ---------------------------------------------------------------------

void test_coast_decays_and_stops_after_the_glide() {
    Coaster c;
    flick(c, 600, true, 1000);           // full speed, launched at 1040
    float s0 = c.speed(1040, cfg());
    float s1 = c.speed(1540, cfg());     // a third of the glide: e^-1
    TEST_ASSERT_FLOAT_WITHIN(0.01f, 1.0f, s0);
    TEST_ASSERT_FLOAT_WITHIN(0.01f, expf(-1.0f), s1);
    TEST_ASSERT_TRUE(c.speed(2400, cfg()) > 0);   // still going just before the glide
    TEST_ASSERT_EQUAL_FLOAT(0, c.speed(2560, cfg()));  // past it: stopped
    TEST_ASSERT_FALSE(c.active());
}

void test_longer_glide_coasts_longer() {
    Coaster a, b;
    Config longGlide = cfg();
    longGlide.glideMs = 4000;
    flick(a, 600, true, 1000);
    flick(b, 600, true, 1000);
    TEST_ASSERT_TRUE(b.speed(2000, longGlide) > a.speed(2000, cfg()));
}

void test_zero_glide_stops_at_once() {
    Coaster c;
    Config none = cfg();
    none.glideMs = 0;
    flick(c, 600, true, 1000);
    TEST_ASSERT_EQUAL_FLOAT(0, c.speed(1100, none));
}

// ---- catching and replacing -------------------------------------------------------------

void test_pressing_alt_catches_the_coast() {
    Coaster c;
    flick(c, 600, true, 1000);
    c.feed(0, false, 1100, cfg());   // Alt let go: still coasting
    TEST_ASSERT_TRUE(c.speed(1100, cfg()) > 0.5f);
    c.feed(0, true, 1200, cfg());    // pressed again: caught
    TEST_ASSERT_EQUAL_FLOAT(0, c.speed(1200, cfg()));
    TEST_ASSERT_FALSE(c.active());
}

void test_bounce_back_after_a_flick_is_ignored() {
    Coaster c;
    uint32_t t = flick(c, 600, true, 1000);   // launched at 1040
    // The wrist springs back the other way just after.
    c.feed(-300, true, t + 10, cfg());
    c.feed(-200, true, t + 20, cfg());
    c.feed(0, true, t + 30, cfg());
    TEST_ASSERT_TRUE(c.speed(t + 30, cfg()) > 0.5f);   // still the first direction
}

void test_a_later_flick_replaces_the_coast() {
    Coaster c;
    flick(c, 600, true, 1000);
    uint32_t t = flick(c, -300, true, 1400);   // other way, past the settle time
    TEST_ASSERT_TRUE(c.speed(t, cfg()) < 0);
    TEST_ASSERT_TRUE(c.speed(t, cfg()) > -0.5f);
}

void test_stop() {
    Coaster c;
    flick(c, 600, true, 1000);
    c.stop();
    TEST_ASSERT_FALSE(c.active());
    TEST_ASSERT_EQUAL_FLOAT(0, c.speed(1100, cfg()));
}

void test_a_too_weak_peak_never_launches() {
    Coaster c;
    Config wide = cfg();
    wide.startDps = 10;
    wide.fullDps = 10000;
    flick(c, 20, true, 1000, wide);   // 0.2% of full: below kStopBelow
    TEST_ASSERT_FALSE(c.active());
}

void test_full_at_or_below_start_still_works() {
    Coaster c;
    Config odd = cfg();
    odd.fullDps = 50;   // misconfigured: below the start rate
    flick(c, 300, true, 1000, odd);
    TEST_ASSERT_EQUAL_FLOAT(1.0f, c.speed(1040, odd));
}

// ---- stick mapping ---------------------------------------------------------------------

void test_stick_for_speed_ends_and_direction() {
    TEST_ASSERT_EQUAL(0, stickForSpeed(0));
    TEST_ASSERT_EQUAL(-127, stickForSpeed(1.0f));    // + = counterclockwise = stick left
    TEST_ASSERT_EQUAL(127, stickForSpeed(-1.0f));
    TEST_ASSERT_EQUAL(-127, stickForSpeed(5.0f));    // clamped
    volatile float zero = 0;
    TEST_ASSERT_EQUAL(0, stickForSpeed(zero / zero));
}

// The dome drive turns the stick back into about the coast speed.
void test_stick_for_speed_round_trips_through_the_dome_curve() {
    const float full = fabsf(dome_stick_speed(127, 0, false, 1.0f, false));
    for (float v = 0.1f; v <= 1.0f; v += 0.1f) {
        int x = stickForSpeed(-v);   // stick right
        float back = fabsf(dome_stick_speed((int8_t)x, 0, false, 1.0f, false)) / full;
        TEST_ASSERT_FLOAT_WITHIN(0.03f, v, back);
    }
    // Every nonzero coast clears the drive's deadband.
    TEST_ASSERT_TRUE(fabsf(dome_stick_speed((int8_t)stickForSpeed(kStopBelow), 0, false, 1.0f, false)) > 0);
}

int main(int, char **) {
    UNITY_BEGIN();
    RUN_TEST(test_flick_without_alt_does_nothing);
    RUN_TEST(test_flick_with_alt_launches_at_its_peak);
    RUN_TEST(test_launch_speed_caps_at_full);
    RUN_TEST(test_slow_turns_arent_flicks);
    RUN_TEST(test_direction_follows_the_flick);
    RUN_TEST(test_letting_go_of_alt_mid_flick_launches_it);
    RUN_TEST(test_coast_decays_and_stops_after_the_glide);
    RUN_TEST(test_longer_glide_coasts_longer);
    RUN_TEST(test_zero_glide_stops_at_once);
    RUN_TEST(test_pressing_alt_catches_the_coast);
    RUN_TEST(test_bounce_back_after_a_flick_is_ignored);
    RUN_TEST(test_a_later_flick_replaces_the_coast);
    RUN_TEST(test_stop);
    RUN_TEST(test_a_too_weak_peak_never_launches);
    RUN_TEST(test_full_at_or_below_start_still_works);
    RUN_TEST(test_stick_for_speed_ends_and_direction);
    RUN_TEST(test_stick_for_speed_round_trips_through_the_dome_curve);
    return UNITY_END();
}
