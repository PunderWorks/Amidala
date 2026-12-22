// test_maestro.cpp
// Unit tests for include/maestro_protocol.h and include/maestro_command.h
// (issue #275): Pololu-protocol packets for a Maestro on Amidala's own
// serial port, the MA,... commands that make them, and the splitter that
// pulls those commands out of a command string.
//
// The expected bytes come from Pololu's Maestro user guide (0J40), 5.c, 5.e
// and 5.f: https://www.pololu.com/docs/0J40/5.e

#include "servos/maestro_command.h"
#include <unity.h>

#include <string.h>

using namespace maestro;

void setUp(void) {}
void tearDown(void) {}

static void assertBytes(const Packet &p, const uint8_t *want, uint8_t len) {
    TEST_ASSERT_EQUAL_UINT8(len, p.len);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(want, p.bytes, len);
}

// ---- Packets ----------------------------------------------------------------

// The guide's own example (5.c): device 12, channel 0, target 1500 µs
// (6000 quarter-µs) is 0xAA, 0x0C, 0x04, 0x00, 0x70, 0x2E.
void test_set_target_matches_the_guides_example() {
    const uint8_t want[] = {0xAA, 0x0C, 0x04, 0x00, 0x70, 0x2E};
    assertBytes(setTarget(12, 0, 6000), want, sizeof(want));
}

void test_set_target_zero_turns_the_channel_off() {
    const uint8_t want[] = {0xAA, 0x0C, 0x04, 0x05, 0x00, 0x00};
    assertBytes(setTarget(12, 5, 0), want, sizeof(want));
}

void test_fourteen_bit_values_split_low_seven_bits_first() {
    // 16383 is the largest 14-bit value: both bytes 0x7F.
    const uint8_t want[] = {0xAA, 0x01, 0x04, 0x17, 0x7F, 0x7F};
    assertBytes(setTarget(1, 23, 16383), want, sizeof(want));
    // 128 is bit 7 alone: low byte 0, high byte 1.
    const uint8_t want128[] = {0xAA, 0x0C, 0x07, 0x02, 0x00, 0x01};
    assertBytes(setSpeed(12, 2, 128), want128, sizeof(want128));
}

// A move is Set Speed then Set Target, one buffer, clamped to 14 bits.
void test_move_bytes_are_speed_then_target() {
    uint8_t out[kMaxMove];
    uint8_t n = moveBytes(12, 0, 6000, 10, out);
    const uint8_t want[] = {0xAA, 0x0C, 0x07, 0x00, 0x0A, 0x00, 0xAA, 0x0C, 0x04, 0x00, 0x70, 0x2E};
    TEST_ASSERT_EQUAL(sizeof(want), n);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(want, out, n);
    n = moveBytes(1, 23, 20000, 20000, out);
    TEST_ASSERT_EQUAL(12, n);
    TEST_ASSERT_EQUAL_HEX8(0x7F, out[4]);
    TEST_ASSERT_EQUAL_HEX8(0x7F, out[5]);
    TEST_ASSERT_EQUAL_HEX8(0x7F, out[10]);
    TEST_ASSERT_EQUAL_HEX8(0x7F, out[11]);
}

void test_set_speed_and_acceleration() {
    const uint8_t speed[] = {0xAA, 0x0C, 0x07, 0x03, 0x0A, 0x00};
    assertBytes(setSpeed(12, 3, 10), speed, sizeof(speed));
    // 255 needs the high byte: 0x7F, 0x01.
    const uint8_t accel[] = {0xAA, 0x0C, 0x09, 0x03, 0x7F, 0x01};
    assertBytes(setAcceleration(12, 3, 255), accel, sizeof(accel));
}

void test_go_home_and_stop_script_have_no_data() {
    const uint8_t home[] = {0xAA, 0x0C, 0x22};
    assertBytes(goHome(12), home, sizeof(home));
    const uint8_t stop[] = {0xAA, 0x05, 0x24};
    assertBytes(stopScript(5), stop, sizeof(stop));
}

void test_restart_script_with_and_without_a_parameter() {
    const uint8_t sub[] = {0xAA, 0x0C, 0x27, 0x04};
    assertBytes(restartScript(12, 4), sub, sizeof(sub));
    // 2000 = 0b11111010000: low 0x50, high 0x0F.
    const uint8_t param[] = {0xAA, 0x0C, 0x28, 0x04, 0x50, 0x0F};
    assertBytes(restartScript(12, 4, 2000), param, sizeof(param));
}

void test_every_byte_after_the_start_byte_is_a_data_byte() {
    // The Pololu protocol clears the command byte's top bit, and nothing but
    // 0xAA may have it set, even if a caller passes out-of-range values.
    Packet p = setTarget(200, 200, 0xFFFF);
    for (uint8_t i = 1; i < p.len; i++) TEST_ASSERT_EQUAL_HEX8(0, p.bytes[i] & 0x80);
}

// ---- Commands ---------------------------------------------------------------

