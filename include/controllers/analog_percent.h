// analog_percent.h
// Streams an analog input (a trigger) as "<prefix><percent>" serial
// commands, e.g. DM:PIEPCT42 to hold the dome's pie panels 42% open
// (AstroPixelsPlus PRs #7/#8). Used by Snips analog bindings
// (snips_bindings.h, target kPercent) and the Bluetooth gamepad's L2/R2
// (params.btpct, bt_gamepad.cpp, through PrefixedStream).
//
// The dome moves its panels to the newest value it gets, so:
//   - a resting trigger reads exactly 0 (dead zone) and full travel reads
//     exactly 100 (snap), so the panels can close and open all the way;
//   - travel in between is smoothed (Smoother, kSmoothingMs) so a noisy
//     trigger doesn't make the panels twitch; rest and full travel aren't,
//     so letting go still closes at once;
//   - a value is sent only when it moves by kDeadband or more (or reaches
//     0 or 100), and at most once per kMinIntervalMs per stream, with the
//     latest value sent at the end of each window so the final position
//     isn't lost (call tick() every loop);
//   - returning to rest sends 0 at once, rate limit or not;
//   - release() (controller disconnect) sends 0 if the panels were open;
//   - nothing is resent while the trigger is still, so a dome sequence can
//     take the panels back until the trigger moves again.
//
// Pure: no Arduino dependency, unit-tested natively.
#pragma once

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

namespace AnalogPercent {

constexpr float kDeadZone = 0.05f;  // at or below: 0
constexpr float kFullAt = 0.95f;    // at or above: 100
constexpr int kDeadband = 2;
constexpr uint32_t kMinIntervalMs = 50;  // ~20 Hz per stream
// Time constant of the travel smoothing: a step change is ~63 % through
// after this long and ~95 % after three times it.
constexpr float kSmoothingMs = 100.0f;

// Prefix storage, NUL included: "DM:WAVEPCT" is 10.
constexpr size_t kPrefixLen = 16;
// Longest command: prefix + "100" + NUL.
constexpr size_t kCommandLen = kPrefixLen + 3;

// 0..1 (trigger travel) to 0..100 with the dead zone and the snap.
inline int toPercent(float v) {
  if (!(v > kDeadZone)) return 0;  // also catches NaN
  if (v >= kFullAt) return 100;
  int pct = (int)((v - kDeadZone) / (kFullAt - kDeadZone) * 100.0f + 0.5f);
  if (pct < 0) pct = 0;
  if (pct > 100) pct = 100;
  return pct;
}

// A prefix is 1-15 printable characters with no space, comma (config
// separator), quote or backslash (JSON), so it can be stored and shown as is.
inline bool isPrefixChar(char c) {
  return c > ' ' && c <= '~' && c != ',' && c != '"' && c != '\\';
}

inline bool validPrefix(const char *s) {
  if (!s || !*s) return false;
  size_t n = 0;
  for (; s[n]; n++) {
    if (n >= kPrefixLen - 1 || !isPrefixChar(s[n])) return false;
  }
  return true;
}

// Copies `s` into `out` (kPrefixLen) if it's empty or valid. Returns false,
// leaving `out` untouched, otherwise.
inline bool setPrefix(char *out, const char *s) {
  if (!s) s = "";
  if (*s && !validPrefix(s)) return false;
  strncpy(out, s, kPrefixLen - 1);
  out[kPrefixLen - 1] = '\0';
  return true;
}

// "<prefix><pct>" into `buf`. Returns the length written.
inline int formatCommand(char *buf, size_t size, const char *prefix, int pct) {
  return snprintf(buf, size, "%s%d", prefix, pct);
}

// Exponential moving average of the travel (0..1), by elapsed time rather
// than per sample, so it smooths the same whether it's fed every loop
// (Bluetooth) or once per uplink (Snips). Rest (dead zone) and full travel
// pass straight through: the panels close and open fully without lag.
class Smoother {
public:
  float update(float v, uint32_t nowMs) {
    if (!(v > kDeadZone) || v >= kFullAt || !fPrimed) {
      fValue = (v > kDeadZone) ? v : 0.0f;  // NaN reads as rest
      fPrimed = v > kDeadZone && v < kFullAt;
      fMs = nowMs;
      return fValue;
    }
    float dt = (float)(uint32_t)(nowMs - fMs);
    fMs = nowMs;
    fValue += (v - fValue) * (dt / (kSmoothingMs + dt));
    return fValue;
  }

  void reset() { *this = Smoother(); }

private:
  float fValue = 0;
  uint32_t fMs = 0;
  bool fPrimed = false;  // fValue holds a smoothed in-between value
};

class Stream {
public:
  // Feed the current percent. Returns the percent to send now, or -1.
  int update(int pct, uint32_t nowMs) {
    fLatest = pct;
    if (!wants(pct)) {
      fPending = false;
      return -1;
    }
    if (pct == 0) return send(0, nowMs);  // back at rest: always, at once
    if (fSent >= 0 && nowMs - fSentMs < kMinIntervalMs) {
      fPending = true;
      return -1;
    }
    return send(pct, nowMs);
  }

