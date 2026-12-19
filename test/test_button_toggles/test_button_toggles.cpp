#include "arduino_mock.h"
#include <unity.h>

#include "buttons/button_config_parse.h"
#include "buttons/button_seq_toggle.h"
#include "buttons/button_servo_toggle.h"
#include "web/web_api.h"

void setUp() {}
void tearDown() {}

void test_servo_toggle_parse_all_kinds_and_format() {
    AmidalaParameters p;
    memset(&p, 0, sizeof(p));
    ButtonAction b;
    char out[button_servo_toggle::kFormatLen];
    char name[kServoToggleTargetLen];
    uint16_t num = 0;

    TEST_ASSERT_EQUAL(button_servo_toggle::Parse::kOk,
                      button_servo_toggle::parse(p, b, "3,g:Pie Panels"));
    TEST_ASSERT_EQUAL(ButtonAction::kServoToggle, b.action);
    TEST_ASSERT_EQUAL(3, b.serialid);
    TEST_ASSERT_EQUAL_STRING("g:Pie Panels", button_servo_toggle::ref(p, b));
    TEST_ASSERT_EQUAL(button_servo_toggle::TargetKind::kGroup,
                      button_servo_toggle::parseTarget("g:Pie Panels", name, sizeof(name), num));
    TEST_ASSERT_EQUAL_STRING("Pie Panels", name);
    TEST_ASSERT_TRUE(button_servo_toggle::format(p, b, out, sizeof(out)));
    TEST_ASSERT_EQUAL_STRING("3,g:Pie Panels", out);

    TEST_ASSERT_EQUAL(button_servo_toggle::Parse::kOk,
                      button_servo_toggle::parse(p, b, "0,c:ASTRO:8"));
    TEST_ASSERT_EQUAL(button_servo_toggle::TargetKind::kCapi,
                      button_servo_toggle::parseTarget("c:ASTRO:8", name, sizeof(name), num));
    TEST_ASSERT_EQUAL_STRING("ASTRO", name);
    TEST_ASSERT_EQUAL(8, num);

    TEST_ASSERT_EQUAL(button_servo_toggle::Parse::kOk,
                      button_servo_toggle::parse(p, b, "0,a:2"));
    TEST_ASSERT_EQUAL(button_servo_toggle::TargetKind::kAmidala,
                      button_servo_toggle::parseTarget("a:2", name, sizeof(name), num));
    TEST_ASSERT_EQUAL(2, num);

    TEST_ASSERT_EQUAL(button_servo_toggle::Parse::kOk,
                      button_servo_toggle::parse(p, b, "0,m:42"));
    TEST_ASSERT_EQUAL(button_servo_toggle::TargetKind::kManual,
                      button_servo_toggle::parseTarget("m:42", name, sizeof(name), num));
    TEST_ASSERT_EQUAL(42, num);
}

void test_servo_toggle_rejects_bad_targets() {
    AmidalaParameters p;
    memset(&p, 0, sizeof(p));
    ButtonAction b;
    TEST_ASSERT_EQUAL(button_servo_toggle::Parse::kBad, button_servo_toggle::parse(p, b, "bad"));
    TEST_ASSERT_EQUAL(button_servo_toggle::Parse::kBad, button_servo_toggle::parse(p, b, "0,"));
    TEST_ASSERT_EQUAL(button_servo_toggle::Parse::kBad, button_servo_toggle::parse(p, b, "0,x:1"));
    TEST_ASSERT_EQUAL(button_servo_toggle::Parse::kBad, button_servo_toggle::parse(p, b, "0,g:"));
    TEST_ASSERT_EQUAL(button_servo_toggle::Parse::kBad, button_servo_toggle::parse(p, b, "0,g:A|B"));
    TEST_ASSERT_EQUAL(button_servo_toggle::Parse::kBad, button_servo_toggle::parse(p, b, "0,g:12345678901234567890123456789"));
    TEST_ASSERT_EQUAL(button_servo_toggle::Parse::kBad, button_servo_toggle::parse(p, b, "0,c:ASTRO"));
    TEST_ASSERT_EQUAL(button_servo_toggle::Parse::kBad, button_servo_toggle::parse(p, b, "0,c:ASTRO:255"));
    TEST_ASSERT_EQUAL(button_servo_toggle::Parse::kBad, button_servo_toggle::parse(p, b, "0,a:255"));
    TEST_ASSERT_EQUAL(button_servo_toggle::Parse::kBad, button_servo_toggle::parse(p, b, "0,m:0"));
    TEST_ASSERT_EQUAL(button_servo_toggle::Parse::kBad, button_servo_toggle::parse(p, b, "0,m:65536"));
    TEST_ASSERT_EQUAL(ButtonAction::kNone, b.action);
    TEST_ASSERT_TRUE(strlen(button_servo_toggle::refusal(button_servo_toggle::Parse::kBad)) > 0);
    TEST_ASSERT_TRUE(strlen(button_servo_toggle::refusal(button_servo_toggle::Parse::kFull)) > 0);
    TEST_ASSERT_EQUAL_STRING("", button_servo_toggle::refusal(button_servo_toggle::Parse::kOk));
}

