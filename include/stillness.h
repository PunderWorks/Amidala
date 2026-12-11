// stillness.h
// Whether the droid is still enough for a restart: a firmware update, a
// reboot, or (later) a config restore. Any of those cuts the motor commands
// at once, so they wait until the droid has stopped moving.
//
// The main loop samples what's moving each pass (the drive stick deflected,
// the dome turning). The droid counts as still once nothing has moved for
// kSettleMs, which also covers a smoothed drive mode easing to a stop
// (drive_modes.h). A part whose motors are locked (e-stop, switched off,
// power stop) can't move, so it never blocks: pressing E-stop is always a
// way to get an update through, even with a stick that drifts.
//
// Pure and Arduino-free, so it's covered natively (test/test_stillness).
#pragma once

#include <stdint.h>

namespace stillness {

constexpr uint32_t kSettleMs = 3000;

class Tracker {
public:
  void sample(uint32_t nowMs, bool driving, bool domeMoving) {
    if (driving) { fDriveSeen = true; fLastDriveMs = nowMs; }
    if (domeMoving) { fDomeSeen = true; fLastDomeMs = nowMs; }
  }

  // Why a restart has to wait, or nullptr when the droid is still.
  const char *why(uint32_t nowMs, bool driveLocked, bool domeLocked) const {
    if (!driveLocked && fDriveSeen && nowMs - fLastDriveMs < kSettleMs)
      return "the droid is driving; stop it (or press E-stop) and try again";
    if (!domeLocked && fDomeSeen && nowMs - fLastDomeMs < kSettleMs)
      return "the dome is turning; stop it (or press E-stop) and try again";
    return nullptr;
  }

private:
  bool fDriveSeen = false;
  bool fDomeSeen = false;
  uint32_t fLastDriveMs = 0;
  uint32_t fLastDomeMs = 0;
};

}  // namespace stillness
