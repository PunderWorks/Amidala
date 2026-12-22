// sequence_runner.h
// Non-blocking timeline sequence runner (#351/#353).
//
// Plays one sequence_store::Sequence at a time using a caller-supplied
// millisecond clock (millis()) and Executor interface:
// - Fires all events due on the current tick together.
// - Never blocks loop().
// - Aborts immediately on e-stop / MotorLock without sending further commands
//   or undoing prior moves.
// - Handles Amidala local servos via Executor::moveAmidalaServo (which passes
//   start/end % and easing to ReelTwo ServoDispatch) and CAPI/Manual remote
//   servos via native timed moves or stepped easing interpolation.
// - Strictly 32-bit millis() rollover-safe (unsigned subtraction only).
//
// Pure C++ (no Arduino/SD/CAN dependencies), unit-tested with a fake clock.
#pragma once

#include <math.h>
#include <stdint.h>
#include <string.h>

#include "core/json_text.h"
#include "sequences/sequence_store.h"
#include "servos/servo_group_dispatch.h"
#include "servos/servo_store.h"

namespace sequence_runner {

enum class StopReason : uint8_t {
  kNone = 0,
  kCompleted = 1,
  kUser = 2,
  kReplaced = 3,
  kEstop = 4,
};

inline const char *stopReasonName(StopReason r) {
  switch (r) {
    case StopReason::kNone: return "";
    case StopReason::kCompleted: return "completed";
    case StopReason::kUser: return "stopped";
    case StopReason::kReplaced: return "replaced";
    case StopReason::kEstop: return "estop";
  }
  return "";
}

inline float ease(sequence_store::EasingKind kind, float u) {
  if (u <= 0.0f) return 0.0f;
  if (u >= 1.0f) return 1.0f;
  switch (kind) {
    case sequence_store::EasingKind::kLinear:
      return u;
    case sequence_store::EasingKind::kEaseIn:
      return u * u;
    case sequence_store::EasingKind::kEaseOut:
      return 1.0f - (1.0f - u) * (1.0f - u);
    case sequence_store::EasingKind::kEaseInOut:
      if (u < 0.5f) return 2.0f * u * u;
      return 1.0f - (-2.0f * u + 2.0f) * (-2.0f * u + 2.0f) * 0.5f;
    case sequence_store::EasingKind::kBounceOut: {
      const float n1 = 7.5625f;
      const float d1 = 2.75f;
      if (u < 1.0f / d1) return n1 * u * u;
      if (u < 2.0f / d1) {
        u -= 1.5f / d1;
        return n1 * u * u + 0.75f;
      }
      if (u < 2.5f / d1) {
        u -= 2.25f / d1;
        return n1 * u * u + 0.9375f;
      }
      u -= 2.625f / d1;
      return n1 * u * u + 0.984375f;
    }
  }
  return u;
}

// Lightweight deterministic PRNG (xorshift32) for reproducible preview runs
// and native unit tests. Live hardware runs use Executor::randomUint32().
class Prng {
public:
  void seed(uint32_t s) { fState = s ? s : 0x6D2B79F5u; }

  uint32_t next() {
    uint32_t x = fState ? fState : 0x6D2B79F5u;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    fState = x;
    return x;
  }

  uint32_t range(uint32_t lo, uint32_t hi) {
    if (lo >= hi) return lo;
    return lo + (next() % ((hi - lo) + 1u));
  }

private:
  uint32_t fState = 0x6D2B79F5u;
};

class Executor {
public:
  virtual ~Executor() {}
  virtual bool isMotionStopped() = 0;
  virtual bool isDomeStopped() = 0;
  virtual bool isAmidalaServoFree(uint8_t idx) = 0;
  virtual bool isCapiServoSlowLink(const char *board) {
    (void)board;
    return true;
  }
  virtual bool supportsCapiEasing(const char *board) {
    (void)board;
    return true;
  }
  virtual bool isCapiServoManaged(const char *board, uint8_t idx) {
    (void)board;
    (void)idx;
    return false;
  }
  virtual bool isManualServoSlowLink(uint16_t id) {
    (void)id;
    return false;
  }
  virtual void playNativeAudio(const char *ref) = 0;
  virtual void playHcrWav(uint8_t channel, uint16_t wavNum) = 0;
  virtual void playHcrEmote(uint8_t emotion, uint8_t level) = 0;
  virtual void moveAmidalaServo(uint8_t idx, int8_t startPct, uint8_t endPct,
                                uint32_t durationMs, sequence_store::EasingKind easing) = 0;
  virtual void moveCapiServo(const char *board, uint8_t idx, uint8_t pct, bool hasMs, uint16_t ms,
                             sequence_store::EasingKind easing = sequence_store::EasingKind::kLinear) = 0;
  virtual void moveCapiServoMask(const char *board, uint32_t mask, uint8_t pct, bool hasMs, uint16_t ms,
                                 sequence_store::EasingKind easing = sequence_store::EasingKind::kLinear) {
    for (uint8_t bit = 0; bit < 32; bit++) {
      if ((mask & (1u << bit)) != 0) moveCapiServo(board, bit, pct, hasMs, ms, easing);
    }
  }
  virtual const servo_store::NamedGroup *findServoGroup(const char *name) {
    (void)name;
    return nullptr;
  }
  virtual void moveManualServo(uint16_t id, uint8_t pct, uint16_t durationMs) = 0;
  virtual void runDomeOp(sequence_store::DomeOp op, int16_t arg) = 0;
  virtual void sendCapiCmd(const char *board, const char *cmd) = 0;
  virtual void sendSerialCmd(const char *cmd) = 0;
  // Text to the DroidCANBridge labelled `bridge` (can_bridge_sender.h).
  virtual void sendBridgeText(const char *bridge, const char *text, sequence_store::BridgeEol eol) {
    (void)bridge; (void)text; (void)eol;
  }
  virtual void homeCapiServos(const char *board) { (void)board; }
  virtual void relaxCapiServos(const char *board) { (void)board; }
  virtual void homeAllServos() { homeCapiServos("*"); }
  virtual void relaxAllServos() { relaxCapiServos("*"); }
  virtual void runCapiAxis(const char *board, uint8_t index, sequence_store::AxisOp op,
                           int32_t value, bool hasSpeed, uint8_t speed) {
    (void)board; (void)index; (void)op; (void)value; (void)hasSpeed; (void)speed;
  }
  virtual void runCapiLight(const char *board, uint8_t index, sequence_store::LightOp op,
                            int32_t value) {
    (void)board; (void)index; (void)op; (void)value;
  }
  virtual void log(const char *msg) { (void)msg; }
  virtual uint32_t randomUint32() { return 0; }
};

class Runner {
public:
  static constexpr uint8_t kMaxRemoteMoves = 24;
  static constexpr uint8_t kMaxStaggeredMoves = 64;
  static constexpr uint8_t kMaxActiveFlutters = 8;
  static constexpr uint16_t kDefaultFlutterLegMs = 200;
  static constexpr uint16_t kMinFlutterLegMs = 50;
  static constexpr uint16_t kMaxFlutterLegMs = 5000;
  static constexpr uint32_t kFastStepMs = 50;
  static constexpr uint32_t kSlowStepMs = 100;
  static constexpr uint32_t kDomePauseRefreshMs = 60000u;

