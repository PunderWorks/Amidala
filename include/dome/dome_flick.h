// dome_flick.h
// Turning the dome with a flick of a Snips controller, like spinning a wheel:
// hold Alt and flick the controller left or right, and the dome spins at a
// speed set by how hard you flicked, then slows under steady friction until
// it stops.
//
//   - A flick counts only while Alt is held. It starts when the rotation
//     rate passes the start threshold, and launches the dome when the rate
//     drops below half its peak (or Alt is let go). The peak sets the
//     launch speed, in proportion: the flick top speed at or above the
//     "full speed" rate.
//   - The dome then coasts under constant friction: it loses `friction` of
//     the top speed every second. A top-speed flick coasts 1/friction
//     seconds; a half-speed one half as long (and a quarter as far).
//   - Pressing Alt catches it: the dome stops, ready for the next flick.
//     A new flick replaces the coast (a flick the other way reverses it).
//   - The wrist bouncing back after a flick isn't a new flick: starts are
//     ignored for kSettleMs after a launch.
//   - The caller stops it (stop()) when the dome stick moves, on e-stop or
//     the dome motor going off, and when the controller disconnects.
//
// Speeds are fractions of the dome's fastest stick speed: full stick with
// the full throttle boost (stickFor() below), not the dome speed setting,
// so a hard flick can spin the dome faster than the stick normally does.
//
// Snips analog binding target kDomeFlick (snips_bindings.h); top speed and
// friction are droid-wide settings (params.flicktop, params.flickfriction).
// Pure: no Arduino dependency, unit-tested natively.
#pragma once

#include <math.h>
#include <stdint.h>

namespace DomeFlick {

constexpr uint32_t kSettleMs = 250;  // ignore the bounce-back after a launch
constexpr float kEndFraction = 0.5f; // a flick ends below this share of its peak

// Settings defaults and ranges, in percent.
constexpr uint8_t kDefaultTopPct = 80;       // of the dome's fastest stick speed
constexpr uint8_t kDefaultFrictionPct = 33;  // of top speed lost per second: ~3 s coast
constexpr uint8_t kMinTopPct = 10;
constexpr uint8_t kMinFrictionPct = 5;       // a 20 s coast at most

struct Config {
  float startDps = 120;  // a flick starts above this rotation rate
  float fullDps = 400;   // a flick this fast launches at top speed
  float top = kDefaultTopPct / 100.0f;            // 0..1
  float friction = kDefaultFrictionPct / 100.0f;  // share of top lost per second
};

class Coaster {
public:
  // One reading of the bound rotation rate (deg/s, sign = direction).
  void feed(float rateDps, bool altHeld, uint32_t nowMs, const Config &cfg) {
    if (altHeld && !fAltWasHeld) stop();  // Alt pressed: catch
    fAltWasHeld = altHeld;

    float mag = fabsf(rateDps);
    if (fTracking) {
      bool sameWay = (rateDps > 0) == (fPeak > 0);
      if (altHeld && sameWay && mag > fabsf(fPeak)) fPeak = rateDps;
      if (!altHeld || !sameWay || mag < fabsf(fPeak) * kEndFraction) launch(nowMs, cfg);
      return;
    }
    if (!altHeld || mag < cfg.startDps) return;
    if (fLaunched && nowMs - fLaunchMs < kSettleMs) return;
    fTracking = true;
    fPeak = rateDps;
  }

  // The dome speed now, -1..1 of the dome's fastest stick speed (+ = the
  // direction of a positive rate), or 0.
  float speed(uint32_t nowMs, const Config &cfg) {
    if (!fLaunched) return 0;
    float friction = cfg.friction > 0 ? cfg.friction : kMinFrictionPct / 100.0f;
    float lost = cfg.top * friction * (float)(uint32_t)(nowMs - fLaunchMs) / 1000.0f;
    float mag = fabsf(fLaunch) - lost;
    if (mag <= 0) {
      fLaunched = false;
      return 0;
    }
    return fLaunch > 0 ? mag : -mag;
  }

  bool active() const { return fLaunched || fTracking; }

  void stop() {
    fLaunched = false;
    fTracking = false;
  }

private:
  void launch(uint32_t nowMs, const Config &cfg) {
    fTracking = false;
    float full = cfg.fullDps > cfg.startDps ? cfg.fullDps : cfg.startDps + 1;
    float v = fabsf(fPeak) / full;
    if (v > 1) v = 1;
    v *= cfg.top;
    if (v <= 0) return;
    fLaunch = fPeak > 0 ? v : -v;
    fLaunchMs = nowMs;
    fLaunched = true;
  }

  bool fAltWasHeld = false;
  bool fTracking = false;
  float fPeak = 0;
  bool fLaunched = false;
  float fLaunch = 0;
  uint32_t fLaunchMs = 0;
};

// How the dome stick turns a coast speed into a dome speed. The dome drives
// (DomeDriveRoboClaw::driveFromJoystick(), Reeltwo's DomeDrive) all turn
// the stick X with a 0.2 deadband and a 1.4 power curve
// (dome_stick_speed(), dome_position_math.h), times the dome speed setting
// raised toward full by the stick's throttle (l2):
//   dome = curve(x) * (maxSpeed + throttle * (1 - maxSpeed)).
// Full stick and full throttle is the dome's fastest stick speed. A speed
// up to maxSpeed's share of that is stick alone; above it, the stick is
// full and the throttle makes up the rest.
struct Stick {
  int x = 0;           // -128..127, PS3 convention (right is +)
  float throttle = 0;  // 0..1
};

// `speed`: -1..1 of the fastest stick speed, + = counterclockwise seen from
// above (stick left, negative X), the way a controller turned left reads
// +Z. `maxSpeed`: the dome drive's current dome speed setting, 0..1.
inline Stick stickFor(float speed, float maxSpeed) {
  Stick out;
  if (speed == 0 || speed != speed) return out;
  float mag = fabsf(speed);
  if (mag > 1) mag = 1;
  if (!(maxSpeed > 0)) maxSpeed = 0;
  if (maxSpeed > 1) maxSpeed = 1;
  float curve;  // share of the curve's full output, 0..1
  if (mag <= maxSpeed) {
    curve = mag / maxSpeed;
  } else {
    curve = 1;
    out.throttle = (mag - maxSpeed) / (1 - maxSpeed);
  }
  // Inverse of the drive's curve: |m| = 0.2 + 0.8 * curve^(1/1.4).
  float m = 0.2f + 0.8f * powf(curve, 1.0f / 1.4f);
  if (m > 1) m = 1;
  int x = (int)(m * 127.5f + 0.5f);
  if (x > 127) x = 127;
  out.x = speed > 0 ? -x : x;
  return out;
}

}  // namespace DomeFlick
