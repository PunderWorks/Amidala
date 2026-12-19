// test_snips_bindings.cpp
// Tests for include/snips_bindings.h -- Snips analog inputs (trigger, tilt,
// rotation) mapped to drive/dome speed, dome position, servos and buttons.

#include "arduino_mock.h"
#include "controllers/snips_bindings.h"
#include <unity.h>
#include <string.h>

using namespace SnipsBindings;

void setUp(void) {}
void tearDown(void) {}

static Binding make(uint8_t side, Source src, Target tgt, int16_t lo, int16_t hi,
                    uint8_t arg = 0, bool inv = false) {
    Binding b;
    b.used = true; b.side = side; b.source = src; b.target = tgt;
    b.inMin = lo; b.inMax = hi; b.arg = arg; b.invert = inv;
    return b;
}

static Snips::UplinkPacket imuPacket() {
    Snips::UplinkPacket pkt;
    pkt.imuFlags = Snips::UplinkPacket::kImuTiltValid | Snips::UplinkPacket::kImuRatesValid;
    return pkt;
}

// ---- sources and ranges --------------------------------------------------------

void test_source_values() {
    Snips::UplinkPacket pkt = imuPacket();
    pkt.triggerPercent = 40;
    pkt.pitchDeg = -20;
    pkt.rollDeg = 35;
    pkt.rateDeciDps[2] = -905;
    float v;
    TEST_ASSERT_TRUE(sourceValue(Source::kTrigger, pkt, &v)); TEST_ASSERT_EQUAL_FLOAT(40, v);
    TEST_ASSERT_TRUE(sourceValue(Source::kPitch, pkt, &v));   TEST_ASSERT_EQUAL_FLOAT(-20, v);
    TEST_ASSERT_TRUE(sourceValue(Source::kRoll, pkt, &v));    TEST_ASSERT_EQUAL_FLOAT(35, v);
    TEST_ASSERT_TRUE(sourceValue(Source::kRateZ, pkt, &v));   TEST_ASSERT_FLOAT_WITHIN(0.001f, -90.5f, v);
}

void test_imu_sources_absent_without_imu_flags() {
    Snips::UplinkPacket pkt;  // IMU read failed on the controller
    float v;
    TEST_ASSERT_TRUE(sourceValue(Source::kTrigger, pkt, &v));
    TEST_ASSERT_FALSE(sourceValue(Source::kPitch, pkt, &v));
    TEST_ASSERT_FALSE(sourceValue(Source::kRateX, pkt, &v));
    pkt.imuFlags = Snips::UplinkPacket::kImuTiltValid;
    TEST_ASSERT_TRUE(sourceValue(Source::kRoll, pkt, &v));
    TEST_ASSERT_FALSE(sourceValue(Source::kRateY, pkt, &v));
}

void test_normalize_clamps_and_inverts() {
    Binding b = make(0, Source::kPitch, Target::kServo, -45, 45);
    TEST_ASSERT_EQUAL_FLOAT(0.5f, normalize(b, 0));
    TEST_ASSERT_EQUAL_FLOAT(0.0f, normalize(b, -90));
    TEST_ASSERT_EQUAL_FLOAT(1.0f, normalize(b, 90));
    b.invert = true;
    TEST_ASSERT_EQUAL_FLOAT(1.0f, normalize(b, -45));
    b.inMin = b.inMax = 10;
    TEST_ASSERT_EQUAL_FLOAT(1.0f, normalize(b, 10));  // zero width reads 0, inverted
}

void test_default_ranges() {
    int16_t lo, hi;
    defaultRange(Source::kTrigger, &lo, &hi); TEST_ASSERT_EQUAL(0, lo);   TEST_ASSERT_EQUAL(100, hi);
    defaultRange(Source::kRoll, &lo, &hi);    TEST_ASSERT_EQUAL(-45, lo); TEST_ASSERT_EQUAL(45, hi);
    defaultRange(Source::kRateZ, &lo, &hi);   TEST_ASSERT_EQUAL(-180, lo); TEST_ASSERT_EQUAL(180, hi);
}

// ---- config line -------------------------------------------------------------

void test_parse_and_format_round_trip() {
    Binding b;
    TEST_ASSERT_TRUE(parseBinding("1,5,3,0,-180,180,1", &b));
    TEST_ASSERT_TRUE(b.used);
    TEST_ASSERT_EQUAL(1, b.side);
    TEST_ASSERT_TRUE(Source::kRateZ == b.source);
    TEST_ASSERT_TRUE(Target::kDomePosition == b.target);
    TEST_ASSERT_EQUAL(-180, b.inMin);
    TEST_ASSERT_EQUAL(180, b.inMax);
    TEST_ASSERT_TRUE(b.invert);
    char buf[48];
    formatBinding(b, buf, sizeof(buf));
    TEST_ASSERT_EQUAL_STRING("1,5,3,0,-180,180,1", buf);
}

void test_parse_rejects_bad_lines() {
    Binding b;
    b.arg = 77;
    TEST_ASSERT_FALSE(parseBinding("", &b));
    TEST_ASSERT_FALSE(parseBinding("0,0,1,0,0,100", &b));      // short
    TEST_ASSERT_FALSE(parseBinding("2,0,1,0,0,100,0", &b));    // side
    TEST_ASSERT_FALSE(parseBinding("0,6,1,0,0,100,0", &b));    // source
    TEST_ASSERT_FALSE(parseBinding("0,0,10,0,0,100,0", &b));   // target
    TEST_ASSERT_FALSE(parseBinding("0,0,4,300,0,100,0", &b));  // arg
    TEST_ASSERT_FALSE(parseBinding("0,0,1,0,0,40000,0", &b));  // range
    TEST_ASSERT_EQUAL(77, b.arg);  // untouched on failure
}

void test_virtual_button_numbers() {
    TEST_ASSERT_EQUAL(25, buttonFor(0));
    TEST_ASSERT_EQUAL(30, buttonFor(kMaxBindings - 1));
}

// ---- evaluation -----------------------------------------------------------------

