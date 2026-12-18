// test_config_restore.cpp
// Tests for include/config_restore.h (checking a config.txt being restored,
// and putting it in place with the old one kept as the backup) and
// include/config_restore_json.h (the report the web UI shows).

#include "arduino_mock.h"
#include "config/config_restore.h"
#include "config/config_restore_json.h"
#include <unity.h>

#include <map>
#include <string>
#include <vector>

using namespace config_restore;

void setUp(void) {}
void tearDown(void) {}

// A stand-in parser: accepts key=value lines whose key it knows and whose
// value isn't "bad", and records what it saw.
struct FakeParser {
  std::vector<std::string> seen;
  bool operator()(const char *line) {
    seen.push_back(line);
    std::string s(line);
    size_t eq = s.find('=');
    if (eq == std::string::npos) return false;
    std::string key = s.substr(0, eq), value = s.substr(eq + 1);
    if (key != "domespeed" && key != "wifissid" && key != "sstr") return false;
    return value != "bad";
  }
};

static Report checkText(const std::string &text, FakeParser &p, size_t maxLine = 255) {
  return check(text.data(), text.size(), maxLine,
               [&p](const char *line) { return p(line); });
}

// ---- check() -----------------------------------------------------------------

void test_good_file_is_ok() {
  FakeParser p;
  Report r = checkText("domespeed=50\nwifissid=R2\n", p);
  TEST_ASSERT_TRUE(r.ok());
  TEST_ASSERT_EQUAL_UINT32(2, r.settings);
  TEST_ASSERT_EQUAL_UINT32(2, r.accepted);
  TEST_ASSERT_EQUAL_UINT32(0, r.problemCount);
  TEST_ASSERT_EQUAL(2, (int)p.seen.size());
  TEST_ASSERT_EQUAL_STRING("domespeed=50", p.seen[0].c_str());
}

void test_last_line_without_newline_is_checked() {
  FakeParser p;
  Report r = checkText("domespeed=50\nwifissid=R2", p);
  TEST_ASSERT_TRUE(r.ok());
  TEST_ASSERT_EQUAL_UINT32(2, r.settings);
  TEST_ASSERT_EQUAL_STRING("wifissid=R2", p.seen[1].c_str());
}

void test_blank_lines_and_comments_are_skipped() {
  FakeParser p;
  Report r = checkText("# Amidala config\n\n   \n\t# indented comment\ndomespeed=50\n", p);
  TEST_ASSERT_TRUE(r.ok());
  TEST_ASSERT_EQUAL_UINT32(1, r.settings);
  TEST_ASSERT_EQUAL(1, (int)p.seen.size());
}

// Windows (\r\n) and old Mac (\r) line endings split lines the same way, and
// never reach the parser.
void test_crlf_and_cr_line_endings() {
  FakeParser p;
  Report r = checkText("domespeed=50\r\nwifissid=R2\rsstr=1|A|:SE00\r\n", p);
  TEST_ASSERT_TRUE(r.ok());
  TEST_ASSERT_EQUAL_UINT32(3, r.settings);
  TEST_ASSERT_EQUAL_STRING("domespeed=50", p.seen[0].c_str());
  TEST_ASSERT_EQUAL_STRING("wifissid=R2", p.seen[1].c_str());
  TEST_ASSERT_EQUAL_STRING("sstr=1|A|:SE00", p.seen[2].c_str());
}

void test_unknown_key_and_bad_value_are_reported_with_line_numbers() {
  FakeParser p;
  Report r = checkText("domespeed=50\n# note\nfrobnicate=1\ndomespeed=bad\n", p);
  TEST_ASSERT_FALSE(r.ok());
  TEST_ASSERT_EQUAL_UINT32(3, r.settings);
  TEST_ASSERT_EQUAL_UINT32(1, r.accepted);
  TEST_ASSERT_EQUAL_UINT32(2, r.problemCount);
  TEST_ASSERT_EQUAL(2, r.shown);
  TEST_ASSERT_EQUAL_UINT32(3, r.problems[0].line);
  TEST_ASSERT_TRUE(r.problems[0].why == Why::kRejected);
  TEST_ASSERT_EQUAL_STRING("frobnicate=1", r.problems[0].text);
  TEST_ASSERT_EQUAL_UINT32(4, r.problems[1].line);
  TEST_ASSERT_EQUAL_STRING("domespeed=bad", r.problems[1].text);
}