static Packet parsed(const char *cmd, uint8_t dev = 12) {
    Packet p;
    TEST_ASSERT_EQUAL_MESSAGE((int)Parse::kOk, (int)parse(cmd, dev, &p), cmd);
    return p;
}

static void assertSame(const Packet &want, const Packet &got) {
    TEST_ASSERT_EQUAL_UINT8(want.len, got.len);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(want.bytes, got.bytes, want.len);
}

void test_each_command_makes_its_packet() {
    assertSame(restartScript(12, 4), parsed("MA,sub,4"));
    assertSame(restartScript(12, 4, 2000), parsed("MA,sub,4,2000"));
    assertSame(stopScript(12), parsed("MA,stopScript"));
    assertSame(goHome(12), parsed("MA,goHome"));
    assertSame(setTarget(12, 0, 6000), parsed("MA,setTarget,0,6000"));
    assertSame(setSpeed(12, 3, 10), parsed("MA,setSpeed,3,10"));
    assertSame(setAcceleration(12, 3, 20), parsed("MA,setAccel,3,20"));
}

void test_the_device_comes_from_the_setting_or_the_command() {
    assertSame(restartScript(7, 1), parsed("MA,sub,1", 7));
    assertSame(restartScript(5, 1), parsed("MA5,sub,1", 7));
    assertSame(restartScript(0, 1), parsed("MA0,sub,1"));
    assertSame(restartScript(127, 1), parsed("MA127,sub,1"));
}

void test_words_are_case_insensitive() {
    assertSame(setTarget(12, 1, 4000), parsed("MA,SETTARGET,1,4000"));
    assertSame(stopScript(12), parsed("MA,stopscript"));
    assertSame(restartScript(12, 2), parsed("MA,Sub,2"));
}

void test_other_commands_are_not_maestro_commands() {
    Packet p;
    const char *others[] = {"", "M", "MA", "MAGIC", "MA5", "ma,sub,4", ":SE01", "DM:ALARM", "MB,sub,4", "XMA,sub,4"};
    for (const char *c : others)
        TEST_ASSERT_EQUAL_MESSAGE((int)Parse::kNotMaestro, (int)parse(c, 12, &p), c);
}

void test_malformed_or_out_of_range_commands_are_bad() {
    Packet p;
    const char *bad[] = {
        "MA,",                   // no word
        "MA,jump",               // unknown word
        "MA128,sub,1",           // device over 127
        "MA,sub",                // no subroutine
        "MA,sub,128",            // subroutine over 127
        "MA,sub,4,16384",        // parameter over 16383
        "MA,sub,4,1,2",          // too many numbers
        "MA,sub,-1",             // no signs
        "MA,sub,4x",             // not a number
        "MA,sub,,4",             // empty field
        "MA,stopScript,1",       // takes nothing
        "MA,goHome,0",
        "MA,setTarget,0",        // missing the target
        "MA,setTarget,24,6000",  // channel over 23
        "MA,setTarget,0,16384",  // target over 16383
        "MA,setSpeed,0,16384",
        "MA,setAccel,0,256",     // acceleration over 255
        "MA,setTarget,0,6000,1", // too many numbers
        "MA,sub,1,2,3,4,5",      // too many fields
        "MA,sub,0000001",        // too many digits
    };
    for (const char *c : bad) TEST_ASSERT_EQUAL_MESSAGE((int)Parse::kBad, (int)parse(c, 12, &p), c);
}

void test_limits_are_accepted() {
    parsed("MA,sub,127,16383");
    parsed("MA,setTarget,23,16383");
    parsed("MA,setAccel,23,255");
    parsed("MA,setSpeed,0,0");
}

// ---- Routing ----------------------------------------------------------------

struct Sink {
    Packet sent[8];
    uint8_t count = 0;
    bool fail = false;
};

static bool sinkSend(void *ctx, const Packet &p) {
    Sink *s = static_cast<Sink *>(ctx);
    if (s->fail) return false;
    s->sent[s->count++] = p;
    return true;
}

void test_route_sends_maestro_pieces_and_keeps_the_rest() {
    Sink sink;
    char rest[64];
    RouteResult r = route(":SE01:MA,sub,4:DM:ALARM", ':', 12, sinkSend, &sink, rest, sizeof(rest));
    TEST_ASSERT_EQUAL_UINT8(1, r.sent);
    TEST_ASSERT_EQUAL_UINT8(0, r.bad);
    TEST_ASSERT_EQUAL_UINT8(1, sink.count);
    assertSame(restartScript(12, 4), sink.sent[0]);
    // The empty leading piece is dropped, as the CAN splitter does.
    TEST_ASSERT_EQUAL_STRING("SE01:DM:ALARM", rest);
}

void test_route_with_only_maestro_pieces_leaves_nothing() {
    Sink sink;
    char rest[64];
    RouteResult r = route("MA,setTarget,0,6000|MA2,goHome", '|', 12, sinkSend, &sink, rest, sizeof(rest));
    TEST_ASSERT_EQUAL_UINT8(2, r.sent);
    TEST_ASSERT_EQUAL_STRING("", rest);
    assertSame(setTarget(12, 0, 6000), sink.sent[0]);
    assertSame(goHome(2), sink.sent[1]);
}

