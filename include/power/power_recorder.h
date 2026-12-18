// power_recorder.h
// Records what the power boards report over time: the graph history
// (power_history.h), the session peaks (power_peaks.h) and the optional SD
// log (power_log.h). Fed every reading by PowerSystem (power_system.h).
//
// A peak is written to the log once its surge is over (kSeparationMs with
// nothing higher), so a ramp up to it is one row, not one per reading.
//
// Deliberately free of any Arduino dependency so it's unit-testable natively.
#pragma once

#include <stdint.h>
#include "power/power_history.h"
#include "power/power_json.h"
#include "power/power_log.h"
#include "power/power_peaks.h"
#include "power/power_system.h"
#include "console/recent_commands.h"

namespace dps {

// What the motors are doing, for a peak's context.
class MotionSource {
public:
  virtual ~MotionSource() {}
  virtual bool driving() const = 0;
  virtual bool domeMoving() const = 0;
};

class PowerRecorder : public ReadingObserver {
public:
  PowerRecorder(LogStore &store, const RecentCommands &commands, const MotionSource &motion)
      : fLog(store), fCommands(commands), fMotion(motion) {}

  void onReading(const Reading &r, uint32_t nowMs) override {
    if (r.circuit < 1 || r.circuit > kCircuitCount) return;
    fHistory.add(r, nowMs);
    fLog.sample(r, nowMs);
    if (r.currentMa == kAbsent || !fPeaks.wants(r.circuit, r.currentMa, nowMs)) return;
    Peak p;
    p.atMs = nowMs;
    p.ma = r.currentMa;
    p.mv = r.voutMv != kAbsent ? r.voutMv : (r.vbatMv != kAbsent ? r.vbatMv : 0);
    p.ctx.fillCommands(fCommands, nowMs, PeakContext::kCommandWindowMs);
    p.ctx.driving = fMotion.driving();
    p.ctx.domeMoving = fMotion.domeMoving();
    p.vbatMv = r.vbatMv;
    fPeaks.record(r.circuit, p.ma, p.mv, nowMs, p.ctx, p.vbatMv);
    // A new surge: the last one is over, so log it now.
    Pending &pend = fToLog[r.circuit - 1];
    if (pend.has && nowMs - pend.peak.atMs >= PeakTracker::kSeparationMs)
      fLog.peak(r.circuit, pend.peak, nowMs);
    pend.peak = p;
    pend.has = true;
  }

  // Settings come from params every loop, so they apply live.
  void tick(uint32_t nowMs, bool logOn, uint8_t intervalS, uint32_t logMaxBytes) {
    fLog.configure(logOn, intervalS, logMaxBytes, nowMs);
    fHistory.tick(nowMs);
    for (uint8_t i = 0; i < kCircuitCount; i++) {
      Pending &pend = fToLog[i];
      if (pend.has && nowMs - pend.peak.atMs >= PeakTracker::kSeparationMs) {
        fLog.peak((uint8_t)(i + 1), pend.peak, nowMs);
        pend.has = false;
      }
    }
    fLog.tick(nowMs);
  }

  void resetPeaks() {
    fPeaks.reset();
    for (Pending &p : fToLog) p.has = false;
  }

  const PowerHistory &history() const { return fHistory; }
  const PeakTracker &peaks() const { return fPeaks; }
  PowerLog &log() { return fLog; }
  const PowerLog &log() const { return fLog; }

private:
  struct Pending {
    Peak peak;
    bool has = false;
  };

