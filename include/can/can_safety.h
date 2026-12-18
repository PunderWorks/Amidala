// can_safety.h
// Amidala's motion permit on CAN (PunderCAN's safety stop, V2 and later):
// which groups of moving things the boards on the bus must keep still, and
// why, worked out from the same MotorLock that gates Amidala's own drive and
// dome. PunderCAN's SafetyPublisher broadcasts it at 10 Hz and at once on
// any change; a board that stops hearing it stops everything it moves.
//
//   e-stop                 -> every group (drive, dome, body, other)
//   power stop (DPS)       -> drive and/or dome, as the circuit's setting says
//   motors switched off    -> drive and/or dome
//
// The body and other groups (doors, arms, lifters, periscope) stop only on
// an e-stop, as the estopstr= commands stop them on serial today. The
// reason is the most serious one that applies: e-stop, then power, then
// motors off.
//
// Pure, so it's natively testable.
#pragma once

#include <stdint.h>

#include "core/motor_lock.h"
#include "punder_can/safety.h"

// punderworks.protocol.Safety REASON_*.
namespace can_safety {
constexpr uint8_t kReasonNone = 0;
constexpr uint8_t kReasonEstop = 1;
constexpr uint8_t kReasonRemoteLost = 2;
constexpr uint8_t kReasonPower = 3;
constexpr uint8_t kReasonMotorsOff = 4;
constexpr uint8_t kReasonUpdate = 5;

inline const char *reasonName(uint8_t r) {
  switch (r) {
  case kReasonNone: return "none";
  case kReasonEstop: return "e-stop";
  case kReasonRemoteLost: return "remote lost";
  case kReasonPower: return "power";
  case kReasonMotorsOff: return "motors off";
  case kReasonUpdate: return "firmware update";
  default: return "unknown";
  }
}
}  // namespace can_safety

struct SafetyPermit {
  uint8_t stopped = 0;  // punder_can::safety group bits
  uint8_t reason = can_safety::kReasonNone;
};

inline SafetyPermit safetyPermitFrom(const MotorLock &lock) {
  using namespace punder_can::safety;
  SafetyPermit p;
  if (lock.estopActive()) {
    p.stopped = kAll;
    p.reason = can_safety::kReasonEstop;
    return p;
  }
  if (lock.powerStopDrive()) p.stopped |= kDrive;
  if (lock.powerStopDome()) p.stopped |= kDome;
  if (p.stopped) p.reason = can_safety::kReasonPower;
  uint8_t off = 0;
  if (lock.driveMotorsOff()) off |= kDrive;
  if (lock.domeMotorOff()) off |= kDome;
  if (off && !p.stopped) p.reason = can_safety::kReasonMotorsOff;
  p.stopped |= off;
  return p;
}