  Runner() { reset(); }

  void reset() {
    fActive.clear();
    fRunning = false;
    fDomePausedBySeq = false;
    fLastDomePauseMs = 0;
    fStartMs = 0;
    fTotalMs = 0;
    fNextEvent = 0;
    fNextLoop = 0;
    fLoopIter = 0;
    fRunId = 0;
    fLastStopReason = StopReason::kNone;
    fUseSeededRng = false;
    fPrng.seed(0);
    clearRemoteMoves();
    clearStaggeredMoves();
    clearFlutters();
  }

  bool start(const sequence_store::Sequence &seq, uint32_t nowMs, Executor &exec,
             uint32_t seed = 0) {
    return startInternal(seq, nowMs, exec, seed);
  }

  void stop(StopReason reason = StopReason::kUser, Executor *exec = nullptr) {
    const bool wasRunning = fRunning;
    const bool wasDomePaused = fDomePausedBySeq;
    const bool homeOnStop = fActive.homeOnStop;
    const bool relaxOnEnd = fActive.relaxOnEnd;

    fRunning = false;
    fDomePausedBySeq = false;
    fLastStopReason = reason;
    clearRemoteMoves();
    clearStaggeredMoves();
    clearFlutters();

    if (!wasRunning || !exec) return;

    if (wasDomePaused && reason != StopReason::kEstop && !exec->isDomeStopped()) {
      exec->runDomeOp(sequence_store::DomeOp::kResume, 0);
    }
    if (reason == StopReason::kCompleted && relaxOnEnd && !exec->isMotionStopped()) {
      exec->relaxAllServos();
    }
    if (reason == StopReason::kUser && homeOnStop && !exec->isMotionStopped()) {
      exec->homeAllServos();
    }
  }

  // Maps elapsed wall-clock ms to timeline ms and active loop state.
  static void wallToTimeline(const sequence_store::Sequence &seq, uint32_t elapsedMs,
                             uint32_t &outTimelineMs, int8_t &outLoopIdx, uint8_t &outLoopIter) {
    uint64_t priorExtra = 0;
    for (uint8_t i = 0; i < seq.loopCount; i++) {
      const sequence_store::LoopRegion &l = seq.loops[i];
      uint64_t loopWallStart = (uint64_t)l.startMs + priorExtra;
      uint64_t span = (uint64_t)(l.endMs - l.startMs);
      uint64_t loopWallTotal = span * (uint64_t)l.count;
      if ((uint64_t)elapsedMs < loopWallStart) {
        outTimelineMs = (uint32_t)((uint64_t)elapsedMs - priorExtra);
        outLoopIdx = -1;
        outLoopIter = 0;
        return;
      }
      if ((uint64_t)elapsedMs < loopWallStart + loopWallTotal) {
        uint64_t into = (uint64_t)elapsedMs - loopWallStart;
        outLoopIdx = (int8_t)i;
        outLoopIter = (uint8_t)(into / span);
        outTimelineMs = l.startMs + (uint32_t)(into % span);
        return;
      }
      priorExtra += (uint64_t)(l.count - 1u) * span;
    }
    uint64_t tl = (uint64_t)elapsedMs > priorExtra ? (uint64_t)elapsedMs - priorExtra : 0;
    outTimelineMs = tl > 0xFFFFFFFFULL ? 0xFFFFFFFFu : (uint32_t)tl;
    outLoopIdx = -1;
    outLoopIter = 0;
  }

