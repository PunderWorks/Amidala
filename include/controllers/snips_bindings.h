// snips_bindings.h
// Configurable analog inputs for Snips controllers: each binding maps one
// controller's trigger, tilt or rotation rate to something on the droid --
// a drive accelerator, dome speed, dome position, a servo, a button, or
// "<prefix><percent>" serial commands (analog_percent.h), or a dome flick
// (dome_flick.h).
// Set on the Controllers page and stored as sbind= lines in config.txt.
//
// Pure: parsing, formatting and evaluation live here so they're
// unit-testable natively. AmidalaController::applySnipsBindings()
// (src/snips_bindings_apply.cpp) turns an Outputs into real effects.
//
// IMU values come from the controller's uplink (Snips::UplinkPacket), in
// the controller's frame: +X right, +Y toward the stick, +Z out of the top
// face. Pitch is + with the stick end raised, roll + with the right edge
// raised, and rotation rates follow the right-hand rule.
#pragma once

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "controllers/analog_percent.h"
#include "dome/dome_flick.h"
#include "buttons/button_dispatch.h"
#include "controllers/snips_packet.h"

namespace SnipsBindings {

enum class Source : uint8_t {
  kTrigger = 0,  // 0..100 %
  kPitch,        // -90..90 degrees
  kRoll,         // -90..90 degrees
  kRateX,        // degrees per second
  kRateY,
  kRateZ,
  kCount
};

enum class Target : uint8_t {
  kNone = 0,
  kDriveAccel,    // drive speed from 0 up to the speed cap
  kDomeSpeed,     // dome speed from 0 up to its configured maximum
  kDomePosition,  // tilt: +/- arg degrees around front; rate: follows the turn
  kServo,         // servo channel `arg` (1-based) across its travel
  kButton,        // virtual button buttonFor(index), with press/long/alt/double
  kPercent,       // sends prefix + 0..100 (e.g. DM:PIEPCT42), see analog_percent.h
  kDomeFlick,     // rate: Alt + flick turns the dome, coasting to a stop (dome_flick.h);
                  // inMin/inMax = start / full-speed rate; arg unused (it was the
                  // glide time; top speed and friction are params.flicktop/flickfriction)
  kServoGroup = 8, // named servo group in prefix (altPrefix with Alt held), 0..100%
  kCapiServo = 9,  // CAPI servo "<board>:<idx>" in prefix (altPrefix with Alt held), 0..100%
  kCount
};

constexpr int kMaxBindings = 6;
constexpr size_t kTargetNameLen = 32;  // holds 28-char group name, "BOARD:idx", or kPercent prefix
static_assert(kTargetNameLen >= AnalogPercent::kPrefixLen,
              "kTargetNameLen must fit AnalogPercent::kPrefixLen");

// Virtual button numbers 25-30, after the Snips controllers' 24 physical
// buttons, so a binding used as a button gets the same B/LB/AB/DB layers.
constexpr unsigned kFirstVirtualButton = 25;
inline unsigned buttonFor(int index) { return kFirstVirtualButton + (unsigned)index; }

// A binding fires its button when its value rises past kPressAbove and lets
// go below kReleaseBelow, so a value hovering at one point can't chatter.
constexpr float kPressAbove = 0.6f;
constexpr float kReleaseBelow = 0.4f;

// Integrating a rotation rate into a dome heading skips gaps longer than
// this (a dropped link), rather than turning the dome by a burst.
constexpr uint32_t kMaxIntegrateGapMs = 250;

struct Binding {
  bool used = false;
  uint8_t side = 0;  // SnipsRemote::Side: 0 right, 1 left
  Source source = Source::kTrigger;
  Target target = Target::kNone;
  uint8_t arg = 0;     // kServo: channel; kDomePosition (tilt): range degrees;
                       // kDomeFlick: unused
  int16_t inMin = 0;   // source units, mapped to 0
  int16_t inMax = 100; // source units, mapped to 1
  bool invert = false;
  char prefix[kTargetNameLen] = {};     // kPercent / kServoGroup / kCapiServo target
  char altPrefix[kTargetNameLen] = {};  // Alt-held target; "" = same as prefix
};

// Default input range for a source, used when the UI adds a binding.
inline void defaultRange(Source source, int16_t *outMin, int16_t *outMax) {
  switch (source) {
    case Source::kTrigger: *outMin = 0; *outMax = 100; break;
    case Source::kPitch:
    case Source::kRoll: *outMin = -45; *outMax = 45; break;
    default: *outMin = -180; *outMax = 180; break;
  }
}

// Defaults the UI gives a new kDomeFlick binding.
constexpr int16_t kFlickStartDps = 120;
constexpr int16_t kFlickFullDps = 400;

inline bool isRate(Source source) {
  return source == Source::kRateX || source == Source::kRateY || source == Source::kRateZ;
}

// The raw value of `source` in this uplink, or false if the uplink doesn't
// carry it (the controller couldn't read its IMU for this uplink).
inline bool sourceValue(Source source, const Snips::UplinkPacket &pkt, float *out) {
  switch (source) {
    case Source::kTrigger: *out = pkt.triggerPercent; return true;
    case Source::kPitch:
      if (!(pkt.imuFlags & Snips::UplinkPacket::kImuTiltValid)) return false;
      *out = pkt.pitchDeg;
      return true;
    case Source::kRoll:
      if (!(pkt.imuFlags & Snips::UplinkPacket::kImuTiltValid)) return false;
      *out = pkt.rollDeg;
      return true;
    case Source::kRateX:
    case Source::kRateY:
    case Source::kRateZ: {
      if (!(pkt.imuFlags & Snips::UplinkPacket::kImuRatesValid)) return false;
      int axis = (int)source - (int)Source::kRateX;
      *out = pkt.rateDeciDps[axis] / 10.0f;
      return true;
    }
    default: return false;
  }
}

// A flick binding's thresholds with the droid-wide top speed and friction
// (percent, params.flicktop/flickfriction).
inline DomeFlick::Config flickConfig(const Binding &b, uint8_t topPct = DomeFlick::kDefaultTopPct,
                                     uint8_t frictionPct = DomeFlick::kDefaultFrictionPct) {
  DomeFlick::Config c;
  c.startDps = b.inMin;
  c.fullDps = b.inMax;
  c.top = (topPct < DomeFlick::kMinTopPct ? DomeFlick::kMinTopPct : topPct > 100 ? 100 : topPct) / 100.0f;
  c.friction = (frictionPct < DomeFlick::kMinFrictionPct ? DomeFlick::kMinFrictionPct
                : frictionPct > 100 ? 100 : frictionPct) / 100.0f;
  return c;
}

// Maps a raw value through the binding's range to 0..1, clamped, then
// inverted if asked. A zero-width range reads 0.
inline float normalize(const Binding &b, float raw) {
  float span = (float)b.inMax - (float)b.inMin;
  float v = span == 0 ? 0.0f : (raw - b.inMin) / span;
  if (v < 0) v = 0;
  if (v > 1) v = 1;
  return b.invert ? 1.0f - v : v;
}

// Valid named servo group target: 1..28 printable ASCII chars, no '|', ',', '"', '\'.
// Spaces are allowed (e.g. "Pie Panels").
inline bool validGroupTarget(const char *s) {
  if (!s || !*s) return false;
  size_t n = 0;
  for (; s[n]; n++) {
    char c = s[n];
    if (n >= 28 || c < ' ' || c > '~' || c == '|' || c == ',' || c == '"' || c == '\\') {
      return false;
    }
  }
  return true;
}

// Parses "<board>:<idx>" (board 1..16 printable non-space chars without ':,|"\', idx 0..254).
inline bool parseCapiServoTarget(const char *s, char *boardOut, size_t boardCap, uint8_t &idxOut) {
  if (!s || !*s) return false;
  const char *colon = strchr(s, ':');
  if (!colon || colon == s || colon[1] == '\0') return false;
  size_t bLen = (size_t)(colon - s);
  if (bLen > 16 || (boardOut && bLen >= boardCap)) return false;
  for (size_t i = 0; i < bLen; i++) {
    char c = s[i];
    if (c <= ' ' || c > '~' || c == ':' || c == ',' || c == '|' || c == '"' || c == '\\') {
      return false;
    }
  }
  const char *p = colon + 1;
  uint32_t v = 0;
  for (size_t i = 0; p[i]; i++) {
    if (p[i] < '0' || p[i] > '9' || i >= 3) return false;
    v = v * 10u + (uint32_t)(p[i] - '0');
  }
  if (v > 254u) return false;
  if (boardOut && boardCap > 0) {
    memcpy(boardOut, s, bLen);
    boardOut[bLen] = '\0';
  }
  idxOut = (uint8_t)v;
  return true;
}

inline bool validCapiServoTarget(const char *s) {
  uint8_t idx = 0;
  return parseCapiServoTarget(s, nullptr, 0, idx);
}

inline bool setTargetField(Target target, char *out, const char *s) {
  if (!s) s = "";
  if (target == Target::kServoGroup) {
    if (*s && !validGroupTarget(s)) return false;
    strncpy(out, s, kTargetNameLen - 1);
    out[kTargetNameLen - 1] = '\0';
    return true;
  }
  if (target == Target::kCapiServo) {
    if (*s && !validCapiServoTarget(s)) return false;
    strncpy(out, s, kTargetNameLen - 1);
    out[kTargetNameLen - 1] = '\0';
    return true;
  }
  return AnalogPercent::setPrefix(out, s);
}

// ---- config line ------------------------------------------------------------
// sbind=N,side,source,target,arg,inMin,inMax,invert[,prefix[,altPrefix]]
// (N 1-based). The part after "sbind=" is also the value POSTed as
// /api/config key sbind_<N-1>. prefix and altPrefix are the kPercent
// commands, normal and with the Alt button held; empty if left off.

// Parses "side,source,target,arg,inMin,inMax,invert[,prefix[,altPrefix]]"
// into `out`. Returns false (leaving `out` untouched) on a short or
// out-of-range line or a prefix that isn't AnalogPercent::validPrefix().
inline bool parseBinding(const char *csv, Binding *out) {
  long v[7];
  int n = 0;
  const char *p = csv;
  const char *prefix = "";
  while (n < 7) {
    char *end = nullptr;
    v[n] = strtol(p, &end, 10);
    if (end == p) return false;
    n++;
    if (*end != ',') break;
    p = end + 1;
    if (n == 7) prefix = p;
  }
  if (n < 7) return false;
  if (v[0] < 0 || v[0] > 1) return false;
  if (v[1] < 0 || v[1] >= (long)Source::kCount) return false;
  if (v[2] < 0 || v[2] >= (long)Target::kCount) return false;
  if (v[3] < 0 || v[3] > 255) return false;
  if (v[4] < -32768 || v[4] > 32767 || v[5] < -32768 || v[5] > 32767) return false;
  Binding b;
  b.used = true;
  b.side = (uint8_t)v[0];
  b.source = (Source)v[1];
  b.target = (Target)v[2];
  b.arg = (uint8_t)v[3];
  b.inMin = (int16_t)v[4];
  b.inMax = (int16_t)v[5];
  b.invert = v[6] != 0;
  // prefix[,altPrefix]: neither may hold a comma, so split on the first.
  char first[kTargetNameLen + 1];
  const char *comma = strchr(prefix, ',');
  size_t len = comma ? (size_t)(comma - prefix) : strlen(prefix);
  if (len >= sizeof(first)) return false;
  memcpy(first, prefix, len);
  first[len] = '\0';
  if (!setTargetField(b.target, b.prefix, first)) return false;
  if (comma && !setTargetField(b.target, b.altPrefix, comma + 1)) return false;
  *out = b;
  return true;
}

// Writes the parseBinding() form into `buf`. Returns the length written.
// The longest line formatBinding() writes, NUL included.
constexpr size_t kLineLen = 104;

inline int formatBinding(const Binding &b, char *buf, size_t size) {
  bool alt = b.altPrefix[0] != '\0';
  return snprintf(buf, size, "%u,%u,%u,%u,%d,%d,%u%s%s%s%s", (unsigned)b.side,
                  (unsigned)b.source, (unsigned)b.target, (unsigned)b.arg,
                  (int)b.inMin, (int)b.inMax, b.invert ? 1u : 0u,
                  b.prefix[0] || alt ? "," : "", b.prefix,
                  alt ? "," : "", b.altPrefix);
}

// ---- conflicts ------------------------------------------------------------------
// Bindings that would fight over the same output are refused by the web API
// (and flagged if config.txt already has them): one Dome position on the
// droid, and not alongside a Dome flick; one Dome flick, Drive accelerator
// and Dome speed per controller; one Servo binding per channel; and no two
// Send percent bindings sending the same command at the same moment.

inline const char *sideName(uint8_t side) { return side ? "left" : "right"; }

// Why `cand`, in slot `index`, can't sit beside the other bindings: writes
// the reason into `buf` and returns true, or returns false.
inline bool conflictReason(const Binding *all, int index, const Binding &cand, char *buf, size_t size) {
  if (!cand.used || cand.target == Target::kNone) return false;
  for (int j = 0; j < kMaxBindings; j++) {
    const Binding &o = all[j];
    if (j == index || !o.used || o.target == Target::kNone) continue;
    bool sameSide = o.side == cand.side;
    Target t = cand.target;
    if (t == Target::kDomePosition && o.target == Target::kDomePosition) {
      snprintf(buf, size, "Dome position is already set on the %s controller", sideName(o.side));
      return true;
    }
    if ((t == Target::kDomePosition && o.target == Target::kDomeFlick) ||
        (t == Target::kDomeFlick && o.target == Target::kDomePosition)) {
      snprintf(buf, size, "Dome position and Dome flick would fight over the dome");
      return true;
    }
    if (sameSide && t == o.target &&
        (t == Target::kDomeFlick || t == Target::kDriveAccel || t == Target::kDomeSpeed)) {
      snprintf(buf, size, "The %s controller already has a %s", sideName(o.side),
               t == Target::kDomeFlick ? "Dome flick" : t == Target::kDriveAccel ? "Drive accelerator" : "Dome speed");
      return true;
    }
    if (t == Target::kServo && o.target == Target::kServo && cand.arg == o.arg) {
      snprintf(buf, size, "Servo channel %u is already moved by another input", (unsigned)cand.arg);
      return true;
    }
    if (t == Target::kPercent && o.target == Target::kPercent) {
      const char *c = AnalogPercent::clashingCommand(cand.prefix, cand.altPrefix, o.prefix, o.altPrefix, false);
      if (c) {
        snprintf(buf, size, "Another input already sends %s", c);
        return true;
      }
    }
    if (t == Target::kServoGroup && o.target == Target::kServoGroup) {
      for (int held = 0; held < 2; held++) {
        const char *c1 = AnalogPercent::choosePrefix(cand.prefix, cand.altPrefix, held != 0);
        const char *c2 = AnalogPercent::choosePrefix(o.prefix, o.altPrefix, held != 0);
        if (*c1 && *c2 && strcasecmp(c1, c2) == 0) {
          snprintf(buf, size, "Another input already moves group %s", c1);
          return true;
        }
      }
    }
    if (t == Target::kCapiServo && o.target == Target::kCapiServo) {
      for (int held = 0; held < 2; held++) {
        const char *c1 = AnalogPercent::choosePrefix(cand.prefix, cand.altPrefix, held != 0);
        const char *c2 = AnalogPercent::choosePrefix(o.prefix, o.altPrefix, held != 0);
        if (*c1 && *c2 && strcmp(c1, c2) == 0) {
          snprintf(buf, size, "Another input already moves servo %s", c1);
          return true;
        }
      }
    }
  }
  return false;
}

// Another binding reads the same input (controller and source): allowed --
// pulling a trigger can both open panels and press a button -- but shown.
inline bool sharesInput(const Binding *all, int index) {
  const Binding &b = all[index];
  if (!b.used || b.target == Target::kNone) return false;
  for (int j = 0; j < kMaxBindings; j++) {
    const Binding &o = all[j];
    if (j != index && o.used && o.target != Target::kNone && o.side == b.side && o.source == b.source) return true;
  }
  return false;
}

// ---- evaluation ---------------------------------------------------------------

struct ServoMove {
  uint8_t channel;  // 1-based
  float pos;        // 0..1 across the channel's travel
};

struct ButtonEvent {
  unsigned num;
  bool up;
  bool longUp;
};

// A kPercent binding's command to send, e.g. "DM:PIEPCT42".
struct PercentSend {
  uint8_t index;
  char command[AnalogPercent::kCommandLen];
};

// A kServoGroup or kCapiServo binding's uniform percent update.
struct ServoTargetSend {
  uint8_t index = 0;
  Target kind = Target::kNone;
  char target[kTargetNameLen] = {};
  uint8_t pct = 0;
};

// Streams a named servo group or CAPI servo target as 0..100%.
// Reuses AnalogPercent::Smoother and AnalogPercent::Stream for identical
// dead-zone, smoothing, rate limiting, and instant close behavior.
class ServoTargetStream {
public:
  bool step(Target kind, const char *target, bool live, float v, uint32_t nowMs,
            ServoTargetSend *out) {
    if (!target) target = "";
    if (kind != fKind || strcmp(target, fTarget) != 0) {
      int pct = fStream.release();
      fSmooth.reset();
      Target oldKind = fKind;
      char oldTarget[kTargetNameLen];
      memcpy(oldTarget, fTarget, sizeof(oldTarget));
      fKind = kind;
      strncpy(fTarget, target, kTargetNameLen - 1);
      fTarget[kTargetNameLen - 1] = '\0';
      if (pct >= 0 && oldTarget[0] != '\0') {
        writeOut(out, oldKind, oldTarget, pct);
        return true;
      }
    }
    if (!fTarget[0]) return false;
    int pct;
    if (live) {
      pct = fStream.update(AnalogPercent::toPercent(fSmooth.update(v, nowMs)), nowMs);
    } else {
      fSmooth.reset();
      pct = fStream.release();
    }
    if (pct < 0 && live) pct = fStream.tick(nowMs);
    if (pct < 0) return false;
    writeOut(out, fKind, fTarget, pct);
    return true;
  }

