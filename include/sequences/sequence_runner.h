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
  virtual bool isManualServoSlowLink(uint16_t id) {
    (void)id;
    return false;
  }
  virtual void playNativeAudio(const char *ref) = 0;
  virtual void playHcrWav(uint8_t channel, uint16_t wavNum) = 0;
  virtual void playHcrEmote(uint8_t emotion, uint8_t level) = 0;
  virtual void moveAmidalaServo(uint8_t idx, int8_t startPct, uint8_t endPct,
                                uint32_t durationMs, sequence_store::EasingKind easing) = 0;
  virtual void moveCapiServo(const char *board, uint8_t idx, uint8_t pct, bool hasMs, uint16_t ms) = 0;
  virtual void moveManualServo(uint16_t id, uint8_t pct, uint16_t durationMs) = 0;
  virtual void runDomeOp(sequence_store::DomeOp op, int16_t arg) = 0;
  virtual void sendCapiCmd(const char *board, const char *cmd) = 0;
  virtual void sendSerialCmd(const char *cmd) = 0;
  virtual void homeCapiServos(const char *board) { (void)board; }
  virtual void relaxCapiServos(const char *board) { (void)board; }
  virtual void runOnStopSequence(const char *seqName) { (void)seqName; }
  virtual void log(const char *msg) { (void)msg; }
};

class Runner {
public:
  static constexpr uint8_t kMaxRemoteMoves = 24;
  static constexpr uint32_t kFastStepMs = 50;
  static constexpr uint32_t kSlowStepMs = 100;
  static constexpr uint32_t kDomePauseRefreshMs = 60000u;

  Runner() { reset(); }

  void reset() {
    fActive.clear();
    fRunning = false;
    fDomePausedBySeq = false;
    fLastDomePauseMs = 0;
    fIsCleanupRun = false;
    fStartMs = 0;
    fTotalMs = 0;
    fNextEvent = 0;
    fNextLoop = 0;
    fLoopIter = 0;
    fRunId = 0;
    fLastStopReason = StopReason::kNone;
    clearRemoteMoves();
  }

  bool start(const sequence_store::Sequence &seq, uint32_t nowMs, Executor &exec) {
    return startInternal(seq, nowMs, exec, false);
  }

  bool startCleanup(const sequence_store::Sequence &seq, uint32_t nowMs, Executor &exec) {
    return startInternal(seq, nowMs, exec, true);
  }