void test_accelerator_and_dome_speed_follow_trigger() {
    Binding bindings[kMaxBindings];
    bindings[0] = make(0, Source::kTrigger, Target::kDriveAccel, 0, 100);
    bindings[1] = make(1, Source::kTrigger, Target::kDomeSpeed, 0, 100);
    Evaluator eval;
    Snips::UplinkPacket pkt;
    pkt.triggerPercent = 25;

    Outputs right;
    eval.evaluate(0, pkt, 0, bindings, &right);
    TEST_ASSERT_EQUAL_FLOAT(0.25f, right.driveScale);
    TEST_ASSERT_EQUAL_FLOAT(-1.0f, right.domeScale);  // left's binding

    Outputs left;
    eval.evaluate(1, pkt, 0, bindings, &left);
    TEST_ASSERT_EQUAL_FLOAT(-1.0f, left.driveScale);
    TEST_ASSERT_EQUAL_FLOAT(0.25f, left.domeScale);
}

void test_unused_and_none_bindings_do_nothing() {
    Binding bindings[kMaxBindings];
    bindings[0] = make(0, Source::kTrigger, Target::kNone, 0, 100);
    bindings[1] = make(0, Source::kTrigger, Target::kDriveAccel, 0, 100);
    bindings[1].used = false;
    Evaluator eval;
    Outputs out;
    eval.evaluate(0, Snips::UplinkPacket(), 0, bindings, &out);
    TEST_ASSERT_EQUAL_FLOAT(-1.0f, out.driveScale);
    TEST_ASSERT_EQUAL(0, out.servoCount);
    TEST_ASSERT_EQUAL(0, out.buttonCount);
}

void test_servo_moves_across_range() {
    Binding bindings[kMaxBindings];
    bindings[2] = make(0, Source::kRoll, Target::kServo, -45, 45, 3);
    bindings[3] = make(0, Source::kRoll, Target::kServo, -45, 45, 0);  // no channel
    Evaluator eval;
    Snips::UplinkPacket pkt = imuPacket();
    pkt.rollDeg = 45;
    Outputs out;
    eval.evaluate(0, pkt, 0, bindings, &out);
    TEST_ASSERT_EQUAL(1, out.servoCount);
    TEST_ASSERT_EQUAL(3, out.servos[0].channel);
    TEST_ASSERT_EQUAL_FLOAT(1.0f, out.servos[0].pos);
}

void test_tilt_dome_position_sweeps_plus_minus_arg() {
    Binding bindings[kMaxBindings];
    bindings[0] = make(1, Source::kRoll, Target::kDomePosition, -45, 45, 90);
    Evaluator eval;
    Snips::UplinkPacket pkt = imuPacket();
    pkt.rollDeg = -45;
    Outputs out;
    eval.evaluate(1, pkt, 0, bindings, &out);
    TEST_ASSERT_TRUE(out.hasDomeAngle);
    TEST_ASSERT_EQUAL_FLOAT(-90.0f, out.domeAngle);
}

void test_rate_dome_position_integrates_turn() {
    Binding bindings[kMaxBindings];
    bindings[0] = make(1, Source::kRateZ, Target::kDomePosition, -180, 180);
    Evaluator eval;
    Snips::UplinkPacket pkt = imuPacket();
    pkt.rateDeciDps[2] = 900;  // 90 deg/s

    Outputs first;
    eval.evaluate(1, pkt, 1000, bindings, &first);
    TEST_ASSERT_EQUAL_FLOAT(0.0f, first.domeTurn);  // nothing to integrate yet
    TEST_ASSERT_FALSE(first.hasDomeAngle);

    Outputs second;
    eval.evaluate(1, pkt, 1100, bindings, &second);
    TEST_ASSERT_FLOAT_WITHIN(0.001f, 9.0f, second.domeTurn);

    bindings[0].invert = true;
    Outputs inverted;
    eval.evaluate(1, pkt, 1200, bindings, &inverted);
    TEST_ASSERT_FLOAT_WITHIN(0.001f, -9.0f, inverted.domeTurn);
}

void test_rate_integration_skips_long_gaps() {
    Binding bindings[kMaxBindings];
    bindings[0] = make(1, Source::kRateZ, Target::kDomePosition, -180, 180);
    Evaluator eval;
    Snips::UplinkPacket pkt = imuPacket();
    pkt.rateDeciDps[2] = 900;
    Outputs a, b;
    eval.evaluate(1, pkt, 1000, bindings, &a);
    eval.evaluate(1, pkt, 1000 + kMaxIntegrateGapMs + 1, bindings, &b);
    TEST_ASSERT_EQUAL_FLOAT(0.0f, b.domeTurn);
}

void test_button_press_with_hysteresis() {
    Binding bindings[kMaxBindings];
    bindings[4] = make(0, Source::kTrigger, Target::kButton, 0, 100);
    Evaluator eval;
    Snips::UplinkPacket pkt;
    uint32_t t = 0;
    auto step = [&](uint8_t trigger) {
        pkt.triggerPercent = trigger;
        Outputs out;
        eval.evaluate(0, pkt, t += 50, bindings, &out);
        return out;
    };
    TEST_ASSERT_EQUAL(0, step(55).buttonCount);  // not past 60% yet
    TEST_ASSERT_EQUAL(0, step(70).buttonCount);  // pressed: fires on release
    TEST_ASSERT_EQUAL(0, step(45).buttonCount);  // still above 40%
    Outputs released = step(30);
    TEST_ASSERT_EQUAL(1, released.buttonCount);
    TEST_ASSERT_EQUAL(29, released.buttons[0].num);
    TEST_ASSERT_TRUE(released.buttons[0].up);
    TEST_ASSERT_FALSE(released.buttons[0].longUp);
}

void test_button_long_press() {
    Binding bindings[kMaxBindings];
    bindings[0] = make(0, Source::kTrigger, Target::kButton, 0, 100);
    Evaluator eval;
    Snips::UplinkPacket pkt;
    pkt.triggerPercent = 100;
    Outputs down;
    eval.evaluate(0, pkt, 1000, bindings, &down);
    Outputs held;
    eval.evaluate(0, pkt, 1000 + DEFAULT_LONG_PRESS_MS + 1, bindings, &held);
    TEST_ASSERT_EQUAL(1, held.buttonCount);
    TEST_ASSERT_TRUE(held.buttons[0].longUp);
    pkt.triggerPercent = 0;
    Outputs up;
    eval.evaluate(0, pkt, 1000 + DEFAULT_LONG_PRESS_MS + 50, bindings, &up);
    TEST_ASSERT_EQUAL(0, up.buttonCount);  // the long press replaced the short one
}