  bool tick(uint32_t nowMs, ServoTargetSend *out) {
    if (!fTarget[0]) return false;
    int pct = fStream.tick(nowMs);
    if (pct < 0) return false;
    writeOut(out, fKind, fTarget, pct);
    return true;
  }

  bool release(ServoTargetSend *out) {
    int pct = fStream.release();
    fSmooth.reset();
    bool r = pct >= 0 && fTarget[0] != '\0';
    if (r) writeOut(out, fKind, fTarget, pct);
    fTarget[0] = '\0';
    fKind = Target::kNone;
    return r;
  }

private:
  static void writeOut(ServoTargetSend *out, Target kind, const char *target, int pct) {
    if (!out) return;
    out->kind = kind;
    strncpy(out->target, target, kTargetNameLen - 1);
    out->target[kTargetNameLen - 1] = '\0';
    out->pct = pct < 0 ? 0 : (pct > 100 ? 100 : (uint8_t)pct);
  }

  Target fKind = Target::kNone;
  char fTarget[kTargetNameLen] = {};
  AnalogPercent::Stream fStream;
  AnalogPercent::Smoother fSmooth;
};

// What one uplink asks for. A scale of -1 means "this side has no binding
// for it".
struct Outputs {
  float driveScale = -1;
  float domeScale = -1;
  bool hasDomeAngle = false;
  float domeAngle = 0;   // degrees from front, from a tilt binding
  float domeTurn = 0;    // degrees to add, from a rotation-rate binding
  ServoMove servos[kMaxBindings];
  int servoCount = 0;
  ButtonEvent buttons[kMaxBindings];
  int buttonCount = 0;
  PercentSend percents[kMaxBindings];
  int percentCount = 0;
  ServoTargetSend servoTargets[kMaxBindings];
  int servoTargetCount = 0;
};

class Evaluator {
public:
  // The droid-wide flick top speed and friction, percent
  // (params.flicktop/flickfriction). Set before evaluate()/flickSpeed().
  void setFlickTuning(uint8_t topPct, uint8_t frictionPct) {
    fFlickTop = topPct;
    fFlickFriction = frictionPct;
  }