// Line numbers count \r\n as one ending.
void test_line_numbers_with_crlf() {
  FakeParser p;
  Report r = checkText("domespeed=50\r\n\r\nnope\r\n", p);
  TEST_ASSERT_EQUAL_UINT32(1, r.problemCount);
  TEST_ASSERT_EQUAL_UINT32(3, r.problems[0].line);
}

// A line longer than loading keeps whole would be cut short at boot, so it's
// a problem and never reaches the parser.
void test_too_long_line_is_a_problem() {
  FakeParser p;
  std::string longLine = "wifissid=" + std::string(60, 'x');
  Report r = checkText("domespeed=50\n" + longLine + "\n", p, 63);
  TEST_ASSERT_FALSE(r.ok());
  TEST_ASSERT_EQUAL_UINT32(1, r.problemCount);
  TEST_ASSERT_TRUE(r.problems[0].why == Why::kTooLong);
  TEST_ASSERT_EQUAL_UINT32(2, r.problems[0].line);
  TEST_ASSERT_EQUAL(1, (int)p.seen.size());
}

void test_line_exactly_max_long_is_checked() {
  FakeParser p;
  std::string line = "wifissid=" + std::string(63 - 9, 'x');
  Report r = checkText(line + "\n", p, 63);
  TEST_ASSERT_TRUE(r.ok());
  TEST_ASSERT_EQUAL_STRING(line.c_str(), p.seen[0].c_str());
}

// Lines longer than check()'s own buffer are refused without overrunning it,
// whatever maxLine says.
void test_line_longer_than_the_buffer_is_too_long() {
  FakeParser p;
  std::string line = "wifissid=" + std::string(2000, 'x');
  Report r = checkText(line + "\n", p, 100000);
  TEST_ASSERT_EQUAL_UINT32(1, r.problemCount);
  TEST_ASSERT_TRUE(r.problems[0].why == Why::kTooLong);
  TEST_ASSERT_EQUAL(0, (int)p.seen.size());
}

// The report keeps a short piece of a long line.
void test_problem_text_is_cut_to_fit() {
  FakeParser p;
  std::string line = "nope=" + std::string(100, 'y');
  Report r = checkText(line + "\n", p);
  TEST_ASSERT_EQUAL(kProblemTextLen - 1, strlen(r.problems[0].text));
  TEST_ASSERT_EQUAL(0, strncmp(r.problems[0].text, line.c_str(), kProblemTextLen - 1));
}

void test_only_the_first_problems_are_kept_but_all_counted() {
  FakeParser p;
  std::string text;
  for (int i = 0; i < kMaxProblems + 5; i++) text += "nope=1\n";
  Report r = checkText(text, p);
  TEST_ASSERT_EQUAL_UINT32(kMaxProblems + 5, r.problemCount);
  TEST_ASSERT_EQUAL(kMaxProblems, r.shown);
  TEST_ASSERT_EQUAL_UINT32(kMaxProblems, r.problems[kMaxProblems - 1].line);
}

void test_too_big_file_is_refused_unread() {
  FakeParser p;
  std::string text(kMaxBytes + 1, '#');
  Report r = checkText(text, p);
  TEST_ASSERT_TRUE(r.tooBig);
  TEST_ASSERT_FALSE(r.ok());
  TEST_ASSERT_EQUAL(0, (int)p.seen.size());
}

void test_file_at_the_limit_is_checked() {
  FakeParser p;
  std::string text = "domespeed=50\n";
  text += std::string(kMaxBytes - text.size(), '\n');
  Report r = checkText(text, p);
  TEST_ASSERT_FALSE(r.tooBig);
  TEST_ASSERT_TRUE(r.ok());
}

