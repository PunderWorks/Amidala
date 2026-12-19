// test_sequence_runner.cpp
// Fake-clock unit tests for include/sequence_runner.h (#351/#353).

#include <memory>
#include <string>
#include <vector>
#include <unity.h>

#include "arduino_mock.h"
#include "sequences/sequence_runner.h"

using namespace sequence_store;
using namespace sequence_runner;

struct RecordedCall {
  uint32_t atMs;
  std::string kind;
  std::string detail;
};

class FakeExecutor : public Executor {
public:
  bool motionStopped = false;
  bool domeStopped = false;
  uint8_t blockedServoIdx = 255;
  bool slowLink = false;
  bool capiEasing = true;
  const servo_store::NamedGroup *groupPtr = nullptr;
  uint32_t nowMs = 0;
  std::vector<RecordedCall> calls;

  bool isMotionStopped() override { return motionStopped; }
  bool isDomeStopped() override { return domeStopped; }
  bool isAmidalaServoFree(uint8_t idx) override { return idx != blockedServoIdx; }
  bool isCapiServoSlowLink(const char *board) override {
    (void)board;
    return slowLink;
  }
  bool supportsCapiEasing(const char *board) override {
    (void)board;
    return capiEasing;
  }
  const servo_store::NamedGroup *findServoGroup(const char *name) override {
    if (groupPtr && strcmp(groupPtr->name, name) == 0) return groupPtr;
    return nullptr;
  }

  void playNativeAudio(const char *ref) override {
    calls.push_back({nowMs, "audio_native", ref});
  }
  void playHcrWav(uint8_t channel, uint16_t wavNum) override {
    calls.push_back({nowMs, "audio_hcr", std::string(channel == 2 ? "B:" : "A:") + std::to_string(wavNum)});
  }
  void playHcrEmote(uint8_t emotion, uint8_t level) override {
    calls.push_back({nowMs, "audio_emote", std::to_string(emotion) + ":" + std::to_string(level)});
  }
  void moveAmidalaServo(uint8_t idx, int8_t startPct, uint8_t endPct,
                        uint32_t durationMs, EasingKind easing) override {
    calls.push_back({nowMs, "servo_amidala",
                     std::to_string(idx) + ":" + std::to_string(startPct) + "->" +
                         std::to_string(endPct) + "@" + std::to_string(durationMs) + ":" +
                         easingName(easing)});
  }
  void moveCapiServo(const char *board, uint8_t idx, uint8_t pct, bool hasMs, uint16_t ms,
                     EasingKind easing = EasingKind::kLinear) override {
    calls.push_back({nowMs, "servo_capi",
                     std::string(board) + ":" + std::to_string(idx) + "=" + std::to_string(pct) +
                         (hasMs ? ("@" + std::to_string(ms)) : "") +
                         (easing != EasingKind::kLinear ? (std::string(":") + easingName(easing)) : "")});
  }
  void moveCapiServoMask(const char *board, uint32_t mask, uint8_t pct, bool hasMs, uint16_t ms,
                         EasingKind easing = EasingKind::kLinear) override {
    calls.push_back({nowMs, "servo_capi_mask",
                     std::string(board) + ":" + std::to_string(mask) + "=" + std::to_string(pct) +
                         (hasMs ? ("@" + std::to_string(ms)) : "") +
                         (easing != EasingKind::kLinear ? (std::string(":") + easingName(easing)) : "")});
  }
  void moveManualServo(uint16_t id, uint8_t pct, uint16_t durationMs) override {
    calls.push_back({nowMs, "servo_manual",
                     std::to_string(id) + "=" + std::to_string(pct) + "@" + std::to_string(durationMs)});
  }
  void runDomeOp(DomeOp op, int16_t arg) override {
    calls.push_back({nowMs, "dome", std::string(domeOpName(op)) + ":" + std::to_string(arg)});
  }
  void sendCapiCmd(const char *board, const char *cmd) override {
    calls.push_back({nowMs, "capi", std::string(board) + ":" + cmd});
  }
  void sendSerialCmd(const char *cmd) override {
    calls.push_back({nowMs, "serial", cmd});
  }
  void homeCapiServos(const char *board) override {
    calls.push_back({nowMs, "servo_home", board ? board : ""});
  }
  void relaxCapiServos(const char *board) override {
    calls.push_back({nowMs, "servo_relax", board ? board : ""});
  }
  void runOnStopSequence(const char *seqName) override {
    calls.push_back({nowMs, "on_stop", seqName ? seqName : ""});
  }
};

