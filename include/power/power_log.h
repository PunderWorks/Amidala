// power_log.h
// The optional power log on the SD card (config powerlog, off by default):
// a CSV file per boot under /powerlog with one row per circuit per interval
// (powerloginterval seconds, default 10) holding the min, average and max
// current over it, plus a row for every new session peak (power_peaks.h)
// with what was running at the time.
//
// Rows are collected in memory and written in one append every kFlushMs,
// never per reading. All the power logs together stay under maxBytes
// (powerlogmaxkb): the oldest files are deleted first, and if this boot's
// file alone would pass the limit, rows are dropped (capped()) until there's
// room again.
//
// Amidala has no clock, so rows carry the time since boot; once the Power
// page has told it the time (setClock()), they carry the real time too.
//
// The SD card is behind LogStore so all of this is unit-testable natively;
// the firmware's adapter is a thin wrapper over SD.
#pragma once

#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "power/power_history.h"
#include "power/power_peaks.h"

// Where the firmware keeps the power logs on the SD card.
#define POWER_LOG_DIR "/powerlog"

namespace dps {

struct LogFileInfo {
  char name[24];
  uint32_t size;
};

// The files of the power log directory, by bare name.
class LogStore {
public:
  virtual ~LogStore() {}
  virtual bool append(const char *name, const char *data, size_t len) = 0;
  virtual bool remove(const char *name) = 0;
  // Up to `max` files; returns how many.
  virtual uint8_t list(LogFileInfo *out, uint8_t max) = 0;
};

// "power_00042.csv" -> 42, anything else -> 0.
inline uint32_t powerLogIndex(const char *name) {
  unsigned long v = 0;
  char tail[8];
  if (sscanf(name, "power_%lu.%7s", &v, tail) != 2 || strcmp(tail, "csv") != 0) return 0;
  return (uint32_t)v;
}

// The browser's clock (milliseconds since 1970, as Date.now() gives it).
// Anything before 2024 or unparseable is refused: better no time than a
// wrong one.
inline bool parseEpochMs(const char *s, uint64_t *out) {
  if (!s || !*s) return false;
  uint64_t v = 0;
  for (const char *p = s; *p; p++) {
    if (*p < '0' || *p > '9' || v > 100000000000000ull) return false;
    v = v * 10 + (uint64_t)(*p - '0');
  }
  if (v < 1704067200000ull) return false;  // 2024-01-01
  *out = v;
  return true;
}

// Seconds since 1970 -> "2026-12-09T16:40:05Z" (out at least 21 bytes).
inline void formatUtc(uint64_t epochS, char *out, size_t size) {
  uint32_t secs = (uint32_t)(epochS % 86400);
  int64_t days = (int64_t)(epochS / 86400);
  // Howard Hinnant's civil_from_days.
  days += 719468;
  int64_t era = days / 146097;
  uint32_t doe = (uint32_t)(days - era * 146097);
  uint32_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
  int64_t y = (int64_t)yoe + era * 400;
  uint32_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
  uint32_t mp = (5 * doy + 2) / 153;
  uint32_t d = doy - (153 * mp + 2) / 5 + 1;
  uint32_t m = mp < 10 ? mp + 3 : mp - 9;
  if (m <= 2) y++;
  snprintf(out, size, "%04d-%02u-%02uT%02u:%02u:%02uZ", (int)y, (unsigned)m, (unsigned)d,
           (unsigned)(secs / 3600), (unsigned)(secs / 60 % 60), (unsigned)(secs % 60));
}

class PowerLog {
public:
  static constexpr uint32_t kFlushMs = 60000;
  static constexpr uint8_t kMaxFiles = 32;  // listed at once (on the stack)
  static constexpr const char *kHeader =
      "kind,time,uptime_s,circuit,ma_min,ma_avg,ma_max,vbat_mv,soc_pct,mw,context\n";

  explicit PowerLog(LogStore &store) : fStore(store) {}