// An empty file (or only comments) would leave the droid on all defaults:
// not something to restore by accident.
void test_file_with_no_settings_is_not_ok() {
  FakeParser p;
  TEST_ASSERT_FALSE(checkText("", p).ok());
  TEST_ASSERT_FALSE(checkText("# just a comment\n\n", p).ok());
}

// Gadget settings are in config.txt but read by the web server, not the
// config parser: they're fine.
void test_gadget_lines_are_accepted_without_the_parser() {
  FakeParser p;
  Report r = checkText("domespeed=50\ngadget=0,2\n", p);
  TEST_ASSERT_TRUE(r.ok());
  TEST_ASSERT_EQUAL_UINT32(2, r.accepted);
  TEST_ASSERT_EQUAL(1, (int)p.seen.size());
}

// Registered Capabilities API boards (#361) are read by the web server too.
void test_capi_board_lines_are_accepted_without_the_parser() {
  FakeParser p;
  Report r = checkText("domespeed=50\ncapiboard=ASTRO,Astro,1.0+gabc,2026-12-16,7\n", p);
  TEST_ASSERT_TRUE(r.ok());
  TEST_ASSERT_EQUAL_UINT32(2, r.accepted);
  TEST_ASSERT_EQUAL(1, (int)p.seen.size());
}

// "Restore anyway": a file with some lines this firmware doesn't take (an
// old key) can be forced; one with nothing accepted, or too big, can't.
void test_can_force_only_a_file_with_accepted_settings() {
  FakeParser p;
  Report some = checkText("domespeed=50\ndomeseekmin=8\n", p);
  TEST_ASSERT_FALSE(some.ok());
  TEST_ASSERT_TRUE(some.canForce());
  Report none = checkText("hello\nworld\n", p);
  TEST_ASSERT_FALSE(none.canForce());
  Report empty = checkText("", p);
  TEST_ASSERT_FALSE(empty.canForce());
  Report big;
  big.tooBig = true;
  big.accepted = 5;
  TEST_ASSERT_FALSE(big.canForce());
}

void test_out_of_memory_is_not_ok() {
  Report r;
  r.settings = 3;
  r.accepted = 3;
  r.outOfMemory = true;
  TEST_ASSERT_FALSE(r.ok());
  TEST_ASSERT_FALSE(r.canForce());
}

// ---- install() / restorePrevious() --------------------------------------------

// An in-memory filesystem that logs every call and can fail one operation.
struct FakeFs : public ConfigFs {
  std::map<std::string, std::string> files;
  std::vector<std::string> log;
  std::string failOn;  // e.g. "rename /config.txt /config.bak"

  bool fails(const std::string &op) {
    log.push_back(op);
    return !failOn.empty() && op == failOn;
  }
  bool exists(const char *path) override { return files.count(path) > 0; }
  bool remove(const char *path) override {
    if (fails(std::string("remove ") + path)) return false;
    return files.erase(path) > 0;
  }
  bool rename(const char *from, const char *to) override {
    if (fails(std::string("rename ") + from + " " + to)) return false;
    auto it = files.find(from);
    if (it == files.end()) return false;
    files[to] = it->second;
    files.erase(from);
    return true;
  }
  bool write(const char *path, const char *data, size_t len) override {
    if (fails(std::string("write ") + path)) return false;
    files[path] = std::string(data, len);
    return true;
  }
};

static Result installText(FakeFs &fs, const std::string &text) {
  return install(fs, text.data(), text.size());
}

void test_install_writes_new_then_keeps_old_as_backup() {
  FakeFs fs;
  fs.files["/config.txt"] = "old";
  TEST_ASSERT_TRUE(installText(fs, "new") == Result::kOk);
  TEST_ASSERT_EQUAL_STRING("new", fs.files["/config.txt"].c_str());
  TEST_ASSERT_EQUAL_STRING("old", fs.files["/config.bak"].c_str());
  TEST_ASSERT_FALSE(fs.exists("/config.new"));
  // The order matters: the new file is safely written before the old one
  // moves, so a power cut never leaves no config.txt and no backup.
  std::vector<std::string> want = {
      "write /config.new",
      "rename /config.txt /config.bak",
      "rename /config.new /config.txt",
  };
  TEST_ASSERT_EQUAL(want.size(), fs.log.size());
  for (size_t i = 0; i < want.size(); i++)
    TEST_ASSERT_EQUAL_STRING(want[i].c_str(), fs.log[i].c_str());
}