  void tick(uint32_t nowMs, Executor &exec) {
    if (!fRunning) return;
    if (exec.isMotionStopped()) {
      stop(StopReason::kEstop, &exec);
      return;
    }

    if (fDomePausedBySeq && !exec.isDomeStopped() &&
        (uint32_t)(nowMs - fLastDomePauseMs) >= kDomePauseRefreshMs) {
      exec.runDomeOp(sequence_store::DomeOp::kPause, 300);
      fLastDomePauseMs = nowMs;
    }

    uint32_t elapsed = (uint32_t)(nowMs - fStartMs);
    uint32_t targetTlMs = 0;
    int8_t targetLoopIdx = -1;
    uint8_t targetLoopIter = 0;
    wallToTimeline(fActive, elapsed, targetTlMs, targetLoopIdx, targetLoopIter);

    while (fNextLoop < fActive.loopCount) {
      const sequence_store::LoopRegion &l = fActive.loops[fNextLoop];
      const bool targetAfterLoop =
          (targetLoopIdx < 0 && targetTlMs >= l.endMs) ||
          (targetLoopIdx > (int8_t)fNextLoop);
      if (targetAfterLoop) {
        while (fLoopIter < l.count) {
          if (!fireEventsUpTo(l.endMs, true, fLoopIter > 0, nowMs, exec)) return;
          if (fLoopIter + 1 < l.count) {
            rewindEventsTo(l.startMs);
          }
          fLoopIter++;
        }
        fNextLoop++;
        fLoopIter = 0;
        continue;
      }
      if (targetLoopIdx == (int8_t)fNextLoop) {
        while (fLoopIter < targetLoopIter) {
          if (!fireEventsUpTo(l.endMs, true, fLoopIter > 0, nowMs, exec)) return;
          rewindEventsTo(l.startMs);
          fLoopIter++;
        }
        if (!fireEventsUpTo(targetTlMs, false, fLoopIter > 0, nowMs, exec)) return;
        break;
      }
      // Target is before loop fNextLoop.
      if (!fireEventsUpTo(targetTlMs, false, false, nowMs, exec)) return;
      break;
    }
    if (fNextLoop >= fActive.loopCount) {
      if (!fireEventsUpTo(targetTlMs, false, false, nowMs, exec)) return;
    }

    tickFlutters(nowMs, exec);
    if (!fRunning) return;
    tickStaggeredMoves(nowMs, exec);
    tickRemoteMoves(nowMs, exec);

    if (fNextLoop >= fActive.loopCount && fNextEvent >= fActive.eventCount &&
        !hasActiveFlutter() && !hasActiveStaggeredMove() && !hasActiveRemoteMove() &&
        elapsed >= fTotalMs) {
      stop(StopReason::kCompleted, &exec);
    }
  }

  bool running() const { return fRunning; }
  const char *activeName() const { return fActive.name; }
  uint8_t runId() const { return fRunId; }
  StopReason lastStopReason() const { return fLastStopReason; }

  uint32_t elapsedMs(uint32_t nowMs) const {
    if (!fRunning) return 0;
    uint32_t e = (uint32_t)(nowMs - fStartMs);
    return e > fTotalMs ? fTotalMs : e;
  }

  uint32_t totalMs() const { return fRunning ? fTotalMs : 0; }

  int progressPercent(uint32_t nowMs) const {
    if (!fRunning) return -1;
    if (fTotalMs == 0) return 100;
    uint32_t e = elapsedMs(nowMs);
    uint32_t pct = (uint32_t)(((uint64_t)e * 100ULL) / (uint64_t)fTotalMs);
    return pct > 100 ? 100 : (int)pct;
  }

  String buildStatusJson(uint32_t nowMs, bool motionStopped, const char *motorStopWhy) const {
    uint32_t el = elapsedMs(nowMs);
    uint32_t tlMs = el;
    int8_t loopIdx = -1;
    uint8_t loopIter = 0;
    if (fRunning) {
      wallToTimeline(fActive, el, tlMs, loopIdx, loopIter);
    }
    String json;
    json.reserve(320);
    json += "{\"running\":";
    json += fRunning ? "true" : "false";
    json += ",\"active\":";
    json_text::appendString(json, fRunning ? fActive.name : "");
    json += ",\"run_id\":";
    json += String((unsigned)fRunId);
    json += ",\"elapsed_ms\":";
    json += String((unsigned long)el);
    json += ",\"timeline_ms\":";
    json += String((unsigned long)tlMs);
    json += ",\"loop_idx\":";
    json += String((int)loopIdx);
    json += ",\"loop_iter\":";
    json += String((unsigned)loopIter);
    json += ",\"total_ms\":";
    json += String((unsigned long)totalMs());
    json += ",\"progress_pct\":";
    json += String(progressPercent(nowMs));
    json += ",\"last_stop\":\"";
    json += stopReasonName(fLastStopReason);
    json += "\",\"stopped\":";
    json += motionStopped ? "true" : "false";
    json += ",\"stop_reason\":";
    json_text::appendString(json, motorStopWhy ? motorStopWhy : "");
    json += '}';
    return json;
  }

private:
  struct RemoteMove {
    bool active = false;
    sequence_store::ServoKind kind = sequence_store::ServoKind::kCapi;
    char board[sequence_store::kMaxBoardLen + 1] = {};
    uint16_t id = 0;
    uint8_t startPct = 0;
    uint8_t endPct = 0;
    uint8_t lastSentPct = 255;
    sequence_store::EasingKind easing = sequence_store::EasingKind::kLinear;
    uint32_t startMs = 0;
    uint32_t durationMs = 0;
    uint32_t lastStepMs = 0;
    uint32_t stepIntervalMs = kFastStepMs;
  };

  struct KnownPct {
    bool valid = false;
    sequence_store::ServoKind kind = sequence_store::ServoKind::kCapi;
    char board[sequence_store::kMaxBoardLen + 1] = {};
    uint16_t id = 0;
    uint8_t pct = 0;
  };

  struct StaggeredMove {
    bool active = false;
    servo_store::GroupMember member;
    int8_t startPct = -1;
    uint8_t endPct = 0;
    uint32_t durationMs = 0;
    sequence_store::EasingKind easing = sequence_store::EasingKind::kLinear;
    uint32_t originMs = 0;
    uint32_t delayMs = 0;
  };

  struct ActiveFlutter {
    bool active = false;
    char groupName[sequence_store::kMaxArgLen + 1] = {};
    uint32_t originMs = 0;
    uint32_t windowMs = 0;
    uint32_t nextPulseOriginMs = 0;
    uint32_t nextPulseDelayMs = 0;
    uint16_t stagMinMs = 0;
    uint16_t stagMaxMs = 0;
    uint16_t legMs = kDefaultFlutterLegMs;
    uint8_t minPct = 50;
    uint8_t maxPct = 100;
    uint8_t closePct = 0;
    sequence_store::EasingKind easing = sequence_store::EasingKind::kLinear;
    int8_t lastMemberIdx = -1;
  };

