// test_power_log.cpp
// Tests for include/power_log.h (the SD power log: batching, the size limit,
// the CSV rows) and include/power_recorder.h (what feeds it, the graph and
// the peaks, and their JSON).

#include "arduino_mock.h"
#include "power/power_recorder.h"
#include "power/power_system.h"
#include <map>
#include <string>
#include <unity.h>

using namespace dps;

void setUp(void) {}
void tearDown(void) {}

struct FakeStore : LogStore {
  std::map<std::string, std::string> files;
  int appends = 0;
  bool append(const char *name, const char *data, size_t len) override {
    appends++;
    files[name].append(data, len);
    return true;
  }
  bool remove(const char *name) override { return files.erase(name) > 0; }
  uint8_t list(LogFileInfo *out, uint8_t max) override {
    uint8_t n = 0;
    for (auto &f : files) {
      if (n >= max) break;
      snprintf(out[n].name, sizeof(out[n].name), "%s", f.first.c_str());
      out[n].size = (uint32_t)f.second.size();
      n++;
    }
    return n;
  }
  // Reads without creating (files[] would make an empty file the log then sees).
  std::string get(const std::string &name) const {
    auto it = files.find(name);
    return it == files.end() ? std::string() : it->second;
  }
  size_t lines(const std::string &name) const {
    size_t n = 0;
    for (char c : get(name)) n += c == '\n';
    return n;
  }
};

struct Motion : MotionSource {
  bool drive = false, dome = false;
  bool driving() const override { return drive; }
  bool domeMoving() const override { return dome; }
};

static Reading status(uint8_t circuit, int32_t ma, int32_t vout = 24000) {
  Reading r;
  r.circuit = circuit;
  r.currentMa = ma;
  r.vbatMv = vout + 100;
  r.voutMv = vout;
  r.socPct = 64;
  r.flags = 1;
  return r;
}

static bool contains(const std::string &s, const char *part) { return s.find(part) != std::string::npos; }
static bool contains(const String &s, const char *part) { return strstr(s.c_str(), part) != nullptr; }

// ---- Helpers ---------------------------------------------------------------------

void test_log_file_index_and_utc_time() {
  TEST_ASSERT_EQUAL_UINT32(42, powerLogIndex("power_00042.csv"));
  TEST_ASSERT_EQUAL_UINT32(0, powerLogIndex("debug_00001.log"));
  TEST_ASSERT_EQUAL_UINT32(0, powerLogIndex("power_00042.txt"));
  TEST_ASSERT_EQUAL_UINT32(0, powerLogIndex("power_.csv"));
  char buf[24];
  formatUtc(0, buf, sizeof(buf));
  TEST_ASSERT_EQUAL_STRING("1970-01-01T00:00:00Z", buf);
  formatUtc(1796834405ull, buf, sizeof(buf));
  TEST_ASSERT_EQUAL_STRING("2026-12-09T16:40:05Z", buf);
  formatUtc(951782400ull, buf, sizeof(buf));  // a leap day
  TEST_ASSERT_EQUAL_STRING("2000-02-29T00:00:00Z", buf);
}

void test_browser_clock_is_parsed_and_checked() {
  uint64_t v = 0;
  TEST_ASSERT_TRUE(parseEpochMs("1796834405123", &v));
  TEST_ASSERT_TRUE(v == 1796834405123ull);
  TEST_ASSERT_FALSE(parseEpochMs("", &v));
  TEST_ASSERT_FALSE(parseEpochMs(nullptr, &v));
  TEST_ASSERT_FALSE(parseEpochMs("12345", &v));            // before 2024
  TEST_ASSERT_FALSE(parseEpochMs("1796834405123x", &v));   // junk
  TEST_ASSERT_FALSE(parseEpochMs("-1796834405123", &v));
  TEST_ASSERT_FALSE(parseEpochMs("99999999999999999999999", &v));  // overflow
  TEST_ASSERT_TRUE(v == 1796834405123ull);                 // untouched
}

// ---- PowerLog --------------------------------------------------------------------

