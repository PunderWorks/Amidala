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
  uint8_t managedServoIdx = 255;
  uint32_t randCounter = 1;
  uint32_t randCalls = 0;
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
  bool isCapiServoManaged(const char *board, uint8_t idx) override {
    (void)board;
    return idx == managedServoIdx;
  }
  uint32_t randomUint32() override {
    randCalls++;
    randCounter = randCounter * 1664525u + 1013904223u;
    return randCounter;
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
  void runCapiAxis(const char *board, uint8_t index, AxisOp op,
                   int32_t value, bool hasSpeed, uint8_t speed) override {
    calls.push_back({nowMs, "axis",
                     std::string(board) + ":" + std::to_string(index) + ":" + axisOpName(op) +
                         ":" + std::to_string(value) + (hasSpeed ? ("@" + std::to_string(speed)) : "")});
  }
  void runCapiLight(const char *board, uint8_t index, LightOp op,
                    int32_t value) override {
    calls.push_back({nowMs, "light",
                     std::string(board) + ":" + std::to_string(index) + ":" + lightOpName(op) +
                         ":" + std::to_string(value)});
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
  void sendBridgeText(const char *bridge, const char *text, BridgeEol eol) override {
    calls.push_back({nowMs, "bridge", std::string(bridge) + ":" + bridgeEolName(eol) + ":" + text});
  }
  void homeCapiServos(const char *board) override {
    calls.push_back({nowMs, "servo_home", board ? board : ""});
  }
  void relaxCapiServos(const char *board) override {
    calls.push_back({nowMs, "servo_relax", board ? board : ""});
  }
  void homeAllServos() override {
    calls.push_back({nowMs, "servo_home_all", "*"});
  }
  void relaxAllServos() override {
    calls.push_back({nowMs, "servo_relax_all", "*"});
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
  // Always pauses random dome on start, plus both t=0 events fired together.
  TEST_ASSERT_EQUAL(3, exec.calls.size());
  TEST_ASSERT_EQUAL_STRING("dome", exec.calls[0].kind.c_str());
  TEST_ASSERT_EQUAL_STRING("pause:300", exec.calls[0].detail.c_str());
  TEST_ASSERT_EQUAL_STRING("audio_native", exec.calls[1].kind.c_str());
  TEST_ASSERT_EQUAL_STRING("servo_amidala", exec.calls[2].kind.c_str());

  exec.nowMs = 1250;
  runner->tick(exec.nowMs, exec);
  TEST_ASSERT_EQUAL(4, exec.calls.size());
  TEST_ASSERT_EQUAL_STRING("capi", exec.calls[3].kind.c_str());

  exec.nowMs = 1500;
  runner->tick(exec.nowMs, exec);
  TEST_ASSERT_EQUAL(5, exec.calls.size());
  TEST_ASSERT_EQUAL_STRING("dome", exec.calls[4].kind.c_str());
  TEST_ASSERT_EQUAL(50, runner->progressPercent(exec.nowMs));

  exec.nowMs = 1800;
  runner->tick(exec.nowMs, exec);
  TEST_ASSERT_EQUAL(6, exec.calls.size());
  TEST_ASSERT_EQUAL_STRING("serial", exec.calls[5].kind.c_str());
  TEST_ASSERT_TRUE(runner->running());

  exec.nowMs = 2000;
  runner->tick(exec.nowMs, exec);
  TEST_ASSERT_FALSE(runner->running());
  TEST_ASSERT_EQUAL(StopReason::kCompleted, runner->lastStopReason());
  TEST_ASSERT_EQUAL_STRING("resume:0", exec.calls.back().detail.c_str());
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

  // Advancing past seq1's events does NOT fire seq1's remaining events; only seq2's dome resume fires.
  size_t countAfterStart2 = exec.calls.size();
  exec.nowMs = 1000;
  runner->tick(exec.nowMs, exec);
  TEST_ASSERT_FALSE(runner->running());
  TEST_ASSERT_EQUAL(countAfterStart2 + 1, exec.calls.size());
  TEST_ASSERT_EQUAL_STRING("dome", exec.calls.back().kind.c_str());
  TEST_ASSERT_EQUAL_STRING("resume:0", exec.calls.back().detail.c_str());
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
  // Always pauses dome + linear move with startPct=-1 sends single native move with ms=400.
  TEST_ASSERT_EQUAL(2, exec.calls.size());
  TEST_ASSERT_EQUAL_STRING("pause:300", exec.calls[0].detail.c_str());
  TEST_ASSERT_EQUAL_STRING("DOME:0=100@400", exec.calls[1].detail.c_str());

  // Advance to 500ms: Eased move starts at 20% immediately.
  exec.nowMs = 500;
  runner->tick(exec.nowMs, exec);
  TEST_ASSERT_EQUAL(3, exec.calls.size());
  TEST_ASSERT_EQUAL_STRING("DOME:1=20", exec.calls[2].detail.c_str());

  // Step through 550..900ms in 50ms steps; final position must be exactly 80.
  for (uint32_t t = 550; t <= 900; t += 50) {
    exec.nowMs = t;
    runner->tick(t, exec);
  }
  TEST_ASSERT_TRUE(exec.calls.size() > 5);
  TEST_ASSERT_EQUAL_STRING("DOME:1=80", exec.calls.back().detail.c_str());

  // Advance to 1200ms: Manual servo ends at 100, then dome resumes.
  for (uint32_t t = 1000; t <= 1250; t += 50) {
    exec.nowMs = t;
    runner->tick(t, exec);
  }
  TEST_ASSERT_FALSE(runner->running());
  bool sawManualEnd = false;
  for (const auto &c : exec.calls) {
    if (c.kind == "servo_manual" && c.detail == "5=100@0") sawManualEnd = true;
  }
  TEST_ASSERT_TRUE(sawManualEnd);
  TEST_ASSERT_EQUAL_STRING("resume:0", exec.calls.back().detail.c_str());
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
  TEST_ASSERT_EQUAL(4, exec.calls.size());

  exec.nowMs = t0 + 850u;  // 0xFFFFFF6Au
  runner->tick(exec.nowMs, exec);
  TEST_ASSERT_EQUAL(6, exec.calls.size());
  TEST_ASSERT_TRUE(runner->running());

  // Cross UINT32_MAX into small positive values!
  exec.nowMs = t0 + 1000u;  // 0x00000000u
  runner->tick(exec.nowMs, exec);
  TEST_ASSERT_FALSE(runner->running());
  TEST_ASSERT_EQUAL(StopReason::kCompleted, runner->lastStopReason());
}

void test_servo_op_and_lifecycle_hooks_with_rollover() {
  // No opt=pause_dome line needed: random dome is always paused during sequences.
  const char *txt =
      "seq=Show\n"
      "opt=home_on_stop|1\n"
      "opt=relax_on_end|1\n"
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

  // Normal completion: fires relax op, resumes dome, triggers relaxAllServos (no homeAllServos)
  exec.nowMs = t0 + 65300u;
  runner->tick(exec.nowMs, exec);
  TEST_ASSERT_FALSE(runner->running());
  TEST_ASSERT_EQUAL(StopReason::kCompleted, runner->lastStopReason());
  bool sawResume = false, sawRelaxAll = false, sawHomeAll = false;
  for (const auto &c : exec.calls) {
    if (c.kind == "dome" && c.detail == "resume:0") sawResume = true;
    if (c.kind == "servo_relax_all" && c.detail == "*") sawRelaxAll = true;
    if (c.kind == "servo_home_all") sawHomeAll = true;
  }
  TEST_ASSERT_TRUE(sawResume);
  TEST_ASSERT_TRUE(sawRelaxAll);
  TEST_ASSERT_FALSE(sawHomeAll);

  // User stop: resumes dome, runs homeAllServos (no relaxAllServos)
  exec.calls.clear();
  exec.nowMs = 100;
  TEST_ASSERT_TRUE(runner->start(seq, 100, exec));
  runner->stop(StopReason::kUser, &exec);
  sawHomeAll = false;
  sawResume = false;
  sawRelaxAll = false;
  for (const auto &c : exec.calls) {
    if (c.kind == "dome" && c.detail == "resume:0") sawResume = true;
    if (c.kind == "servo_home_all" && c.detail == "*") sawHomeAll = true;
    if (c.kind == "servo_relax_all") sawRelaxAll = true;
  }
  TEST_ASSERT_TRUE(sawResume);
  TEST_ASSERT_TRUE(sawHomeAll);
  TEST_ASSERT_FALSE(sawRelaxAll);

  // When dome is locked, start does not emit dome pause or resume.
  exec.calls.clear();
  exec.domeStopped = true;
  TEST_ASSERT_TRUE(runner->start(seq, 200, exec));
  runner->stop(StopReason::kUser, &exec);
  for (const auto &c : exec.calls) {
    TEST_ASSERT_TRUE(c.kind != "dome");
  }
  exec.domeStopped = false;

  // E-stop skips servo home and dome resume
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
  TEST_ASSERT_EQUAL(2, (int)exec.calls.size());
  TEST_ASSERT_EQUAL_STRING("pause:300", exec.calls[0].detail.c_str());
  TEST_ASSERT_EQUAL_STRING("ASTRO:0=100@200:ease-out", exec.calls[1].detail.c_str());

  exec.nowMs = t0 + 100;  // exactly 0
  runner->tick(exec.nowMs, exec);
  TEST_ASSERT_EQUAL(3, (int)exec.calls.size());
  TEST_ASSERT_EQUAL_STRING("ASTRO:1=100@200:ease-out", exec.calls[2].detail.c_str());
  TEST_ASSERT_TRUE(runner->running());

  exec.nowMs = t0 + 200;  // 100 past wrap
  runner->tick(exec.nowMs, exec);
  TEST_ASSERT_EQUAL(5, (int)exec.calls.size());
  TEST_ASSERT_EQUAL_STRING("ASTRO:2=100@200:ease-out", exec.calls[3].detail.c_str());
  TEST_ASSERT_EQUAL_STRING("resume:0", exec.calls[4].detail.c_str());
  TEST_ASSERT_FALSE(runner->running());
}

void test_prng_determinism_and_bounds() {
  Prng a, b;
  a.seed(0);
  b.seed(0x6D2B79F5u);
  for (int i = 0; i < 20; i++) {
    TEST_ASSERT_EQUAL_UINT32(a.next(), b.next());
    uint32_t va = a.range(10, 20);
    uint32_t vb = b.range(10, 20);
    TEST_ASSERT_EQUAL_UINT32(va, vb);
    TEST_ASSERT_TRUE(va >= 10 && va <= 20);
  }
  TEST_ASSERT_EQUAL_UINT32(7, a.range(7, 7));
  TEST_ASSERT_EQUAL_UINT32(9, a.range(9, 4));
}

void test_random_subset_seeded_reproducible_skips_managed_and_respects_bounds() {
  servo_store::NamedGroup grp;
  strcpy(grp.name, "Pie Panels");
  TEST_ASSERT_TRUE(servo_store::ServoStore::parseMemberList(
      "c:ASTRO:0,c:ASTRO:1,~c:ASTRO:2,c:ASTRO:3,c:ASTRO:4",
      grp.members, servo_store::kMaxGroupMembers, grp.memberCount));

  const char *txt =
      "seq=SubSeq\n"
      "track=0|audio|Audio\n"
      "track=1|anim|Pies\n"
      "ev=1|0|400|servo_group|Pie Panels|-1|100|ease-out|50|Sub|subset|3|40|90|100|800\n";
  Sequence seq;
  TEST_ASSERT_TRUE(SequenceStore::parseSingleSequence(txt, strlen(txt), seq));

  std::unique_ptr<Runner> runner(new Runner());
  auto runSeed = [&](uint32_t seed, std::vector<RecordedCall> &outCalls, uint32_t &liveCalls) {
    FakeExecutor exec;
    exec.groupPtr = &grp;
    exec.managedServoIdx = 4;  // must never be picked
    exec.nowMs = 1000;
    TEST_ASSERT_TRUE(runner->start(seq, exec.nowMs, exec, seed));
    for (uint32_t dt = 50; dt <= 1500; dt += 50) {
      exec.nowMs = 1000 + dt;
      runner->tick(exec.nowMs, exec);
    }
    outCalls.clear();
    for (const auto &c : exec.calls) {
      if (c.kind != "dome") outCalls.push_back(c);
    }
    liveCalls = exec.randCalls;
  };

  std::vector<RecordedCall> run1, run2, liveRun;
  uint32_t live1 = 0, live2 = 0, live3 = 0;
  runSeed(4242, run1, live1);
  runSeed(4242, run2, live2);
  TEST_ASSERT_EQUAL_UINT32(0, live1);
  TEST_ASSERT_EQUAL_UINT32(0, live2);
  TEST_ASSERT_EQUAL(3, (int)run1.size());
  TEST_ASSERT_EQUAL(3, (int)run2.size());
  for (size_t i = 0; i < run1.size(); i++) {
    TEST_ASSERT_EQUAL_UINT32(run1[i].atMs, run2[i].atMs);
    TEST_ASSERT_EQUAL_STRING(run1[i].detail.c_str(), run2[i].detail.c_str());
    TEST_ASSERT_TRUE(run1[i].detail.find("ASTRO:4") == std::string::npos);
  }
  // Ensure all 3 picked servos are unique.
  TEST_ASSERT_TRUE(run1[0].detail.substr(0, 7) != run1[1].detail.substr(0, 7));
  TEST_ASSERT_TRUE(run1[0].detail.substr(0, 7) != run1[2].detail.substr(0, 7));
  TEST_ASSERT_TRUE(run1[1].detail.substr(0, 7) != run1[2].detail.substr(0, 7));

  // Live hardware RNG path (seed == 0) calls Executor::randomUint32().
  runSeed(0, liveRun, live3);
  TEST_ASSERT_TRUE(live3 > 0);
  TEST_ASSERT_EQUAL(3, (int)liveRun.size());
}

void test_random_flutter_window_pairs_open_close_rolls_over_and_aborts_on_estop() {
  servo_store::NamedGroup grp;
  strcpy(grp.name, "Lower Panels");
  TEST_ASSERT_TRUE(servo_store::ServoStore::parseMemberList(
      "c:ASTRO:0,c:ASTRO:1,c:ASTRO:2",
      grp.members, servo_store::kMaxGroupMembers, grp.memberCount));

  const char *txt =
      "seq=FlutSeq\n"
      "track=0|audio|Audio\n"
      "track=1|anim|Lowers\n"
      "ev=1|0|1000|servo_group|Lower Panels|0|100|linear|150|Flut|flutter|0|50|100|200|150\n";
  Sequence seq;
  TEST_ASSERT_TRUE(SequenceStore::parseSingleSequence(txt, strlen(txt), seq));

  std::unique_ptr<Runner> runner(new Runner());
  FakeExecutor exec;
  exec.groupPtr = &grp;
  // Cross UINT32_MAX during the flutter window!
  uint32_t t0 = 0xFFFFFE00u;  // 512 ms before wrap
  exec.nowMs = t0;
  TEST_ASSERT_TRUE(runner->start(seq, t0, exec, 777));
  for (uint32_t dt = 50; dt <= 1500; dt += 50) {
    exec.nowMs = t0 + dt;
    runner->tick(exec.nowMs, exec);
  }
  TEST_ASSERT_FALSE(runner->running());

  int opens = 0, closes = 0;
  std::string prevOpenServo;
  for (const auto &c : exec.calls) {
    if (c.kind != "servo_capi") continue;
    if (c.detail.find("=0@") != std::string::npos) {
      closes++;
    } else {
      opens++;
      std::string srv = c.detail.substr(0, 7);
      TEST_ASSERT_TRUE(srv != prevOpenServo);  // never repeats back-to-back with 3 panels
      prevOpenServo = srv;
    }
  }
  TEST_ASSERT_TRUE(opens >= 3);
  TEST_ASSERT_EQUAL(opens, closes);  // every open paired with a close!

  // E-stop mid-flutter aborts cleanly without firing further moves.
  exec.calls.clear();
  exec.motionStopped = false;
  exec.nowMs = 1000;
  TEST_ASSERT_TRUE(runner->start(seq, 1000, exec, 777));
  size_t countAtAbort = exec.calls.size();
  exec.motionStopped = true;
  exec.nowMs = 1200;
  runner->tick(exec.nowMs, exec);
  TEST_ASSERT_FALSE(runner->running());
  TEST_ASSERT_EQUAL(StopReason::kEstop, runner->lastStopReason());
  TEST_ASSERT_EQUAL(countAtAbort, exec.calls.size());
}

void test_loop_region_with_random_subset_rerolls_each_iteration() {
  servo_store::NamedGroup grp;
  strcpy(grp.name, "Pie Panels");
  TEST_ASSERT_TRUE(servo_store::ServoStore::parseMemberList(
      "c:ASTRO:0,c:ASTRO:1,c:ASTRO:2,c:ASTRO:3",
      grp.members, servo_store::kMaxGroupMembers, grp.memberCount));

  const char *txt =
      "seq=LoopRand\n"
      "track=0|audio|Audio\n"
      "track=1|anim|Pies\n"
      "loop=0|500|4|Spin\n"
      "ev=1|0|200|servo_group|Pie Panels|-1|100|linear|0|Pick|subset|1|20|100|0|0\n";
  Sequence seq;
  TEST_ASSERT_TRUE(SequenceStore::parseSingleSequence(txt, strlen(txt), seq));

  std::unique_ptr<Runner> runner(new Runner());
  FakeExecutor exec;
  exec.groupPtr = &grp;
  exec.nowMs = 100;
  TEST_ASSERT_TRUE(runner->start(seq, 100, exec, 99));
  for (uint32_t dt = 50; dt <= 2500; dt += 50) {
    exec.nowMs = 100 + dt;
    runner->tick(exec.nowMs, exec);
  }
  std::vector<RecordedCall> servoCalls;
  for (const auto &c : exec.calls) {
    if (c.kind != "dome") servoCalls.push_back(c);
  }
  TEST_ASSERT_EQUAL(4, (int)servoCalls.size());
  bool anyDifferent = false;
  for (size_t i = 1; i < servoCalls.size(); i++) {
    if (servoCalls[i].detail != servoCalls[0].detail) anyDifferent = true;
  }
  TEST_ASSERT_TRUE(anyDifferent);
}

void test_axis_events_fire_and_respect_motion_stop() {
  const char *txt =
      "seq=AxisRun\n"
      "track=0|audio|Audio\n"
      "track=1|anim|Axes\n"
      "ev=1|0|1000|axis|PERI|0|move|100|50|Lift\n"
      "ev=1|200|500|axis|PERI|1|vel|0|-1|StopSpin\n"
      "ev=1|300|300|axis|PERI|*|stop|0|-1|StopAll\n";
  Sequence seq;
  TEST_ASSERT_TRUE(SequenceStore::parseSingleSequence(txt, strlen(txt), seq));

  std::unique_ptr<Runner> runner(new Runner());
  FakeExecutor exec;
  exec.nowMs = 0;
  TEST_ASSERT_TRUE(runner->start(seq, 0, exec));
  runner->tick(0, exec);
  runner->tick(200, exec);
  runner->tick(300, exec);

  std::vector<RecordedCall> axisCalls;
  for (const auto &c : exec.calls) {
    if (c.kind == "axis") axisCalls.push_back(c);
  }
  TEST_ASSERT_EQUAL(3, (int)axisCalls.size());
  TEST_ASSERT_EQUAL_STRING("PERI:0:move:100@50", axisCalls[0].detail.c_str());
  TEST_ASSERT_EQUAL_STRING("PERI:1:vel:0", axisCalls[1].detail.c_str());
  TEST_ASSERT_EQUAL_STRING("PERI:255:stop:0", axisCalls[2].detail.c_str());
}

void test_bridge_events_fire_on_time() {
  const char *txt =
      "seq=BridgeRun\n"
      "track=1|anim|PSI\n"
      "ev=1|0|300|bridge|dome-front-psi|auto|4T6|20|Leia\n"
      "ev=1|200|300|bridge|body-hcr|none|<SH1>|Hello\n";
  Sequence seq;
  TEST_ASSERT_TRUE(SequenceStore::parseSingleSequence(txt, strlen(txt), seq));
  std::unique_ptr<Runner> runner(new Runner());
  FakeExecutor exec;
  TEST_ASSERT_TRUE(runner->start(seq, 0, exec));
  runner->tick(0, exec);
  runner->tick(100, exec);
  std::vector<RecordedCall> bridgeCalls;
  for (const auto &c : exec.calls)
    if (c.kind == "bridge") bridgeCalls.push_back(c);
  TEST_ASSERT_EQUAL(1, (int)bridgeCalls.size());
  runner->tick(200, exec);
  bridgeCalls.clear();
  for (const auto &c : exec.calls)
    if (c.kind == "bridge") bridgeCalls.push_back(c);
  TEST_ASSERT_EQUAL(2, (int)bridgeCalls.size());
  TEST_ASSERT_EQUAL_STRING("dome-front-psi:auto:4T6|20", bridgeCalls[0].detail.c_str());
  TEST_ASSERT_EQUAL_STRING("body-hcr:none:<SH1>", bridgeCalls[1].detail.c_str());
}

void test_light_events_fire_on_time() {
  const char *txt =
      "seq=LightRun\n"
      "track=0|audio|Audio\n"
      "track=1|anim|Lights\n"
      "ev=1|0|300|light|PERI|*|power|0|Blackout\n"
      "ev=1|100|300|light|PERI|0|color|0A84FF|Blue\n"
      "ev=1|200|300|light|PERI|0|mode|R|Random\n";
  Sequence seq;
  TEST_ASSERT_TRUE(SequenceStore::parseSingleSequence(txt, strlen(txt), seq));

  std::unique_ptr<Runner> runner(new Runner());
  FakeExecutor exec;
  TEST_ASSERT_TRUE(runner->start(seq, 0, exec));
  runner->tick(0, exec);
  runner->tick(100, exec);
  runner->tick(200, exec);

  std::vector<RecordedCall> lightCalls;
  for (const auto &c : exec.calls) {
    if (c.kind == "light") lightCalls.push_back(c);
  }
  TEST_ASSERT_EQUAL(3, (int)lightCalls.size());
  TEST_ASSERT_EQUAL_STRING("PERI:255:power:0", lightCalls[0].detail.c_str());
  TEST_ASSERT_EQUAL_STRING("PERI:0:color:689407", lightCalls[1].detail.c_str());
  TEST_ASSERT_EQUAL_STRING("PERI:0:mode:-1", lightCalls[2].detail.c_str());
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
  RUN_TEST(test_prng_determinism_and_bounds);
  RUN_TEST(test_random_subset_seeded_reproducible_skips_managed_and_respects_bounds);
  RUN_TEST(test_random_flutter_window_pairs_open_close_rolls_over_and_aborts_on_estop);
  RUN_TEST(test_loop_region_with_random_subset_rerolls_each_iteration);
  RUN_TEST(test_axis_events_fire_and_respect_motion_stop);
  RUN_TEST(test_light_events_fire_on_time);
  RUN_TEST(test_bridge_events_fire_on_time);
  return UNITY_END();
}
