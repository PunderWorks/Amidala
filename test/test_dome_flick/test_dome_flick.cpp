// test_dome_flick.cpp
// Tests for include/dome_flick.h -- turning the dome with a flick of a
// Snips controller, coasting to a stop under steady friction.

#include "arduino_mock.h"
#include "dome/dome_flick.h"
#include "dome/dome_position_math.h"
#include <unity.h>

using namespace DomeFlick;

void setUp(void) {}
void tearDown(void) {}

// start 120, full 400 deg/s, top 80 %, friction 33 %/s
static Config cfg() { return Config(); }
// Top speed 100 %, so launch speeds read as plain shares of full.
static Config fullTop() { Config c; c.top = 1.0f; return c; }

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
    uint32_t t = flick(c, 200, true, 1000, fullTop());
    // Launched when the rate fell below half its peak (the 0.2 reading at
    // t = 1040); 200 deg/s of a 400 full-speed flick is half speed.
    TEST_ASSERT_TRUE(c.active());
    TEST_ASSERT_FLOAT_WITHIN(0.02f, 0.5f, c.speed(1040, fullTop()));
    TEST_ASSERT_TRUE(c.speed(t, fullTop()) > 0.45f);
}

void test_launch_speed_caps_at_the_top_speed() {
    Coaster c;
    flick(c, 2000, true, 1000);
    TEST_ASSERT_FLOAT_WITHIN(0.001f, 0.8f, c.speed(1040, cfg()));   // default top: 80 %
}

void test_launch_speed_scales_with_the_top_speed() {
    Coaster c;
    flick(c, 200, true, 1000);   // half of full
    TEST_ASSERT_FLOAT_WITHIN(0.01f, 0.4f, c.speed(1040, cfg()));   // half of 80 %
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
    TEST_ASSERT_FLOAT_WITHIN(0.02f, 0.6f, c.speed(1010, cfg()));   // 300/400 of 80 %
}

// ---- coasting ---------------------------------------------------------------------

// The default friction loses a third of the top speed a second, so a
// top-speed flick coasts about 3 s.
void test_top_speed_flick_coasts_about_three_seconds() {
    Coaster c;
    flick(c, 400, true, 1000);           // top speed, launched at 1040
    TEST_ASSERT_FLOAT_WITHIN(0.001f, 0.8f, c.speed(1040, cfg()));
    TEST_ASSERT_FLOAT_WITHIN(0.01f, 0.4f, c.speed(1040 + 1515, cfg()));   // half way
    TEST_ASSERT_TRUE(c.speed(1040 + 2900, cfg()) > 0);
    TEST_ASSERT_EQUAL_FLOAT(0, c.speed(1040 + 3100, cfg()));
    TEST_ASSERT_FALSE(c.active());
}

// Friction is steady, not a fixed glide time: the speed falls by the same
// amount every second, whatever it started at.
void test_friction_slows_at_a_steady_rate() {
    Coaster c;
    flick(c, 400, true, 1000);
    float a = c.speed(1100, cfg());
    float b = c.speed(1600, cfg());
    float d = c.speed(2100, cfg());
    TEST_ASSERT_FLOAT_WITHIN(0.002f, a - b, b - d);
    TEST_ASSERT_FLOAT_WITHIN(0.002f, 0.8f * 0.33f * 0.5f, a - b);
}

// A harder flick spins faster and longer: half the launch speed coasts
// half as long.
void test_harder_flick_coasts_longer() {
    Coaster hard, soft;
    flick(hard, 400, true, 1000);
    flick(soft, 200, true, 1000);
    TEST_ASSERT_TRUE(soft.speed(1040 + 1400, cfg()) > 0);
    TEST_ASSERT_EQUAL_FLOAT(0, soft.speed(1040 + 1600, cfg()));
    TEST_ASSERT_TRUE(hard.speed(1040 + 1600, cfg()) > 0);
}

void test_less_friction_coasts_longer() {
    Coaster a, b;
    Config slippery = cfg();
    slippery.friction = 0.1f;
    flick(a, 400, true, 1000);
    flick(b, 400, true, 1000);
    TEST_ASSERT_EQUAL_FLOAT(0, a.speed(5000, cfg()));
    TEST_ASSERT_TRUE(b.speed(5000, slippery) > 0.35f);
}

void test_zero_friction_still_stops() {
    Coaster c;
    Config none = cfg();
    none.friction = 0;   // treated as the minimum, not an endless spin
    flick(c, 400, true, 1000);
    TEST_ASSERT_EQUAL_FLOAT(0, c.speed(1040 + 21000, none));
}

// ---- catching and replacing -------------------------------------------------------------

void test_pressing_alt_catches_the_coast() {
    Coaster c;
    flick(c, 600, true, 1000);
    c.feed(0, false, 1100, cfg());   // Alt let go: still coasting
    TEST_ASSERT_TRUE(c.speed(1100, cfg()) > 0.7f);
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
    TEST_ASSERT_TRUE(c.speed(t + 30, cfg()) > 0.7f);   // still the first direction
}

