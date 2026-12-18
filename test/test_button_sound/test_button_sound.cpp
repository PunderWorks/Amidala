// test_button_sound.cpp
// Tests for include/button_sound.h: ButtonAction::kPlaySound, a button or
// gesture that plays a sound library sound or folder, or an HCR WAV.

#include "arduino_mock.h"
#include "buttons/button_sound.h"
#include <unity.h>
#include <string.h>

// Big (serial strings), so one shared copy, cleared before each test.
static AmidalaParameters sP;

void setUp(void) { memset(&sP, 0, sizeof(sP)); }
void tearDown(void) {}

static ButtonAction none() {
    ButtonAction b;
    memset(&b, 0, sizeof(b));
    return b;
}

// ---- code: source and number ------------------------------------------------

void test_set_keeps_source_and_number_apart() {
    ButtonAction b = none();
    button_sound::set(b, ButtonAction::kPlayHcrB, 9999);
    TEST_ASSERT_EQUAL(ButtonAction::kPlaySound, b.action);
    TEST_ASSERT_EQUAL(ButtonAction::kPlayHcrB, button_sound::source(b));
    TEST_ASSERT_EQUAL(9999, button_sound::number(b));
    button_sound::set(b, ButtonAction::kPlayNative, 63);
    TEST_ASSERT_EQUAL(ButtonAction::kPlayNative, button_sound::source(b));
    TEST_ASSERT_EQUAL(63, button_sound::number(b));
}

void test_action_type_is_17() { TEST_ASSERT_EQUAL(17, ButtonAction::kPlaySound); }

// ---- validRef ----------------------------------------------------------------

void test_valid_refs() {
    TEST_ASSERT_TRUE(button_sound::validRef("beep"));
    TEST_ASSERT_TRUE(button_sound::validRef("happy/chirp"));
    TEST_ASSERT_TRUE(button_sound::validRef("happy"));
    TEST_ASSERT_TRUE(button_sound::validRef("hi, there; [2]"));
    TEST_ASSERT_TRUE(button_sound::validRef("caf\xc3\xa9"));  // UTF-8
    char longest[kSoundRefLen];
    memset(longest, 'a', sizeof(longest) - 1);
    longest[sizeof(longest) - 1] = '\0';
    TEST_ASSERT_TRUE(button_sound::validRef(longest));
}

void test_invalid_refs() {
    TEST_ASSERT_FALSE(button_sound::validRef(nullptr));
    TEST_ASSERT_FALSE(button_sound::validRef(""));
    TEST_ASSERT_FALSE(button_sound::validRef("/beep"));
    TEST_ASSERT_FALSE(button_sound::validRef("happy/"));
    TEST_ASSERT_FALSE(button_sound::validRef("a/b/c"));
    TEST_ASSERT_FALSE(button_sound::validRef("say \"hi\""));
    TEST_ASSERT_FALSE(button_sound::validRef("back\\slash"));
    TEST_ASSERT_FALSE(button_sound::validRef("tab\there"));
    char tooLong[kSoundRefLen + 1];
    memset(tooLong, 'a', sizeof(tooLong) - 1);
    tooLong[sizeof(tooLong) - 1] = '\0';
    TEST_ASSERT_FALSE(button_sound::validRef(tooLong));
}

// ---- parse ------------------------------------------------------------------

void test_parse_native_sound_takes_a_slot() {
    ButtonAction b = none();
    TEST_ASSERT_TRUE(button_sound::Parse::kOk == button_sound::parse(sP, b, "0,0,happy/chirp"));
    TEST_ASSERT_EQUAL(ButtonAction::kPlaySound, b.action);
    TEST_ASSERT_EQUAL(ButtonAction::kPlayNative, button_sound::source(b));
    TEST_ASSERT_EQUAL_STRING("happy/chirp", button_sound::ref(sP, b));
    TEST_ASSERT_EQUAL(0, b.serialid);
}

void test_parse_native_keeps_serialid_and_commas_in_the_name() {
    ButtonAction b = none();
    TEST_ASSERT_TRUE(button_sound::Parse::kOk == button_sound::parse(sP, b, "0,12,hi, there\r\n"));
    TEST_ASSERT_EQUAL(12, b.serialid);
    TEST_ASSERT_EQUAL_STRING("hi, there", button_sound::ref(sP, b));
}

void test_parse_hcr_wav() {
    ButtonAction b = none();
    TEST_ASSERT_TRUE(button_sound::Parse::kOk == button_sound::parse(sP, b, "1,42"));
    TEST_ASSERT_EQUAL(ButtonAction::kPlayHcrA, button_sound::source(b));
    TEST_ASSERT_EQUAL(42, button_sound::number(b));
    TEST_ASSERT_EQUAL(0, b.serialid);
    TEST_ASSERT_NULL(button_sound::ref(sP, b));
    TEST_ASSERT_TRUE(button_sound::Parse::kOk == button_sound::parse(sP, b, "2,9999,7\r"));
    TEST_ASSERT_EQUAL(ButtonAction::kPlayHcrB, button_sound::source(b));
    TEST_ASSERT_EQUAL(9999, button_sound::number(b));
    TEST_ASSERT_EQUAL(7, b.serialid);
}

