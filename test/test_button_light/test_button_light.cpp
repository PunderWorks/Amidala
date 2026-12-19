#include "arduino_mock.h"
#include <unity.h>

#include "buttons/button_light.h"

void test_parse_valid_light_specs() {
  button_light::Spec sp;

  TEST_ASSERT_TRUE(button_light::parseSpec("PERI:0:toggle", sp));
  TEST_ASSERT_EQUAL_STRING("PERI", sp.board);
  TEST_ASSERT_EQUAL_UINT8(0, sp.index);
  TEST_ASSERT_EQUAL_INT((int)button_light::Op::kToggle, (int)sp.op);

  TEST_ASSERT_TRUE(button_light::parseSpec("PERI:*:power:0", sp));
  TEST_ASSERT_EQUAL_UINT8(255, sp.index);
  TEST_ASSERT_EQUAL_INT((int)button_light::Op::kPower, (int)sp.op);
  TEST_ASSERT_EQUAL_UINT8(0, sp.value);

  TEST_ASSERT_TRUE(button_light::parseSpec("PERI:1:bright:75", sp));
  TEST_ASSERT_EQUAL_INT((int)button_light::Op::kBright, (int)sp.op);
  TEST_ASSERT_EQUAL_UINT8(75, sp.value);

  TEST_ASSERT_TRUE(button_light::parseSpec("PERI:0:color:0a84ff", sp));
  TEST_ASSERT_EQUAL_INT((int)button_light::Op::kColor, (int)sp.op);
  TEST_ASSERT_EQUAL_UINT32(0x0A84FFu, sp.color);

  TEST_ASSERT_TRUE(button_light::parseSpec("PERI:0:mode:R", sp));
  TEST_ASSERT_EQUAL_INT((int)button_light::Op::kMode, (int)sp.op);
  TEST_ASSERT_TRUE(sp.randomMode);

  TEST_ASSERT_TRUE(button_light::parseSpec("PERI:0:mode:3", sp));
  TEST_ASSERT_FALSE(sp.randomMode);
  TEST_ASSERT_EQUAL_UINT8(3, sp.value);
}

void test_reject_invalid_light_specs() {
  TEST_ASSERT_FALSE(button_light::validSpec(""));
  TEST_ASSERT_FALSE(button_light::validSpec("PERI:0"));
  TEST_ASSERT_FALSE(button_light::validSpec("PERI:0:bogus"));
  TEST_ASSERT_FALSE(button_light::validSpec("PERI:*:mode:R"));
  TEST_ASSERT_FALSE(button_light::validSpec("PERI:0:power:2"));
  TEST_ASSERT_FALSE(button_light::validSpec("PERI:0:bright:101"));
  TEST_ASSERT_FALSE(button_light::validSpec("PERI:0:color:ZZZZZZ"));
  TEST_ASSERT_FALSE(button_light::validSpec("PERI:0:toggle:1"));
  TEST_ASSERT_FALSE(button_light::validSpec("PERI:255:power:1"));
}

void test_pool_parse_dedup_and_format() {
  AmidalaParameters p;
  memset(&p, 0, sizeof(p));
  ButtonAction b1, b2;

  TEST_ASSERT_EQUAL_INT((int)button_light::Parse::kOk,
                        (int)button_light::parse(p, b1, "0,PERI:0:color:FF2D2D"));
  TEST_ASSERT_EQUAL_INT((int)button_light::Parse::kOk,
                        (int)button_light::parse(p, b2, "5,PERI:0:color:FF2D2D"));
  TEST_ASSERT_EQUAL_UINT8(ButtonAction::kLightCmd, b1.action);
  TEST_ASSERT_EQUAL_UINT8(b1.lightcmd.slot, b2.lightcmd.slot);
  TEST_ASSERT_EQUAL_UINT16(5, b2.serialid);

  char buf[button_light::kFormatLen];
  TEST_ASSERT_TRUE(button_light::format(p, b2, buf, sizeof(buf)));
  TEST_ASSERT_EQUAL_STRING("5,PERI:0:color:FF2D2D", buf);
}

int main() {
  UNITY_BEGIN();
  RUN_TEST(test_parse_valid_light_specs);
  RUN_TEST(test_reject_invalid_light_specs);
  RUN_TEST(test_pool_parse_dedup_and_format);
  return UNITY_END();
}