  // Call every loop: sends the latest value once its window has passed.
  int tick(uint32_t nowMs) {
    if (!fPending || nowMs - fSentMs < kMinIntervalMs) return -1;
    fPending = false;
    return wants(fLatest) ? send(fLatest, nowMs) : -1;
  }

  // The controller went away: 0 if the panels were left open, else -1.
  // Starts over, so a resting trigger on reconnect sends nothing.
  int release() {
    int r = fSent > 0 ? 0 : -1;
    *this = Stream();
    return r;
  }

  int lastSent() const { return fSent; }

private:
  bool wants(int pct) const {
    if (fSent < 0) return pct > 0;  // nothing sent yet: rest isn't news
    if (pct == fSent) return false;
    if (pct == 0 || pct == 100) return true;
    int d = pct - fSent;
    return d >= kDeadband || d <= -kDeadband;
  }

  int send(int pct, uint32_t nowMs) {
    fSent = pct;
    fSentMs = nowMs;
    fPending = false;
    return pct;
  }

  int fSent = -1;  // last percent sent, -1 for none yet
  int fLatest = 0;
  uint32_t fSentMs = 0;
  bool fPending = false;
};

// The command an input streams: its alt command while the Alt button is
// held, if it has one, else its normal one.
inline const char *choosePrefix(const char *prefix, const char *altPrefix, bool altHeld) {
  if (altHeld && altPrefix && *altPrefix) return altPrefix;
  return prefix ? prefix : "";
}

// The command an input sends with Alt held or not ("" for none). A gamepad
// trigger's alt command applies only once it has a normal one
// (altNeedsNormal): without one, the trigger is a button.
inline const char *commandFor(const char *normal, const char *alt, bool altHeld, bool altNeedsNormal) {
  if (altNeedsNormal && !(normal && *normal)) return "";
  return choosePrefix(normal, alt, altHeld);
}

// The command two inputs would both send at the same moment (Alt held, or
// not), fighting over what it moves, or nullptr if they never do.
inline const char *clashingCommand(const char *normal1, const char *alt1,
                                   const char *normal2, const char *alt2, bool altNeedsNormal) {
  for (int held = 0; held < 2; held++) {
    const char *c1 = commandFor(normal1, alt1, held != 0, altNeedsNormal);
    const char *c2 = commandFor(normal2, alt2, held != 0, altNeedsNormal);
    if (*c1 && strcmp(c1, c2) == 0) return c1;
  }
  return nullptr;
}

// A Stream with its prefix taken from a setting that can change under it: a
// setting edited live from the web UI, or the Alt button switching to the
// alt command. A change first closes (sends 0 to) what the old command
// opened. An empty prefix means the input isn't streamed.
class PrefixedStream {
public:
  // Call every loop. prefix: the setting now. live: the controller is
  // connected. v: the input's travel, 0..1. Writes a command to send into
  // `cmd` (kCommandLen) and returns true, or returns false.
  bool step(const char *prefix, bool live, float v, uint32_t nowMs, char *cmd) {
    if (!prefix) prefix = "";
    if (strcmp(prefix, fPrefix) != 0) {
      // Changed or cleared: close what the old command opened first.
      int pct = fStream.release();
      fSmooth.reset();
      char old[kPrefixLen];
      memcpy(old, fPrefix, sizeof(old));
      if (!setPrefix(fPrefix, prefix)) fPrefix[0] = '\0';
      if (pct >= 0) {
        formatCommand(cmd, kCommandLen, old, pct);
        return true;
      }
    }
    if (!fPrefix[0]) return false;
    int pct;
    if (live) {
      pct = fStream.update(toPercent(fSmooth.update(v, nowMs)), nowMs);
    } else {
      fSmooth.reset();
      pct = fStream.release();
    }
    if (pct < 0 && live) pct = fStream.tick(nowMs);
    if (pct < 0) return false;
    formatCommand(cmd, kCommandLen, fPrefix, pct);
    return true;
  }

  // Between new values: sends the latest one once its window has passed.
  bool tick(uint32_t nowMs, char *cmd) {
    if (!fPrefix[0]) return false;
    int pct = fStream.tick(nowMs);
    if (pct < 0) return false;
    formatCommand(cmd, kCommandLen, fPrefix, pct);
    return true;
  }

  // Disconnect or a removed binding: sends 0 for what's open, then forgets
  // the command, so the next step() starts fresh.
  bool release(char *cmd) {
    int pct = fStream.release();
    fSmooth.reset();
    bool r = pct >= 0 && fPrefix[0];
    if (r) formatCommand(cmd, kCommandLen, fPrefix, pct);
    fPrefix[0] = '\0';
    return r;
  }

private:
  char fPrefix[kPrefixLen] = {};
  Stream fStream;
  Smoother fSmooth;
};

}  // namespace AnalogPercent