void test_servo_toggle_pool_dedup_reclaim_and_full() {
    AmidalaParameters p;
    memset(&p, 0, sizeof(p));
    ButtonAction b1, b2;
    TEST_ASSERT_EQUAL(button_servo_toggle::Parse::kOk, button_servo_toggle::parse(p, b1, "0,g:Pie Panels"));
    TEST_ASSERT_EQUAL(button_servo_toggle::Parse::kOk, button_servo_toggle::parse(p, b2, "0,g:pie panels"));
    TEST_ASSERT_EQUAL(b1.servotoggle.slot, b2.servotoggle.slot);

    for (uint8_t i = 0; i < kServoToggleSlots; i++) {
        char args[32];
        snprintf(args, sizeof(args), "0,g:G%u", (unsigned)i);
        ButtonAction &dst = i < MAX_BUTTONS ? p.B[i] : p.LB[i - MAX_BUTTONS];
        TEST_ASSERT_EQUAL(button_servo_toggle::Parse::kOk, button_servo_toggle::parse(p, dst, args));
    }
    ButtonAction extra;
    TEST_ASSERT_EQUAL(button_servo_toggle::Parse::kFull,
                      button_servo_toggle::parse(p, extra, "0,g:Overflow"));
    // Free slot 5 and confirm reuse.
    memset(&p.B[5], 0, sizeof(p.B[5]));
    TEST_ASSERT_EQUAL(button_servo_toggle::Parse::kOk,
                      button_servo_toggle::parse(p, extra, "0,g:Reclaimed"));
    TEST_ASSERT_EQUAL(5, extra.servotoggle.slot);
}

