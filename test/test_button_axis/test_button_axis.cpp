// test_button_axis.cpp
// Unit tests for button_axis.h (ButtonAction::kAxisCmd = 23).

#include <string.h>
#include "arduino_mock.h"
#include "buttons/button_axis.h"
#include <unity.h>

void setUp(void) {}
void tearDown(void) {}

void test_parse_valid_specs() {
  button_axis::Spec sp;
  TEST_ASSERT_TRUE(button_axis::parseSpec("PERI:0:toggle", sp));
  TEST_ASSERT_EQUAL(button_axis::Op::kToggle, sp.op);
  TEST_ASSERT_EQUAL_STRING("PERI", sp.board);
  TEST_ASSERT_EQUAL_UINT8(0, sp.index);

  TEST_ASSERT_TRUE(button_axis::parseSpec("PERI:1:move:180:60", sp));
  TEST_ASSERT_EQUAL(button_axis::Op::kMove, sp.op);
  TEST_ASSERT_EQUAL_INT32(180, sp.value);
  TEST_ASSERT_TRUE(sp.hasSpeed);
  TEST_ASSERT_EQUAL_UINT8(60, sp.speed);

  TEST_ASSERT_TRUE(button_axis::parseSpec("PERI:1:rel:-45", sp));
  TEST_ASSERT_EQUAL(button_axis::Op::kRel, sp.op);
  TEST_ASSERT_EQUAL_INT32(-45, sp.value);
  TEST_ASSERT_FALSE(sp.hasSpeed);

  TEST_ASSERT_TRUE(button_axis::parseSpec("PERI:1:vel:-100", sp));
  TEST_ASSERT_EQUAL(button_axis::Op::kVel, sp.op);
  TEST_ASSERT_EQUAL_INT32(-100, sp.value);

  TEST_ASSERT_TRUE(button_axis::parseSpec("PERI:*:home", sp));
  TEST_ASSERT_EQUAL(button_axis::Op::kHome, sp.op);
  TEST_ASSERT_EQUAL_UINT8(255, sp.index);

  TEST_ASSERT_TRUE(button_axis::parseSpec("PERI:*:stop", sp));
  TEST_ASSERT_EQUAL(button_axis::Op::kStop, sp.op);
  TEST_ASSERT_EQUAL_UINT8(255, sp.index);
}

void test_parse_rejects_invalid_specs() {
  TEST_ASSERT_FALSE(button_axis::validSpec(""));
  TEST_ASSERT_FALSE(button_axis::validSpec("PERI:0"));
  TEST_ASSERT_FALSE(button_axis::validSpec("PERI:*:move:50"));
  TEST_ASSERT_FALSE(button_axis::validSpec("PERI:*:toggle"));
  TEST_ASSERT_FALSE(button_axis::validSpec("PERI:0:vel:101"));
  TEST_ASSERT_FALSE(button_axis::validSpec("PERI:0:move:50:101"));
  TEST_ASSERT_FALSE(button_axis::validSpec("PERI:0:home:1"));
  TEST_ASSERT_FALSE(button_axis::validSpec("PERI:0:bogus"));
  TEST_ASSERT_FALSE(button_axis::validSpec("PERI:255:stop"));
}

void test_pool_parse_format_and_reuse() {
  AmidalaParameters p;
  memset(&p, 0, sizeof(p));
  ButtonAction b1, b2;
  TEST_ASSERT_EQUAL(button_axis::Parse::kOk, button_axis::parse(p, b1, "0,PERI:0:toggle"));
  TEST_ASSERT_EQUAL(ButtonAction::kAxisCmd, b1.action);
  TEST_ASSERT_EQUAL_STRING("PERI:0:toggle", button_axis::ref(p, b1));

  // Identical spec shares the same slot.
  TEST_ASSERT_EQUAL(button_axis::Parse::kOk, button_axis::parse(p, b2, "7,PERI:0:toggle"));
  TEST_ASSERT_EQUAL_UINT8(b1.axiscmd.slot, b2.axiscmd.slot);

  char buf[button_axis::kFormatLen];
  TEST_ASSERT_TRUE(button_axis::format(p, b2, buf, sizeof(buf)));
  TEST_ASSERT_EQUAL_STRING("7,PERI:0:toggle", buf);
}

int main(int, char **) {
  UNITY_BEGIN();
  RUN_TEST(test_parse_valid_specs);
  RUN_TEST(test_parse_rejects_invalid_specs);
  RUN_TEST(test_pool_parse_format_and_reuse);
  return UNITY_END();
}