void setUp(void) {}
void tearDown(void) {}

static Sequence makeParallelSeq() {
  const char *txt =
      "seq=ParallelShow\n"
      "track=0|audio|Audio\n"
      "track=1|anim|Panels\n"
      "track=2|anim|Lights\n"
      "ev=0|0|1000|audio_native|scream|Scream\n"
      "ev=1|0|400|servo|amidala|AMIDALA|2|0|100|ease-in-out|Open2\n"
      "ev=2|250|200|capi|ASTRO|DM:ALARM|Alarm\n"
      "ev=2|500|300|dome|goto|90|Dome90\n"
      "ev=1|800|200|serial|@0T1|Reset\n";
  Sequence seq;
  TEST_ASSERT_TRUE(SequenceStore::parseSingleSequence(txt, strlen(txt), seq));
  return seq;
}

void test_parallel_events_fire_on_time_and_complete() {
  std::unique_ptr<Runner> runner(new Runner());
  FakeExecutor exec;
  Sequence seq = makeParallelSeq();

  exec.nowMs = 1000;
  TEST_ASSERT_TRUE(runner->start(seq, exec.nowMs, exec));
  TEST_ASSERT_TRUE(runner->running());
  TEST_ASSERT_EQUAL_STRING("ParallelShow", runner->activeName());
  TEST_ASSERT_EQUAL_UINT32(1000, runner->totalMs());
  // Both t=0 events fired together on start.
  TEST_ASSERT_EQUAL(2, exec.calls.size());
  TEST_ASSERT_EQUAL_STRING("audio_native", exec.calls[0].kind.c_str());
  TEST_ASSERT_EQUAL_STRING("servo_amidala", exec.calls[1].kind.c_str());

  exec.nowMs = 1250;
  runner->tick(exec.nowMs, exec);
  TEST_ASSERT_EQUAL(3, exec.calls.size());
  TEST_ASSERT_EQUAL_STRING("capi", exec.calls[2].kind.c_str());

  exec.nowMs = 1500;
  runner->tick(exec.nowMs, exec);
  TEST_ASSERT_EQUAL(4, exec.calls.size());
  TEST_ASSERT_EQUAL_STRING("dome", exec.calls[3].kind.c_str());
  TEST_ASSERT_EQUAL(50, runner->progressPercent(exec.nowMs));

  exec.nowMs = 1800;
  runner->tick(exec.nowMs, exec);
  TEST_ASSERT_EQUAL(5, exec.calls.size());
  TEST_ASSERT_EQUAL_STRING("serial", exec.calls[4].kind.c_str());
  TEST_ASSERT_TRUE(runner->running());

  exec.nowMs = 2000;
  runner->tick(exec.nowMs, exec);
  TEST_ASSERT_FALSE(runner->running());
  TEST_ASSERT_EQUAL(StopReason::kCompleted, runner->lastStopReason());
}