void test_log_off_writes_nothing() {
  FakeStore st;
  PowerLog log(st);
  log.configure(false, 10, 1 << 20, 0);
  for (uint32_t t = 0; t < 200000; t += 200) {
    log.sample(status(1, 1000), t);
    log.tick(t);
  }
  TEST_ASSERT_TRUE(st.files.empty());
  TEST_ASSERT_EQUAL(0u, log.pending());
  TEST_ASSERT_EQUAL_STRING("", log.currentFile());
}

void test_log_batches_rows_and_writes_once_a_minute() {
  FakeStore st;
  PowerLog log(st);
  log.configure(true, 10, 1 << 20, 0);
  for (uint32_t t = 0; t < 59000; t += 200) {
    log.sample(status(1, 1000 + (int32_t)(t % 1000)), t);
    log.sample(status(2, 300), t);
    log.tick(t);
  }
  TEST_ASSERT_EQUAL(0, st.appends);  // nothing written yet
  TEST_ASSERT_TRUE(log.pending() > 0);
  log.tick(60000);
  TEST_ASSERT_EQUAL_STRING("power_00001.csv", log.currentFile());
  std::string f = st.get("power_00001.csv");
  TEST_ASSERT_TRUE(f.rfind(PowerLog::kHeader, 0) == 0);
  // Ten-second rows for both circuits: 5 each in the first 59 s.
  TEST_ASSERT_EQUAL(1 + 10, st.lines("power_00001.csv"));
  TEST_ASSERT_TRUE(contains(f, "s,,10.0,1,1000,"));
  TEST_ASSERT_TRUE(contains(f, ",1800,24100,64,,\n"));
  TEST_ASSERT_TRUE(contains(f, ",2,300,300,300,24100,64,,\n"));
  TEST_ASSERT_LESS_OR_EQUAL(2, st.appends);  // header + the batch
}

void test_log_uses_the_real_time_once_known() {
  FakeStore st;
  PowerLog log(st);
  log.configure(true, 5, 1 << 20, 0);
  log.setClock(1796834405000ull, 1000);  // 16:40:05 at uptime 1 s
  TEST_ASSERT_TRUE(log.clockKnown());
  log.sample(status(1, 500), 1000);
  log.tick(6000);
  log.flush(6000);
  TEST_ASSERT_TRUE(contains(st.get("power_00001.csv"), "s,2026-12-09T16:40:10Z,6.0,1,"));
}

void test_log_turning_off_writes_what_it_has() {
  FakeStore st;
  PowerLog log(st);
  log.configure(true, 5, 1 << 20, 0);
  log.sample(status(1, 500), 0);
  log.tick(5000);
  TEST_ASSERT_EQUAL(0, st.appends);
  log.configure(false, 5, 1 << 20, 6000);
  TEST_ASSERT_EQUAL(2, (int)st.lines("power_00001.csv"));
  TEST_ASSERT_FALSE(log.enabled());
}

void test_new_boot_starts_the_next_file() {
  FakeStore st;
  st.files["power_00007.csv"] = "old\n";
  st.files["notes.txt"] = "not ours\n";
  PowerLog log(st);
  log.configure(true, 5, 1 << 20, 0);
  log.sample(status(1, 500), 0);
  log.tick(5000);
  log.flush(5000);
  TEST_ASSERT_EQUAL_STRING("power_00008.csv", log.currentFile());
  TEST_ASSERT_EQUAL(1u, st.files.count("notes.txt"));
}

void test_size_limit_deletes_oldest_logs_first() {
  FakeStore st;
  st.files["power_00001.csv"] = std::string(400, 'x');
  st.files["power_00002.csv"] = std::string(400, 'x');
  st.files["other.txt"] = std::string(5000, 'x');  // not counted, never deleted
  PowerLog log(st);
  log.configure(true, 5, 900, 0);  // 800 used + this boot's first write
  log.sample(status(1, 500), 0);
  log.tick(5000);
  log.flush(5000);
  TEST_ASSERT_EQUAL(0u, st.files.count("power_00001.csv"));
  TEST_ASSERT_EQUAL(1u, st.files.count("power_00002.csv"));
  TEST_ASSERT_EQUAL(1u, st.files.count("power_00003.csv"));
  TEST_ASSERT_EQUAL(1u, st.files.count("other.txt"));
  TEST_ASSERT_FALSE(log.capped());
}