  void clearRemoteMoves() {
    for (uint8_t i = 0; i < kMaxRemoteMoves; i++) fRemoteMoves[i].active = false;
    for (uint8_t i = 0; i < kMaxRemoteMoves; i++) fKnownPcts[i].valid = false;
  }

  void clearStaggeredMoves() {
    for (uint8_t i = 0; i < kMaxStaggeredMoves; i++) fStaggered[i].active = false;
  }

  void clearFlutters() {
    for (uint8_t i = 0; i < kMaxActiveFlutters; i++) fFlutters[i].active = false;
  }

  bool hasActiveFlutter() const {
    for (uint8_t i = 0; i < kMaxActiveFlutters; i++) {
      if (fFlutters[i].active) return true;
    }
    return false;
  }

  uint32_t nextRand(Executor &exec) {
    return fUseSeededRng ? fPrng.next() : exec.randomUint32();
  }

  uint32_t randRange(Executor &exec, uint32_t lo, uint32_t hi) {
    if (lo >= hi) return lo;
    return lo + (nextRand(exec) % ((hi - lo) + 1u));
  }

  bool enqueueStaggered(const servo_store::GroupMember &member, int8_t startPct, uint8_t endPct,
                        uint32_t durationMs, sequence_store::EasingKind easing,
                        uint32_t originMs, uint32_t delayMs) {
    for (uint8_t k = 0; k < kMaxStaggeredMoves; k++) {
      if (!fStaggered[k].active) {
        StaggeredMove &sm = fStaggered[k];
        sm.active = true;
        sm.member = member;
        sm.startPct = startPct;
        sm.endPct = endPct;
        sm.durationMs = durationMs;
        sm.easing = easing;
        sm.originMs = originMs;
        sm.delayMs = delayMs;
        return true;
      }
    }
    return false;
  }

  bool memberHasPendingMove(const servo_store::GroupMember &m) const {
    for (uint8_t k = 0; k < kMaxStaggeredMoves; k++) {
      const StaggeredMove &sm = fStaggered[k];
      if (!sm.active) continue;
      if (sm.member.kind == m.kind && sm.member.id == m.id &&
          strcmp(sm.member.board, m.board) == 0) {
        return true;
      }
    }
    return false;
  }

  static uint8_t collectEligibleMembers(const servo_store::NamedGroup &g, Executor &exec,
                                        uint8_t *outIdx) {
    uint8_t n = 0;
    for (uint8_t i = 0; i < g.memberCount; i++) {
      const servo_store::GroupMember &m = g.members[i];
      if (m.kind == servo_store::MemberKind::kCapi && exec.isCapiServoManaged(m.board, (uint8_t)m.id)) {
        continue;
      }
      outIdx[n++] = i;
    }
    return n;
  }

  uint32_t pickFlutterDelay(const ActiveFlutter &fl, Executor &exec) {
    if (fl.stagMinMs == 0 && fl.stagMaxMs == 0) return fl.legMs;
    uint32_t lo = fl.stagMinMs;
    uint32_t hi = fl.stagMaxMs >= lo ? fl.stagMaxMs : lo;
    if (lo < 50u) lo = 50u;
    if (hi < lo) hi = lo;
    return randRange(exec, lo, hi);
  }

  void fireFlutterPulse(ActiveFlutter &fl, const servo_store::NamedGroup &g,
                        uint32_t nowMs, Executor &exec) {
    uint8_t eligible[servo_store::kMaxGroupMembers];
    uint8_t count = collectEligibleMembers(g, exec, eligible);
    if (count == 0) return;

    // Prefer panels not currently mid-pulse and not equal to lastMemberIdx.
    uint8_t candidates[servo_store::kMaxGroupMembers];
    uint8_t cCount = 0;
    for (uint8_t i = 0; i < count; i++) {
      uint8_t idx = eligible[i];
      if (count > 1 && (int8_t)idx == fl.lastMemberIdx) continue;
      if (memberHasPendingMove(g.members[idx])) continue;
      candidates[cCount++] = idx;
    }
    if (cCount == 0) {
      for (uint8_t i = 0; i < count; i++) {
        uint8_t idx = eligible[i];
        if (count > 1 && (int8_t)idx == fl.lastMemberIdx) continue;
        candidates[cCount++] = idx;
      }
    }
    if (cCount == 0) {
      candidates[cCount++] = eligible[0];
    }

    uint8_t picked = candidates[randRange(exec, 0, (uint32_t)(cCount - 1u))];
    fl.lastMemberIdx = (int8_t)picked;
    uint8_t openPct = (uint8_t)randRange(exec, fl.minPct, fl.maxPct);
    const servo_store::GroupMember &m = g.members[picked];
    dispatchSingleGroupMember(m, -1, openPct, fl.legMs, fl.easing, nowMs, exec);
    enqueueStaggered(m, -1, fl.closePct, fl.legMs, fl.easing, nowMs, fl.legMs);
  }

  void tickFlutters(uint32_t nowMs, Executor &exec) {
    for (uint8_t i = 0; i < kMaxActiveFlutters; i++) {
      ActiveFlutter &fl = fFlutters[i];
      if (!fl.active) continue;
      uint32_t elapsed = (uint32_t)(nowMs - fl.originMs);
      if (elapsed + fl.legMs >= fl.windowMs) {
        fl.active = false;
        continue;
      }
      if ((uint32_t)(nowMs - fl.nextPulseOriginMs) < fl.nextPulseDelayMs) continue;
      const servo_store::NamedGroup *g = exec.findServoGroup(fl.groupName);
      if (!g || g->memberCount == 0) {
        fl.active = false;
        continue;
      }
      fireFlutterPulse(fl, *g, nowMs, exec);
      fl.nextPulseOriginMs = nowMs;
      fl.nextPulseDelayMs = pickFlutterDelay(fl, exec);
      if (exec.isMotionStopped()) {
        stop(StopReason::kEstop, &exec);
        return;
      }
    }
  }