void test_a_later_flick_replaces_the_coast() {
    Coaster c;
    flick(c, 600, true, 1000);
    uint32_t t = flick(c, -200, true, 1400);   // other way, past the settle time
    TEST_ASSERT_TRUE(c.speed(t, cfg()) < 0);
    TEST_ASSERT_TRUE(c.speed(t, cfg()) > -0.45f);
}

void test_stop() {
    Coaster c;
    flick(c, 600, true, 1000);
    c.stop();
    TEST_ASSERT_FALSE(c.active());
    TEST_ASSERT_EQUAL_FLOAT(0, c.speed(1100, cfg()));
}

void test_full_at_or_below_start_still_works() {
    Coaster c;
    Config odd = cfg();
    odd.fullDps = 50;   // misconfigured: below the start rate
    flick(c, 300, true, 1000, odd);
    TEST_ASSERT_FLOAT_WITHIN(0.001f, 0.8f, c.speed(1040, odd));
}

// ---- stick mapping ---------------------------------------------------------------------

void test_stick_for_ends_and_direction() {
    TEST_ASSERT_EQUAL(0, stickFor(0, 0.5f).x);
    TEST_ASSERT_EQUAL(-127, stickFor(1.0f, 0.5f).x);    // + = counterclockwise = stick left
    TEST_ASSERT_EQUAL(127, stickFor(-1.0f, 0.5f).x);
    TEST_ASSERT_EQUAL_FLOAT(1.0f, stickFor(5.0f, 0.5f).throttle);   // clamped
    volatile float zero = 0;
    TEST_ASSERT_EQUAL(0, stickFor(zero / zero, 0.5f).x);
}

// What the dome drive makes of a Stick, as a share of its fastest stick
// speed (full stick, full boost).
static float domeShare(const Stick &s, float maxSpeed) {
    const float fastest = fabsf(dome_stick_speed(127, 255, true, maxSpeed, false));
    uint8_t trig = (uint8_t)(s.throttle * 255.0f + 0.5f);
    return fabsf(dome_stick_speed((int8_t)s.x, trig, true, maxSpeed, false)) / fastest;
}

// The dome drive turns the stick and boost back into about the coast
// speed, above and below the dome speed setting.
void test_stick_for_round_trips_through_the_dome_drive() {
    const float maxSpeeds[] = {0.3f, 0.5f, 1.0f};
    for (float maxSpeed : maxSpeeds) {
        for (float v = 0.05f; v <= 1.0f; v += 0.05f) {
            Stick s = stickFor(-v, maxSpeed);
            TEST_ASSERT_FLOAT_WITHIN(0.03f, v, domeShare(s, maxSpeed));
        }
    }
}

// Below the dome speed setting it's stick alone; above, full stick plus boost.
void test_stick_for_boosts_only_past_the_dome_speed_setting() {
    TEST_ASSERT_EQUAL_FLOAT(0, stickFor(0.4f, 0.5f).throttle);
    Stick s = stickFor(0.75f, 0.5f);
    TEST_ASSERT_EQUAL(-127, s.x);
    TEST_ASSERT_FLOAT_WITHIN(0.001f, 0.5f, s.throttle);
    // A dome speed of 0 (a Dome speed binding's trigger at rest): all boost.
    TEST_ASSERT_FLOAT_WITHIN(0.001f, 0.3f, stickFor(0.3f, 0).throttle);
}

int main(int, char **) {
    UNITY_BEGIN();
    RUN_TEST(test_flick_without_alt_does_nothing);
    RUN_TEST(test_flick_with_alt_launches_at_its_peak);
    RUN_TEST(test_launch_speed_caps_at_the_top_speed);
    RUN_TEST(test_launch_speed_scales_with_the_top_speed);
    RUN_TEST(test_slow_turns_arent_flicks);
    RUN_TEST(test_direction_follows_the_flick);
    RUN_TEST(test_letting_go_of_alt_mid_flick_launches_it);
    RUN_TEST(test_top_speed_flick_coasts_about_three_seconds);
    RUN_TEST(test_friction_slows_at_a_steady_rate);
    RUN_TEST(test_harder_flick_coasts_longer);
    RUN_TEST(test_less_friction_coasts_longer);
    RUN_TEST(test_zero_friction_still_stops);
    RUN_TEST(test_pressing_alt_catches_the_coast);
    RUN_TEST(test_bounce_back_after_a_flick_is_ignored);
    RUN_TEST(test_a_later_flick_replaces_the_coast);
    RUN_TEST(test_stop);
    RUN_TEST(test_full_at_or_below_start_still_works);
    RUN_TEST(test_stick_for_ends_and_direction);
    RUN_TEST(test_stick_for_round_trips_through_the_dome_drive);
    RUN_TEST(test_stick_for_boosts_only_past_the_dome_speed_setting);
    return UNITY_END();
}