void test_starting_second_sequence_cancels_first() {
  std::unique_ptr<Runner> runner(new Runner());
  FakeExecutor exec;
  Sequence seq1 = makeParallelSeq();

  const char *txt2 =
      "seq=Quick\n"
      "track=1|anim|A\n"
      "ev=1|0|100|serial|:SE01|S1\n";
  Sequence seq2;
  TEST_ASSERT_TRUE(SequenceStore::parseSingleSequence(txt2, strlen(txt2), seq2));

  exec.nowMs = 100;
  TEST_ASSERT_TRUE(runner->start(seq1, exec.nowMs, exec));
  uint8_t id1 = runner->runId();

  exec.nowMs = 200;
  TEST_ASSERT_TRUE(runner->start(seq2, exec.nowMs, exec));
  TEST_ASSERT_NOT_EQUAL(id1, runner->runId());
  TEST_ASSERT_EQUAL_STRING("Quick", runner->activeName());

  // Advancing past seq1's events does NOT fire seq1's remaining events.
  size_t countAfterStart2 = exec.calls.size();
  exec.nowMs = 1000;
  runner->tick(exec.nowMs, exec);
  TEST_ASSERT_FALSE(runner->running());
  TEST_ASSERT_EQUAL(countAfterStart2, exec.calls.size());
}

void test_estop_and_motor_locks_halt_without_firing_due_events() {
  std::unique_ptr<Runner> runner(new Runner());
  FakeExecutor exec;
  exec.blockedServoIdx = 2;  // channel 2 owned by motor
  exec.domeStopped = true;
  Sequence seq = makeParallelSeq();

  exec.nowMs = 100;
  TEST_ASSERT_TRUE(runner->start(seq, exec.nowMs, exec));
  // servo_amidala(2) was refused; only audio_native fired.
  TEST_ASSERT_EQUAL(1, exec.calls.size());
  TEST_ASSERT_EQUAL_STRING("audio_native", exec.calls[0].kind.c_str());

  // Dome event at t=500 skipped because dome is locked.
  exec.nowMs = 600;
  runner->tick(exec.nowMs, exec);
  TEST_ASSERT_EQUAL(2, exec.calls.size());  // only capi at 250 fired

  // E-stop active before t=800 event: stops runner immediately without firing @0T1.
  exec.motionStopped = true;
  exec.nowMs = 900;
  runner->tick(exec.nowMs, exec);
  TEST_ASSERT_FALSE(runner->running());
  TEST_ASSERT_EQUAL(StopReason::kEstop, runner->lastStopReason());
  TEST_ASSERT_EQUAL(2, exec.calls.size());
}

void test_remote_servo_linear_vs_eased_stepped_interpolation() {
  const char *txt =
      "seq=ServoEase\n"
      "track=1|anim|Panels\n"
      "ev=1|0|400|servo|capi|DOME|0|-1|100|linear|Lin\n"
      "ev=1|500|400|servo|capi|DOME|1|20|80|ease-in-out|Eased\n"
      "ev=1|1000|200|servo|manual||5|0|100|ease-out|Man\n";
  Sequence seq;
  TEST_ASSERT_TRUE(SequenceStore::parseSingleSequence(txt, strlen(txt), seq));

  std::unique_ptr<Runner> runner(new Runner());
  FakeExecutor exec;
  exec.nowMs = 0;
  TEST_ASSERT_TRUE(runner->start(seq, 0, exec));
  // Linear with startPct=-1 sends single native move with ms=400.
  TEST_ASSERT_EQUAL(1, exec.calls.size());
  TEST_ASSERT_EQUAL_STRING("DOME:0=100@400", exec.calls[0].detail.c_str());

  // Advance to 500ms: Eased move starts at 20% immediately.
  exec.nowMs = 500;
  runner->tick(exec.nowMs, exec);
  TEST_ASSERT_EQUAL(2, exec.calls.size());
  TEST_ASSERT_EQUAL_STRING("DOME:1=20", exec.calls[1].detail.c_str());

  // Step through 550..900ms in 50ms steps; final position must be exactly 80.
  for (uint32_t t = 550; t <= 900; t += 50) {
    exec.nowMs = t;
    runner->tick(t, exec);
  }
  TEST_ASSERT_TRUE(exec.calls.size() > 4);
  TEST_ASSERT_EQUAL_STRING("DOME:1=80", exec.calls.back().detail.c_str());

  // Advance to 1200ms: Manual servo ends at 100.
  for (uint32_t t = 1000; t <= 1250; t += 50) {
    exec.nowMs = t;
    runner->tick(t, exec);
  }
  TEST_ASSERT_FALSE(runner->running());
  TEST_ASSERT_EQUAL_STRING("5=100@0", exec.calls.back().detail.c_str());
}

