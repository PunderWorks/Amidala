// test_button_capi.cpp
// Tests for include/button_capi.h: ButtonAction::kCapiCmd, a button or
// gesture that sends a command declared by a CAPI daughter board.

#include "arduino_mock.h"
#include "buttons/button_capi.h"
#include <unity.h>
#include <string.h>

static AmidalaParameters sP;

void setUp(void) { memset(&sP, 0, sizeof(sP)); }
void tearDown(void) {}

static ButtonAction none() {
    ButtonAction b;
    memset(&b, 0, sizeof(b));
    return b;
}

void test_action_type_is_18() { TEST_ASSERT_EQUAL(18, ButtonAction::kCapiCmd); }

void test_valid_board_and_cmd() {
    TEST_ASSERT_TRUE(button_capi::validBoard("ASTRO"));
    TEST_ASSERT_TRUE(button_capi::validBoard("BD-1"));
    TEST_ASSERT_TRUE(button_capi::validBoard("A12345"));  // 6 chars max
    TEST_ASSERT_FALSE(button_capi::validBoard(nullptr));
    TEST_ASSERT_FALSE(button_capi::validBoard(""));
    TEST_ASSERT_FALSE(button_capi::validBoard("TOOLONG"));  // 7 chars
    TEST_ASSERT_FALSE(button_capi::validBoard("A B"));      // space
    TEST_ASSERT_FALSE(button_capi::validBoard("A,B"));      // comma
    TEST_ASSERT_FALSE(button_capi::validBoard("A\"B"));     // quote
    TEST_ASSERT_FALSE(button_capi::validBoard("A\\B"));     // backslash

    TEST_ASSERT_TRUE(button_capi::validCmd("DM:LEIA"));
    TEST_ASSERT_TRUE(button_capi::validCmd("AM,AUDIO,PLAY,hi"));
    char longest[kCapiCmdLen];
    memset(longest, 'x', sizeof(longest) - 1);
    longest[sizeof(longest) - 1] = '\0';
    TEST_ASSERT_TRUE(button_capi::validCmd(longest));

    TEST_ASSERT_FALSE(button_capi::validCmd(nullptr));
    TEST_ASSERT_FALSE(button_capi::validCmd(""));
    TEST_ASSERT_FALSE(button_capi::validCmd("BAD\"CMD"));
    TEST_ASSERT_FALSE(button_capi::validCmd("BAD\\CMD"));
    TEST_ASSERT_FALSE(button_capi::validCmd("TAB\tCMD"));
    char tooLong[kCapiCmdLen + 1];
    memset(tooLong, 'x', sizeof(tooLong) - 1);
    tooLong[sizeof(tooLong) - 1] = '\0';
    TEST_ASSERT_FALSE(button_capi::validCmd(tooLong));
}

void test_parse_valid_board_command_and_commas_and_serialid() {
    ButtonAction b = none();
    TEST_ASSERT_TRUE(button_capi::Parse::kOk == button_capi::parse(sP, b, "0,ASTRO,DM:LEIA"));
    TEST_ASSERT_EQUAL(ButtonAction::kCapiCmd, b.action);
    TEST_ASSERT_EQUAL(0, b.serialid);
    const CapiCmdRef *r = button_capi::ref(sP, b);
    TEST_ASSERT_NOT_NULL(r);
    TEST_ASSERT_EQUAL_STRING("ASTRO", r->board);
    TEST_ASSERT_EQUAL_STRING("DM:LEIA", r->cmd);

    ButtonAction b2 = none();
    TEST_ASSERT_TRUE(button_capi::Parse::kOk == button_capi::parse(sP, b2, "12,BODY,BD:POSE,1,2\r\n"));
    TEST_ASSERT_EQUAL(12, b2.serialid);
    const CapiCmdRef *r2 = button_capi::ref(sP, b2);
    TEST_ASSERT_NOT_NULL(r2);
    TEST_ASSERT_EQUAL_STRING("BODY", r2->board);
    TEST_ASSERT_EQUAL_STRING("BD:POSE,1,2", r2->cmd);
}

void test_parse_refuses_bad_inputs_and_clears_action() {
    std::string longBoard(kCapiBoardLen, 'A');
    std::string badBoard = "0," + longBoard + ",CMD";
    std::string longCmd(kCapiCmdLen, 'C');
    std::string badCmd = "0,ASTRO," + longCmd;
    const char *bad[] = {"", "0", "0,ASTRO", "0,,DM:LEIA", "0,ASTRO,", "0,ASTRO,   ",
                         "0,TOO_LONG,DM:LEIA", "70000,ASTRO,DM:LEIA", "x,ASTRO,DM:LEIA",
                         "0,A B,DM:LEIA", "0,ASTRO,A\"B", badBoard.c_str(), badCmd.c_str()};
    for (const char *text : bad) {
        ButtonAction b = none();
        b.action = ButtonAction::kEstop;
        TEST_ASSERT_TRUE_MESSAGE(button_capi::Parse::kBad == button_capi::parse(sP, b, text), text);
        TEST_ASSERT_EQUAL_MESSAGE(ButtonAction::kNone, b.action, text);
    }
    ButtonAction b = none();
    TEST_ASSERT_TRUE(button_capi::Parse::kBad == button_capi::parse(sP, b, nullptr));
}

void test_identical_pair_shares_slot_and_case_differs() {
    TEST_ASSERT_TRUE(button_capi::Parse::kOk == button_capi::parse(sP, sP.B[0], "0,ASTRO,DM:LEIA"));
    TEST_ASSERT_TRUE(button_capi::Parse::kOk == button_capi::parse(sP, sP.G[0].action, "5,ASTRO,DM:LEIA"));
    TEST_ASSERT_EQUAL(sP.B[0].capi.slot, sP.G[0].action.capi.slot);

    // Case-sensitive command strings get separate slots.
    TEST_ASSERT_TRUE(button_capi::Parse::kOk == button_capi::parse(sP, sP.B[1], "0,ASTRO,dm:leia"));
    TEST_ASSERT_NOT_EQUAL(sP.B[0].capi.slot, sP.B[1].capi.slot);
}