void test_parse_refuses_bad_text_and_leaves_nothing() {
    const char *bad[] = {"", "0", "0,beep", "0,0,", "0,0,/x", "0,0,a/b/c", "3,1", "x,1", "1,",
                         "1,10000", "1,5,x", "1,5,", "1,abc", "0,70000,beep"};
    for (const char *text : bad) {
        ButtonAction b = none();
        b.action = ButtonAction::kEstop;
        TEST_ASSERT_TRUE_MESSAGE(button_sound::Parse::kBad == button_sound::parse(sP, b, text), text);
        TEST_ASSERT_EQUAL_MESSAGE(ButtonAction::kNone, b.action, text);
    }
    ButtonAction b = none();
    TEST_ASSERT_TRUE(button_sound::Parse::kBad == button_sound::parse(sP, b, nullptr));
}

// ---- slots ------------------------------------------------------------------

void test_same_name_shares_a_slot_and_keeps_the_newest_spelling() {
    TEST_ASSERT_TRUE(button_sound::Parse::kOk == button_sound::parse(sP, sP.B[0], "0,0,Happy"));
    TEST_ASSERT_TRUE(button_sound::Parse::kOk == button_sound::parse(sP, sP.G[0].action, "0,0,happy"));
    TEST_ASSERT_EQUAL(button_sound::number(sP.B[0]), button_sound::number(sP.G[0].action));
    TEST_ASSERT_EQUAL_STRING("happy", button_sound::ref(sP, sP.B[0]));
}

void test_every_layer_and_gestures_hold_their_slots() {
    button_sound::parse(sP, sP.B[1], "0,0,a");
    button_sound::parse(sP, sP.LB[2], "0,0,b");
    button_sound::parse(sP, sP.AB[3], "0,0,c");
    button_sound::parse(sP, sP.DB[4], "0,0,d");
    button_sound::parse(sP, sP.G[5].action, "0,0,e");
    button_sound::parse(sP, sP.G[6].action, "1,3");  // an HCR WAV holds no slot
    bool used[kSoundRefSlots];
    button_sound::markUsed(sP, used);
    int count = 0;
    for (bool u : used) count += u ? 1 : 0;
    TEST_ASSERT_EQUAL(5, count);
    TEST_ASSERT_TRUE(used[button_sound::number(sP.DB[4])]);
}

void test_full_pool_is_refused_until_an_action_lets_go() {
    char text[32];
    for (unsigned i = 0; i < kSoundRefSlots; i++) {
        snprintf(text, sizeof(text), "0,0,sound%u", i);
        TEST_ASSERT_TRUE(button_sound::Parse::kOk == button_sound::parse(sP, sP.G[i].action, text));
    }
    ButtonAction b = none();
    TEST_ASSERT_TRUE(button_sound::Parse::kFull == button_sound::parse(sP, b, "0,0,one more"));
    TEST_ASSERT_EQUAL(ButtonAction::kNone, b.action);
    // A name already in a slot still fits.
    TEST_ASSERT_TRUE(button_sound::Parse::kOk == button_sound::parse(sP, b, "0,0,sound7"));
    // Once a gesture plays something else, its slot is free again.
    uint16_t freed = button_sound::number(sP.G[5].action);
    memset(&sP.G[5].action, 0, sizeof(ButtonAction));
    TEST_ASSERT_TRUE(button_sound::Parse::kOk == button_sound::parse(sP, sP.B[0], "0,0,one more"));
    TEST_ASSERT_EQUAL(freed, button_sound::number(sP.B[0]));
    TEST_ASSERT_EQUAL_STRING("one more", button_sound::ref(sP, sP.B[0]));
}

void test_ref_is_null_for_other_actions_and_empty_slots() {
    ButtonAction b = none();
    b.action = ButtonAction::kEstop;
    TEST_ASSERT_NULL(button_sound::ref(sP, b));
    button_sound::set(b, ButtonAction::kPlayNative, 3);  // nothing stored there
    TEST_ASSERT_NULL(button_sound::ref(sP, b));
    button_sound::set(b, ButtonAction::kPlayNative, kSoundRefSlots);  // out of range
    TEST_ASSERT_NULL(button_sound::ref(sP, b));
}

// ---- format -----------------------------------------------------------------

