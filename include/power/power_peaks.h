// power_peaks.h
// The highest draws on each power circuit this session (since boot or the
// last reset), with what was going on at the time: the commands started just
// before (recent_commands.h) and whether the drive and dome were in use.
//
// Keeps the top kTop separate peaks per circuit, by current. Readings within
// kSeparationMs of a recorded peak belong to that peak (one surge, one
// entry): a higher one raises it, a lower one is ignored. Only draw counts;
// regen (negative current) never does.
//
// Deliberately free of any Arduino dependency so it's unit-testable natively.
#pragma once

#include <stdint.h>
#include <string.h>
#include "power/power_model.h"
#include "console/recent_commands.h"

namespace dps {

// Whether a stick is pushed past the dead band (12 of 127): counts as the
// drive or dome being in use for a peak's context.
inline bool stickDeflected(int x, int y, int deadband = 12) {
  return x > deadband || x < -deadband || y > deadband || y < -deadband;
}

struct PeakContext {
  static constexpr uint8_t kMaxCmds = 3;
  // How far back a command counts as running when a peak happens.
  static constexpr uint32_t kCommandWindowMs = 10000;
  uint8_t cmdCount = 0;
  char cmd[kMaxCmds][RecentCommands::kNameLen] = {};
  uint32_t cmdAgoMs[kMaxCmds] = {};
  bool driving = false;     // the drive stick was in use
  bool domeMoving = false;  // the dome was turning, or its stick in use

  // The commands started within windowMs before nowMs, newest first.
  void fillCommands(const RecentCommands &recent, uint32_t nowMs, uint32_t windowMs) {
    cmdCount = 0;
    for (uint8_t i = 0; i < kMaxCmds; i++) {
      uint32_t ago = 0;
      const char *name = recent.within(i, nowMs, windowMs, &ago);
      if (!name) break;
      strncpy(cmd[i], name, sizeof(cmd[i]) - 1);
      cmd[i][sizeof(cmd[i]) - 1] = '\0';
      cmdAgoMs[i] = ago;
      cmdCount++;
    }
  }
};

struct Peak {
  uint32_t atMs = 0;
  int32_t ma = 0;
  int32_t mv = 0;  // output voltage (or battery, if that's all there was)
  int32_t vbatMv = kAbsent;
  PeakContext ctx;

  int32_t mw() const { return (int32_t)((int64_t)ma * mv / 1000); }
};

class PeakTracker {
public:
  static constexpr uint8_t kTop = 5;
  static constexpr uint32_t kSeparationMs = 10000;

  // Whether a reading of `ma` now would be recorded, so the caller only
  // gathers the context when it's needed.
  bool wants(uint8_t circuit, int32_t ma, uint32_t nowMs) const {
    const List *l = list(circuit);
    if (!l || ma <= 0) return false;
    int8_t same = sameSurge(*l, nowMs);
    if (same >= 0) return ma > l->peaks[same].ma;
    return l->count < kTop || ma > l->peaks[l->count - 1].ma;
  }

  // Records a reading `wants()` accepted (does nothing otherwise).
  void record(uint8_t circuit, int32_t ma, int32_t mv, uint32_t nowMs, const PeakContext &ctx,
              int32_t vbatMv = kAbsent) {
    if (!wants(circuit, ma, nowMs)) return;
    List &l = *list(circuit);
    int8_t slot = sameSurge(l, nowMs);
    if (slot < 0) slot = (int8_t)(l.count < kTop ? l.count++ : l.count - 1);  // replaces the smallest
    Peak &p = l.peaks[slot];
    p.atMs = nowMs;
    p.ma = ma;
    p.mv = mv;
    p.vbatMv = vbatMv;
    p.ctx = ctx;
    // Keep largest first: the changed entry only ever moves up.
    for (int8_t i = slot; i > 0 && l.peaks[i].ma > l.peaks[i - 1].ma; i--) {
      Peak t = l.peaks[i];
      l.peaks[i] = l.peaks[i - 1];
      l.peaks[i - 1] = t;
    }
    l.changes++;
  }

  uint8_t count(uint8_t circuit) const {
    const List *l = list(circuit);
    return l ? l->count : 0;
  }

  // Largest first.
  const Peak *at(uint8_t circuit, uint8_t i) const {
    const List *l = list(circuit);
    return (l && i < l->count) ? &l->peaks[i] : nullptr;
  }

  // Counts every change, so a log can tell when a new peak was recorded.
  uint32_t changes(uint8_t circuit) const {
    const List *l = list(circuit);
    return l ? l->changes : 0;
  }

  void reset() {
    for (List &l : fLists) {
      uint32_t c = l.changes;
      l = List();
      l.changes = c;
    }
  }

private:
  struct List {
    Peak peaks[kTop];
    uint8_t count = 0;
    uint32_t changes = 0;
  };

  List *list(uint8_t c) { return (c >= 1 && c <= kCircuitCount) ? &fLists[c - 1] : nullptr; }
  const List *list(uint8_t c) const { return (c >= 1 && c <= kCircuitCount) ? &fLists[c - 1] : nullptr; }

  static int8_t sameSurge(const List &l, uint32_t nowMs) {
    for (uint8_t i = 0; i < l.count; i++)
      if (nowMs - l.peaks[i].atMs < kSeparationMs) return (int8_t)i;
    return -1;
  }

  List fLists[kCircuitCount];
};

}  // namespace dps