  bool hasActiveStaggeredMove() const {
    for (uint8_t i = 0; i < kMaxStaggeredMoves; i++) {
      if (fStaggered[i].active) return true;
    }
    return false;
  }

  bool hasActiveRemoteMove() const {
    for (uint8_t i = 0; i < kMaxRemoteMoves; i++) {
      if (fRemoteMoves[i].active) return true;
    }
    return false;
  }

  bool lookupKnownPct(sequence_store::ServoKind kind, const char *board, uint16_t id, uint8_t &outPct) const {
    for (uint8_t i = 0; i < kMaxRemoteMoves; i++) {
      const KnownPct &k = fKnownPcts[i];
      if (k.valid && k.kind == kind && k.id == id && strcmp(k.board, board) == 0) {
        outPct = k.pct;
        return true;
      }
    }
    return false;
  }

  void rememberPct(sequence_store::ServoKind kind, const char *board, uint16_t id, uint8_t pct) {
    int freeIdx = -1;
    for (uint8_t i = 0; i < kMaxRemoteMoves; i++) {
      KnownPct &k = fKnownPcts[i];
      if (k.valid && k.kind == kind && k.id == id && strcmp(k.board, board) == 0) {
        k.pct = pct;
        return;
      }
      if (!k.valid && freeIdx < 0) freeIdx = (int)i;
    }
    if (freeIdx >= 0) {
      KnownPct &k = fKnownPcts[freeIdx];
      k.valid = true;
      k.kind = kind;
      sequence_store::detail::copyStr(k.board, sizeof(k.board), board);
      k.id = id;
      k.pct = pct;
    }
  }

  void fireEvent(const sequence_store::Event &ev, uint32_t nowMs, Executor &exec) {
    switch (ev.type) {
      case sequence_store::EventType::kAudioNative:
        exec.playNativeAudio(ev.text);
        break;
      case sequence_store::EventType::kAudioHcrWav:
        exec.playHcrWav(ev.subKind, (uint16_t)ev.intArg);
        break;
      case sequence_store::EventType::kAudioHcrEmote:
        exec.playHcrEmote(ev.subKind, ev.subArg);
        break;
      case sequence_store::EventType::kServo:
        fireServoEvent(ev, nowMs, exec);
        break;
      case sequence_store::EventType::kDome:
        if (exec.isDomeStopped()) {
          exec.log("SEQ: skipped dome event (dome locked)");
        } else {
          exec.runDomeOp((sequence_store::DomeOp)ev.subKind, ev.intArg);
        }
        break;
      case sequence_store::EventType::kCapi:
        if (!sequence_store::isForbiddenCommand(ev.text)) {
          exec.sendCapiCmd(ev.board, ev.text);
        }
        break;
      case sequence_store::EventType::kSerial:
        if (!sequence_store::isForbiddenCommand(ev.text)) {
          exec.sendSerialCmd(ev.text);
        }
        break;
      case sequence_store::EventType::kBridge:
        exec.sendBridgeText(ev.board, ev.text, (sequence_store::BridgeEol)ev.subKind);
        break;
      case sequence_store::EventType::kServoOp:
        if ((sequence_store::ServoOp)ev.subKind == sequence_store::ServoOp::kRelax) {
          exec.relaxCapiServos(ev.board);
        } else {
          exec.homeCapiServos(ev.board);
        }
        break;
      case sequence_store::EventType::kServoGroup:
        fireServoGroupEvent(ev, nowMs, exec);
        break;
      case sequence_store::EventType::kAxis: {
        auto op = (sequence_store::AxisOp)ev.subKind;
        bool isStop = (op == sequence_store::AxisOp::kStop) ||
                      (op == sequence_store::AxisOp::kVel && ev.axisValue == 0);
        if (!isStop && exec.isMotionStopped()) break;
        bool hasSpd = ev.axisSpeed >= 0;
        exec.runCapiAxis(ev.board, (uint8_t)ev.intArg, op, ev.axisValue, hasSpd,
                         hasSpd ? (uint8_t)ev.axisSpeed : 0);
        break;
      }
      case sequence_store::EventType::kLight: {
        // Lights are not motion — fire even while MotorLock stops motion.
        auto op = (sequence_store::LightOp)ev.subKind;
        exec.runCapiLight(ev.board, (uint8_t)ev.intArg, op, ev.lightValue);
        break;
      }
    }
  }

  void fireServoEvent(const sequence_store::Event &ev, uint32_t nowMs, Executor &exec) {
    auto sk = (sequence_store::ServoKind)ev.subKind;
    auto easing = (sequence_store::EasingKind)ev.subArg;
    uint16_t sid = (uint16_t)ev.intArg;

    if (sk == sequence_store::ServoKind::kAmidala) {
      uint8_t idx = (uint8_t)sid;
      if (!exec.isAmidalaServoFree(idx)) {
        exec.log("SEQ: refused motor-owned Amidala servo");
        return;
      }
      exec.moveAmidalaServo(idx, ev.startPct, ev.endPct, ev.durationMs, easing);
      return;
    }

    startRemoteOrDirect(sk, ev.board, sid, ev.startPct, ev.endPct, ev.durationMs, easing, nowMs, exec);
  }