void test_reset_forgets_held_button() {
    Binding bindings[kMaxBindings];
    bindings[0] = make(0, Source::kTrigger, Target::kButton, 0, 100);
    Evaluator eval;
    Snips::UplinkPacket pkt;
    pkt.triggerPercent = 100;
    Outputs out;
    eval.evaluate(0, pkt, 1000, bindings, &out);
    eval.reset(0, bindings);  // link lost while held
    pkt.triggerPercent = 0;
    Outputs after;
    eval.evaluate(0, pkt, 2000, bindings, &after);
    TEST_ASSERT_EQUAL(0, after.buttonCount);
}

void test_highest_accelerator_wins_on_one_side() {
    Binding bindings[kMaxBindings];
    bindings[0] = make(0, Source::kTrigger, Target::kDriveAccel, 0, 100);
    bindings[1] = make(0, Source::kPitch, Target::kDriveAccel, 0, 45);
    Evaluator eval;
    Snips::UplinkPacket pkt = imuPacket();
    pkt.triggerPercent = 20;
    pkt.pitchDeg = 45;
    Outputs out;
    eval.evaluate(0, pkt, 0, bindings, &out);
    TEST_ASSERT_EQUAL_FLOAT(1.0f, out.driveScale);
}


// ---- kPercent: trigger streamed as <prefix><percent> ------------------------

static Binding percentBinding(uint8_t side, const char *prefix) {
    Binding b = make(side, Source::kTrigger, Target::kPercent, 0, 100);
    strcpy(b.prefix, prefix);
    return b;
}

// The percent at the end of a sent command ("DM:PIEPCT42" -> 42).
static int pctOf(const PercentSend &p) {
    const char *end = p.command + strlen(p.command);
    const char *d = end;
    while (d > p.command && d[-1] >= '0' && d[-1] <= '9') d--;
    return atoi(d);
}

static Snips::UplinkPacket trig(uint8_t pct) {
    Snips::UplinkPacket pkt;
    pkt.triggerPercent = pct;
    return pkt;
}

void test_percent_binding_round_trips_its_prefix() {
    Binding b;
    TEST_ASSERT_TRUE(parseBinding("1,0,6,0,0,100,0,DM:PIEPCT", &b));
    TEST_ASSERT_EQUAL(Target::kPercent, b.target);
    TEST_ASSERT_EQUAL_STRING("DM:PIEPCT", b.prefix);
    char buf[64];
    formatBinding(b, buf, sizeof(buf));
    TEST_ASSERT_EQUAL_STRING("1,0,6,0,0,100,0,DM:PIEPCT", buf);

    // No prefix: an older line, or one not set yet.
    TEST_ASSERT_TRUE(parseBinding("0,0,5,0,0,100,0", &b));
    TEST_ASSERT_EQUAL_STRING("", b.prefix);
    formatBinding(b, buf, sizeof(buf));
    TEST_ASSERT_EQUAL_STRING("0,0,5,0,0,100,0", buf);
    TEST_ASSERT_TRUE(parseBinding("0,0,6,0,0,100,0,", &b));
    TEST_ASSERT_EQUAL_STRING("", b.prefix);

    // With an alt command, and an alt command alone.
    TEST_ASSERT_TRUE(parseBinding("0,0,6,0,0,100,0,DM:PIEPCT,DM:WAVEPCT", &b));
    TEST_ASSERT_EQUAL_STRING("DM:PIEPCT", b.prefix);
    TEST_ASSERT_EQUAL_STRING("DM:WAVEPCT", b.altPrefix);
    formatBinding(b, buf, sizeof(buf));
    TEST_ASSERT_EQUAL_STRING("0,0,6,0,0,100,0,DM:PIEPCT,DM:WAVEPCT", buf);
    TEST_ASSERT_TRUE(parseBinding("0,0,6,0,0,100,0,,DM:WAVEPCT", &b));
    TEST_ASSERT_EQUAL_STRING("", b.prefix);
    TEST_ASSERT_EQUAL_STRING("DM:WAVEPCT", b.altPrefix);
    formatBinding(b, buf, sizeof(buf));
    TEST_ASSERT_EQUAL_STRING("0,0,6,0,0,100,0,,DM:WAVEPCT", buf);

    // The longest line fits the buffer config.txt is written with.
    TEST_ASSERT_TRUE(parseBinding("1,5,6,255,-32768,-32768,1,123456789012345,123456789012345", &b));
    TEST_ASSERT_TRUE(formatBinding(b, buf, sizeof(buf)) < (int)kLineLen);
}

void test_percent_binding_rejects_a_bad_prefix() {
    Binding b = percentBinding(0, "KEEP");
    TEST_ASSERT_FALSE(parseBinding("0,0,6,0,0,100,0,DM PIE", &b));
    TEST_ASSERT_FALSE(parseBinding("0,0,6,0,0,100,0,DM:PIE,X,Y", &b));       // three
    TEST_ASSERT_FALSE(parseBinding("0,0,6,0,0,100,0,DM:PIE,X Y", &b));       // bad alt
    TEST_ASSERT_FALSE(parseBinding("0,0,6,0,0,100,0,12345678901234567,X", &b));
    TEST_ASSERT_FALSE(parseBinding("0,0,6,0,0,100,0,1234567890123456", &b));
    TEST_ASSERT_EQUAL_STRING("KEEP", b.prefix);
}

void test_percent_binding_maps_dead_zone_and_snap() {
    Binding bindings[kMaxBindings] = {percentBinding(0, "DM:PIEPCT")};
    Evaluator eval;
    Outputs out;
    eval.evaluate(0, trig(3), 0, bindings, &out);     // resting jitter
    TEST_ASSERT_EQUAL(0, out.percentCount);
    out = Outputs();
    eval.evaluate(0, trig(50), 100, bindings, &out);
    TEST_ASSERT_EQUAL(1, out.percentCount);
    TEST_ASSERT_EQUAL(0, out.percents[0].index);
    TEST_ASSERT_EQUAL(50, pctOf(out.percents[0]));
    out = Outputs();
    eval.evaluate(0, trig(97), 200, bindings, &out);
    TEST_ASSERT_EQUAL(100, pctOf(out.percents[0]));
    out = Outputs();
    eval.evaluate(0, trig(2), 210, bindings, &out);   // back at rest: at once
    TEST_ASSERT_EQUAL(1, out.percentCount);
    TEST_ASSERT_EQUAL(0, pctOf(out.percents[0]));
}

void test_percent_binding_honours_range_and_invert() {
    Binding b = percentBinding(0, "DM:WAVEPCT");
    b.inMin = 20; b.inMax = 80; b.invert = true;
    Binding bindings[kMaxBindings] = {b};
    Evaluator eval;
    Outputs out;
    eval.evaluate(0, trig(20), 0, bindings, &out);   // inverted: full
    TEST_ASSERT_EQUAL(100, pctOf(out.percents[0]));
}