  // From params, every loop: so the settings apply live. Turning it off
  // writes what's collected first.
  void configure(bool enabled, uint8_t intervalS, uint32_t maxBytes, uint32_t nowMs) {
    if (fEnabled && !enabled) {
      flush(nowMs);
      for (Accumulator &a : fAcc) a.restart();
    }
    fEnabled = enabled;
    fIntervalMs = (uint32_t)(intervalS ? intervalS : 10) * 1000;
    fMaxBytes = maxBytes;
  }

  bool enabled() const { return fEnabled; }
  bool capped() const { return fCapped; }
  // This boot's file ("" until the first write).
  const char *currentFile() const { return fName; }

  // The real time, from the Power page: epochMs at nowMs.
  void setClock(uint64_t epochMs, uint32_t nowMs) {
    fClockEpochMs = epochMs;
    fClockAtMs = nowMs;
    fClockKnown = true;
  }
  bool clockKnown() const { return fClockKnown; }

  void sample(const Reading &r, uint32_t nowMs) {
    if (!fEnabled || r.circuit < 1 || r.circuit > kCircuitCount) return;
    fAcc[r.circuit - 1].add(r, nowMs);
  }

  void peak(uint8_t circuit, const Peak &p, uint32_t nowMs) {
    if (!fEnabled) return;
    char ctx[160];
    describe(p.ctx, ctx, sizeof(ctx));
    char row[256];
    int n = rowStart(row, sizeof(row), "peak", circuit, p.atMs);
    // No min or average for a peak; its battery voltage and load power.
    n += snprintf(row + n, sizeof(row) - n, ",,,%ld,", (long)p.ma);
    if (p.vbatMv != kAbsent) n += snprintf(row + n, sizeof(row) - n, "%ld", (long)p.vbatMv);
    snprintf(row + n, sizeof(row) - n, ",,%ld,\"%s\"\n", (long)p.mw(), ctx);
    add(row, nowMs);
  }

  void tick(uint32_t nowMs) {
    if (!fEnabled) return;
    for (uint8_t i = 0; i < kCircuitCount; i++) {
      Accumulator &a = fAcc[i];
      if (a.empty() || nowMs - a.firstMs < fIntervalMs) continue;
      char row[160];
      int n = rowStart(row, sizeof(row), "s", (uint8_t)(i + 1), nowMs);
      n += snprintf(row + n, sizeof(row) - n, ",%ld,%ld,%ld,", (long)a.minMa, (long)a.avgMa(),
                    (long)a.maxMa);
      if (a.vbatMv != kAbsent) n += snprintf(row + n, sizeof(row) - n, "%ld", (long)a.vbatMv);
      n += snprintf(row + n, sizeof(row) - n, ",");
      if (a.socPct != kAbsent && a.socPct != kSocUnknown)
        n += snprintf(row + n, sizeof(row) - n, "%ld", (long)a.socPct);
      snprintf(row + n, sizeof(row) - n, ",,\n");
      add(row, nowMs);
      a.restart();
    }
    if (fPendingLen && nowMs - fLastFlushMs >= kFlushMs) flush(nowMs);
  }

  // Writes what's collected now.
  void flush(uint32_t nowMs) {
    fLastFlushMs = nowMs;
    if (!fPendingLen) return;
    if (!fName[0]) startFile();
    const char *header = fSize == 0 ? kHeader : "";
    size_t need = strlen(header) + fPendingLen;
    if (!makeRoom(need)) {
      fCapped = true;
      fPendingLen = 0;
      return;
    }
    bool ok = (!*header || fStore.append(fName, header, strlen(header))) &&
              fStore.append(fName, fPending, fPendingLen);
    if (ok) {
      fSize += need;
      fCapped = false;
    }
    fPendingLen = 0;
  }

  // A file was deleted from the page. This boot's file starts again (with
  // its header) at the next write.
  void removed(const char *name) {
    if (strcmp(name, fName) == 0) fSize = 0;
  }