void test_size_limit_caps_this_boots_file_then_recovers() {
  FakeStore st;
  PowerLog log(st);
  log.configure(true, 5, 200, 0);
  uint32_t t = 0;
  for (int i = 0; i < 20; i++) {
    log.sample(status(1, 500), t);
    t += 5000;
    log.tick(t);
    log.flush(t);
  }
  TEST_ASSERT_TRUE(log.capped());
  TEST_ASSERT_LESS_OR_EQUAL(200, (int)st.get("power_00001.csv").size());
  // Deleted from the page: room again, and the file restarts with its header.
  st.remove("power_00001.csv");
  log.removed("power_00001.csv");
  log.sample(status(1, 500), t);
  t += 5000;
  log.tick(t);
  log.flush(t);
  TEST_ASSERT_FALSE(log.capped());
  TEST_ASSERT_TRUE(st.get("power_00001.csv").rfind(PowerLog::kHeader, 0) == 0);
  log.removed("power_09999.csv");  // someone else's: no effect
}

void test_peak_row_describes_what_was_running() {
  FakeStore st;
  PowerLog log(st);
  log.configure(true, 10, 1 << 20, 0);
  Peak p;
  p.atMs = 12345;
  p.ma = 18200;
  p.mv = 24000;
  p.vbatMv = 24100;
  RecentCommands rc;
  rc.note("Dome \"spin\"", 11000);
  rc.note("Leia", 12100);
  p.ctx.fillCommands(rc, 12345, PeakContext::kCommandWindowMs);
  p.ctx.driving = true;
  log.peak(1, p, 13000);
  Peak quiet;
  quiet.atMs = 40000;
  quiet.ma = 900;
  quiet.mv = 12000;
  quiet.vbatMv = 12100;
  log.peak(2, quiet, 41000);
  log.flush(41000);
  std::string f = st.get("power_00001.csv");
  TEST_ASSERT_TRUE(contains(f, "peak,,12.3,1,,,18200,24100,,436800,"
                               "\"Leia (0.2 s before); Dome 'spin' (1.3 s before) | drive stick in use; dome still\"\n"));
  TEST_ASSERT_TRUE(contains(f, "peak,,40.0,2,,,900,12100,,10800,\"no command in the last 10 s | drive idle; dome still\"\n"));
}

void test_a_full_buffer_writes_early() {
  FakeStore st;
  PowerLog log(st);
  log.configure(true, 10, 1 << 20, 0);
  Peak p;
  p.ma = 1000;
  p.mv = 24000;
  for (int i = 0; i < 40; i++) log.peak(1, p, 100);
  TEST_ASSERT_TRUE(st.appends > 0);  // didn't wait a minute
  TEST_ASSERT_TRUE(log.pending() < 2048);
}

// ---- PowerRecorder ---------------------------------------------------------------

struct Rig {
  FakeStore store;
  RecentCommands cmds;
  Motion motion;
  PowerRecorder rec{store, cmds, motion};
  PowerSystem sys;
  Rig() { sys.setObserver(&rec); }
  void feed(uint8_t circuit, int32_t ma, uint32_t now) { sys.ingest(status(circuit, ma), {LinkType::kSerial, 1}, now); }
};