void test_route_without_maestro_pieces_changes_nothing() {
    Sink sink;
    char rest[64];
    RouteResult r = route("@0T1|MAGIC|*ON00", '|', 12, sinkSend, &sink, rest, sizeof(rest));
    TEST_ASSERT_EQUAL_UINT8(0, r.sent);
    TEST_ASSERT_EQUAL_UINT8(0, r.bad);
    TEST_ASSERT_EQUAL_UINT8(0, sink.count);
    TEST_ASSERT_EQUAL_STRING("@0T1|MAGIC|*ON00", rest);
}

// A malformed Maestro piece is dropped, not sent on as text: on the line it
// would reach whatever else is wired there.
void test_route_drops_a_malformed_maestro_piece() {
    Sink sink;
    char rest[64];
    RouteResult r = route("MA,sub,999|@0T1", '|', 12, sinkSend, &sink, rest, sizeof(rest));
    TEST_ASSERT_EQUAL_UINT8(0, r.sent);
    TEST_ASSERT_EQUAL_UINT8(1, r.bad);
    TEST_ASSERT_EQUAL_STRING("@0T1", rest);
}

void test_route_drops_an_overlong_maestro_piece() {
    Sink sink;
    char rest[96];
    RouteResult r = route("MA,setTarget,0,600000000000000000000000000000|@0T1", '|', 12, sinkSend, &sink, rest,
                          sizeof(rest));
    TEST_ASSERT_EQUAL_UINT8(1, r.bad);
    TEST_ASSERT_EQUAL_STRING("@0T1", rest);
    // ...but a long piece that isn't a Maestro command passes through.
    r = route("MAGIC_IS_A_VERY_LONG_COMMAND_NAME_INDEED", '|', 12, sinkSend, &sink, rest, sizeof(rest));
    TEST_ASSERT_EQUAL_UINT8(0, r.bad);
    TEST_ASSERT_EQUAL_STRING("MAGIC_IS_A_VERY_LONG_COMMAND_NAME_INDEED", rest);
}

void test_route_counts_a_failed_send_as_not_sent() {
    Sink sink;
    sink.fail = true;
    char rest[64];
    RouteResult r = route("MA,goHome", ':', 12, sinkSend, &sink, rest, sizeof(rest));
    TEST_ASSERT_EQUAL_UINT8(0, r.sent);
    TEST_ASSERT_EQUAL_UINT8(1, r.bad);
    TEST_ASSERT_EQUAL_STRING("", rest);
}

// With ',' as the delimiter, "MA,sub,4" is split into "MA", "sub" and "4",
// none of which is a Maestro command: they pass through unchanged.
void test_route_with_a_comma_delimiter_finds_no_maestro_commands() {
    Sink sink;
    char rest[64];
    RouteResult r = route("MA,sub,4", ',', 12, sinkSend, &sink, rest, sizeof(rest));
    TEST_ASSERT_EQUAL_UINT8(0, r.sent);
    TEST_ASSERT_EQUAL_UINT8(0, r.bad);
    TEST_ASSERT_EQUAL_STRING("MA,sub,4", rest);
}

int main(int, char **) {
    UNITY_BEGIN();
    RUN_TEST(test_set_target_matches_the_guides_example);
    RUN_TEST(test_set_target_zero_turns_the_channel_off);
    RUN_TEST(test_fourteen_bit_values_split_low_seven_bits_first);
    RUN_TEST(test_move_bytes_are_speed_then_target);
    RUN_TEST(test_set_speed_and_acceleration);
    RUN_TEST(test_go_home_and_stop_script_have_no_data);
    RUN_TEST(test_restart_script_with_and_without_a_parameter);
    RUN_TEST(test_every_byte_after_the_start_byte_is_a_data_byte);
    RUN_TEST(test_each_command_makes_its_packet);
    RUN_TEST(test_the_device_comes_from_the_setting_or_the_command);
    RUN_TEST(test_words_are_case_insensitive);
    RUN_TEST(test_other_commands_are_not_maestro_commands);
    RUN_TEST(test_malformed_or_out_of_range_commands_are_bad);
    RUN_TEST(test_limits_are_accepted);
    RUN_TEST(test_route_sends_maestro_pieces_and_keeps_the_rest);
    RUN_TEST(test_route_with_only_maestro_pieces_leaves_nothing);
    RUN_TEST(test_route_without_maestro_pieces_changes_nothing);
    RUN_TEST(test_route_drops_a_malformed_maestro_piece);
    RUN_TEST(test_route_drops_an_overlong_maestro_piece);
    RUN_TEST(test_route_counts_a_failed_send_as_not_sent);
    RUN_TEST(test_route_with_a_comma_delimiter_finds_no_maestro_commands);
    return UNITY_END();
}
