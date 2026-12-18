// test_button_sequence.cpp
// Tests for include/button_sequence.h (ButtonAction::kRunSequence) and
// include/button_config_parse.h (including legacy kServo=2 / kDigitalOut=3
// config lines loading cleanly as kNone).

#include <string.h>
#include <string>
#include <unity.h>

#include "arduino_mock.h"
#include "buttons/button_config_parse.h"
#include "buttons/button_sequence.h"

static AmidalaParameters sP;

void setUp(void) { memset(&sP, 0, sizeof(sP)); }
void tearDown(void) {}

static ButtonAction none() {
  ButtonAction b;
  memset(&b, 0, sizeof(b));
  return b;
}

void test_action_type_is_19() { TEST_ASSERT_EQUAL(19, ButtonAction::kRunSequence); }

void test_valid_names() {
  TEST_ASSERT_TRUE(button_sequence::validName("Scream & Panels"));
  TEST_ASSERT_TRUE(button_sequence::validName("A"));
  char longest[kSeqRefLen];
  memset(longest, 'x', sizeof(longest) - 1);
  longest[sizeof(longest) - 1] = '\0';
  TEST_ASSERT_TRUE(button_sequence::validName(longest));

  TEST_ASSERT_FALSE(button_sequence::validName(nullptr));
  TEST_ASSERT_FALSE(button_sequence::validName(""));
  TEST_ASSERT_FALSE(button_sequence::validName("Bad\"Name"));
  TEST_ASSERT_FALSE(button_sequence::validName("Bad\\Name"));
  TEST_ASSERT_FALSE(button_sequence::validName("Bad|Pipe"));
  TEST_ASSERT_FALSE(button_sequence::validName("Tab\tName"));
  char tooLong[kSeqRefLen + 1];
  memset(tooLong, 'x', sizeof(tooLong) - 1);
  tooLong[sizeof(tooLong) - 1] = '\0';
  TEST_ASSERT_FALSE(button_sequence::validName(tooLong));
}

void test_parse_format_and_case_insensitive_slot_sharing() {
  TEST_ASSERT_TRUE(button_sequence::Parse::kOk == button_sequence::parse(sP, sP.B[0], "0,Scream & Panels"));
  TEST_ASSERT_EQUAL(ButtonAction::kRunSequence, sP.B[0].action);
  TEST_ASSERT_EQUAL(0, sP.B[0].serialid);
  TEST_ASSERT_EQUAL_STRING("Scream & Panels", button_sequence::ref(sP, sP.B[0]));

  TEST_ASSERT_TRUE(button_sequence::Parse::kOk == button_sequence::parse(sP, sP.G[0].action, "5,scream & panels\r\n"));
  TEST_ASSERT_EQUAL(5, sP.G[0].action.serialid);
  TEST_ASSERT_EQUAL(sP.B[0].seq.slot, sP.G[0].action.seq.slot);
  TEST_ASSERT_EQUAL_STRING("scream & panels", button_sequence::ref(sP, sP.B[0]));

  char out[button_sequence::kFormatLen];
  TEST_ASSERT_TRUE(button_sequence::format(sP, sP.G[0].action, out, sizeof(out)));
  TEST_ASSERT_EQUAL_STRING("5,scream & panels", out);

  TEST_ASSERT_FALSE(button_sequence::format(sP, sP.G[0].action, out, 4));
  TEST_ASSERT_FALSE(button_sequence::format(sP, sP.G[0].action, nullptr, sizeof(out)));
}