void test_millis_32bit_rollover_across_uint32_max() {
  std::unique_ptr<Runner> runner(new Runner());
  FakeExecutor exec;
  Sequence seq = makeParallelSeq();  // totalMs = 1000

  uint32_t t0 = 0xFFFFFC18u;  // -1000 ms before rollover (wrap happens right at end!)
  exec.nowMs = t0;
  TEST_ASSERT_TRUE(runner->start(seq, t0, exec));
  TEST_ASSERT_TRUE(runner->running());

  exec.nowMs = t0 + 300u;  // 0xFFFFFD44u
  runner->tick(exec.nowMs, exec);
  TEST_ASSERT_EQUAL(3, exec.calls.size());

  exec.nowMs = t0 + 850u;  // 0xFFFFFF6Au
  runner->tick(exec.nowMs, exec);
  TEST_ASSERT_EQUAL(5, exec.calls.size());
  TEST_ASSERT_TRUE(runner->running());

  // Cross UINT32_MAX into small positive values!
  exec.nowMs = t0 + 1000u;  // 0x00000000u
  runner->tick(exec.nowMs, exec);
  TEST_ASSERT_FALSE(runner->running());
  TEST_ASSERT_EQUAL(StopReason::kCompleted, runner->lastStopReason());
}

void test_servo_op_and_lifecycle_hooks_with_rollover() {
  const char *txt =
      "seq=Show\n"
      "opt=pause_dome|1\n"
      "opt=home_on_stop|1\n"
      "opt=relax_on_end|1\n"
      "opt=on_stop|Reset All\n"
      "track=1|anim|Main\n"
      "ev=1|0|300|servo_op|home|ASTRO|Home ASTRO\n"
      "ev=1|65000|300|servo_op|relax|*|Relax All\n";
  Sequence seq;
  TEST_ASSERT_TRUE(SequenceStore::parseSingleSequence(txt, strlen(txt), seq));

  std::unique_ptr<Runner> runner(new Runner());
  FakeExecutor exec;

  // Start just before UINT32_MAX so the 60s dome pause refresh crosses wraparound.
  uint32_t t0 = 0xFFFF8000u;
  exec.nowMs = t0;
  TEST_ASSERT_TRUE(runner->start(seq, t0, exec));
  // Pause dome + t=0 servo_op home
  TEST_ASSERT_EQUAL(2, (int)exec.calls.size());
  TEST_ASSERT_EQUAL_STRING("dome", exec.calls[0].kind.c_str());
  TEST_ASSERT_EQUAL_STRING("pause:300", exec.calls[0].detail.c_str());
  TEST_ASSERT_EQUAL_STRING("servo_home", exec.calls[1].kind.c_str());
  TEST_ASSERT_EQUAL_STRING("ASTRO", exec.calls[1].detail.c_str());

  // 60s later (past UINT32_MAX rollover): dome pause refreshed
  exec.nowMs = t0 + 60000u;
  runner->tick(exec.nowMs, exec);
  TEST_ASSERT_EQUAL(3, (int)exec.calls.size());
  TEST_ASSERT_EQUAL_STRING("pause:300", exec.calls[2].detail.c_str());

  // Normal completion: fires relax op, resumes dome, triggers relaxOnEnd (no homeOnStop / onStop)
  exec.nowMs = t0 + 65300u;
  runner->tick(exec.nowMs, exec);
  TEST_ASSERT_FALSE(runner->running());
  TEST_ASSERT_EQUAL(StopReason::kCompleted, runner->lastStopReason());
  bool sawResume = false, sawRelaxAll = false, sawOnStop = false;
  for (const auto &c : exec.calls) {
    if (c.kind == "dome" && c.detail == "resume:0") sawResume = true;
    if (c.kind == "servo_relax" && c.detail == "*") sawRelaxAll = true;
    if (c.kind == "on_stop") sawOnStop = true;
  }
  TEST_ASSERT_TRUE(sawResume);
  TEST_ASSERT_TRUE(sawRelaxAll);
  TEST_ASSERT_FALSE(sawOnStop);

  // User stop: resumes dome, runs homeOnStop and onStop
  exec.calls.clear();
  exec.nowMs = 100;
  TEST_ASSERT_TRUE(runner->start(seq, 100, exec));
  runner->stop(StopReason::kUser, &exec);
  bool sawHomeAll = false;
  sawResume = false;
  sawOnStop = false;
  for (const auto &c : exec.calls) {
    if (c.kind == "dome" && c.detail == "resume:0") sawResume = true;
    if (c.kind == "servo_home" && c.detail == "*") sawHomeAll = true;
    if (c.kind == "on_stop" && c.detail == "Reset All") sawOnStop = true;
  }
  TEST_ASSERT_TRUE(sawResume);
  TEST_ASSERT_TRUE(sawHomeAll);
  TEST_ASSERT_TRUE(sawOnStop);

  // Cleanup run cannot trigger chained onStop
  exec.calls.clear();
  TEST_ASSERT_TRUE(runner->startCleanup(seq, 200, exec));
  runner->stop(StopReason::kUser, &exec);
  for (const auto &c : exec.calls) {
    TEST_ASSERT_TRUE(c.kind != "on_stop");
  }

  // E-stop skips servo home and onStop
  exec.calls.clear();
  TEST_ASSERT_TRUE(runner->start(seq, 300, exec));
  exec.calls.clear();
  exec.motionStopped = true;
  runner->tick(350, exec);
  TEST_ASSERT_FALSE(runner->running());
  TEST_ASSERT_EQUAL(StopReason::kEstop, runner->lastStopReason());
  TEST_ASSERT_EQUAL(0, (int)exec.calls.size());
}

