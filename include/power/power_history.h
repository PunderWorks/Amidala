// power_history.h
// Recent current, voltage and charge per power circuit, for the Power page's
// graphs: one point per kBucketMs, kept for the last kPoints buckets (30
// minutes). Each point keeps the min, average and max current over its
// bucket, so a short spike still shows even though points are seconds apart.
// No point is made for a bucket with no readings (the board was offline):
// the graph shows a gap.
//
// Accumulator is also what the SD log (power_log.h) averages its rows with.
//
// Deliberately free of any Arduino dependency so it's unit-testable natively.
#pragma once

#include <stdint.h>
#include "power/power_model.h"

namespace dps {

// Min, average and max current over a stretch of readings, plus the latest
// voltage and charge.
struct Accumulator {
  int32_t minMa = 0;
  int32_t maxMa = 0;
  int64_t sumMa = 0;
  uint32_t n = 0;
  int32_t vbatMv = kAbsent;
  int32_t socPct = kAbsent;
  uint32_t firstMs = 0;

  bool empty() const { return n == 0; }

  // A reading with no current (a battery-detail line) only updates the
  // voltage and charge, and doesn't start the stretch.
  void add(const Reading &r, uint32_t nowMs) {
    if (r.vbatMv != kAbsent) vbatMv = r.vbatMv;
    if (r.socPct != kAbsent) socPct = r.socPct;
    if (r.currentMa == kAbsent) return;
    if (n == 0) {
      minMa = maxMa = r.currentMa;
      firstMs = nowMs;
    } else {
      if (r.currentMa < minMa) minMa = r.currentMa;
      if (r.currentMa > maxMa) maxMa = r.currentMa;
    }
    sumMa += r.currentMa;
    n++;
  }

  int32_t avgMa() const { return n ? (int32_t)(sumMa / (int64_t)n) : 0; }

  // Starts a new stretch, keeping the last voltage and charge.
  void restart() {
    minMa = maxMa = 0;
    sumMa = 0;
    n = 0;
  }
};

struct HistoryPoint {
  uint32_t endMs;
  int32_t minMa;
  int32_t avgMa;
  int32_t maxMa;
  int32_t vbatMv;  // kAbsent if unknown
  int32_t socPct;  // kAbsent or kSocUnknown if unknown
};

class PowerHistory {
public:
  static constexpr uint32_t kBucketMs = 5000;
  static constexpr uint16_t kPoints = 360;  // 30 minutes

  void add(const Reading &r, uint32_t nowMs) {
    if (r.circuit < 1 || r.circuit > kCircuitCount) return;
    fRings[r.circuit - 1].acc.add(r, nowMs);
  }

  // Closes buckets that have run their time. Call every loop.
  void tick(uint32_t nowMs) {
    for (Ring &ring : fRings) {
      Accumulator &a = ring.acc;
      if (a.empty() || nowMs - a.firstMs < kBucketMs) continue;
      HistoryPoint &p = ring.points[ring.head];
      p.endMs = nowMs;
      p.minMa = a.minMa;
      p.avgMa = a.avgMa();
      p.maxMa = a.maxMa;
      p.vbatMv = a.vbatMv;
      p.socPct = a.socPct;
      ring.head = (uint16_t)((ring.head + 1) % kPoints);
      if (ring.count < kPoints) ring.count++;
      a.restart();
    }
  }

  uint16_t count(uint8_t circuit) const {
    return (circuit >= 1 && circuit <= kCircuitCount) ? fRings[circuit - 1].count : 0;
  }

  // Oldest first.
  const HistoryPoint *at(uint8_t circuit, uint16_t i) const {
    if (circuit < 1 || circuit > kCircuitCount) return nullptr;
    const Ring &ring = fRings[circuit - 1];
    if (i >= ring.count) return nullptr;
    return &ring.points[(ring.head + kPoints - ring.count + i) % kPoints];
  }

private:
  struct Ring {
    HistoryPoint points[kPoints] = {};
    uint16_t head = 0;
    uint16_t count = 0;
    Accumulator acc;
  };
  Ring fRings[kCircuitCount];
};

}  // namespace dps