void test_recorder_records_peaks_with_context_and_history() {
  Rig r;
  r.cmds.note("Scream", 900);
  r.motion.dome = true;
  r.feed(1, 2000, 1000);
  r.feed(1, 15000, 1200);
  r.rec.tick(6000, false, 10, 1 << 20);
  TEST_ASSERT_EQUAL(1, r.rec.peaks().count(1));
  const Peak *p = r.rec.peaks().at(1, 0);
  TEST_ASSERT_EQUAL(15000, p->ma);
  TEST_ASSERT_EQUAL(24000, p->mv);  // output voltage
  TEST_ASSERT_EQUAL_STRING("Scream", p->ctx.cmd[0]);
  TEST_ASSERT_TRUE(p->ctx.domeMoving);
  TEST_ASSERT_FALSE(p->ctx.driving);
  TEST_ASSERT_EQUAL(1, r.rec.history().count(1));
  TEST_ASSERT_EQUAL(15000, r.rec.history().at(1, 0)->maxMa);
  r.rec.resetPeaks();
  TEST_ASSERT_EQUAL(0, r.rec.peaks().count(1));
}

void test_recorder_logs_a_peak_once_its_surge_is_over() {
  Rig r;
  r.feed(1, 5000, 1000);
  r.feed(1, 8000, 1400);
  r.feed(1, 9000, 1800);
  r.rec.tick(2000, true, 10, 1 << 20);
  r.rec.tick(11700, true, 10, 1 << 20);  // < 10 s since the 9 A reading
  r.rec.log().flush(11700);
  TEST_ASSERT_FALSE(contains(r.store.get("power_00001.csv"), "peak,"));
  r.rec.tick(11800, true, 10, 1 << 20);
  r.rec.log().flush(11800);
  std::string f = r.store.get("power_00001.csv");
  TEST_ASSERT_TRUE(contains(f, "peak,,1.8,1,,,9000,"));
  TEST_ASSERT_FALSE(contains(f, ",8000,24000,"));  // the ramp isn't logged
}

void test_recorder_logs_the_previous_surge_when_a_new_one_starts() {
  Rig r;
  r.rec.tick(0, true, 10, 1 << 20);
  r.feed(2, 4000, 1000);
  r.feed(2, 6000, 12000);  // a new surge before any tick
  r.rec.log().flush(12000);
  TEST_ASSERT_TRUE(contains(r.store.get("power_00001.csv"), "peak,,1.0,2,,,4000,"));
}

void test_history_json_and_peaks_json() {
  Rig r;
  r.cmds.note("Leia \"message\"", 500);
  r.feed(1, 1000, 1000);
  r.feed(1, 7000, 1200);
  r.rec.tick(6000, false, 10, 1 << 20);
  r.feed(1, 2000, 7000);
  r.rec.tick(12000, false, 10, 1 << 20);
  String j = buildHistoryJson(r.rec, 1, 1800, 12000);
  TEST_ASSERT_TRUE(contains(j, "{\"circuit\":1,\"bucket_ms\":5000,\"points\":[[6000,1000,4000,7000,24100,64],[0,2000,2000,2000,24100,64]]"));
  TEST_ASSERT_TRUE(contains(j, "\"peaks\":[{\"age_ms\":10800,\"ma\":7000,\"mv\":24000,\"mw\":168000,"
                               "\"cmds\":[{\"name\":\"Leia \\\"message\\\"\",\"before_ms\":700}],"
                               "\"driving\":false,\"dome_moving\":false}]}"));
  // The range drops older points.
  j = buildHistoryJson(r.rec, 1, 5, 12000);
  TEST_ASSERT_TRUE(contains(j, "\"points\":[[0,2000,2000,2000,24100,64]]"));
  // A circuit with nothing.
  j = buildHistoryJson(r.rec, 2, 1800, 12000);
  TEST_ASSERT_TRUE(contains(j, "\"points\":[],\"peaks\":[]}"));
}

void test_history_json_unknown_voltage_and_charge_are_null() {
  Rig r;
  Reading x;
  x.circuit = 2;
  x.currentMa = 300;
  x.socPct = kSocUnknown;
  r.sys.ingest(x, {LinkType::kSerial, 1}, 100);
  r.rec.tick(5100, false, 10, 1 << 20);
  TEST_ASSERT_TRUE(contains(buildHistoryJson(r.rec, 2, 60, 5100), "[0,300,300,300,null,null]"));
}