  // Evaluates every binding for `side` against one uplink. altHeld picks
  // kPercent bindings' alt commands.
  void evaluate(uint8_t side, const Snips::UplinkPacket &pkt, uint32_t nowMs,
                const Binding *bindings, Outputs *out, bool altHeld = false) {
    for (int i = 0; i < kMaxBindings; i++) {
      const Binding &b = bindings[i];
      if (!b.used || b.side != side || b.target == Target::kNone) continue;
      float raw;
      if (!sourceValue(b.source, pkt, &raw)) continue;
      float v = normalize(b, raw);
      switch (b.target) {
        case Target::kDriveAccel:
          if (v > out->driveScale) out->driveScale = v;
          break;
        case Target::kDomeSpeed:
          if (v > out->domeScale) out->domeScale = v;
          break;
        case Target::kDomePosition:
          if (isRate(b.source)) {
            out->domeTurn += integrate(i, b.invert ? -raw : raw, nowMs);
          } else {
            out->hasDomeAngle = true;
            out->domeAngle = (v * 2.0f - 1.0f) * b.arg;
          }
          break;
        case Target::kServo:
          if (b.arg >= 1) out->servos[out->servoCount++] = {b.arg, v};
          break;
        case Target::kButton:
          pressButton(i, v, nowMs, out);
          break;
        case Target::kDomeFlick:
          if (isRate(b.source)) fFlick[i].feed(b.invert ? -raw : raw, altHeld, nowMs, flickConfig(b, fFlickTop, fFlickFriction));
          break;
        case Target::kPercent: {
          // Alt pressed or let go mid-pull: closes one command, then opens
          // the other on the next uplink.
          const char *prefix = AnalogPercent::choosePrefix(b.prefix, b.altPrefix, altHeld);
          keepSent(i, fPercent[i].step(prefix, true, v, nowMs, nextCommand(out)), out);
          break;
        }
        case Target::kServoGroup:
        case Target::kCapiServo: {
          const char *target = AnalogPercent::choosePrefix(b.prefix, b.altPrefix, altHeld);
          keepServoTarget(i, fServoTarget[i].step(b.target, target, true, v, nowMs, nextServoTarget(out)), out);
          break;
        }
        default:
          break;
      }
    }
  }