  void fireServoGroupEvent(const sequence_store::Event &ev, uint32_t nowMs, Executor &exec) {
    const servo_store::NamedGroup *g = exec.findServoGroup(ev.text);
    if (!g || g->memberCount == 0) {
      exec.log("SEQ: servo group not found or empty");
      return;
    }
    auto easing = (sequence_store::EasingKind)ev.subArg;
    auto randMode = (sequence_store::RandMode)ev.subKind;
    uint16_t staggerMs = ev.intArg > 0 ? (uint16_t)ev.intArg : 0;
    uint16_t dur16 = ev.durationMs > 65535u ? 65535u : (uint16_t)ev.durationMs;

    if (randMode == sequence_store::RandMode::kSubset) {
      uint8_t eligible[servo_store::kMaxGroupMembers];
      uint8_t poolLen = collectEligibleMembers(*g, exec, eligible);
      if (poolLen == 0) return;
      for (uint8_t i = poolLen - 1; i > 0; i--) {
        uint8_t j = (uint8_t)randRange(exec, 0, i);
        uint8_t tmp = eligible[i];
        eligible[i] = eligible[j];
        eligible[j] = tmp;
      }
      uint8_t pick = (ev.randCount == 0 || ev.randCount > poolLen) ? poolLen : ev.randCount;
      uint32_t pctLo = ev.randMinPct <= ev.randMaxPct ? ev.randMinPct : ev.randMaxPct;
      uint32_t pctHi = ev.randMinPct <= ev.randMaxPct ? ev.randMaxPct : ev.randMinPct;
      uint32_t stagLo = staggerMs;
      uint32_t stagHi = ev.randStaggerMaxMs >= stagLo ? ev.randStaggerMaxMs : stagLo;
      uint32_t durLo = ev.durationMs;
      uint32_t durHi = ev.randSpeedMs > durLo ? ev.randSpeedMs : durLo;
      uint32_t cumDelay = 0;
      for (uint8_t i = 0; i < pick; i++) {
        uint8_t targetPct = (uint8_t)randRange(exec, pctLo, pctHi);
        uint32_t moveDur = randRange(exec, durLo, durHi);
        if (i == 0) {
          dispatchSingleGroupMember(g->members[eligible[i]], ev.startPct, targetPct,
                                    moveDur, easing, nowMs, exec);
        } else {
          cumDelay += randRange(exec, stagLo, stagHi);
          enqueueStaggered(g->members[eligible[i]], ev.startPct, targetPct,
                           moveDur, easing, nowMs, cumDelay);
        }
      }
      return;
    }

    if (randMode == sequence_store::RandMode::kFlutter) {
      int slot = -1;
      for (uint8_t k = 0; k < kMaxActiveFlutters; k++) {
        if (!fFlutters[k].active) { slot = (int)k; break; }
      }
      if (slot < 0) return;
      ActiveFlutter &fl = fFlutters[slot];
      fl = ActiveFlutter();
      fl.active = true;
      sequence_store::detail::copyStr(fl.groupName, sizeof(fl.groupName), ev.text);
      fl.originMs = nowMs;
      fl.windowMs = ev.durationMs;
      fl.legMs = ev.randSpeedMs == 0 ? kDefaultFlutterLegMs
               : ev.randSpeedMs < kMinFlutterLegMs ? kMinFlutterLegMs
               : ev.randSpeedMs > kMaxFlutterLegMs ? kMaxFlutterLegMs
               : ev.randSpeedMs;
      fl.stagMinMs = staggerMs;
      fl.stagMaxMs = ev.randStaggerMaxMs >= staggerMs ? ev.randStaggerMaxMs : staggerMs;
      fl.minPct = ev.randMinPct <= ev.randMaxPct ? ev.randMinPct : ev.randMaxPct;
      fl.maxPct = ev.randMinPct <= ev.randMaxPct ? ev.randMaxPct : ev.randMinPct;
      fl.closePct = ev.startPct >= 0 ? (uint8_t)ev.startPct : 0;
      fl.easing = easing;
      fl.lastMemberIdx = -1;
      fireFlutterPulse(fl, *g, nowMs, exec);
      fl.nextPulseOriginMs = nowMs;
      fl.nextPulseDelayMs = pickFlutterDelay(fl, exec);
      return;
    }

    if (staggerMs == 0) {
      struct RunnerGroupSink : public servo_group_dispatch::Sink {
        Runner &runner;
        Executor &exec;
        uint32_t nowMs;
        uint32_t fullDurMs;
        RunnerGroupSink(Runner &r, Executor &e, uint32_t t, uint32_t d)
            : runner(r), exec(e), nowMs(t), fullDurMs(d) {}
        bool isCapiManaged(const char *board, uint8_t idx) override {
          return exec.isCapiServoManaged(board, idx);
        }
        void moveCapiSingle(const char *board, uint8_t idx, int8_t startPct, uint8_t endPct,
                            uint16_t durationMs, sequence_store::EasingKind easing) override {
          (void)durationMs;
          runner.startRemoteOrDirect(sequence_store::ServoKind::kCapi, board, idx,
                                     startPct, endPct, fullDurMs, easing, nowMs, exec);
        }
        void moveCapiMask(const char *board, uint32_t mask, int8_t startPct, uint8_t endPct,
                          uint16_t durationMs, sequence_store::EasingKind easing) override {
          bool nativeOk = (fullDurMs == 0) ||
                          (startPct < 0 && (easing == sequence_store::EasingKind::kLinear ||
                                            exec.supportsCapiEasing(board)));
          if (nativeOk) {
            exec.moveCapiServoMask(board, mask, endPct, durationMs > 0, durationMs, easing);
            for (uint8_t bit = 0; bit < 32; bit++) {
              if ((mask & (1u << bit)) != 0) {
                runner.rememberPct(sequence_store::ServoKind::kCapi, board, bit, endPct);
              }
            }
            return;
          }
          for (uint8_t bit = 0; bit < 32; bit++) {
            if ((mask & (1u << bit)) == 0) continue;
            runner.startRemoteOrDirect(sequence_store::ServoKind::kCapi, board, bit,
                                       startPct, endPct, fullDurMs, easing, nowMs, exec);
          }
        }
        void moveAmidala(uint8_t idx, int8_t startPct, uint8_t endPct,
                         uint16_t durationMs, sequence_store::EasingKind easing) override {
          (void)durationMs;
          if (!exec.isAmidalaServoFree(idx)) {
            exec.log("SEQ: refused motor-owned Amidala servo");
            return;
          }
          exec.moveAmidalaServo(idx, startPct, endPct, fullDurMs, easing);
        }
        void moveManual(uint16_t id, int8_t startPct, uint8_t endPct,
                        uint16_t durationMs, sequence_store::EasingKind easing) override {
          (void)durationMs;
          runner.startRemoteOrDirect(sequence_store::ServoKind::kManual, "", id,
                                     startPct, endPct, fullDurMs, easing, nowMs, exec);
        }
      };
      RunnerGroupSink sink(*this, exec, nowMs, ev.durationMs);
      servo_group_dispatch::dispatchGroup(*g, ev.startPct, ev.endPct, dur16, easing, sink);
      return;
    }

    // Staggered wave: fire member 0 immediately and schedule members 1..N-1.
    dispatchSingleGroupMember(g->members[0], ev.startPct, ev.endPct, ev.durationMs, easing, nowMs, exec);
    for (uint8_t i = 1; i < g->memberCount; i++) {
      if (!enqueueStaggered(g->members[i], ev.startPct, ev.endPct, ev.durationMs,
                            easing, nowMs, (uint32_t)i * (uint32_t)staggerMs)) {
        break;
      }
    }
  }