void test_percent_binding_without_prefix_sends_nothing() {
    Binding bindings[kMaxBindings] = {percentBinding(0, "")};
    Evaluator eval;
    Outputs out;
    eval.evaluate(0, trig(60), 0, bindings, &out);
    eval.tick(1000, bindings, &out);
    eval.reset(0, bindings, &out);
    TEST_ASSERT_EQUAL(0, out.percentCount);
}

void test_percent_binding_tick_flushes_the_latest_value() {
    Binding bindings[kMaxBindings] = {percentBinding(0, "DM:PIEPCT")};
    Evaluator eval;
    Outputs out;
    eval.evaluate(0, trig(30), 1000, bindings, &out);
    out = Outputs();
    eval.evaluate(0, trig(60), 1020, bindings, &out);   // inside the window
    TEST_ASSERT_EQUAL(0, out.percentCount);
    eval.tick(1030, bindings, &out);
    TEST_ASSERT_EQUAL(0, out.percentCount);
    eval.tick(1050, bindings, &out);
    TEST_ASSERT_EQUAL(1, out.percentCount);
    // The latest value, smoothed (analog_percent.h).
    AnalogPercent::Smoother ref;
    ref.update(0.3f, 1000);
    TEST_ASSERT_EQUAL(AnalogPercent::toPercent(ref.update(0.6f, 1020)), pctOf(out.percents[0]));
}

void test_percent_binding_sends_zero_on_disconnect() {
    Binding bindings[kMaxBindings] = {percentBinding(0, "DM:PIEPCT"),
                                      percentBinding(1, "DM:WAVEPCT"),
                                      percentBinding(0, "DM:OTHER")};
    bindings[2].inMin = 90;   // trigger 80 leaves this one closed
    Evaluator eval;
    Outputs out;
    eval.evaluate(0, trig(80), 0, bindings, &out);
    eval.evaluate(1, trig(40), 0, bindings, &out);
    out = Outputs();
    eval.reset(0, bindings, &out);   // right controller lost
    // Only the open right-side binding closes; the left one is untouched
    // and binding 2 was never above 0.
    TEST_ASSERT_EQUAL(1, out.percentCount);
    TEST_ASSERT_EQUAL(0, out.percents[0].index);
    TEST_ASSERT_EQUAL(0, pctOf(out.percents[0]));
    out = Outputs();
    eval.reset(0, bindings, &out);   // nothing left open
    TEST_ASSERT_EQUAL(0, out.percentCount);
    out = Outputs();
    eval.evaluate(1, trig(41), 100, bindings, &out);   // left keeps its state
    TEST_ASSERT_EQUAL(0, out.percentCount);            // inside its deadband
}

void test_two_percent_bindings_on_one_trigger_are_independent() {
    Binding bindings[kMaxBindings] = {percentBinding(0, "DM:PIEPCT"),
                                      percentBinding(0, "DM:WAVEPCT")};
    bindings[1].invert = true;
    Evaluator eval;
    Outputs out;
    eval.evaluate(0, trig(50), 0, bindings, &out);
    TEST_ASSERT_EQUAL(2, out.percentCount);
    TEST_ASSERT_EQUAL(1, out.percents[1].index);
    out = Outputs();
    eval.evaluate(0, trig(70), 10, bindings, &out);   // both inside their windows
    eval.tick(50, bindings, &out);
    TEST_ASSERT_EQUAL(2, out.percentCount);
    // Each smoothed on its own (analog_percent.h).
    AnalogPercent::Smoother up, down;
    up.update(0.5f, 0);
    down.update(0.5f, 0);
    TEST_ASSERT_EQUAL(AnalogPercent::toPercent(up.update(0.7f, 10)), pctOf(out.percents[0]));
    TEST_ASSERT_EQUAL(AnalogPercent::toPercent(down.update(0.3f, 10)), pctOf(out.percents[1]));
}

void test_percent_binding_closes_when_edited() {
    Binding bindings[kMaxBindings] = {percentBinding(0, "DM:PIEPCT"), percentBinding(0, "DM:WAVEPCT")};
    Evaluator eval;
    Outputs out;
    eval.evaluate(0, trig(80), 0, bindings, &out);
    out = Outputs();
    eval.releasePercent(0, &out);
    TEST_ASSERT_EQUAL(1, out.percentCount);
    TEST_ASSERT_EQUAL(0, out.percents[0].index);
    TEST_ASSERT_EQUAL(0, pctOf(out.percents[0]));
    out = Outputs();
    eval.releasePercent(0, &out);       // already closed
    eval.releasePercent(-1, &out);      // out of range
    eval.releasePercent(kMaxBindings, &out);
    eval.releasePercent(2, &out);                    // never sent anything
    TEST_ASSERT_EQUAL(0, out.percentCount);
}

void test_percent_binding_alt_command_while_alt_held() {
    Binding b = percentBinding(0, "DM:PIEPCT");
    strcpy(b.altPrefix, "DM:WAVEPCT");
    Binding bindings[kMaxBindings] = {b};
    Evaluator eval;
    Outputs out;
    eval.evaluate(0, trig(50), 0, bindings, &out, true);
    TEST_ASSERT_EQUAL(1, out.percentCount);
    TEST_ASSERT_EQUAL_STRING("DM:WAVEPCT50", out.percents[0].command);

    // Alt let go mid-pull: the wave panel closes, then the pies open.
    out = Outputs();
    eval.evaluate(0, trig(50), 100, bindings, &out, false);
    TEST_ASSERT_EQUAL(1, out.percentCount);
    TEST_ASSERT_EQUAL_STRING("DM:WAVEPCT0", out.percents[0].command);
    out = Outputs();
    eval.evaluate(0, trig(50), 120, bindings, &out, false);
    TEST_ASSERT_EQUAL_STRING("DM:PIEPCT50", out.percents[0].command);

    // Disconnect closes whichever command is open.
    out = Outputs();
    eval.reset(0, bindings, &out);
    TEST_ASSERT_EQUAL(1, out.percentCount);
    TEST_ASSERT_EQUAL_STRING("DM:PIEPCT0", out.percents[0].command);
}