  // Bytes waiting to be written, for diagnostics and tests.
  size_t pending() const { return fPendingLen; }

private:
  // "kind,time,uptime_s,circuit"
  int rowStart(char *row, size_t size, const char *kind, uint8_t circuit, uint32_t atMs) const {
    char when[24] = "";
    if (fClockKnown) {
      int64_t deltaMs = (int64_t)(int32_t)(atMs - fClockAtMs);
      int64_t utcMs = (int64_t)fClockEpochMs + deltaMs;
      if (utcMs >= 0) formatUtc((uint64_t)utcMs / 1000, when, sizeof(when));
    }
    return snprintf(row, size, "%s,%s,%lu.%lu,%u", kind, when, (unsigned long)(atMs / 1000),
                    (unsigned long)(atMs % 1000 / 100), (unsigned)circuit);
  }

  // "Dome spin (1.2 s before); Leia (4.0 s before) | drive stick in use; dome still"
  static void describe(const PeakContext &c, char *out, size_t size) {
    size_t n = 0;
    out[0] = '\0';
    if (c.cmdCount == 0) n += snprintf(out + n, size - n, "no command in the last %lu s",
                                       (unsigned long)(PeakContext::kCommandWindowMs / 1000));
    for (uint8_t i = 0; i < c.cmdCount && n < size; i++) {
      char name[RecentCommands::kNameLen];
      // Quotes would end the CSV field.
      size_t k = 0;
      for (const char *s = c.cmd[i]; *s && k < sizeof(name) - 1; s++) name[k++] = *s == '"' ? '\'' : *s;
      name[k] = '\0';
      n += snprintf(out + n, size - n, "%s%s (%lu.%lu s before)", i ? "; " : "", name,
                    (unsigned long)(c.cmdAgoMs[i] / 1000), (unsigned long)(c.cmdAgoMs[i] % 1000 / 100));
    }
    if (n < size)
      snprintf(out + n, size - n, " | drive %s; dome %s", c.driving ? "stick in use" : "idle",
               c.domeMoving ? "moving" : "still");
  }

  void add(const char *row, uint32_t nowMs) {
    size_t len = strlen(row);
    if (fPendingLen + len > sizeof(fPending)) flush(nowMs);
    if (fPendingLen + len > sizeof(fPending)) return;  // a row longer than the buffer
    memcpy(fPending + fPendingLen, row, len);
    fPendingLen += len;
  }

  // This boot's file: one past the highest number there.
  void startFile() {
    LogFileInfo files[kMaxFiles];
    uint8_t n = fStore.list(files, kMaxFiles);
    uint32_t last = 0;
    for (uint8_t i = 0; i < n; i++) {
      uint32_t idx = powerLogIndex(files[i].name);
      if (idx > last) last = idx;
    }
    snprintf(fName, sizeof(fName), "power_%05lu.csv", (unsigned long)(last + 1));
    fSize = 0;
  }

  // Deletes the oldest other power logs until `need` more bytes fit.
  bool makeRoom(size_t need) {
    LogFileInfo files[kMaxFiles];
    uint8_t n = fStore.list(files, kMaxFiles);
    uint64_t total = 0;
    for (uint8_t i = 0; i < n; i++)
      if (powerLogIndex(files[i].name)) total += files[i].size;
    while (total + need > fMaxBytes) {
      int8_t oldest = -1;
      for (uint8_t i = 0; i < n; i++) {
        uint32_t idx = powerLogIndex(files[i].name);
        if (!idx || strcmp(files[i].name, fName) == 0) continue;
        if (oldest < 0 || idx < powerLogIndex(files[oldest].name)) oldest = (int8_t)i;
      }
      if (oldest < 0) return false;
      fStore.remove(files[oldest].name);
      total -= files[oldest].size;
      files[oldest] = files[--n];
    }
    return true;
  }

  LogStore &fStore;
  bool fEnabled = false;
  bool fCapped = false;
  uint32_t fIntervalMs = 10000;
  uint32_t fMaxBytes = 4u * 1024 * 1024;
  uint64_t fClockEpochMs = 0;
  uint32_t fClockAtMs = 0;
  bool fClockKnown = false;
  Accumulator fAcc[kCircuitCount];
  char fPending[2048];
  size_t fPendingLen = 0;
  uint32_t fLastFlushMs = 0;
  char fName[24] = "";
  size_t fSize = 0;
};

}  // namespace dps
