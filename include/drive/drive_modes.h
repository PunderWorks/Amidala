// drive_modes.h
// Three named drive modes, each with its own top speed and how gently the
// droid speeds up and slows down: e.g. a slow, soft mode for crowds and a
// full-speed one for open floors. A button steps through them or picks one;
// every boot starts in the boot mode.
//
// A mode's top speed multiplies the speed cap the speed buttons step
// (drive_speed.h): 50 % in a 40 % mode is 20 % of the drive's maximum.
//
// Smoothing is Reeltwo TankDrive's acceleration scale: each update moves the
// motors 1/N of the way to the stick's position, so 1 is instant and larger
// numbers are gentler. A stop (e-stop, motors off, power stop, a lost
// controller) never ramps: Reeltwo zeroes the motors at once.
//
// Config: drivemode1-drivemode3=name,max%,speedup,slowdown and
// drivemodeboot=1-3. Pure and Arduino-free, so it's covered natively
// (test/test_drive_modes).
#pragma once

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

namespace drive_modes {

constexpr uint8_t kCount = 3;
constexpr uint8_t kMaxSmoothing = 100;
constexpr size_t kNameSize = 13;  // 12 characters

struct Mode {
  char name[kNameSize];
  uint8_t maxPct;    // top speed, 1-100 % of the speed cap
  uint8_t speedUp;   // smoothing when speeding up, 1 (instant) - 100
  uint8_t slowDown;  // smoothing when slowing down, 1 (instant) - 100
};

// The defaults: mode 2, the boot mode, is today's behaviour (full speed,
// instant), so a droid that never touches these drives as before.
inline Mode defaultMode(uint8_t index) {
  switch (index) {
    case 0: return {"Crowd", 35, 60, 30};
    case 2: return {"Smooth", 100, 30, 15};
    default: return {"Normal", 100, 1, 1};
  }
}
constexpr uint8_t kDefaultBootMode = 2;  // 1-based, as config.txt has it

// Parses "name,max,speedup,slowdown". The name is 1-12 printable characters
// without a comma; the numbers must be in range. Leaves `out` alone and
// returns false on anything else.
inline bool parse(const char *text, Mode &out) {
  if (!text) return false;
  const char *comma = strchr(text, ',');
  if (!comma) return false;
  size_t len = (size_t)(comma - text);
  if (len == 0 || len >= kNameSize) return false;
  for (size_t i = 0; i < len; i++) {
    unsigned char c = (unsigned char)text[i];
    if (c < 0x20 || c > 0x7e || c == '"' || c == '\\') return false;
  }
  long nums[3];
  const char *p = comma + 1;
  for (int i = 0; i < 3; i++) {
    char *end = nullptr;
    if (*p < '0' || *p > '9') return false;
    nums[i] = strtol(p, &end, 10);
    if (i < 2) {
      if (*end != ',') return false;
      p = end + 1;
    } else if (*end != '\0') {
      return false;
    }
  }
  if (nums[0] < 1 || nums[0] > 100) return false;
  if (nums[1] < 1 || nums[1] > kMaxSmoothing) return false;
  if (nums[2] < 1 || nums[2] > kMaxSmoothing) return false;
  memcpy(out.name, text, len);
  out.name[len] = '\0';
  out.maxPct = (uint8_t)nums[0];
  out.speedUp = (uint8_t)nums[1];
  out.slowDown = (uint8_t)nums[2];
  return true;
}

// "name,max,speedup,slowdown", as parse() reads it.
inline int format(const Mode &m, char *buf, size_t size) {
  return snprintf(buf, size, "%s,%u,%u,%u", m.name, (unsigned)m.maxPct, (unsigned)m.speedUp,
                  (unsigned)m.slowDown);
}

// A button's choice: 0 steps to the next mode (after the last, the first),
// 1-3 picks that mode. Returns the new 0-based mode.
inline uint8_t select(uint8_t choice, uint8_t current) {
  if (choice >= 1 && choice <= kCount) return (uint8_t)(choice - 1);
  return (uint8_t)((current + 1) % kCount);
}

// The fraction of the drive's maximum to run at: the mode's top speed times
// the speed cap (both percentages).
inline float maxFraction(const Mode &m, uint8_t capPct) {
  return (m.maxPct / 100.0f) * (capPct / 100.0f);
}

// What Reeltwo's TankDrive is set to for a mode. Turning eases in twice as
// gently as driving forward (Amidala's fixed settings always used double
// the scale for turning), so spins don't snap.
struct Ramp {
  bool scaling;
  unsigned throttleUp, throttleDown, turnUp, turnDown;
};
inline Ramp rampFor(const Mode &m) {
  Ramp r;
  r.scaling = m.speedUp > 1 || m.slowDown > 1;
  r.throttleUp = m.speedUp;
  r.throttleDown = m.slowDown;
  r.turnUp = m.speedUp > 1 ? (unsigned)m.speedUp * 2 : 1;
  r.turnDown = m.slowDown;
  return r;
}

}  // namespace drive_modes