void test_seq_toggle_parse_format_and_pool() {
    AmidalaParameters p;
    memset(&p, 0, sizeof(p));
    ButtonAction b1, b2;
    char out[button_seq_toggle::kFormatLen];

    TEST_ASSERT_EQUAL(button_seq_toggle::Parse::kOk,
                      button_seq_toggle::parse(p, b1, "7,Panels Open | Panels Close"));
    TEST_ASSERT_EQUAL(ButtonAction::kSeqToggle, b1.action);
    TEST_ASSERT_EQUAL(7, b1.serialid);
    const SeqToggleRef *r = button_seq_toggle::ref(p, b1);
    TEST_ASSERT_NOT_NULL(r);
    TEST_ASSERT_EQUAL_STRING("Panels Open", r->openName);
    TEST_ASSERT_EQUAL_STRING("Panels Close", r->closeName);
    TEST_ASSERT_TRUE(button_seq_toggle::format(p, b1, out, sizeof(out)));
    TEST_ASSERT_EQUAL_STRING("7,Panels Open|Panels Close", out);

    // Case-insensitive dedup.
    TEST_ASSERT_EQUAL(button_seq_toggle::Parse::kOk,
                      button_seq_toggle::parse(p, b2, "0,panels open|panels close"));
    TEST_ASSERT_EQUAL(b1.seqtoggle.slot, b2.seqtoggle.slot);

    // Invalid inputs.
    ButtonAction bad;
    TEST_ASSERT_EQUAL(button_seq_toggle::Parse::kBad, button_seq_toggle::parse(p, bad, "0,OnlyOne"));
    TEST_ASSERT_EQUAL(button_seq_toggle::Parse::kBad, button_seq_toggle::parse(p, bad, "0,|Close"));
    TEST_ASSERT_EQUAL(button_seq_toggle::Parse::kBad, button_seq_toggle::parse(p, bad, "0,Open|"));
    TEST_ASSERT_EQUAL(button_seq_toggle::Parse::kBad, button_seq_toggle::parse(p, bad, "0,A|B|C"));
    TEST_ASSERT_TRUE(strlen(button_seq_toggle::refusal(button_seq_toggle::Parse::kBad)) > 0);
    TEST_ASSERT_TRUE(strlen(button_seq_toggle::refusal(button_seq_toggle::Parse::kFull)) > 0);
    TEST_ASSERT_EQUAL_STRING("", button_seq_toggle::refusal(button_seq_toggle::Parse::kOk));

    // Fill all slots and verify kFull.
    for (uint8_t i = 0; i < kSeqToggleSlots; i++) {
        char args[48];
        snprintf(args, sizeof(args), "0,O%u|C%u", (unsigned)i, (unsigned)i);
        ButtonAction &dst = i < MAX_BUTTONS ? p.B[i] : p.LB[i - MAX_BUTTONS];
        TEST_ASSERT_EQUAL(button_seq_toggle::Parse::kOk, button_seq_toggle::parse(p, dst, args));
    }
    TEST_ASSERT_EQUAL(button_seq_toggle::Parse::kFull,
                      button_seq_toggle::parse(p, bad, "0,ExtraO|ExtraC"));
}

void test_toggle_state_tracker() {
    button_servo_toggle::ToggleStateTracker<4> tracker;
    TEST_ASSERT_FALSE(tracker.isOpen(0));
    TEST_ASSERT_TRUE(tracker.nextIsOpen(0));
    TEST_ASSERT_TRUE(tracker.isOpen(0));
    TEST_ASSERT_FALSE(tracker.nextIsOpen(0));
    TEST_ASSERT_FALSE(tracker.isOpen(0));
    tracker.set(2, true);
    TEST_ASSERT_TRUE(tracker.isOpen(2));
    tracker.reset();
    TEST_ASSERT_FALSE(tracker.isOpen(2));
    // Out-of-range slot is safe.
    TEST_ASSERT_TRUE(tracker.nextIsOpen(9));
    TEST_ASSERT_FALSE(tracker.isOpen(9));
}

void test_config_parse_and_web_api_json() {
    AmidalaParameters p;
    memset(&p, 0, sizeof(p));
    uint16_t args1[] = {21, 0};
    ButtonAction b1;
    button_config::parseActionFields(p, &b1, args1, 2, "0,g:Utility Arms");
    TEST_ASSERT_EQUAL(ButtonAction::kServoToggle, b1.action);
    String j1 = buttonActionJson(b1, &p);
    TEST_ASSERT_EQUAL_STRING("{\"t\":21,\"x\":0,\"tg\":\"g:Utility Arms\"}", j1.c_str());

    uint16_t args2[] = {22, 0};
    ButtonAction b2;
    button_config::parseActionFields(p, &b2, args2, 2, "0,Arms Open|Arms Close");
    TEST_ASSERT_EQUAL(ButtonAction::kSeqToggle, b2.action);
    String j2 = buttonActionJson(b2, &p);
    TEST_ASSERT_EQUAL_STRING("{\"t\":22,\"x\":0,\"o\":\"Arms Open\",\"cl\":\"Arms Close\"}", j2.c_str());
}

int main(int argc, char **argv) {
    (void)argc; (void)argv;
    UNITY_BEGIN();
    RUN_TEST(test_servo_toggle_parse_all_kinds_and_format);
    RUN_TEST(test_servo_toggle_rejects_bad_targets);
    RUN_TEST(test_servo_toggle_pool_dedup_reclaim_and_full);
    RUN_TEST(test_seq_toggle_parse_format_and_pool);
    RUN_TEST(test_toggle_state_tracker);
    RUN_TEST(test_config_parse_and_web_api_json);
    return UNITY_END();
}