void test_install_replaces_an_older_backup() {
  FakeFs fs;
  fs.files["/config.txt"] = "old";
  fs.files["/config.bak"] = "older";
  TEST_ASSERT_TRUE(installText(fs, "new") == Result::kOk);
  TEST_ASSERT_EQUAL_STRING("new", fs.files["/config.txt"].c_str());
  TEST_ASSERT_EQUAL_STRING("old", fs.files["/config.bak"].c_str());
}

void test_install_clears_a_leftover_new_file() {
  FakeFs fs;
  fs.files["/config.txt"] = "old";
  fs.files["/config.new"] = "half-written";
  TEST_ASSERT_TRUE(installText(fs, "new") == Result::kOk);
  TEST_ASSERT_EQUAL_STRING("new", fs.files["/config.txt"].c_str());
}

// A fresh SD card: nothing to keep as the backup.
void test_install_without_a_current_config() {
  FakeFs fs;
  TEST_ASSERT_TRUE(installText(fs, "new") == Result::kOk);
  TEST_ASSERT_EQUAL_STRING("new", fs.files["/config.txt"].c_str());
  TEST_ASSERT_FALSE(fs.exists("/config.bak"));
}

void test_install_write_failure_changes_nothing() {
  FakeFs fs;
  fs.files["/config.txt"] = "old";
  fs.files["/config.bak"] = "older";
  fs.failOn = "write /config.new";
  TEST_ASSERT_TRUE(installText(fs, "new") == Result::kWriteFailed);
  TEST_ASSERT_EQUAL_STRING("old", fs.files["/config.txt"].c_str());
  TEST_ASSERT_EQUAL_STRING("older", fs.files["/config.bak"].c_str());
  TEST_ASSERT_FALSE(fs.exists("/config.new"));
}

void test_install_backup_failure_changes_nothing() {
  FakeFs fs;
  fs.files["/config.txt"] = "old";
  fs.failOn = "rename /config.txt /config.bak";
  TEST_ASSERT_TRUE(installText(fs, "new") == Result::kBackupFailed);
  TEST_ASSERT_EQUAL_STRING("old", fs.files["/config.txt"].c_str());
  TEST_ASSERT_FALSE(fs.exists("/config.new"));
}

void test_install_old_backup_that_wont_go_changes_nothing() {
  FakeFs fs;
  fs.files["/config.txt"] = "old";
  fs.files["/config.bak"] = "older";
  fs.failOn = "remove /config.bak";
  TEST_ASSERT_TRUE(installText(fs, "new") == Result::kBackupFailed);
  TEST_ASSERT_EQUAL_STRING("old", fs.files["/config.txt"].c_str());
  TEST_ASSERT_EQUAL_STRING("older", fs.files["/config.bak"].c_str());
}

void test_install_swap_failure_puts_the_old_file_back() {
  FakeFs fs;
  fs.files["/config.txt"] = "old";
  fs.failOn = "rename /config.new /config.txt";
  TEST_ASSERT_TRUE(installText(fs, "new") == Result::kSwapFailed);
  TEST_ASSERT_EQUAL_STRING("old", fs.files["/config.txt"].c_str());
  TEST_ASSERT_FALSE(fs.exists("/config.new"));
}

void test_restore_previous_swaps_the_two_files() {
  FakeFs fs;
  fs.files["/config.txt"] = "restored";
  fs.files["/config.bak"] = "before";
  TEST_ASSERT_TRUE(restorePrevious(fs) == Result::kOk);
  TEST_ASSERT_EQUAL_STRING("before", fs.files["/config.txt"].c_str());
  TEST_ASSERT_EQUAL_STRING("restored", fs.files["/config.bak"].c_str());
  TEST_ASSERT_FALSE(fs.exists("/config.swp"));
  // ...so doing it again undoes it.
  TEST_ASSERT_TRUE(restorePrevious(fs) == Result::kOk);
  TEST_ASSERT_EQUAL_STRING("restored", fs.files["/config.txt"].c_str());
  TEST_ASSERT_EQUAL_STRING("before", fs.files["/config.bak"].c_str());
}

