// power_safety_policy.h
// How Amidala reacts when a DroidPowerSense board reports trouble.
//
// Each circuit has a "this circuit powers" mask (config dps1powers/dps2powers)
// and the reaction follows from it:
//   - Amidala itself: Amidala is about to lose power and with it control of
//     every motor, so stop the drive and park the dome while it still can.
//   - Foot motors: stop the drive.
//   - Dome motor: park the dome (if it can), then stop it.
//   - Other electronics: alert only (nothing here).
//
// Triggers, from events or status-flag edges, whichever comes first (the
// flags are the durable state, so a missed event still triggers):
//   - Critical low battery (LOW_BATT_CRITICAL): a cutoff follows after a
//     countdown. Stop the drive at once; park the dome and stop it when it
//     arrives, or kDomeMarginMs before the countdown ends.
//   - A load cutoff of any reason, an LM5060 fault, or a cutoff waiting for
//     regen to end: stop the drive and dome at once. They may have lost
//     power already; stopping them keeps a later RESTORE from waking them
//     up with stale commands.
//
// The stops latch until the user resumes (resume()). Recovering from low
// battery doesn't release them: stopping removes the sag, so the pack could
// flap between recovered and critical.
//
// Deliberately free of any Arduino/controller dependency so it's
// unit-testable natively; AmidalaController applies the actions it returns.
#pragma once

#include <stdint.h>
#include "power/power_model.h"

namespace dps {

enum PowersBit : uint8_t {
  kPowersAmidala = 1u << 0,
  kPowersDrive   = 1u << 1,
  kPowersDome    = 1u << 2,
  kPowersOther   = 1u << 3,
};
constexpr uint8_t kPowersAll = kPowersAmidala | kPowersDrive | kPowersDome | kPowersOther;

inline bool powersStopDrive(uint8_t mask) { return (mask & (kPowersAmidala | kPowersDrive)) != 0; }
inline bool powersStopDome(uint8_t mask) { return (mask & (kPowersAmidala | kPowersDome)) != 0; }

// What the dome can do right now. canPark: it can drive to a heading (a
// homed, calibrated RoboClaw dome that isn't obstructed). busy: it's still
// moving to the heading it was sent to.
struct DomeParkStatus {
  bool canPark;
  bool busy;
};

// What to do this tick. Each is an edge: act once when it's true.
struct PolicyActions {
  bool stopDrive = false;
  bool parkDome = false;
  bool stopDome = false;
  bool any() const { return stopDrive || parkDome || stopDome; }
};

enum class PolicyTrigger : uint8_t { kNone, kLowBattCritical, kCutoff };

class PowerSafetyPolicy {
public:
  // How long before a low-battery cutoff the dome must be stopped, even if
  // it hasn't reached its park heading.
  static constexpr uint32_t kDomeMarginMs = 3000;
  // Countdown assumed when the critical flag is seen without its event (or
  // the board's LOWBATT_COUNTDOWN_S): the spec's minimum.
  static constexpr uint16_t kFallbackCountdownS = 5;

  void setPowers(uint8_t circuit, uint8_t mask) {
    if (valid(circuit)) fCircuit[circuit - 1].powers = mask & kPowersAll;
  }
  uint8_t powers(uint8_t circuit) const {
    return valid(circuit) ? fCircuit[circuit - 1].powers : 0;
  }

  // The board's LOWBATT_COUNTDOWN_S, when known. Used for a critical flag
  // seen without its event.
  void setCountdownHint(uint8_t circuit, uint16_t seconds) {
    if (valid(circuit)) fCircuit[circuit - 1].countdownHintS = seconds;
  }

  // Every status-flags value a link delivers.
  void onFlags(uint8_t circuit, uint16_t flags, uint32_t nowMs) {
    if (!valid(circuit)) return;
    Circuit &c = fCircuit[circuit - 1];
    uint16_t rising = (uint16_t)(flags & ~c.flags);
    uint16_t falling = (uint16_t)(c.flags & ~flags);
    c.flags = flags;
    if (rising & kFlagLowBattCritical) {
      uint16_t s = c.countdownHintS ? c.countdownHintS : kFallbackCountdownS;
      lowBattCritical(circuit, s, nowMs);
    }
    if (falling & kFlagLowBattCritical) c.criticalActive = false;
    if (rising & (kFlagCutoff | kFlagHwFault | kFlagCutoffPendingRegen)) cutoff(circuit);
  }

  // Every event a link delivers.
  void onEvent(uint8_t circuit, uint8_t code, uint16_t arg, uint32_t nowMs) {
    if (!valid(circuit)) return;
    switch (code) {
    case kEventLowBattCritical:
      lowBattCritical(circuit, arg, nowMs);
      break;
    case kEventLowBattRecovered:
      fCircuit[circuit - 1].criticalActive = false;
      fCircuit[circuit - 1].criticalExpired = false;
      break;
    case kEventOvercurrentCutoff:
    case kEventLowBattCutoff:
    case kEventCommandCutoff:
    case kEventHwFault:
    case kEventCutoffHeldRegen:
      cutoff(circuit);
      break;
    default:
      break;
    }
  }