static void roundTrip(const char *text, const char *expected) {
    ButtonAction b = none();
    TEST_ASSERT_TRUE_MESSAGE(button_sound::Parse::kOk == button_sound::parse(sP, b, text), text);
    char out[button_sound::kFormatLen];
    TEST_ASSERT_TRUE(button_sound::format(sP, b, out, sizeof(out)));
    TEST_ASSERT_EQUAL_STRING(expected, out);
}

void test_format_round_trips() {
    roundTrip("0,0,happy/chirp", "0,0,happy/chirp");
    roundTrip("0,9,a, b", "0,9,a, b");
    roundTrip("1,42", "1,42");
    roundTrip("2,7,3", "2,7,3");
    roundTrip("2,7,0", "2,7");
}

void test_format_refuses_what_it_cant_write() {
    char out[button_sound::kFormatLen];
    ButtonAction b = none();
    b.action = ButtonAction::kEstop;
    TEST_ASSERT_FALSE(button_sound::format(sP, b, out, sizeof(out)));
    button_sound::set(b, ButtonAction::kPlayNative, 4);  // empty slot
    TEST_ASSERT_FALSE(button_sound::format(sP, b, out, sizeof(out)));
    button_sound::parse(sP, b, "0,0,a long enough name");
    TEST_ASSERT_FALSE(button_sound::format(sP, b, out, 8));  // too small
    TEST_ASSERT_FALSE(button_sound::format(sP, b, nullptr, 8));
}

// ---- whyNot / refusal -------------------------------------------------------

void test_why_not_matches_source_to_audio_board() {
    TEST_ASSERT_NULL(button_sound::whyNot(ButtonAction::kPlayNative, AUDIO_HW_NATIVE));
    TEST_ASSERT_NULL(button_sound::whyNot(ButtonAction::kPlayHcrA, AUDIO_HW_HCR));
    TEST_ASSERT_NULL(button_sound::whyNot(ButtonAction::kPlayHcrB, AUDIO_HW_HCR));
    TEST_ASSERT_NOT_NULL(button_sound::whyNot(ButtonAction::kPlayNative, AUDIO_HW_HCR));
    TEST_ASSERT_NOT_NULL(button_sound::whyNot(ButtonAction::kPlayHcrA, AUDIO_HW_NATIVE));
    TEST_ASSERT_NOT_NULL(button_sound::whyNot(ButtonAction::kPlayNative, AUDIO_HW_NONE));
    TEST_ASSERT_NOT_NULL(button_sound::whyNot(ButtonAction::kPlayHcrB, AUDIO_HW_NONE));
}

void test_refusals_say_something() {
    TEST_ASSERT_NOT_NULL(strstr(button_sound::refusal(button_sound::Parse::kFull), "64"));
    TEST_ASSERT_TRUE(strlen(button_sound::refusal(button_sound::Parse::kBad)) > 0);
    TEST_ASSERT_EQUAL_STRING("", button_sound::refusal(button_sound::Parse::kOk));
}

// ---- printDescription -------------------------------------------------------

void test_print_description() {
    ButtonAction b = none();
    button_sound::set(b, ButtonAction::kPlayHcrB, 12);
    StringPrint out;
    b.printDescription(&out);
    TEST_ASSERT_NOT_NULL(strstr(out.buf, "Play HCR WAV #12 on B"));
    button_sound::set(b, ButtonAction::kPlayHcrA, 3);
    StringPrint outA;
    b.printDescription(&outA);
    TEST_ASSERT_NOT_NULL(strstr(outA.buf, "on A"));
    button_sound::set(b, ButtonAction::kPlayNative, 5);
    StringPrint outN;
    b.printDescription(&outN);
    TEST_ASSERT_NOT_NULL(strstr(outN.buf, "Play Sound (slot 5)"));
}

int main(int, char **) {
    UNITY_BEGIN();
    RUN_TEST(test_set_keeps_source_and_number_apart);
    RUN_TEST(test_action_type_is_17);
    RUN_TEST(test_valid_refs);
    RUN_TEST(test_invalid_refs);
    RUN_TEST(test_parse_native_sound_takes_a_slot);
    RUN_TEST(test_parse_native_keeps_serialid_and_commas_in_the_name);
    RUN_TEST(test_parse_hcr_wav);
    RUN_TEST(test_parse_refuses_bad_text_and_leaves_nothing);
    RUN_TEST(test_same_name_shares_a_slot_and_keeps_the_newest_spelling);
    RUN_TEST(test_every_layer_and_gestures_hold_their_slots);
    RUN_TEST(test_full_pool_is_refused_until_an_action_lets_go);
    RUN_TEST(test_ref_is_null_for_other_actions_and_empty_slots);
    RUN_TEST(test_format_round_trips);
    RUN_TEST(test_format_refuses_what_it_cant_write);
    RUN_TEST(test_why_not_matches_source_to_audio_board);
    RUN_TEST(test_refusals_say_something);
    RUN_TEST(test_print_description);
    return UNITY_END();
}