void test_loop_region_repeats_anim_skips_audio_and_handles_coarse_tick_and_rollover() {
  const char *txt =
      "seq=LoopShow\n"
      "opt=pause_dome|1\n"
      "track=0|audio|Audio\n"
      "track=1|anim|Panels\n"
      "loop=1000|2000|3|Beat\n"
      "loop=3000|3500|2|Tag\n"
      "ev=0|0|5000|audio_native|cantina|Cantina\n"
      "ev=0|1100|500|audio_emote|0|0|OnceOnly\n"
      "ev=1|1000|200|serial|A|Beat A\n"
      "ev=1|1500|200|serial|B|Beat B\n"
      "ev=1|2200|100|serial|MID|Mid\n"
      "ev=1|3000|100|serial|TAG|Tag\n";
  Sequence seq;
  TEST_ASSERT_TRUE(SequenceStore::parseSingleSequence(txt, strlen(txt), seq));

  // Fine-grained run across UINT32_MAX rollover mid-loop.
  std::unique_ptr<Runner> runner(new Runner());
  FakeExecutor exec;
  uint32_t t0 = 0xFFFFF830u;  // 2000ms before wrap (loop 0 iter 1 wraps!)
  exec.nowMs = t0;
  TEST_ASSERT_TRUE(runner->start(seq, t0, exec));

  // Total wall duration: loop0 ends 4000, loop1 [3000..3500] shifts by +2000 -> [5000..5500] x2 -> 6000.
  TEST_ASSERT_EQUAL_UINT32(6000, runner->totalMs());

  for (uint32_t el = 100; el <= 6100; el += 100) {
    exec.nowMs = t0 + el;
    runner->tick(exec.nowMs, exec);
  }
  TEST_ASSERT_FALSE(runner->running());
  TEST_ASSERT_EQUAL(StopReason::kCompleted, runner->lastStopReason());

  int cntAudioNat = 0, cntEmote = 0, cntA = 0, cntB = 0, cntMid = 0, cntTag = 0;
  for (const auto &c : exec.calls) {
    if (c.kind == "audio_native") cntAudioNat++;
    if (c.kind == "audio_emote") cntEmote++;
    if (c.kind == "serial" && c.detail == "A") cntA++;
    if (c.kind == "serial" && c.detail == "B") cntB++;
    if (c.kind == "serial" && c.detail == "MID") cntMid++;
    if (c.kind == "serial" && c.detail == "TAG") cntTag++;
  }
  TEST_ASSERT_EQUAL(1, cntAudioNat);
  TEST_ASSERT_EQUAL(1, cntEmote);   // inside loop, but Track 0 fires ONLY on iteration 0!
  TEST_ASSERT_EQUAL(3, cntA);
  TEST_ASSERT_EQUAL(3, cntB);
  TEST_ASSERT_EQUAL(1, cntMid);
  TEST_ASSERT_EQUAL(2, cntTag);

  // Coarse tick jumping straight past loop 0 must still fire all 3 passes + MID.
  exec.calls.clear();
  exec.nowMs = 1000;
  TEST_ASSERT_TRUE(runner->start(seq, 1000, exec));
  exec.nowMs = 5300;  // elapsed = 4300 -> past loop0 (ends wall 4000) and past MID (wall 4200)
  runner->tick(exec.nowMs, exec);
  cntA = 0; cntB = 0; cntMid = 0; cntEmote = 0;
  for (const auto &c : exec.calls) {
    if (c.kind == "audio_emote") cntEmote++;
    if (c.kind == "serial" && c.detail == "A") cntA++;
    if (c.kind == "serial" && c.detail == "B") cntB++;
    if (c.kind == "serial" && c.detail == "MID") cntMid++;
  }
  TEST_ASSERT_EQUAL(1, cntEmote);
  TEST_ASSERT_EQUAL(3, cntA);
  TEST_ASSERT_EQUAL(3, cntB);
  TEST_ASSERT_EQUAL(1, cntMid);

  // Status JSON reports active loop state
  exec.nowMs = 1000 + 2500;  // inside loop0 iter 1 (tlMs=1500)
  String st = runner->buildStatusJson(exec.nowMs, false, "");
  TEST_ASSERT_NOT_NULL(strstr(st.c_str(), "\"timeline_ms\":1500"));
  TEST_ASSERT_NOT_NULL(strstr(st.c_str(), "\"loop_idx\":0"));
  TEST_ASSERT_NOT_NULL(strstr(st.c_str(), "\"loop_iter\":1"));

  // Stopping mid-loop resumes dome cleanly
  runner->stop(StopReason::kUser, &exec);
  bool sawResume = false;
  for (const auto &c : exec.calls) {
    if (c.kind == "dome" && c.detail == "resume:0") sawResume = true;
  }
  TEST_ASSERT_TRUE(sawResume);
}