  PolicyActions tick(uint32_t nowMs, DomeParkStatus dome) {
    for (uint8_t i = 0; i < kCircuitCount; i++) {
      if (fCircuit[i].criticalActive && !fCircuit[i].criticalExpired &&
          reached(nowMs, fCircuit[i].criticalDeadlineMs)) {
        fCircuit[i].criticalExpired = true;
      }
    }
    PolicyActions a;
    if (fWantDriveStop && !fDriveStopped) {
      a.stopDrive = true;
      fDriveStopped = true;
    }
    if (fDome == DomeState::kStopped) return a;
    if (fWantDomeStop) {
      a.stopDome = true;
      fDome = DomeState::kStopped;
      return a;
    }
    if (fDome == DomeState::kIdle && fWantDomePark) {
      if (dome.canPark && !reached(nowMs, fParkDeadlineMs)) {
        a.parkDome = true;
        fDome = DomeState::kParkSent;
      } else {
        a.stopDome = true;
        fDome = DomeState::kStopped;
      }
      return a;
    }
    if (fDome == DomeState::kParkSent) {
      fDome = DomeState::kParking;  // give the dome one tick to report busy
    } else if (fDome == DomeState::kParking) {
      if (!dome.busy || !dome.canPark || reached(nowMs, fParkDeadlineMs)) {
        a.stopDome = true;
        fDome = DomeState::kStopped;
      }
    }
    return a;
  }

  // The user resumed: release the stops. A condition that's still there
  // doesn't trigger again until it clears and comes back.
  void resume() {
    fWantDriveStop = fWantDomePark = fWantDomeStop = false;
    fDriveStopped = false;
    fDome = DomeState::kIdle;
    fLastTrigger = PolicyTrigger::kNone;
    fLastCircuit = 0;
  }

  // A stop has been triggered and not yet resumed.
  bool active() const { return fWantDriveStop || fWantDomePark || fWantDomeStop; }
  bool driveStopped() const { return fDriveStopped; }
  bool domeStopped() const { return fDome == DomeState::kStopped; }
  bool domeParking() const { return fDome == DomeState::kParkSent || fDome == DomeState::kParking; }
  PolicyTrigger lastTrigger() const { return fLastTrigger; }
  uint8_t lastCircuit() const { return fLastCircuit; }

  // Milliseconds left on a circuit's low-battery countdown, or -1 if none
  // is running.
  int32_t countdownRemainingMs(uint8_t circuit, uint32_t nowMs) const {
    if (!valid(circuit)) return -1;
    const Circuit &c = fCircuit[circuit - 1];
    if (!c.criticalActive) return -1;
    if (c.criticalExpired || reached(nowMs, c.criticalDeadlineMs)) return 0;
    return (int32_t)(c.criticalDeadlineMs - nowMs);
  }

private:
  enum class DomeState : uint8_t { kIdle, kParkSent, kParking, kStopped };

  struct Circuit {
    uint8_t powers = kPowersAll;
    uint16_t flags = 0;
    uint16_t countdownHintS = 0;
    bool criticalActive = false;
    bool criticalExpired = false;
    uint32_t criticalDeadlineMs = 0;
  };

  static bool valid(uint8_t circuit) { return circuit >= 1 && circuit <= kCircuitCount; }
  static bool reached(uint32_t nowMs, uint32_t deadlineMs) { return (int32_t)(nowMs - deadlineMs) >= 0; }

  void note(uint8_t circuit, PolicyTrigger t) {
    // Keep the most serious: a cutoff outranks a countdown.
    if (fLastTrigger == PolicyTrigger::kCutoff && t != PolicyTrigger::kCutoff) return;
    fLastTrigger = t;
    fLastCircuit = circuit;
  }

  void lowBattCritical(uint8_t circuit, uint16_t countdownS, uint32_t nowMs) {
    Circuit &c = fCircuit[circuit - 1];
    uint32_t deadline = nowMs + (uint32_t)countdownS * 1000u;
    // The first report wins unless a later one is sooner: never extend, and
    // never revive an already-expired critical countdown past rollover.
    if (!c.criticalActive || (!c.criticalExpired && reached(c.criticalDeadlineMs, deadline))) {
      c.criticalDeadlineMs = deadline;
      c.criticalExpired = false;
    }
    c.criticalActive = true;
    uint8_t mask = c.powers;
    if (!powersStopDrive(mask) && !powersStopDome(mask)) return;
    note(circuit, PolicyTrigger::kLowBattCritical);
    if (powersStopDrive(mask)) fWantDriveStop = true;
    if (powersStopDome(mask)) {
      uint32_t parkBy = c.criticalDeadlineMs - kDomeMarginMs;
      if (c.criticalExpired || countdownS * 1000u <= kDomeMarginMs) parkBy = nowMs;
      if (!fWantDomePark || reached(fParkDeadlineMs, parkBy)) fParkDeadlineMs = parkBy;
      fWantDomePark = true;
    }
  }

  void cutoff(uint8_t circuit) {
    uint8_t mask = fCircuit[circuit - 1].powers;
    if (!powersStopDrive(mask) && !powersStopDome(mask)) return;
    note(circuit, PolicyTrigger::kCutoff);
    if (powersStopDrive(mask)) fWantDriveStop = true;
    if (powersStopDome(mask)) fWantDomeStop = true;
  }

  Circuit fCircuit[kCircuitCount];
  bool fWantDriveStop = false;
  bool fWantDomePark = false;
  bool fWantDomeStop = false;
  bool fDriveStopped = false;
  DomeState fDome = DomeState::kIdle;
  uint32_t fParkDeadlineMs = 0;
  PolicyTrigger fLastTrigger = PolicyTrigger::kNone;
  uint8_t fLastCircuit = 0;
};

}  // namespace dps