  void dispatchSingleGroupMember(const servo_store::GroupMember &m, int8_t startPct, uint8_t endPct,
                                 uint32_t durationMs, sequence_store::EasingKind easing,
                                 uint32_t nowMs, Executor &exec) {
    int8_t sp = servo_group_dispatch::applyInvertStart(startPct, m.invert);
    uint8_t ep = servo_group_dispatch::applyInvert(endPct, m.invert);
    if (m.kind == servo_store::MemberKind::kAmidala) {
      uint8_t idx = (uint8_t)m.id;
      if (!exec.isAmidalaServoFree(idx)) {
        exec.log("SEQ: refused motor-owned Amidala servo");
        return;
      }
      exec.moveAmidalaServo(idx, sp, ep, durationMs, easing);
    } else if (m.kind == servo_store::MemberKind::kManual) {
      startRemoteOrDirect(sequence_store::ServoKind::kManual, "", m.id, sp, ep,
                          durationMs, easing, nowMs, exec);
    } else {
      uint8_t idx = (uint8_t)m.id;
      if (exec.isCapiServoManaged(m.board, idx)) return;
      startRemoteOrDirect(sequence_store::ServoKind::kCapi, m.board, idx, sp, ep,
                          durationMs, easing, nowMs, exec);
    }
  }

  void tickStaggeredMoves(uint32_t nowMs, Executor &exec) {
    for (uint8_t i = 0; i < kMaxStaggeredMoves; i++) {
      StaggeredMove &sm = fStaggered[i];
      if (!sm.active) continue;
      if ((uint32_t)(nowMs - sm.originMs) >= sm.delayMs) {
        sm.active = false;
        dispatchSingleGroupMember(sm.member, sm.startPct, sm.endPct, sm.durationMs,
                                  sm.easing, nowMs, exec);
        if (exec.isMotionStopped()) {
          stop(StopReason::kEstop, &exec);
          return;
        }
      }
    }
  }

  void startRemoteOrDirect(sequence_store::ServoKind sk, const char *board, uint16_t sid,
                           int8_t evStartPct, uint8_t endPct, uint32_t durationMs,
                           sequence_store::EasingKind easing, uint32_t nowMs, Executor &exec) {
    const bool needStepped = (sk == sequence_store::ServoKind::kCapi)
        ? ((evStartPct >= 0) || (easing != sequence_store::EasingKind::kLinear && !exec.supportsCapiEasing(board)))
        : ((easing != sequence_store::EasingKind::kLinear) || (evStartPct >= 0));
    if (!needStepped || durationMs == 0) {
      uint16_t ms = durationMs > 65535u ? 65535u : (uint16_t)durationMs;
      if (sk == sequence_store::ServoKind::kCapi) {
        exec.moveCapiServo(board, (uint8_t)sid, endPct, ms > 0, ms, easing);
      } else {
        exec.moveManualServo(sid, endPct, ms);
      }
      rememberPct(sk, board, sid, endPct);
      return;
    }

    // Resolve start% (either explicit or last known, fallback opposite of endPct).
    uint8_t startPct = 0;
    if (evStartPct >= 0) {
      startPct = (uint8_t)evStartPct;
    } else if (!lookupKnownPct(sk, board, sid, startPct)) {
      startPct = (endPct == 0) ? 100 : 0;
    }

    // Cancel any existing active stepped move on the same remote servo.
    int slot = -1;
    for (uint8_t i = 0; i < kMaxRemoteMoves; i++) {
      RemoteMove &m = fRemoteMoves[i];
      if (m.active && m.kind == sk && m.id == sid && strcmp(m.board, board) == 0) {
        m.active = false;
        if (slot < 0) slot = (int)i;
      } else if (!m.active && slot < 0) {
        slot = (int)i;
      }
    }

    if (slot < 0) {
      // Fallback to native single-shot if remote move pool is saturated.
      uint16_t ms = durationMs > 65535u ? 65535u : (uint16_t)durationMs;
      if (sk == sequence_store::ServoKind::kCapi) {
        exec.moveCapiServo(board, (uint8_t)sid, endPct, true, ms, easing);
      } else {
        exec.moveManualServo(sid, endPct, ms);
      }
      rememberPct(sk, board, sid, endPct);
      return;
    }

    RemoteMove &m = fRemoteMoves[slot];
    m.active = true;
    m.kind = sk;
    sequence_store::detail::copyStr(m.board, sizeof(m.board), board);
    m.id = sid;
    m.startPct = startPct;
    m.endPct = endPct;
    m.easing = easing;
    m.startMs = nowMs;
    m.durationMs = durationMs;
    m.lastStepMs = nowMs;
    const bool slow = (sk == sequence_store::ServoKind::kCapi)
                          ? exec.isCapiServoSlowLink(board)
                          : exec.isManualServoSlowLink(sid);
    m.stepIntervalMs = slow ? kSlowStepMs : kFastStepMs;

    if (evStartPct >= 0) {
      if (sk == sequence_store::ServoKind::kCapi) {
        exec.moveCapiServo(board, (uint8_t)sid, startPct, false, 0);
      } else {
        exec.moveManualServo(sid, startPct, 0);
      }
      m.lastSentPct = startPct;
      rememberPct(sk, board, sid, startPct);
    } else {
      m.lastSentPct = 255;
    }
  }