void test_percent_binding_without_alt_command_keeps_its_own() {
    Binding bindings[kMaxBindings] = {percentBinding(0, "DM:PIEPCT")};
    Evaluator eval;
    Outputs out;
    eval.evaluate(0, trig(50), 0, bindings, &out, true);
    TEST_ASSERT_EQUAL_STRING("DM:PIEPCT50", out.percents[0].command);
    out = Outputs();
    eval.evaluate(0, trig(50), 100, bindings, &out, false);   // alt let go: nothing changes
    TEST_ASSERT_EQUAL(0, out.percentCount);
}

void test_percent_binding_alt_only_sends_only_with_alt() {
    Binding b = percentBinding(0, "");
    strcpy(b.altPrefix, "DM:WAVEPCT");
    Binding bindings[kMaxBindings] = {b};
    Evaluator eval;
    Outputs out;
    eval.evaluate(0, trig(80), 0, bindings, &out, false);
    TEST_ASSERT_EQUAL(0, out.percentCount);
    eval.evaluate(0, trig(80), 100, bindings, &out, true);
    TEST_ASSERT_EQUAL(1, out.percentCount);
    TEST_ASSERT_EQUAL(pctOf(out.percents[0]), AnalogPercent::toPercent(0.8f));
}

void test_percent_outputs_never_overflow() {
    Binding bindings[kMaxBindings];
    char name[8];
    for (int i = 0; i < kMaxBindings; i++) {
        snprintf(name, sizeof(name), "P%d:", i);
        bindings[i] = percentBinding(0, name);
    }
    Evaluator eval;
    Outputs out;
    eval.evaluate(0, trig(60), 0, bindings, &out);
    TEST_ASSERT_EQUAL(kMaxBindings, out.percentCount);
    eval.reset(0, bindings, &out);   // a full Outputs: the extra sends are dropped
    TEST_ASSERT_EQUAL(kMaxBindings, out.percentCount);
    TEST_ASSERT_EQUAL_STRING("P5:61", out.percents[5].command);
}

// ---- kDomeFlick ------------------------------------------------------------------

static Binding flickBinding(uint8_t side) {
    return make(side, Source::kRateZ, Target::kDomeFlick, kFlickStartDps, kFlickFullDps, 0);
}

static Snips::UplinkPacket rateZ(float dps) {
    Snips::UplinkPacket pkt = imuPacket();
    pkt.rateDeciDps[2] = (int16_t)(dps * 10);
    return pkt;
}

static void flickOn(Evaluator &eval, const Binding *bindings, uint8_t side, float peak, bool alt, uint32_t t) {
    const float shape[] = {0.3f, 1.0f, 0.2f};
    for (float f : shape) {
        Outputs out;
        eval.evaluate(side, rateZ(peak * f), t, bindings, &out, alt);
        t += 10;
    }
}

void test_flick_binding_round_trips() {
    // The Controllers page fills in these same defaults (test_web_pages).
    TEST_ASSERT_EQUAL(120, kFlickStartDps);
    TEST_ASSERT_EQUAL(400, kFlickFullDps);
    Binding b;
    // An older line's glide time (arg 15) still parses; it's unused now.
    TEST_ASSERT_TRUE(parseBinding("1,5,7,15,120,600,0", &b));
    TEST_ASSERT_EQUAL(Target::kDomeFlick, b.target);
    DomeFlick::Config c = flickConfig(b);
    TEST_ASSERT_EQUAL_FLOAT(120, c.startDps);
    TEST_ASSERT_EQUAL_FLOAT(600, c.fullDps);
    TEST_ASSERT_EQUAL_FLOAT(0.80f, c.top);
    TEST_ASSERT_EQUAL_FLOAT(0.33f, c.friction);
}

void test_flick_config_takes_and_clamps_the_droid_settings() {
    Binding b = flickBinding(1);
    DomeFlick::Config c = flickConfig(b, 60, 20);
    TEST_ASSERT_EQUAL_FLOAT(0.60f, c.top);
    TEST_ASSERT_EQUAL_FLOAT(0.20f, c.friction);
    c = flickConfig(b, 0, 0);
    TEST_ASSERT_EQUAL_FLOAT(DomeFlick::kMinTopPct / 100.0f, c.top);
    TEST_ASSERT_EQUAL_FLOAT(DomeFlick::kMinFrictionPct / 100.0f, c.friction);
    c = flickConfig(b, 250, 250);
    TEST_ASSERT_EQUAL_FLOAT(1.0f, c.top);
    TEST_ASSERT_EQUAL_FLOAT(1.0f, c.friction);
}

void test_evaluator_uses_the_flick_tuning() {
    Binding bindings[kMaxBindings] = {flickBinding(1)};
    Evaluator eval;
    eval.setFlickTuning(100, 50);
    flickOn(eval, bindings, 1, 800, true, 1000);   // past full: top speed
    TEST_ASSERT_FLOAT_WITHIN(0.001f, 1.0f, eval.flickSpeed(1020, bindings));
    TEST_ASSERT_FLOAT_WITHIN(0.01f, 0.5f, eval.flickSpeed(2020, bindings));   // half lost in 1 s
}

void test_flick_binding_turns_the_dome_with_alt() {
    Binding bindings[kMaxBindings] = {flickBinding(1)};
    Evaluator eval;
    flickOn(eval, bindings, 1, 300, false, 1000);
    TEST_ASSERT_EQUAL_FLOAT(0, eval.flickSpeed(1030, bindings));
    flickOn(eval, bindings, 1, 200, true, 2000);
    TEST_ASSERT_FLOAT_WITHIN(0.02f, 0.4f, eval.flickSpeed(2020, bindings));   // half of the 80 % top
}

void test_flick_binding_invert_reverses() {
    Binding b = flickBinding(1);
    b.invert = true;
    Binding bindings[kMaxBindings] = {b};
    Evaluator eval;
    flickOn(eval, bindings, 1, 300, true, 1000);
    TEST_ASSERT_TRUE(eval.flickSpeed(1020, bindings) < 0);
}

void test_flick_binding_ignores_non_rate_sources() {
    Binding b = flickBinding(1);
    b.source = Source::kPitch;
    Binding bindings[kMaxBindings] = {b};
    Evaluator eval;
    Snips::UplinkPacket pkt = imuPacket();
    pkt.pitchDeg = 90;
    Outputs out;
    eval.evaluate(1, pkt, 0, bindings, &out, true);
    TEST_ASSERT_EQUAL_FLOAT(0, eval.flickSpeed(10, bindings));
}

