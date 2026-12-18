#include <unity.h>
#include <string.h>

#include "drive/drive_modes.h"

using drive_modes::Mode;

void setUp(void) {}
void tearDown(void) {}

static void test_defaults_keep_todays_behaviour_in_the_boot_mode() {
  Mode boot = drive_modes::defaultMode(drive_modes::kDefaultBootMode - 1);
  TEST_ASSERT_EQUAL_STRING("Normal", boot.name);
  TEST_ASSERT_EQUAL_UINT8(100, boot.maxPct);
  drive_modes::Ramp r = drive_modes::rampFor(boot);
  TEST_ASSERT_FALSE(r.scaling);  // instant, as SCALING false always was
  TEST_ASSERT_EQUAL_STRING("Crowd", drive_modes::defaultMode(0).name);
  TEST_ASSERT_EQUAL_STRING("Smooth", drive_modes::defaultMode(2).name);
}

static void test_parse_good() {
  Mode m = drive_modes::defaultMode(0);
  TEST_ASSERT_TRUE(drive_modes::parse("Parade,40,50,25", m));
  TEST_ASSERT_EQUAL_STRING("Parade", m.name);
  TEST_ASSERT_EQUAL_UINT8(40, m.maxPct);
  TEST_ASSERT_EQUAL_UINT8(50, m.speedUp);
  TEST_ASSERT_EQUAL_UINT8(25, m.slowDown);
  TEST_ASSERT_TRUE(drive_modes::parse("Twelve chars,100,1,100", m));
  TEST_ASSERT_EQUAL_STRING("Twelve chars", m.name);
}

static void test_parse_bad_leaves_mode_alone() {
  const char *bad[] = {
      "", "Name", "Name,40,50", ",40,50,25", "Thirteen char,40,50,25", "Name,0,50,25",
      "Name,101,50,25", "Name,40,0,25", "Name,40,50,101", "Name,40,50,25,", "Name,40,50,25x",
      "Name,-4,50,25", "Na\"me,40,50,25", "Name, 40,50,25", "Na\tme,40,50,25"};
  for (const char *text : bad) {
    Mode m = drive_modes::defaultMode(1);
    TEST_ASSERT_FALSE_MESSAGE(drive_modes::parse(text, m), text);
    TEST_ASSERT_EQUAL_STRING("Normal", m.name);
    TEST_ASSERT_EQUAL_UINT8(100, m.maxPct);
  }
  Mode m = drive_modes::defaultMode(1);
  TEST_ASSERT_FALSE(drive_modes::parse(nullptr, m));
}

static void test_format_round_trips() {
  Mode m = {"Crowd", 35, 60, 30};
  char buf[40];
  drive_modes::format(m, buf, sizeof(buf));
  TEST_ASSERT_EQUAL_STRING("Crowd,35,60,30", buf);
  Mode back = drive_modes::defaultMode(1);
  TEST_ASSERT_TRUE(drive_modes::parse(buf, back));
  TEST_ASSERT_EQUAL_STRING("Crowd", back.name);
  TEST_ASSERT_EQUAL_UINT8(35, back.maxPct);
}

static void test_select() {
  TEST_ASSERT_EQUAL_UINT8(1, drive_modes::select(0, 0));  // next
  TEST_ASSERT_EQUAL_UINT8(2, drive_modes::select(0, 1));
  TEST_ASSERT_EQUAL_UINT8(0, drive_modes::select(0, 2));  // wraps
  TEST_ASSERT_EQUAL_UINT8(0, drive_modes::select(1, 2));  // pick mode 1
  TEST_ASSERT_EQUAL_UINT8(2, drive_modes::select(3, 0));
  TEST_ASSERT_EQUAL_UINT8(1, drive_modes::select(9, 0));  // out of range: next
}

static void test_max_fraction_multiplies_the_cap() {
  Mode m = {"Crowd", 40, 1, 1};
  TEST_ASSERT_FLOAT_WITHIN(0.0001f, 0.4f, drive_modes::maxFraction(m, 100));
  TEST_ASSERT_FLOAT_WITHIN(0.0001f, 0.2f, drive_modes::maxFraction(m, 50));
  TEST_ASSERT_FLOAT_WITHIN(0.0001f, 0.0f, drive_modes::maxFraction(m, 0));
}

static void test_ramp() {
  drive_modes::Ramp r = drive_modes::rampFor({"Smooth", 100, 30, 15});
  TEST_ASSERT_TRUE(r.scaling);
  TEST_ASSERT_EQUAL_UINT(30, r.throttleUp);
  TEST_ASSERT_EQUAL_UINT(15, r.throttleDown);
  TEST_ASSERT_EQUAL_UINT(60, r.turnUp);  // turning eases in twice as gently
  TEST_ASSERT_EQUAL_UINT(15, r.turnDown);
  r = drive_modes::rampFor({"Brake", 100, 1, 20});  // instant start, soft stop
  TEST_ASSERT_TRUE(r.scaling);
  TEST_ASSERT_EQUAL_UINT(1, r.turnUp);
}

int main(int, char **) {
  UNITY_BEGIN();
  RUN_TEST(test_defaults_keep_todays_behaviour_in_the_boot_mode);
  RUN_TEST(test_parse_good);
  RUN_TEST(test_parse_bad_leaves_mode_alone);
  RUN_TEST(test_format_round_trips);
  RUN_TEST(test_select);
  RUN_TEST(test_max_fraction_multiplies_the_cap);
  RUN_TEST(test_ramp);
  return UNITY_END();
}