void test_mark_used_across_layers_and_gestures() {
    button_capi::parse(sP, sP.B[1], "0,ASTRO,DM:A");
    button_capi::parse(sP, sP.LB[2], "0,ASTRO,DM:B");
    button_capi::parse(sP, sP.AB[3], "0,BODY,BD:C");
    button_capi::parse(sP, sP.DB[4], "0,PERI,PS:D");
    button_capi::parse(sP, sP.G[5].action, "0,ASTRO,DM:E");
    bool used[kCapiCmdSlots];
    button_capi::markUsed(sP, used);
    int count = 0;
    for (bool u : used) count += u ? 1 : 0;
    TEST_ASSERT_EQUAL(5, count);
    TEST_ASSERT_TRUE(used[sP.DB[4].capi.slot]);
}

void test_full_pool_and_reclamation() {
    char text[48];
    for (unsigned i = 0; i < kCapiCmdSlots; i++) {
        snprintf(text, sizeof(text), "0,ASTRO,CMD%u", i);
        TEST_ASSERT_TRUE(button_capi::Parse::kOk == button_capi::parse(sP, sP.G[i].action, text));
    }
    ButtonAction b = none();
    TEST_ASSERT_TRUE(button_capi::Parse::kFull == button_capi::parse(sP, b, "0,ASTRO,OVERFLOW"));
    TEST_ASSERT_EQUAL(ButtonAction::kNone, b.action);

    // Existing pair reuses its slot even when full.
    TEST_ASSERT_TRUE(button_capi::Parse::kOk == button_capi::parse(sP, b, "0,ASTRO,CMD7"));

    // Freeing a gesture frees its slot for reuse.
    uint8_t freed = sP.G[5].action.capi.slot;
    memset(&sP.G[5].action, 0, sizeof(ButtonAction));
    TEST_ASSERT_TRUE(button_capi::Parse::kOk == button_capi::parse(sP, sP.B[0], "0,PERI,PS:SCAN"));
    TEST_ASSERT_EQUAL(freed, sP.B[0].capi.slot);
    TEST_ASSERT_EQUAL_STRING("PS:SCAN", button_capi::ref(sP, sP.B[0])->cmd);
}

void test_ref_returns_null_for_other_actions_and_empty_slots() {
    ButtonAction b = none();
    b.action = ButtonAction::kEstop;
    TEST_ASSERT_NULL(button_capi::ref(sP, b));
    b.action = ButtonAction::kCapiCmd;
    b.capi.slot = 3;
    TEST_ASSERT_NULL(button_capi::ref(sP, b));
    b.capi.slot = kCapiCmdSlots;
    TEST_ASSERT_NULL(button_capi::ref(sP, b));
}

void test_format_round_trips_and_failures() {
    ButtonAction b = none();
    TEST_ASSERT_TRUE(button_capi::Parse::kOk == button_capi::parse(sP, b, "0,ASTRO,DM:LEIA"));
    char out[button_capi::kFormatLen];
    TEST_ASSERT_TRUE(button_capi::format(sP, b, out, sizeof(out)));
    TEST_ASSERT_EQUAL_STRING("0,ASTRO,DM:LEIA", out);

    TEST_ASSERT_TRUE(button_capi::Parse::kOk == button_capi::parse(sP, b, "9,BODY,BD:POSE,1"));
    TEST_ASSERT_TRUE(button_capi::format(sP, b, out, sizeof(out)));
    TEST_ASSERT_EQUAL_STRING("9,BODY,BD:POSE,1", out);

    TEST_ASSERT_FALSE(button_capi::format(sP, b, out, 8));
    TEST_ASSERT_FALSE(button_capi::format(sP, b, nullptr, sizeof(out)));
    b.action = ButtonAction::kEstop;
    TEST_ASSERT_FALSE(button_capi::format(sP, b, out, sizeof(out)));
}

void test_refusals_and_print_description() {
    TEST_ASSERT_NOT_NULL(strstr(button_capi::refusal(button_capi::Parse::kFull), "64"));
    TEST_ASSERT_TRUE(strlen(button_capi::refusal(button_capi::Parse::kBad)) > 0);
    TEST_ASSERT_EQUAL_STRING("", button_capi::refusal(button_capi::Parse::kOk));

    ButtonAction b = none();
    TEST_ASSERT_TRUE(button_capi::Parse::kOk == button_capi::parse(sP, b, "0,ASTRO,DM:LEIA"));
    StringPrint out;
    b.printDescription(&out);
    TEST_ASSERT_NOT_NULL(strstr(out.buf, "Board Cmd #0"));
}

int main(int, char **) {
    UNITY_BEGIN();
    RUN_TEST(test_action_type_is_18);
    RUN_TEST(test_valid_board_and_cmd);
    RUN_TEST(test_parse_valid_board_command_and_commas_and_serialid);
    RUN_TEST(test_parse_refuses_bad_inputs_and_clears_action);
    RUN_TEST(test_identical_pair_shares_slot_and_case_differs);
    RUN_TEST(test_mark_used_across_layers_and_gestures);
    RUN_TEST(test_full_pool_and_reclamation);
    RUN_TEST(test_ref_returns_null_for_other_actions_and_empty_slots);
    RUN_TEST(test_format_round_trips_and_failures);
    RUN_TEST(test_refusals_and_print_description);
    return UNITY_END();
}