void test_flick_stops_on_request_disconnect_or_edit() {
    Binding bindings[kMaxBindings] = {flickBinding(1), flickBinding(0)};
    Evaluator eval;
    flickOn(eval, bindings, 1, 600, true, 1000);
    TEST_ASSERT_TRUE(eval.flickSpeed(1020, bindings) > 0);
    eval.stopFlicks();
    TEST_ASSERT_EQUAL_FLOAT(0, eval.flickSpeed(1030, bindings));

    flickOn(eval, bindings, 1, 600, true, 2000);
    eval.reset(0, bindings);                       // the other controller
    TEST_ASSERT_TRUE(eval.flickSpeed(2020, bindings) > 0);
    eval.reset(1, bindings);                       // this one
    TEST_ASSERT_EQUAL_FLOAT(0, eval.flickSpeed(2030, bindings));

    flickOn(eval, bindings, 1, 600, true, 3000);
    bindings[0].target = Target::kServo;           // edited mid-coast
    TEST_ASSERT_EQUAL_FLOAT(0, eval.flickSpeed(3020, bindings));
    bindings[0].target = Target::kDomeFlick;
    TEST_ASSERT_EQUAL_FLOAT(0, eval.flickSpeed(3030, bindings));
}

void test_fastest_flick_wins() {
    Binding bindings[kMaxBindings] = {flickBinding(1), flickBinding(0)};
    Evaluator eval;
    flickOn(eval, bindings, 1, 150, true, 1000);
    flickOn(eval, bindings, 0, -600, true, 1000);
    TEST_ASSERT_FLOAT_WITHIN(0.02f, -0.8f, eval.flickSpeed(1020, bindings));
}

// ---- conflicts ---------------------------------------------------------------------

static bool conflicts(const Binding *all, int index, const Binding &cand, const char *expect = nullptr) {
    char buf[96] = "";
    bool c = conflictReason(all, index, cand, buf, sizeof(buf));
    if (expect) TEST_ASSERT_EQUAL_STRING(expect, buf);
    return c;
}

void test_conflict_one_dome_position() {
    Binding all[kMaxBindings] = {make(1, Source::kPitch, Target::kDomePosition, -45, 45, 90)};
    TEST_ASSERT_TRUE(conflicts(all, 1, make(0, Source::kRoll, Target::kDomePosition, -45, 45, 90),
                               "Dome position is already set on the left controller"));
    TEST_ASSERT_FALSE(conflicts(all, 0, all[0]));   // itself, being edited
}

void test_conflict_dome_position_and_flick() {
    Binding all[kMaxBindings] = {make(1, Source::kRateZ, Target::kDomeFlick, 120, 600, 15)};
    TEST_ASSERT_TRUE(conflicts(all, 1, make(0, Source::kPitch, Target::kDomePosition, -45, 45, 90),
                               "Dome position and Dome flick would fight over the dome"));
    Binding pos[kMaxBindings] = {make(1, Source::kPitch, Target::kDomePosition, -45, 45, 90)};
    TEST_ASSERT_TRUE(conflicts(pos, 1, all[0]));
}

void test_conflict_one_per_controller() {
    Binding all[kMaxBindings] = {make(0, Source::kTrigger, Target::kDriveAccel, 0, 100),
                                 make(1, Source::kRateZ, Target::kDomeFlick, 120, 600, 15),
                                 make(0, Source::kTrigger, Target::kDomeSpeed, 0, 100)};
    TEST_ASSERT_TRUE(conflicts(all, 3, make(0, Source::kPitch, Target::kDriveAccel, 0, 45),
                               "The right controller already has a Drive accelerator"));
    TEST_ASSERT_FALSE(conflicts(all, 3, make(1, Source::kTrigger, Target::kDriveAccel, 0, 100)));  // other side
    TEST_ASSERT_TRUE(conflicts(all, 3, make(1, Source::kRateY, Target::kDomeFlick, 120, 600, 15),
                               "The left controller already has a Dome flick"));
    TEST_ASSERT_FALSE(conflicts(all, 3, make(0, Source::kRateZ, Target::kDomeFlick, 120, 600, 15)));
    TEST_ASSERT_TRUE(conflicts(all, 3, make(0, Source::kRoll, Target::kDomeSpeed, 0, 45),
                               "The right controller already has a Dome speed"));
}

void test_conflict_servo_channel() {
    Binding all[kMaxBindings] = {make(0, Source::kTrigger, Target::kServo, 0, 100, 3)};
    TEST_ASSERT_TRUE(conflicts(all, 1, make(1, Source::kPitch, Target::kServo, -45, 45, 3),
                               "Servo channel 3 is already moved by another input"));
    TEST_ASSERT_FALSE(conflicts(all, 1, make(1, Source::kPitch, Target::kServo, -45, 45, 4)));
}

void test_conflict_same_percent_command() {
    Binding all[kMaxBindings] = {percentBinding(0, "DM:PIEPCT")};
    strcpy(all[0].altPrefix, "DM:WAVEPCT");
    TEST_ASSERT_TRUE(conflicts(all, 1, percentBinding(1, "DM:PIEPCT"), "Another input already sends DM:PIEPCT"));
    // Alt held: the first sends DM:WAVEPCT, and this would too.
    Binding altOnly = percentBinding(1, "");
    strcpy(altOnly.altPrefix, "DM:WAVEPCT");
    TEST_ASSERT_TRUE(conflicts(all, 1, altOnly, "Another input already sends DM:WAVEPCT"));
    // Never at the same moment: fine.
    Binding swapped = percentBinding(1, "DM:WAVEPCT");
    strcpy(swapped.altPrefix, "DM:PIEPCT");
    TEST_ASSERT_FALSE(conflicts(all, 1, swapped));
    TEST_ASSERT_FALSE(conflicts(all, 1, percentBinding(1, "")));   // nothing sent yet
}

void test_no_conflict_for_buttons_none_or_unused() {
    Binding all[kMaxBindings] = {make(0, Source::kTrigger, Target::kButton, 0, 100),
                                 make(0, Source::kTrigger, Target::kNone, 0, 100)};
    TEST_ASSERT_FALSE(conflicts(all, 2, make(0, Source::kTrigger, Target::kButton, 0, 100)));
    TEST_ASSERT_FALSE(conflicts(all, 2, make(0, Source::kTrigger, Target::kNone, 0, 100)));
    Binding unused;
    TEST_ASSERT_FALSE(conflicts(all, 2, unused));
    all[1].used = false;
    all[1].target = Target::kDriveAccel;   // an unused slot never conflicts
    TEST_ASSERT_FALSE(conflicts(all, 2, make(0, Source::kPitch, Target::kDriveAccel, 0, 45)));
}

