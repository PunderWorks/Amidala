// dome_flick.h
// Turning the dome with a flick of a Snips controller, like momentum
// scrolling on a phone: hold Alt and flick the controller left or right,
// and the dome keeps turning at a speed set by how hard you flicked (up to
// its max speed), slowing smoothly to a stop.
//
//   - A flick counts only while Alt is held. It starts when the rotation
//     rate passes the start threshold, and launches the dome when the rate
//     drops below half its peak (or Alt is let go). The peak sets the
//     launch speed: full speed at or above the "full speed" rate.
//   - The dome then coasts: speed = launch * e^(-t/tau), with tau a third
//     of the glide time, so a full-speed flick is down to 5% (and stops)
//     after about the glide time.
//   - Pressing Alt catches it: the dome stops, ready for the next flick.
//     A new flick replaces the coast (a flick the other way reverses it).
//   - The wrist bouncing back after a flick isn't a new flick: starts are
//     ignored for kSettleMs after a launch.
//   - The caller stops it (stop()) when the dome stick moves, on e-stop or
//     the dome motor going off, and when the controller disconnects.
//
// Snips analog binding target kDomeFlick (snips_bindings.h). Pure: no
// Arduino dependency, unit-tested natively.
#pragma once

#include <math.h>
#include <stdint.h>

namespace DomeFlick {

constexpr uint32_t kSettleMs = 250;  // ignore the bounce-back after a launch
constexpr float kStopBelow = 0.05f;  // coast speed (0..1) that counts as stopped
constexpr float kEndFraction = 0.5f; // a flick ends below this share of its peak

struct Config {
  float startDps = 120;  // a flick starts above this rotation rate
  float fullDps = 600;   // a flick this fast launches at full speed
  uint32_t glideMs = 1500;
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

  // The dome speed now, -1..1 (+ = the direction of a positive rate), or 0.
  float speed(uint32_t nowMs, const Config &cfg) {
    if (!fLaunched) return 0;
    float tau = (cfg.glideMs ? cfg.glideMs : 1) / 3.0f;
    float v = fLaunch * expf(-(float)(nowMs - fLaunchMs) / tau);
    if (fabsf(v) < kStopBelow) {
      fLaunched = false;
      return 0;
    }
    return v;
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
    if (v < kStopBelow) return;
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

// A coast speed (0..1 of the dome stick's full deflection, signed) as a
// dome stick X (-128..127) the dome drive turns back into about that speed:
// the inverse of its 0.2 deadband and 1.4 power curve (dome_stick_speed(),
// dome_position_math.h), so 1 is full stick and the dome's usual top speed.
// Positive speed turns the dome counterclockwise seen from above, which is
// stick left (negative X), the way a controller turned left reads +Z.
inline int stickForSpeed(float speed) {
  if (speed == 0 || speed != speed) return 0;
  float mag = fabsf(speed);
  if (mag > 1) mag = 1;
  float m = 0.2f + 0.8f * powf(mag, 1.0f / 1.4f);  // the drive's |m| before its curve
  if (m > 1) m = 1;
  int x = (int)(m * 127.5f + 0.5f);
  if (x > 127) x = 127;
  return speed > 0 ? -x : x;
}

}  // namespace DomeFlick