  // Call every loop, uplink or not: sends a kPercent, kServoGroup, or kCapiServo
  // binding's latest value once its rate-limit window has passed (analog_percent.h).
  void tick(uint32_t nowMs, const Binding *bindings, Outputs *out) {
    for (int i = 0; i < kMaxBindings; i++) {
      const Binding &b = bindings[i];
      if (!b.used) continue;
      if (b.target == Target::kPercent) {
        keepSent(i, fPercent[i].tick(nowMs, nextCommand(out)), out);
      } else if (b.target == Target::kServoGroup || b.target == Target::kCapiServo) {
        keepServoTarget(i, fServoTarget[i].tick(nowMs, nextServoTarget(out)), out);
      }
    }
  }

  // The dome speed flick bindings ask for now, -1..1 (0 for none): the
  // fastest one coasting. Call every loop.
  float flickSpeed(uint32_t nowMs, const Binding *bindings) {
    float best = 0;
    for (int i = 0; i < kMaxBindings; i++) {
      const Binding &b = bindings[i];
      if (!b.used || b.target != Target::kDomeFlick) {
        fFlick[i].stop();  // edited away mid-coast
        continue;
      }
      float v = fFlick[i].speed(nowMs, flickConfig(b, fFlickTop, fFlickFriction));
      if (fabsf(v) > fabsf(best)) best = v;
    }
    return best;
  }

