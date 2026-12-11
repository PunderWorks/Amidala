// test_whats_new.cpp
// Tests for include/whats_new.h: noticing an update at boot, showing the
// notice once, and the JSON the update page reads.

#include "arduino_mock.h"
#include "whats_new.h"
#include <unity.h>

using namespace whats_new;

void setUp(void) {}
void tearDown(void) {}

static Stored stored(const char *version, const char *from, bool pending) {
  Stored s;
  copyVersion(s.version, version);
  copyVersion(s.from, from);
  s.pending = pending;
  return s;
}

// ---- onBoot() ----------------------------------------------------------------

void test_same_version_changes_nothing() {
  Stored before = stored("1.5.0", "", false);
  Stored after = onBoot(before, "1.5.0");
  TEST_ASSERT_TRUE(same(before, after));
  TEST_ASSERT_FALSE(after.pending);
}

void test_new_version_is_an_update_from_the_old_one() {
  Stored after = onBoot(stored("1.4.1", "", false), "1.5.0");
  TEST_ASSERT_EQUAL_STRING("1.5.0", after.version);
  TEST_ASSERT_EQUAL_STRING("1.4.1", after.from);
  TEST_ASSERT_TRUE(after.pending);
}

// A downgrade is a change of version too, and its notes are worth showing.
void test_older_version_counts_too() {
  Stored after = onBoot(stored("1.5.0", "", false), "1.4.1");
  TEST_ASSERT_TRUE(after.pending);
  TEST_ASSERT_EQUAL_STRING("1.5.0", after.from);
}

// Nothing stored: a new board, or the first firmware that keeps this. The
// old version is unknown, but the notes still show.
void test_nothing_stored_shows_the_notes_without_a_from() {
  Stored after = onBoot(Stored(), "1.5.0");
  TEST_ASSERT_EQUAL_STRING("1.5.0", after.version);
  TEST_ASSERT_EQUAL_STRING("", after.from);
  TEST_ASSERT_TRUE(after.pending);
}

// A notice nobody has seen yet survives restarts.
void test_unseen_notice_survives_a_restart() {
  Stored before = stored("1.5.0", "1.4.1", true);
  Stored after = onBoot(before, "1.5.0");
  TEST_ASSERT_TRUE(after.pending);
  TEST_ASSERT_EQUAL_STRING("1.4.1", after.from);
}

// Two updates before anyone looks: "from" is the version just before.
void test_second_update_before_seen_reports_the_latest_from() {
  Stored after = onBoot(stored("1.5.0", "1.4.1", true), "1.6.0");
  TEST_ASSERT_EQUAL_STRING("1.5.0", after.from);
  TEST_ASSERT_TRUE(after.pending);
}

void test_long_version_is_cut_to_fit() {
  Stored after = onBoot(Stored(), "123.456.789-beta.10");
  TEST_ASSERT_EQUAL(kVersionLen - 1, strlen(after.version));
  // ...and the same long version next boot isn't an update again.
  TEST_ASSERT_TRUE(same(onBoot(after, "123.456.789-beta.10"), after));
}

// ---- seen() ------------------------------------------------------------------

void test_seen_clears_the_notice_but_keeps_the_version() {
  Stored after = seen(stored("1.5.0", "1.4.1", true));
  TEST_ASSERT_FALSE(after.pending);
  TEST_ASSERT_EQUAL_STRING("1.5.0", after.version);
  TEST_ASSERT_EQUAL_STRING("", after.from);
  TEST_ASSERT_TRUE(same(onBoot(after, "1.5.0"), after));
}

void test_same_compares_every_field() {
  TEST_ASSERT_TRUE(same(stored("1.5.0", "1.4.1", true), stored("1.5.0", "1.4.1", true)));
  TEST_ASSERT_FALSE(same(stored("1.5.0", "1.4.1", true), stored("1.5.1", "1.4.1", true)));
  TEST_ASSERT_FALSE(same(stored("1.5.0", "1.4.1", true), stored("1.5.0", "1.4.0", true)));
  TEST_ASSERT_FALSE(same(stored("1.5.0", "1.4.1", true), stored("1.5.0", "1.4.1", false)));
}

// ---- buildWhatsNewJson() -------------------------------------------------------

void test_json_after_an_update() {
  String j = buildWhatsNewJson("1.5.0", stored("1.5.0", "1.4.1", true), "### Fixed\n- a \"thing\"");
  TEST_ASSERT_EQUAL_STRING(
      "{\"version\":\"1.5.0\",\"from\":\"1.4.1\",\"pending\":true,"
      "\"notes\":\"### Fixed\\n- a \\\"thing\\\"\"}",
      j.c_str());
}

// Once seen, "from" isn't reported even if something is left in it.
void test_json_when_nothing_is_pending() {
  String j = buildWhatsNewJson("1.5.0", stored("1.5.0", "1.4.1", false), "");
  TEST_ASSERT_EQUAL_STRING(
      "{\"version\":\"1.5.0\",\"from\":\"\",\"pending\":false,\"notes\":\"\"}", j.c_str());
}

void test_json_escapes_control_characters_and_backslashes() {
  String j = buildWhatsNewJson("1.5.0", Stored(), "a\\b\tc\r");
  TEST_ASSERT_TRUE(strstr(j.c_str(), "\"notes\":\"a\\\\b\\u0009c\\u000d\"") != nullptr);
}

void test_json_handles_null_notes() {
  String j = buildWhatsNewJson("1.5.0", Stored(), nullptr);
  TEST_ASSERT_TRUE(strstr(j.c_str(), "\"notes\":\"\"") != nullptr);
}

int main(int, char **) {
  UNITY_BEGIN();
  RUN_TEST(test_same_version_changes_nothing);
  RUN_TEST(test_new_version_is_an_update_from_the_old_one);
  RUN_TEST(test_older_version_counts_too);
  RUN_TEST(test_nothing_stored_shows_the_notes_without_a_from);
  RUN_TEST(test_unseen_notice_survives_a_restart);
  RUN_TEST(test_second_update_before_seen_reports_the_latest_from);
  RUN_TEST(test_long_version_is_cut_to_fit);
  RUN_TEST(test_seen_clears_the_notice_but_keeps_the_version);
  RUN_TEST(test_same_compares_every_field);
  RUN_TEST(test_json_after_an_update);
  RUN_TEST(test_json_when_nothing_is_pending);
  RUN_TEST(test_json_escapes_control_characters_and_backslashes);
  RUN_TEST(test_json_handles_null_notes);
  return UNITY_END();
}