  PowerHistory fHistory;
  PeakTracker fPeaks;
  PowerLog fLog;
  const RecentCommands &fCommands;
  const MotionSource &fMotion;
  Pending fToLog[kCircuitCount];
};

// ---- JSON --------------------------------------------------------------------

inline void appendPeakJson(String &json, const Peak &p, uint32_t nowMs) {
  json += "{";
  appendJsonInt(json, "age_ms", (int32_t)PowerModel::age(nowMs, p.atMs));
  json += ",";
  appendJsonInt(json, "ma", p.ma);
  json += ",";
  appendJsonInt(json, "mv", p.mv);
  json += ",";
  appendJsonInt(json, "mw", p.mw());
  json += ",\"cmds\":[";
  for (uint8_t i = 0; i < p.ctx.cmdCount; i++) {
    if (i) json += ",";
    json += "{\"name\":";
    appendJsonString(json, p.ctx.cmd[i]);
    json += ",";
    appendJsonInt(json, "before_ms", (int32_t)p.ctx.cmdAgoMs[i]);
    json += "}";
  }
  json += "],\"driving\":";
  json += p.ctx.driving ? "true" : "false";
  json += ",\"dome_moving\":";
  json += p.ctx.domeMoving ? "true" : "false";
  json += "}";
}

// GET /api/power/history?c=N&range_s=S: the circuit's graph points from the
// last `rangeS` seconds (oldest first, as [age_ms, min_ma, avg_ma, max_ma,
// vbat_mv, soc]) and its session peaks (largest first).
inline String buildHistoryJson(const PowerRecorder &rec, uint8_t circuit, uint32_t rangeS, uint32_t nowMs) {
  const PowerHistory &h = rec.history();
  String json;
  json.reserve(256 + (size_t)h.count(circuit) * 52 + (size_t)rec.peaks().count(circuit) * 96);
  json = "{\"circuit\":";
  json += (unsigned)circuit;
  json += ",\"bucket_ms\":";
  json += (unsigned long)PowerHistory::kBucketMs;
  json += ",\"points\":[";
  bool first = true;
  char buf[96];
  for (uint16_t i = 0; i < h.count(circuit); i++) {
    const HistoryPoint *p = h.at(circuit, i);
    uint32_t age = PowerModel::age(nowMs, p->endMs);
    if (age > rangeS * 1000) continue;
    char v[12], s[8];
    if (p->vbatMv == kAbsent) snprintf(v, sizeof(v), "null");
    else snprintf(v, sizeof(v), "%ld", (long)p->vbatMv);
    if (p->socPct == kAbsent || p->socPct == kSocUnknown) snprintf(s, sizeof(s), "null");
    else snprintf(s, sizeof(s), "%ld", (long)p->socPct);
    snprintf(buf, sizeof(buf), "%s[%lu,%ld,%ld,%ld,%s,%s]", first ? "" : ",", (unsigned long)age,
             (long)p->minMa, (long)p->avgMa, (long)p->maxMa, v, s);
    json += buf;
    first = false;
  }
  json += "],\"peaks\":[";
  for (uint8_t i = 0; i < rec.peaks().count(circuit); i++) {
    if (i) json += ",";
    appendPeakJson(json, *rec.peaks().at(circuit, i), nowMs);
  }
  json += "]}";
  return json;
}

// GET /api/powerlog: the settings (from params: they apply at the next
// tick), the log's state and its files (newest first).
inline String buildPowerLogJson(const PowerLog &log, LogStore &store, bool enabled, uint8_t intervalS,
                                uint32_t maxBytes) {
  LogFileInfo files[PowerLog::kMaxFiles];
  uint8_t n = store.list(files, PowerLog::kMaxFiles);
  // Newest (highest number) first; other files aren't ours.
  for (uint8_t i = 1; i < n; i++)
    for (uint8_t j = i; j > 0 && powerLogIndex(files[j].name) > powerLogIndex(files[j - 1].name); j--) {
      LogFileInfo t = files[j];
      files[j] = files[j - 1];
      files[j - 1] = t;
    }
  String json;
  json.reserve(256 + (size_t)n * 52);
  json = "{\"enabled\":";
  json += enabled ? "true" : "false";
  json += ",\"interval_s\":";
  json += (unsigned)intervalS;
  json += ",\"capped\":";
  json += log.capped() ? "true" : "false";
  json += ",\"clock\":";
  json += log.clockKnown() ? "true" : "false";
  json += ",\"current\":";
  appendJsonString(json, log.currentFile());
  json += ",\"max_bytes\":";
  json += (unsigned long)maxBytes;
  uint64_t used = 0;
  String list;
  list.reserve((size_t)n * 48);
  bool first = true;
  for (uint8_t i = 0; i < n; i++) {
    if (!powerLogIndex(files[i].name)) continue;
    used += files[i].size;
    list += first ? "{\"name\":" : ",{\"name\":";
    appendJsonString(list, files[i].name);
    list += ",\"size\":";
    list += String((unsigned long)files[i].size);
    list += "}";
    first = false;
  }
  json += ",\"used_bytes\":";
  json += String((unsigned long)used);
  json += ",\"files\":[";
  json += list;
  json += "]}";
  return json;
}

}  // namespace dps
