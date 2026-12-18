// drive_center.h
// The foot drive only turns on while its stick is centered.
//
// The drive is turned on (AmidalaController::enableController()) when a
// controller connects, an e-stop or power stop is cleared, the foot motors
// are switched back on, or the lag-based safety stop recovers. If the stick
// is off center right then -- held, or resting outside the drive's dead
// zone because of a badly set controller -- the droid would drive off by
// itself. So with params.drivecenter on, a request to turn the drive on
// waits until the active drive stick reads centered, checked every loop.
// Anything that turns the drive off (emergencyStop()) drops a waiting
// request, so the next turn-on starts over.
//
// Centered means inside the dead zone Reeltwo's TankDrive applies before it
// moves the motors: under 0.2 of full deflection on both axes.
//
// Pure: no Arduino dependency, unit-tested natively.
#pragma once

#include <stdint.h>

namespace drive_center {

// TankDrive::driveStick()'s dead zone, as a share of full deflection.
constexpr float kDeadZone = 0.2f;

// TankDrive's raw-to-axis mapping: -128..127 to about -1..1.
inline float axis(int raw) { return (float)(raw + 128) / 127.5f - 1.0f; }

inline bool centered(int x, int y) {
  float ax = axis(x), ay = axis(y);
  return ax < kDeadZone && ax > -kDeadZone && ay < kDeadZone && ay > -kDeadZone;
}

class Gate {
public:
  // The drive was asked to turn on.
  void request() {
    fPending = true;
    fWarned = false;
  }

  // The drive was turned off: forget a waiting request.
  void cancel() {
    fPending = false;
    fWarned = false;
  }

  bool pending() const { return fPending; }

  // Whether a waiting request may turn the drive on now. `required`:
  // params.drivecenter (off lets it through at once). `connected`: a drive
  // stick is connected, and x/y are its drive axes. Clears the request when
  // it returns true.
  bool ready(bool required, bool connected, int x, int y) {
    if (!fPending) return false;
    if (required && !(connected && centered(x, y))) return false;
    fPending = false;
    fWarned = false;
    return true;
  }

  // True once per waiting request while a connected stick is held off
  // center, for a "center the stick" notice.
  bool shouldWarn(bool required, bool connected, int x, int y) {
    if (!fPending || fWarned || !required || !connected || centered(x, y)) return false;
    fWarned = true;
    return true;
  }

private:
  bool fPending = false;
  bool fWarned = false;
};

}  // namespace drive_center