void test_servo_group_mask_native_easing_v03_fallback_and_stagger_rollover() {
  servo_store::NamedGroup grp;
  strcpy(grp.name, "Pie Panels");
  TEST_ASSERT_TRUE(servo_store::ServoStore::parseMemberList("c:ASTRO:0,c:ASTRO:1,c:ASTRO:2",
                                                            grp.members, servo_store::kMaxGroupMembers, grp.memberCount));

  // Simultaneous group move with native easing (start_pct = -1, stagger = 0) emits ONE mask op!
  const char *simTxt =
      "seq=SimGroup\n"
      "track=0|audio|Audio\n"
      "track=1|anim|Pies\n"
      "ev=1|0|400|servo_group|Pie Panels|-1|100|ease-in-out|0|Open Pies\n";
  Sequence simSeq;
  TEST_ASSERT_TRUE(SequenceStore::parseSingleSequence(simTxt, strlen(simTxt), simSeq));
  std::unique_ptr<Runner> runner(new Runner());
  FakeExecutor exec;
  exec.groupPtr = &grp;
  exec.capiEasing = true;
  exec.nowMs = 100;
  TEST_ASSERT_TRUE(runner->start(simSeq, 100, exec));
  bool sawMask = false;
  for (const auto &c : exec.calls) {
    if (c.kind == "servo_capi_mask" && c.detail == "ASTRO:7=100@400:ease-in-out") sawMask = true;
  }
  TEST_ASSERT_TRUE(sawMask);

  // When board does not support native easing, falls back to stepped single moves.
  exec.calls.clear();
  exec.capiEasing = false;
  exec.nowMs = 1000;
  TEST_ASSERT_TRUE(runner->start(simSeq, 1000, exec));
  int maskCnt = 0;
  for (const auto &c : exec.calls) if (c.kind == "servo_capi_mask") maskCnt++;
  TEST_ASSERT_EQUAL(0, maskCnt);
  exec.nowMs = 1450;
  runner->tick(1450, exec);
  int singleEndCnt = 0;
  for (const auto &c : exec.calls) if (c.kind == "servo_capi" && c.detail.find("=100") != std::string::npos) singleEndCnt++;
  TEST_ASSERT_EQUAL(3, singleEndCnt);

  // Staggered wave crossing UINT32_MAX rollover fires member 0, 1, 2 at +0, +100, +200.
  const char *waveTxt =
      "seq=Wave\n"
      "track=0|audio|Audio\n"
      "track=1|anim|Pies\n"
      "ev=1|0|200|servo_group|Pie Panels|-1|100|ease-out|100|Pie Wave\n";
  Sequence waveSeq;
  TEST_ASSERT_TRUE(SequenceStore::parseSingleSequence(waveTxt, strlen(waveTxt), waveSeq));
  exec.calls.clear();
  exec.capiEasing = true;
  uint32_t t0 = 0xFFFFFF9Cu;  // 100ms before wrap!
  exec.nowMs = t0;
  TEST_ASSERT_TRUE(runner->start(waveSeq, t0, exec));
  TEST_ASSERT_EQUAL(1, (int)exec.calls.size());
  TEST_ASSERT_EQUAL_STRING("ASTRO:0=100@200:ease-out", exec.calls[0].detail.c_str());

  exec.nowMs = t0 + 100;  // exactly 0
  runner->tick(exec.nowMs, exec);
  TEST_ASSERT_EQUAL(2, (int)exec.calls.size());
  TEST_ASSERT_EQUAL_STRING("ASTRO:1=100@200:ease-out", exec.calls[1].detail.c_str());
  TEST_ASSERT_TRUE(runner->running());

  exec.nowMs = t0 + 200;  // 100 past wrap
  runner->tick(exec.nowMs, exec);
  TEST_ASSERT_EQUAL(3, (int)exec.calls.size());
  TEST_ASSERT_EQUAL_STRING("ASTRO:2=100@200:ease-out", exec.calls[2].detail.c_str());
  TEST_ASSERT_FALSE(runner->running());
}

int main(int argc, char **argv) {
  (void)argc; (void)argv;
  UNITY_BEGIN();
  RUN_TEST(test_parallel_events_fire_on_time_and_complete);
  RUN_TEST(test_starting_second_sequence_cancels_first);
  RUN_TEST(test_estop_and_motor_locks_halt_without_firing_due_events);
  RUN_TEST(test_remote_servo_linear_vs_eased_stepped_interpolation);
  RUN_TEST(test_millis_32bit_rollover_across_uint32_max);
  RUN_TEST(test_servo_op_and_lifecycle_hooks_with_rollover);
  RUN_TEST(test_loop_region_repeats_anim_skips_audio_and_handles_coarse_tick_and_rollover);
  RUN_TEST(test_servo_group_mask_native_easing_v03_fallback_and_stagger_rollover);
  return UNITY_END();
}