void test_shares_input() {
    Binding all[kMaxBindings] = {percentBinding(0, "DM:PIEPCT"),
                                 make(0, Source::kTrigger, Target::kButton, 0, 100),
                                 make(1, Source::kTrigger, Target::kButton, 0, 100),
                                 make(0, Source::kPitch, Target::kNone, 0, 100)};
    TEST_ASSERT_TRUE(sharesInput(all, 0));
    TEST_ASSERT_TRUE(sharesInput(all, 1));
    TEST_ASSERT_FALSE(sharesInput(all, 2));   // other controller
    TEST_ASSERT_FALSE(sharesInput(all, 3));   // no target
    TEST_ASSERT_FALSE(sharesInput(all, 4));   // unused
}

// ---- kServoGroup / kCapiServo ------------------------------------------------

static Binding groupBinding(uint8_t side, const char *group, const char *alt = "") {
    Binding b = make(side, Source::kTrigger, Target::kServoGroup, 0, 100);
    strncpy(b.prefix, group, kTargetNameLen - 1);
    strncpy(b.altPrefix, alt, kTargetNameLen - 1);
    return b;
}

static Binding capiServoBinding(uint8_t side, const char *target, const char *alt = "") {
    Binding b = make(side, Source::kTrigger, Target::kCapiServo, 0, 100);
    strncpy(b.prefix, target, kTargetNameLen - 1);
    strncpy(b.altPrefix, alt, kTargetNameLen - 1);
    return b;
}

void test_servo_group_and_capi_parse_format() {
    Binding b;
    char buf[kLineLen];
    TEST_ASSERT_TRUE(parseBinding("0,0,8,0,0,100,0,Pie Panels,Lower Panels", &b));
    TEST_ASSERT_EQUAL(Target::kServoGroup, b.target);
    TEST_ASSERT_EQUAL_STRING("Pie Panels", b.prefix);
    TEST_ASSERT_EQUAL_STRING("Lower Panels", b.altPrefix);
    formatBinding(b, buf, sizeof(buf));
    TEST_ASSERT_EQUAL_STRING("0,0,8,0,0,100,0,Pie Panels,Lower Panels", buf);

    // Reject pipe, quote, backslash, and >28 char group name.
    TEST_ASSERT_FALSE(parseBinding("0,0,8,0,0,100,0,Pie|Panels", &b));
    TEST_ASSERT_FALSE(parseBinding("0,0,8,0,0,100,0,Pie\"Panels", &b));
    TEST_ASSERT_FALSE(parseBinding("0,0,8,0,0,100,0,Pie\\Panels", &b));
    TEST_ASSERT_FALSE(parseBinding("0,0,8,0,0,100,0,12345678901234567890123456789", &b));

    // CAPI servo target BOARD:idx
    TEST_ASSERT_TRUE(parseBinding("1,0,9,0,0,100,0,ASTRO:8,BODY:4", &b));
    TEST_ASSERT_EQUAL(Target::kCapiServo, b.target);
    TEST_ASSERT_EQUAL_STRING("ASTRO:8", b.prefix);
    TEST_ASSERT_EQUAL_STRING("BODY:4", b.altPrefix);
    formatBinding(b, buf, sizeof(buf));
    TEST_ASSERT_EQUAL_STRING("1,0,9,0,0,100,0,ASTRO:8,BODY:4", buf);

    char board[17];
    uint8_t idx = 0;
    TEST_ASSERT_TRUE(parseCapiServoTarget("ASTRO:12", board, sizeof(board), idx));
    TEST_ASSERT_EQUAL_STRING("ASTRO", board);
    TEST_ASSERT_EQUAL(12, idx);
    TEST_ASSERT_FALSE(parseBinding("1,0,9,0,0,100,0,ASTRO", &b));
    TEST_ASSERT_FALSE(parseBinding("1,0,9,0,0,100,0,ASTRO:255", &b));
    TEST_ASSERT_FALSE(parseBinding("1,0,9,0,0,100,0,:5", &b));
    TEST_ASSERT_FALSE(parseBinding("1,0,9,0,0,100,0,AS TRO:5", &b));
    TEST_ASSERT_FALSE(parseBinding("1,0,9,0,0,100,0,ASTRO:5a", &b));
}

void test_servo_group_and_capi_conflicts() {
    Binding all[kMaxBindings] = {
        groupBinding(0, "Pie Panels", "Lower Panels"),
        capiServoBinding(1, "ASTRO:8", "BODY:4")
    };
    TEST_ASSERT_TRUE(conflicts(all, 2, groupBinding(1, "pie panels")));
    TEST_ASSERT_TRUE(conflicts(all, 2, groupBinding(1, "Other", "LOWER PANELS")));
    TEST_ASSERT_FALSE(conflicts(all, 2, groupBinding(1, "Utility Arms")));

    TEST_ASSERT_TRUE(conflicts(all, 2, capiServoBinding(0, "ASTRO:8")));
    TEST_ASSERT_TRUE(conflicts(all, 2, capiServoBinding(0, "ASTRO:0", "BODY:4")));
    TEST_ASSERT_FALSE(conflicts(all, 2, capiServoBinding(0, "ASTRO:9")));
}

void test_servo_group_alt_switches_and_closes_on_disconnect() {
    Binding bindings[kMaxBindings] = {groupBinding(0, "Pie Panels", "Lower Panels")};
    Evaluator eval;
    Outputs out;
    eval.evaluate(0, trig(60), 100, bindings, &out, false);
    TEST_ASSERT_EQUAL(1, out.servoTargetCount);
    TEST_ASSERT_EQUAL(Target::kServoGroup, out.servoTargets[0].kind);
    TEST_ASSERT_EQUAL_STRING("Pie Panels", out.servoTargets[0].target);
    TEST_ASSERT_EQUAL(AnalogPercent::toPercent(0.6f), out.servoTargets[0].pct);

    // Hold Alt mid-pull: closes Pie Panels to 0, then next uplink opens Lower Panels.
    out = Outputs();
    eval.evaluate(0, trig(60), 200, bindings, &out, true);
    TEST_ASSERT_EQUAL(1, out.servoTargetCount);
    TEST_ASSERT_EQUAL_STRING("Pie Panels", out.servoTargets[0].target);
    TEST_ASSERT_EQUAL(0, out.servoTargets[0].pct);

    out = Outputs();
    eval.evaluate(0, trig(60), 220, bindings, &out, true);
    TEST_ASSERT_EQUAL(1, out.servoTargetCount);
    TEST_ASSERT_EQUAL_STRING("Lower Panels", out.servoTargets[0].target);
    TEST_ASSERT_EQUAL(AnalogPercent::toPercent(0.6f), out.servoTargets[0].pct);

    // Disconnect closes whichever target is open.
    out = Outputs();
    eval.reset(0, bindings, &out);
    TEST_ASSERT_EQUAL(1, out.servoTargetCount);
    TEST_ASSERT_EQUAL_STRING("Lower Panels", out.servoTargets[0].target);
    TEST_ASSERT_EQUAL(0, out.servoTargets[0].pct);
}