void test_power_json_has_the_session_peak() {
  Rig r;
  r.feed(1, 9500, 100);
  String j = buildPowerJson(r.sys.model(), r.sys.policy(), r.sys.manager(), PowerLinksInfo(), 200,
                            &r.rec.peaks());
  TEST_ASSERT_TRUE(contains(j, "\"ma\":9500,\"peak_ma\":9500,"));
  TEST_ASSERT_TRUE(contains(j, "\"ma\":null,\"peak_ma\":null,"));  // circuit 2
  j = buildPowerJson(r.sys.model(), r.sys.policy(), r.sys.manager(), PowerLinksInfo(), 200);
  TEST_ASSERT_TRUE(contains(j, "\"ma\":9500,\"peak_ma\":null,"));
}

void test_power_log_json_lists_our_files_newest_first() {
  Rig r;
  r.store.files["power_00002.csv"] = std::string(300, 'x');
  r.store.files["power_00010.csv"] = std::string(50, 'x');
  r.store.files["readme.txt"] = "x";
  r.rec.tick(0, true, 10, 4096);
  String j = buildPowerLogJson(r.rec.log(), r.store, true, 15, 4096);
  TEST_ASSERT_TRUE(contains(j, "{\"enabled\":true,\"interval_s\":15,\"capped\":false,\"clock\":false,\"current\":\"\",\"max_bytes\":4096,"
                               "\"used_bytes\":350,\"files\":[{\"name\":\"power_00010.csv\",\"size\":50},"
                               "{\"name\":\"power_00002.csv\",\"size\":300}]}"));
}

void test_log_utc_clock_survives_millis_rollover() {
  FakeStore st;
  PowerLog log(st);
  log.configure(true, 5, 1 << 20, 0xFFFFE000u);
  // Clock synced at 0xFFFFF000u = 2026-12-09T16:40:05Z.
  log.setClock(1796834405000ull, 0xFFFFF000u);
  log.sample(status(1, 500), 0xFFFFF000u);
  // Peak 2 s before setClock -> 16:40:03Z.
  Peak p;
  p.atMs = 0xFFFFF000u - 2000u;
  p.ma = 9000;
  p.mv = 24000;
  p.vbatMv = 24100;
  log.peak(1, p, 0xFFFFF800u);
  // Sample tick +5000 ms after 0xFFFFF000u wraps across UINT32_MAX -> 0x00000388u, 16:40:10Z.
  log.tick(0x00000388u);
  log.flush(0x00000388u);
  std::string f = st.get("power_00001.csv");
  TEST_ASSERT_TRUE(contains(f, "peak,2026-12-09T16:40:03Z,"));
  TEST_ASSERT_TRUE(contains(f, "s,2026-12-09T16:40:10Z,"));
}

int main(int, char **) {
  UNITY_BEGIN();
  RUN_TEST(test_log_file_index_and_utc_time);
  RUN_TEST(test_browser_clock_is_parsed_and_checked);
  RUN_TEST(test_log_off_writes_nothing);
  RUN_TEST(test_log_batches_rows_and_writes_once_a_minute);
  RUN_TEST(test_log_uses_the_real_time_once_known);
  RUN_TEST(test_log_turning_off_writes_what_it_has);
  RUN_TEST(test_new_boot_starts_the_next_file);
  RUN_TEST(test_size_limit_deletes_oldest_logs_first);
  RUN_TEST(test_size_limit_caps_this_boots_file_then_recovers);
  RUN_TEST(test_peak_row_describes_what_was_running);
  RUN_TEST(test_a_full_buffer_writes_early);
  RUN_TEST(test_recorder_records_peaks_with_context_and_history);
  RUN_TEST(test_recorder_logs_a_peak_once_its_surge_is_over);
  RUN_TEST(test_recorder_logs_the_previous_surge_when_a_new_one_starts);
  RUN_TEST(test_history_json_and_peaks_json);
  RUN_TEST(test_history_json_unknown_voltage_and_charge_are_null);
  RUN_TEST(test_power_json_has_the_session_peak);
  RUN_TEST(test_power_log_json_lists_our_files_newest_first);
  RUN_TEST(test_log_utc_clock_survives_millis_rollover);
  return UNITY_END();
}