void test_parse_refuses_bad_and_full_pool_reclaims() {
  ButtonAction b = none();
  b.action = ButtonAction::kEstop;
  TEST_ASSERT_TRUE(button_sequence::Parse::kBad == button_sequence::parse(sP, b, ""));
  TEST_ASSERT_EQUAL(ButtonAction::kNone, b.action);
  TEST_ASSERT_TRUE(button_sequence::Parse::kBad == button_sequence::parse(sP, b, "0,"));
  TEST_ASSERT_TRUE(button_sequence::Parse::kBad == button_sequence::parse(sP, b, nullptr));

  char text[48];
  for (unsigned i = 0; i < kSeqRefSlots; i++) {
    snprintf(text, sizeof(text), "0,Seq%u", i);
    TEST_ASSERT_TRUE(button_sequence::Parse::kOk == button_sequence::parse(sP, sP.G[i].action, text));
  }
  TEST_ASSERT_TRUE(button_sequence::Parse::kFull == button_sequence::parse(sP, b, "0,Overflow"));
  TEST_ASSERT_NOT_EQUAL('\0', button_sequence::refusal(button_sequence::Parse::kFull)[0]);
  TEST_ASSERT_NOT_EQUAL('\0', button_sequence::refusal(button_sequence::Parse::kBad)[0]);
  TEST_ASSERT_EQUAL_STRING("", button_sequence::refusal(button_sequence::Parse::kOk));

  // Free slot 3 and verify reuse.
  uint8_t freed = sP.G[3].action.seq.slot;
  memset(&sP.G[3].action, 0, sizeof(ButtonAction));
  TEST_ASSERT_TRUE(button_sequence::Parse::kOk == button_sequence::parse(sP, sP.LB[0], "0,Recycled"));
  TEST_ASSERT_EQUAL(freed, sP.LB[0].seq.slot);
}

void test_legacy_kservo_and_kdout_config_lines_load_as_none() {
  // Legacy button lines: type 2 (kServo) and type 3 (kDigitalOut)
  TEST_ASSERT_TRUE(button_config::parseButtonLine("1,2,4,90", sP, sP.B));
  TEST_ASSERT_EQUAL(ButtonAction::kNone, sP.B[0].action);

  TEST_ASSERT_TRUE(button_config::parseButtonLine("2,3,2,1", sP, sP.B));
  TEST_ASSERT_EQUAL(ButtonAction::kNone, sP.B[1].action);

  // Legacy gesture lines: type 2 and type 3
  TEST_ASSERT_TRUE(button_config::parseGestureLine("3,2,1,90", sP));
  TEST_ASSERT_EQUAL(1, sP.gcount);
  TEST_ASSERT_EQUAL(ButtonAction::kNone, sP.G[0].action.action);

  TEST_ASSERT_TRUE(button_config::parseGestureLine("12,3,1,0", sP));
  TEST_ASSERT_EQUAL(2, sP.gcount);
  TEST_ASSERT_EQUAL(ButtonAction::kNone, sP.G[1].action.action);

  // New kRunSequence (19) on button and gesture
  TEST_ASSERT_TRUE(button_config::parseButtonLine("3,19,0,Cantina, Finale", sP, sP.B));
  TEST_ASSERT_EQUAL(ButtonAction::kRunSequence, sP.B[2].action);
  TEST_ASSERT_EQUAL_STRING("Cantina, Finale", button_sequence::ref(sP, sP.B[2]));

  TEST_ASSERT_TRUE(button_config::parseGestureLine("258,19,7,Scream", sP));
  TEST_ASSERT_EQUAL(3, sP.gcount);
  TEST_ASSERT_EQUAL(ButtonAction::kRunSequence, sP.G[2].action.action);
  TEST_ASSERT_EQUAL(7, sP.G[2].action.serialid);
  TEST_ASSERT_EQUAL_STRING("Scream", button_sequence::ref(sP, sP.G[2].action));

  // New kMuteToggle (20) on button
  TEST_ASSERT_TRUE(button_config::parseButtonLine("4,20", sP, sP.B));
  TEST_ASSERT_EQUAL(ButtonAction::kMuteToggle, sP.B[3].action);
}

int main(int argc, char **argv) {
  (void)argc; (void)argv;
  UNITY_BEGIN();
  RUN_TEST(test_action_type_is_19);
  RUN_TEST(test_valid_names);
  RUN_TEST(test_parse_format_and_case_insensitive_slot_sharing);
  RUN_TEST(test_parse_refuses_bad_and_full_pool_reclaims);
  RUN_TEST(test_legacy_kservo_and_kdout_config_lines_load_as_none);
  return UNITY_END();
}