  void stop(StopReason reason = StopReason::kUser, Executor *exec = nullptr) {
    const bool wasRunning = fRunning;
    const bool wasDomePaused = fDomePausedBySeq;
    const bool homeOnStop = fActive.homeOnStop;
    const bool relaxOnEnd = fActive.relaxOnEnd;
    const bool wasCleanup = fIsCleanupRun;
    char onStopName[sequence_store::kMaxSeqNameLen + 1];
    sequence_store::detail::copyStr(onStopName, sizeof(onStopName), fActive.onStop);

    fRunning = false;
    fDomePausedBySeq = false;
    fIsCleanupRun = false;
    fLastStopReason = reason;
    clearRemoteMoves();

    if (!wasRunning || !exec) return;

    if (wasDomePaused && reason != StopReason::kEstop && !exec->isDomeStopped()) {
      exec->runDomeOp(sequence_store::DomeOp::kResume, 0);
    }
    if (reason == StopReason::kCompleted && relaxOnEnd && !exec->isMotionStopped()) {
      exec->relaxCapiServos("*");
    }
    if (reason == StopReason::kUser && !exec->isMotionStopped()) {
      if (homeOnStop) exec->homeCapiServos("*");
      if (onStopName[0] && !wasCleanup) exec->runOnStopSequence(onStopName);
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

    tickRemoteMoves(nowMs, exec);

    if (fNextLoop >= fActive.loopCount && fNextEvent >= fActive.eventCount &&
        !hasActiveRemoteMove() && elapsed >= fTotalMs) {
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

  void clearRemoteMoves() {
    for (uint8_t i = 0; i < kMaxRemoteMoves; i++) fRemoteMoves[i].active = false;
    for (uint8_t i = 0; i < kMaxRemoteMoves; i++) fKnownPcts[i].valid = false;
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
      case sequence_store::EventType::kServoOp:
        if ((sequence_store::ServoOp)ev.subKind == sequence_store::ServoOp::kRelax) {
          exec.relaxCapiServos(ev.board);
        } else {
          exec.homeCapiServos(ev.board);
        }
        break;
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

    const bool needStepped = (easing != sequence_store::EasingKind::kLinear) || (ev.startPct >= 0);
    if (!needStepped || ev.durationMs == 0) {
      uint16_t ms = ev.durationMs > 65535u ? 65535u : (uint16_t)ev.durationMs;
      if (sk == sequence_store::ServoKind::kCapi) {
        exec.moveCapiServo(ev.board, (uint8_t)sid, ev.endPct, ms > 0, ms);
      } else {
        exec.moveManualServo(sid, ev.endPct, ms);
      }
      rememberPct(sk, ev.board, sid, ev.endPct);
      return;
    }

    // Resolve start% (either explicit or last known, fallback opposite of endPct).
    uint8_t startPct = 0;
    if (ev.startPct >= 0) {
      startPct = (uint8_t)ev.startPct;
    } else if (!lookupKnownPct(sk, ev.board, sid, startPct)) {
      startPct = (ev.endPct == 0) ? 100 : 0;
    }

    // Cancel any existing active stepped move on the same remote servo.
    int slot = -1;
    for (uint8_t i = 0; i < kMaxRemoteMoves; i++) {
      RemoteMove &m = fRemoteMoves[i];
      if (m.active && m.kind == sk && m.id == sid && strcmp(m.board, ev.board) == 0) {
        m.active = false;
        if (slot < 0) slot = (int)i;
      } else if (!m.active && slot < 0) {
        slot = (int)i;
      }
    }

    if (slot < 0) {
      // Fallback to native single-shot if remote move pool is saturated.
      uint16_t ms = ev.durationMs > 65535u ? 65535u : (uint16_t)ev.durationMs;
      if (sk == sequence_store::ServoKind::kCapi) {
        exec.moveCapiServo(ev.board, (uint8_t)sid, ev.endPct, true, ms);
      } else {
        exec.moveManualServo(sid, ev.endPct, ms);
      }
      rememberPct(sk, ev.board, sid, ev.endPct);
      return;
    }

    RemoteMove &m = fRemoteMoves[slot];
    m.active = true;
    m.kind = sk;
    sequence_store::detail::copyStr(m.board, sizeof(m.board), ev.board);
    m.id = sid;
    m.startPct = startPct;
    m.endPct = ev.endPct;
    m.easing = easing;
    m.startMs = nowMs;
    m.durationMs = ev.durationMs;
    m.lastStepMs = nowMs;
    const bool slow = (sk == sequence_store::ServoKind::kCapi)
                          ? exec.isCapiServoSlowLink(ev.board)
                          : exec.isManualServoSlowLink(sid);
    m.stepIntervalMs = slow ? kSlowStepMs : kFastStepMs;

    if (ev.startPct >= 0) {
      if (sk == sequence_store::ServoKind::kCapi) {
        exec.moveCapiServo(ev.board, (uint8_t)sid, startPct, false, 0);
      } else {
        exec.moveManualServo(sid, startPct, 0);
      }
      m.lastSentPct = startPct;
      rememberPct(sk, ev.board, sid, startPct);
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
                     bool isCleanup) {
    if (exec.isMotionStopped() || seq.eventCount == 0) return false;
    if (fRunning) {
      stop(StopReason::kReplaced, &exec);
    }
    fActive = seq;
    fActive.sortLoops();
    fActive.sortEvents();
    fRunning = true;
    fIsCleanupRun = isCleanup;
    fDomePausedBySeq = false;
    fLastDomePauseMs = nowMs;
    fStartMs = nowMs;
    fTotalMs = fActive.totalDurationMs();
    fNextEvent = 0;
    fNextLoop = 0;
    fLoopIter = 0;
    fLastStopReason = StopReason::kNone;
    clearRemoteMoves();
    fRunId++;
    if (fRunId == 0) fRunId = 1;
    if (fActive.pauseDome && !exec.isDomeStopped()) {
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
  bool fIsCleanupRun = false;
  uint32_t fStartMs = 0;
  uint32_t fTotalMs = 0;
  uint8_t fNextEvent = 0;
  uint8_t fNextLoop = 0;
  uint8_t fLoopIter = 0;
  uint8_t fRunId = 0;
  StopReason fLastStopReason = StopReason::kNone;
  RemoteMove fRemoteMoves[kMaxRemoteMoves];
  KnownPct fKnownPcts[kMaxRemoteMoves];
};

}  // namespace sequence_runner