  void tickRemoteMoves(uint32_t nowMs, Executor &exec) {
    for (uint8_t i = 0; i < kMaxRemoteMoves; i++) {
      RemoteMove &m = fRemoteMoves[i];
      if (!m.active) continue;
      uint32_t elapsed = (uint32_t)(nowMs - m.startMs);
      if (elapsed >= m.durationMs) {
        if (m.lastSentPct != m.endPct) {
          sendRemoteStep(m, m.endPct, 0, exec);
        }
        rememberPct(m.kind, m.board, m.id, m.endPct);
        m.active = false;
        continue;
      }
      if ((uint32_t)(nowMs - m.lastStepMs) < m.stepIntervalMs) continue;
      m.lastStepMs = nowMs;
      float u = (float)elapsed / (float)m.durationMs;
      float k = ease(m.easing, u);
      float pos = (float)m.startPct + ((float)m.endPct - (float)m.startPct) * k;
      int rounded = (int)lroundf(pos);
      if (rounded < 0) rounded = 0;
      if (rounded > 100) rounded = 100;
      uint8_t pct = (uint8_t)rounded;
      if (pct != m.lastSentPct) {
        uint16_t stepMs = (uint16_t)m.stepIntervalMs;
        sendRemoteStep(m, pct, stepMs, exec);
        m.lastSentPct = pct;
        rememberPct(m.kind, m.board, m.id, pct);
      }
    }
  }

  static void sendRemoteStep(const RemoteMove &m, uint8_t pct, uint16_t stepMs, Executor &exec) {
    if (m.kind == sequence_store::ServoKind::kCapi) {
      exec.moveCapiServo(m.board, (uint8_t)m.id, pct, stepMs > 0, stepMs);
    } else {
      exec.moveManualServo(m.id, pct, stepMs);
    }
  }

  bool fireEventsUpTo(uint32_t limitMs, bool exclusive, bool skipAudio, uint32_t nowMs,
                      Executor &exec) {
    while (fNextEvent < fActive.eventCount) {
      const sequence_store::Event &ev = fActive.events[fNextEvent];
      if (exclusive ? (ev.startMs >= limitMs) : (ev.startMs > limitMs)) break;
      if (!skipAudio || ev.track != 0) {
        fireEvent(ev, nowMs, exec);
      }
      fNextEvent++;
      if (exec.isMotionStopped()) {
        stop(StopReason::kEstop, &exec);
        return false;
      }
    }
    return true;
  }

  void rewindEventsTo(uint32_t startMs) {
    uint8_t idx = 0;
    while (idx < fActive.eventCount && fActive.events[idx].startMs < startMs) idx++;
    fNextEvent = idx;
  }

  bool startInternal(const sequence_store::Sequence &seq, uint32_t nowMs, Executor &exec,
                     uint32_t seed) {
    if (exec.isMotionStopped() || seq.eventCount == 0) return false;
    if (fRunning) {
      stop(StopReason::kReplaced, &exec);
    }
    fActive = seq;
    fActive.sortLoops();
    fActive.sortEvents();
    fRunning = true;
    fDomePausedBySeq = false;
    fLastDomePauseMs = nowMs;
    fStartMs = nowMs;
    fTotalMs = fActive.totalDurationMs();
    fNextEvent = 0;
    fNextLoop = 0;
    fLoopIter = 0;
    fLastStopReason = StopReason::kNone;
    if (seed != 0) {
      fUseSeededRng = true;
      fPrng.seed(seed);
    } else {
      fUseSeededRng = false;
    }
    clearRemoteMoves();
    clearStaggeredMoves();
    clearFlutters();
    fRunId++;
    if (fRunId == 0) fRunId = 1;
    if (!exec.isDomeStopped()) {
      exec.runDomeOp(sequence_store::DomeOp::kPause, 300);
      fDomePausedBySeq = true;
      fLastDomePauseMs = nowMs;
    }
    // Fire t=0 events right away on start.
    tick(nowMs, exec);
    return true;
  }

  sequence_store::Sequence fActive;
  bool fRunning = false;
  bool fDomePausedBySeq = false;
  uint32_t fLastDomePauseMs = 0;
  uint32_t fStartMs = 0;
  uint32_t fTotalMs = 0;
  uint8_t fNextEvent = 0;
  uint8_t fNextLoop = 0;
  uint8_t fLoopIter = 0;
  uint8_t fRunId = 0;
  StopReason fLastStopReason = StopReason::kNone;
  bool fUseSeededRng = false;
  Prng fPrng;
  RemoteMove fRemoteMoves[kMaxRemoteMoves];
  KnownPct fKnownPcts[kMaxRemoteMoves];
  StaggeredMove fStaggered[kMaxStaggeredMoves];
  ActiveFlutter fFlutters[kMaxActiveFlutters];
};

}  // namespace sequence_runner