  // The dome stick moved, e-stop, the dome motor went off: stop coasting.
  void stopFlicks() {
    for (auto &f : fFlick) f.stop();
  }

  // Binding `i` is about to be edited or removed: whatever its command
  // or servo target opened is closed first, and its stream starts over.
  void releasePercent(int i, Outputs *out) {
    if (i < 0 || i >= kMaxBindings) return;
    if (out) {
      keepSent(i, fPercent[i].release(nextCommand(out)), out);
      keepServoTarget(i, fServoTarget[i].release(nextServoTarget(out)), out);
    } else {
      fPercent[i].release(fScratch);
      fServoTarget[i].release(&fServoScratch);
    }
  }

  // Forgets held buttons and integration state for `side`'s bindings, so a
  // reconnect starts clean and a held binding doesn't fire on its first
  // uplink back. With `out`, a kPercent/kServoGroup/kCapiServo binding left
  // above 0 sends 0, so the panels don't stay open with no one holding them.
  void reset(uint8_t side, const Binding *bindings, Outputs *out = nullptr) {
    for (int i = 0; i < kMaxBindings; i++) {
      if (bindings[i].side != side) continue;
      releasePercent(i, out);
      fFlick[i].stop();
      fPressed[i] = false;
      fLongPress[i] = ButtonLongPress();
      fLastMs[i] = 0;
      fHaveLast[i] = false;
    }
  }

private:
  // Where a stream writes its command: the next percents[] slot, or
  // scratch space once they're all used.
  char *nextCommand(Outputs *out) {
    return out->percentCount < kMaxBindings ? out->percents[out->percentCount].command : fScratch;
  }