void test_servo_target_stream_tick_and_millis_rollover() {
    Binding bindings[kMaxBindings] = {capiServoBinding(0, "ASTRO:8")};
    Evaluator eval;
    Outputs out;
    const uint32_t t0 = 0xFFFFFFE0u;  // 32 ms before UINT32_MAX wrap
    eval.evaluate(0, trig(50), t0, bindings, &out);
    TEST_ASSERT_EQUAL(1, out.servoTargetCount);
    TEST_ASSERT_EQUAL_STRING("ASTRO:8", out.servoTargets[0].target);
    TEST_ASSERT_EQUAL(AnalogPercent::toPercent(0.5f), out.servoTargets[0].pct);

    // Inside rate-limit window across rollover: deferred until tick past 50 ms.
    out = Outputs();
    eval.evaluate(0, trig(80), t0 + 20u, bindings, &out);
    TEST_ASSERT_EQUAL(0, out.servoTargetCount);
    eval.tick(t0 + 40u, bindings, &out);  // now past UINT32_MAX, still < 50 ms elapsed
    TEST_ASSERT_EQUAL(0, out.servoTargetCount);
    eval.tick(t0 + 55u, bindings, &out);  // 55 ms elapsed across wrap
    TEST_ASSERT_EQUAL(1, out.servoTargetCount);
    TEST_ASSERT_TRUE(out.servoTargets[0].pct > AnalogPercent::toPercent(0.5f));

    // Edit release closes to 0%.
    out = Outputs();
    eval.releasePercent(0, &out);
    TEST_ASSERT_EQUAL(1, out.servoTargetCount);
    TEST_ASSERT_EQUAL(0, out.servoTargets[0].pct);
}

void test_servo_target_outputs_never_overflow() {
    Binding bindings[kMaxBindings];
    char name[16];
    for (int i = 0; i < kMaxBindings; i++) {
        snprintf(name, sizeof(name), "Group %d", i);
        bindings[i] = groupBinding(0, name);
    }
    Evaluator eval;
    Outputs out;
    eval.evaluate(0, trig(75), 0, bindings, &out);
    TEST_ASSERT_EQUAL(kMaxBindings, out.servoTargetCount);
    eval.reset(0, bindings, &out);  // full Outputs: extras dropped safely
    TEST_ASSERT_EQUAL(kMaxBindings, out.servoTargetCount);
}

int main(int argc, char **argv) {
    (void)argc; (void)argv;
    UNITY_BEGIN();
    RUN_TEST(test_source_values);
    RUN_TEST(test_imu_sources_absent_without_imu_flags);
    RUN_TEST(test_normalize_clamps_and_inverts);
    RUN_TEST(test_default_ranges);
    RUN_TEST(test_parse_and_format_round_trip);
    RUN_TEST(test_parse_rejects_bad_lines);
    RUN_TEST(test_virtual_button_numbers);
    RUN_TEST(test_accelerator_and_dome_speed_follow_trigger);
    RUN_TEST(test_unused_and_none_bindings_do_nothing);
    RUN_TEST(test_servo_moves_across_range);
    RUN_TEST(test_tilt_dome_position_sweeps_plus_minus_arg);
    RUN_TEST(test_rate_dome_position_integrates_turn);
    RUN_TEST(test_rate_integration_skips_long_gaps);
    RUN_TEST(test_button_press_with_hysteresis);
    RUN_TEST(test_button_long_press);
    RUN_TEST(test_reset_forgets_held_button);
    RUN_TEST(test_highest_accelerator_wins_on_one_side);
    RUN_TEST(test_percent_binding_round_trips_its_prefix);
    RUN_TEST(test_percent_binding_rejects_a_bad_prefix);
    RUN_TEST(test_percent_binding_maps_dead_zone_and_snap);
    RUN_TEST(test_percent_binding_honours_range_and_invert);
    RUN_TEST(test_percent_binding_without_prefix_sends_nothing);
    RUN_TEST(test_percent_binding_tick_flushes_the_latest_value);
    RUN_TEST(test_percent_binding_sends_zero_on_disconnect);
    RUN_TEST(test_two_percent_bindings_on_one_trigger_are_independent);
    RUN_TEST(test_percent_binding_closes_when_edited);
    RUN_TEST(test_percent_binding_alt_command_while_alt_held);
    RUN_TEST(test_percent_binding_without_alt_command_keeps_its_own);
    RUN_TEST(test_percent_binding_alt_only_sends_only_with_alt);
    RUN_TEST(test_percent_outputs_never_overflow);
    RUN_TEST(test_flick_binding_round_trips);
    RUN_TEST(test_flick_config_takes_and_clamps_the_droid_settings);
    RUN_TEST(test_evaluator_uses_the_flick_tuning);
    RUN_TEST(test_flick_binding_turns_the_dome_with_alt);
    RUN_TEST(test_flick_binding_invert_reverses);
    RUN_TEST(test_flick_binding_ignores_non_rate_sources);
    RUN_TEST(test_flick_stops_on_request_disconnect_or_edit);
    RUN_TEST(test_fastest_flick_wins);
    RUN_TEST(test_conflict_one_dome_position);
    RUN_TEST(test_conflict_dome_position_and_flick);
    RUN_TEST(test_conflict_one_per_controller);
    RUN_TEST(test_conflict_servo_channel);
    RUN_TEST(test_conflict_same_percent_command);
    RUN_TEST(test_no_conflict_for_buttons_none_or_unused);
    RUN_TEST(test_shares_input);
    RUN_TEST(test_servo_group_and_capi_parse_format);
    RUN_TEST(test_servo_group_and_capi_conflicts);
    RUN_TEST(test_servo_group_alt_switches_and_closes_on_disconnect);
    RUN_TEST(test_servo_target_stream_tick_and_millis_rollover);
    RUN_TEST(test_servo_target_outputs_never_overflow);
    return UNITY_END();
}