void test_restore_previous_without_a_backup() {
  FakeFs fs;
  fs.files["/config.txt"] = "current";
  TEST_ASSERT_TRUE(restorePrevious(fs) == Result::kNoBackup);
  TEST_ASSERT_EQUAL_STRING("current", fs.files["/config.txt"].c_str());
}

void test_restore_previous_when_config_txt_is_gone() {
  FakeFs fs;
  fs.files["/config.bak"] = "before";
  TEST_ASSERT_TRUE(restorePrevious(fs) == Result::kOk);
  TEST_ASSERT_EQUAL_STRING("before", fs.files["/config.txt"].c_str());
  TEST_ASSERT_FALSE(fs.exists("/config.bak"));
}

void test_restore_previous_failure_puts_the_current_file_back() {
  FakeFs fs;
  fs.files["/config.txt"] = "current";
  fs.files["/config.bak"] = "before";
  fs.failOn = "rename /config.bak /config.txt";
  TEST_ASSERT_TRUE(restorePrevious(fs) == Result::kSwapFailed);
  TEST_ASSERT_EQUAL_STRING("current", fs.files["/config.txt"].c_str());
  TEST_ASSERT_EQUAL_STRING("before", fs.files["/config.bak"].c_str());
}

void test_restore_previous_that_cant_move_current_changes_nothing() {
  FakeFs fs;
  fs.files["/config.txt"] = "current";
  fs.files["/config.bak"] = "before";
  fs.failOn = "rename /config.txt /config.swp";
  TEST_ASSERT_TRUE(restorePrevious(fs) == Result::kBackupFailed);
  TEST_ASSERT_EQUAL_STRING("current", fs.files["/config.txt"].c_str());
  TEST_ASSERT_EQUAL_STRING("before", fs.files["/config.bak"].c_str());
}

void test_every_result_has_text() {
  const Result all[] = {Result::kOk, Result::kWriteFailed, Result::kBackupFailed,
                        Result::kSwapFailed, Result::kNoBackup};
  for (Result r : all) TEST_ASSERT_TRUE(strlen(resultText(r)) > 1);
}

void test_servos_paths_install_and_restore_previous_without_touching_config() {
  FakeFs fs;
  fs.files["/config.txt"] = "cfg-live";
  fs.files["/servos.txt"] = "sv-old";
  TEST_ASSERT_TRUE(install(fs, kServosPaths, "sv-new", 6) == Result::kOk);
  TEST_ASSERT_EQUAL_STRING("sv-new", fs.files["/servos.txt"].c_str());
  TEST_ASSERT_EQUAL_STRING("sv-old", fs.files["/servos.bak"].c_str());
  TEST_ASSERT_FALSE(fs.exists("/servos.new"));
  TEST_ASSERT_EQUAL_STRING("cfg-live", fs.files["/config.txt"].c_str());

  TEST_ASSERT_TRUE(restorePrevious(fs, kServosPaths) == Result::kOk);
  TEST_ASSERT_EQUAL_STRING("sv-old", fs.files["/servos.txt"].c_str());
  TEST_ASSERT_EQUAL_STRING("sv-new", fs.files["/servos.bak"].c_str());
  TEST_ASSERT_FALSE(fs.exists("/servos.swp"));
  TEST_ASSERT_EQUAL_STRING("cfg-live", fs.files["/config.txt"].c_str());
}

void test_servos_paths_swap_failure_rolls_back() {
  FakeFs fs;
  fs.files["/servos.txt"] = "sv-old";
  fs.failOn = "rename /servos.new /servos.txt";
  TEST_ASSERT_TRUE(install(fs, kServosPaths, "sv-new", 6) == Result::kSwapFailed);
  TEST_ASSERT_EQUAL_STRING("sv-old", fs.files["/servos.txt"].c_str());
  TEST_ASSERT_FALSE(fs.exists("/servos.new"));
}