  // A stream wrote a command into nextCommand(): keep it.
  void keepSent(int i, bool sent, Outputs *out) {
    if (!sent || out->percentCount >= kMaxBindings) return;
    out->percents[out->percentCount].index = (uint8_t)i;
    out->percentCount++;
  }

  ServoTargetSend *nextServoTarget(Outputs *out) {
    return out->servoTargetCount < kMaxBindings ? &out->servoTargets[out->servoTargetCount] : &fServoScratch;
  }

  void keepServoTarget(int i, bool sent, Outputs *out) {
    if (!sent || out->servoTargetCount >= kMaxBindings) return;
    out->servoTargets[out->servoTargetCount].index = (uint8_t)i;
    out->servoTargetCount++;
  }

  float integrate(int i, float rateDps, uint32_t nowMs) {
    float turned = 0;
    if (fHaveLast[i] && nowMs - fLastMs[i] <= kMaxIntegrateGapMs) {
      turned = rateDps * (float)(nowMs - fLastMs[i]) / 1000.0f;
    }
    fHaveLast[i] = true;
    fLastMs[i] = nowMs;
    return turned;
  }

  void pressButton(int i, float v, uint32_t nowMs, Outputs *out) {
    bool wasPressed = fPressed[i];
    if (!wasPressed && v >= kPressAbove) fPressed[i] = true;
    else if (wasPressed && v <= kReleaseBelow) fPressed[i] = false;
    bool down = !wasPressed && fPressed[i];
    bool up = wasPressed && !fPressed[i];
    auto r = fLongPress[i].update(down, up, fPressed[i], nowMs, DEFAULT_LONG_PRESS_MS);
    if (r.up || r.longUp) out->buttons[out->buttonCount++] = {buttonFor(i), r.up, r.longUp};
  }

  bool fPressed[kMaxBindings] = {};
  ButtonLongPress fLongPress[kMaxBindings];
  uint32_t fLastMs[kMaxBindings] = {};
  bool fHaveLast[kMaxBindings] = {};
  AnalogPercent::PrefixedStream fPercent[kMaxBindings];
  ServoTargetStream fServoTarget[kMaxBindings];
  DomeFlick::Coaster fFlick[kMaxBindings];
  uint8_t fFlickTop = DomeFlick::kDefaultTopPct;
  uint8_t fFlickFriction = DomeFlick::kDefaultFrictionPct;
  char fScratch[AnalogPercent::kCommandLen];
  ServoTargetSend fServoScratch;
};

}  // namespace SnipsBindings