// ---- buildReportJson() ---------------------------------------------------------

void test_json_for_a_good_file() {
  FakeParser p;
  Report r = checkText("domespeed=50\n", p);
  TEST_ASSERT_EQUAL_STRING(
      "{\"ok\":true,\"canForce\":true,\"tooBig\":false,\"outOfMemory\":false,\"settings\":1,"
      "\"accepted\":1,\"problemCount\":0,\"problems\":[]}",
      buildReportJson(r).c_str());
}

void test_json_lists_problems() {
  FakeParser p;
  Report r = checkText("nope=1\ndomespeed=bad\n", p);
  TEST_ASSERT_EQUAL_STRING(
      "{\"ok\":false,\"canForce\":false,\"tooBig\":false,\"outOfMemory\":false,\"settings\":2,"
      "\"accepted\":0,\"problemCount\":2,\"problems\":["
      "{\"line\":1,\"why\":\"rejected\",\"text\":\"nope=1\"},"
      "{\"line\":2,\"why\":\"rejected\",\"text\":\"domespeed=bad\"}]}",
      buildReportJson(r).c_str());
}

void test_json_says_a_file_with_some_accepted_lines_can_be_forced() {
  FakeParser p;
  Report r = checkText("domespeed=50\nnope=1\n", p);
  TEST_ASSERT_TRUE(strstr(buildReportJson(r).c_str(), "{\"ok\":false,\"canForce\":true,") != nullptr);
}

// The counts fit however large they get.
void test_json_header_holds_the_largest_counts() {
  Report r;
  r.settings = r.accepted = r.problemCount = 4294967295u;
  String j = buildReportJson(r);
  TEST_ASSERT_TRUE(strstr(j.c_str(), "\"problemCount\":4294967295,\"problems\":[]}") != nullptr);
}

void test_json_marks_too_long_and_too_big() {
  FakeParser p;
  Report r = checkText(std::string(80, 'x') + "\n", p, 63);
  TEST_ASSERT_TRUE(strstr(buildReportJson(r).c_str(), "\"why\":\"tooLong\"") != nullptr);
  Report big;
  big.tooBig = true;
  TEST_ASSERT_TRUE(strstr(buildReportJson(big).c_str(), "\"tooBig\":true") != nullptr);
}

// The text is from the uploaded file: quotes, backslashes and control
// characters can't break the JSON.
void test_json_escapes_line_text() {
  FakeParser p;
  Report r = checkText("say=\"hi\\there\"\tnow\n", p);
  TEST_ASSERT_TRUE(strstr(buildReportJson(r).c_str(),
                          "\"text\":\"say=\\\"hi\\\\there\\\"\\tnow\"") != nullptr);
}

void test_checkInto_resets_reused_report() {
  FakeParser p;
  Report r;
  // First check hits a bad line and a problem.
  const char *badCfg = "bad=1\ndomespeed=2\n";
  checkInto(badCfg, strlen(badCfg), 200,
            [&p](const char *line) { return p(line); }, r);
  TEST_ASSERT_FALSE(r.ok());
  TEST_ASSERT_EQUAL_UINT32(1, r.problemCount);
  TEST_ASSERT_EQUAL_UINT32(2, r.settings);
  TEST_ASSERT_EQUAL_UINT32(1, r.accepted);

  // Second check hits tooBig.
  std::string huge(config_restore::kMaxBytes + 1, 'a');
  checkInto(huge.c_str(), huge.size(), 200,
            [&p](const char *line) { return p(line); }, r);
  TEST_ASSERT_TRUE(r.tooBig);
  TEST_ASSERT_FALSE(r.ok());

  // Reusing the same Report on a clean config must clear all prior state.
  checkInto("domespeed=3\n", 12, 200,
            [&p](const char *line) { return p(line); }, r);
  TEST_ASSERT_TRUE(r.ok());
  TEST_ASSERT_FALSE(r.tooBig);
  TEST_ASSERT_FALSE(r.outOfMemory);
  TEST_ASSERT_EQUAL_UINT32(0, r.problemCount);
  TEST_ASSERT_EQUAL(0, r.shown);
  TEST_ASSERT_EQUAL_UINT32(1, r.settings);
  TEST_ASSERT_EQUAL_UINT32(1, r.accepted);
}

void test_backup_with_dropped_legacy_keys_can_be_forced() {
  FakeParser p;
  const char *legacy = "acktype=a\nb9=n\nackgest=252\nslowgest=858\ndomegest=\ndomespeed=50\n";
  Report r = checkText(legacy, p);
  TEST_ASSERT_FALSE(r.ok());
  TEST_ASSERT_TRUE(r.canForce());
  TEST_ASSERT_EQUAL_UINT32(1, r.accepted);
  TEST_ASSERT_EQUAL_UINT32(5, r.problemCount);
}

int main(int, char **) {
  UNITY_BEGIN();
  RUN_TEST(test_good_file_is_ok);
  RUN_TEST(test_last_line_without_newline_is_checked);
  RUN_TEST(test_blank_lines_and_comments_are_skipped);
  RUN_TEST(test_crlf_and_cr_line_endings);
  RUN_TEST(test_unknown_key_and_bad_value_are_reported_with_line_numbers);
  RUN_TEST(test_line_numbers_with_crlf);
  RUN_TEST(test_too_long_line_is_a_problem);
  RUN_TEST(test_line_exactly_max_long_is_checked);
  RUN_TEST(test_line_longer_than_the_buffer_is_too_long);
  RUN_TEST(test_problem_text_is_cut_to_fit);
  RUN_TEST(test_only_the_first_problems_are_kept_but_all_counted);
  RUN_TEST(test_too_big_file_is_refused_unread);
  RUN_TEST(test_file_at_the_limit_is_checked);
  RUN_TEST(test_file_with_no_settings_is_not_ok);
  RUN_TEST(test_gadget_lines_are_accepted_without_the_parser);
  RUN_TEST(test_capi_board_lines_are_accepted_without_the_parser);
  RUN_TEST(test_can_force_only_a_file_with_accepted_settings);
  RUN_TEST(test_out_of_memory_is_not_ok);
  RUN_TEST(test_install_writes_new_then_keeps_old_as_backup);
  RUN_TEST(test_install_replaces_an_older_backup);
  RUN_TEST(test_install_clears_a_leftover_new_file);
  RUN_TEST(test_install_without_a_current_config);
  RUN_TEST(test_install_write_failure_changes_nothing);
  RUN_TEST(test_install_backup_failure_changes_nothing);
  RUN_TEST(test_install_old_backup_that_wont_go_changes_nothing);
  RUN_TEST(test_install_swap_failure_puts_the_old_file_back);
  RUN_TEST(test_restore_previous_swaps_the_two_files);
  RUN_TEST(test_restore_previous_without_a_backup);
  RUN_TEST(test_restore_previous_when_config_txt_is_gone);
  RUN_TEST(test_restore_previous_failure_puts_the_current_file_back);
  RUN_TEST(test_restore_previous_that_cant_move_current_changes_nothing);
  RUN_TEST(test_every_result_has_text);
  RUN_TEST(test_servos_paths_install_and_restore_previous_without_touching_config);
  RUN_TEST(test_servos_paths_swap_failure_rolls_back);
  RUN_TEST(test_json_for_a_good_file);
  RUN_TEST(test_json_lists_problems);
  RUN_TEST(test_json_says_a_file_with_some_accepted_lines_can_be_forced);
  RUN_TEST(test_json_header_holds_the_largest_counts);
  RUN_TEST(test_json_marks_too_long_and_too_big);
  RUN_TEST(test_json_escapes_line_text);
  RUN_TEST(test_checkInto_resets_reused_report);
  RUN_TEST(test_backup_with_dropped_legacy_keys_can_be_forced);
  return UNITY_END();
}
