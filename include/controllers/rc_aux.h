// rc_aux.h
// Hardware-agnostic RC (PPM) aux channel button & switch mapping (#212).
//
// PPM channels 1-6 remain fixed to Drive stick (Ch 1-2), Dome stick (Ch 3-4),
// and Drive/Dome throttle trims (Ch 5-6). Any extra receiver channels (Ch 7-12,
// slots 0-5) can be mapped as:
//   - Momentary switch: acts like a digital button with Press, Long Press, and
//     Double Press via ButtonLongPress + dispatchButtonPress().
//   - 2-Position switch: fires an immediate action when transitioning into
//     Low (Pos 1) or High (Pos 2).
//   - 3-Position switch: fires an immediate action when entering Low (Pos 1),
//     Mid (Pos 2), or High (Pos 3). A fast sweep across Mid before the debounce
//     window elapses skips Mid cleanly and fires only the destination position.
//
// Operates on normalized 0-1000 channel values (PPMDecoder::channel(ch,0,1000,500)).
// Depends only on plain integer types and button_dispatch.h -- no Arduino
// dependency, natively unit-testable, and 32-bit millis() rollover-safe.

#pragma once

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "buttons/button_dispatch.h"

namespace rcaux {

constexpr uint8_t kMaxSlots = 6;        // PPM Ch 7..12 (0-based decoder Ch 6..11)
constexpr uint8_t kFirstChannel = 6;    // 0-based index of PPM Ch 7
constexpr uint8_t kButtonsPerSlot = 3;  // synthetic button slots 1..18 in params.B[]
constexpr uint8_t kMaxSwitchLabel = 8;  // 0=None, 1=SA .. 8=SH on FrSky diagram

constexpr uint16_t kDefaultMid = 500;
constexpr uint16_t kDefaultLow = 333;
constexpr uint16_t kDefaultHigh = 667;
constexpr uint16_t kMinThresh = 50;
constexpr uint16_t kMaxThresh = 950;
constexpr uint16_t kMinSeparation = 80;
constexpr uint16_t kHysteresis = 30;
constexpr uint32_t kDebounceMs = 40;

enum class Mode : uint8_t {
  kOff = 0,
  kMomentary = 1,
  kTwoPos = 2,
  kThreePos = 3,
};

struct SlotConfig {
  uint8_t mode = 0;      // Mode::kOff .. kThreePos
  uint8_t sw = 0;        // 0=None, 1..8=SA..SH
  bool invert = false;   // Momentary: false = active high (>= mid), true = active low (< mid)
  uint16_t thresh1 = 0;  // 0 = default (500 for Mom/2-Pos, 333 for 3-Pos); else 50..950
  uint16_t thresh2 = 0;  // 0 = default (667 for 3-Pos); else 50..950

  uint16_t effectiveMid() const {
    return (thresh1 >= kMinThresh && thresh1 <= kMaxThresh) ? thresh1 : kDefaultMid;
  }
  uint16_t effectiveLow() const {
    uint16_t lo = (thresh1 >= kMinThresh && thresh1 <= kMaxThresh) ? thresh1 : kDefaultLow;
    uint16_t hi = (thresh2 >= kMinThresh && thresh2 <= kMaxThresh) ? thresh2 : kDefaultHigh;
    return (hi >= lo + kMinSeparation) ? lo : kDefaultLow;
  }
  uint16_t effectiveHigh() const {
    uint16_t lo = (thresh1 >= kMinThresh && thresh1 <= kMaxThresh) ? thresh1 : kDefaultLow;
    uint16_t hi = (thresh2 >= kMinThresh && thresh2 <= kMaxThresh) ? thresh2 : kDefaultHigh;
    return (hi >= lo + kMinSeparation) ? hi : kDefaultHigh;
  }
};

// 1-based params.B[] button index for slot `slotIdx` (0..5) and position `pos` (0..2).
inline unsigned buttonForPos(uint8_t slotIdx, uint8_t pos) {
  return 1u + (unsigned)slotIdx * kButtonsPerSlot + (unsigned)pos;
}

inline bool parseNonNeg(const char *p, const char *end, uint32_t &out) {
  if (p >= end) return false;
  uint32_t v = 0;
  for (const char *c = p; c < end; c++) {
    if (*c < '0' || *c > '9') return false;
    if (v > 100000u) return false;
    v = v * 10u + (uint32_t)(*c - '0');
  }
  out = v;
  return true;
}

// Parse CSV: "<mode>[,<sw>[,<inv>[,<t1>[,<t2>]]]]".
inline bool parse(const char *csv, SlotConfig &out) {
  if (!csv || !*csv) return false;
  uint32_t fields[5] = {0, 0, 0, 0, 0};
  uint8_t count = 0;
  const char *p = csv;
  while (true) {
    const char *comma = strchr(p, ',');
    const char *end = comma ? comma : (p + strlen(p));
    if (count >= 5 || !parseNonNeg(p, end, fields[count])) return false;
    count++;
    if (!comma) break;
    p = comma + 1;
  }
  if (fields[0] > (uint32_t)Mode::kThreePos) return false;
  if (fields[1] > kMaxSwitchLabel) return false;
  if (fields[2] > 1u) return false;
  if (fields[3] != 0u && (fields[3] < kMinThresh || fields[3] > kMaxThresh)) return false;
  if (fields[4] != 0u && (fields[4] < kMinThresh || fields[4] > kMaxThresh)) return false;

  if (fields[0] == (uint32_t)Mode::kThreePos) {
    uint16_t lo = fields[3] ? (uint16_t)fields[3] : kDefaultLow;
    uint16_t hi = fields[4] ? (uint16_t)fields[4] : kDefaultHigh;
    if (hi < lo + kMinSeparation) return false;
  }

  out.mode = (uint8_t)fields[0];
  out.sw = (uint8_t)fields[1];
  out.invert = fields[2] != 0u;
  out.thresh1 = (uint16_t)fields[3];
  out.thresh2 = (uint16_t)fields[4];
  return true;
}

inline void format(const SlotConfig &cfg, char *buf, size_t len) {
  if (!buf || !len) return;
  snprintf(buf, len, "%u,%u,%u,%u,%u",
           (unsigned)cfg.mode, (unsigned)cfg.sw, cfg.invert ? 1u : 0u,
           (unsigned)cfg.thresh1, (unsigned)cfg.thresh2);
}

// Initial classification without hysteresis (only used once on boot/re-sync).
inline uint8_t classifyInitial(const SlotConfig &cfg, uint16_t val) {
  switch ((Mode)cfg.mode) {
    case Mode::kMomentary: {
      uint16_t m = cfg.effectiveMid();
      bool pressed = cfg.invert ? (val < m) : (val >= m);
      return pressed ? 1 : 0;
    }
    case Mode::kTwoPos:
      return (val >= cfg.effectiveMid()) ? 1 : 0;
    case Mode::kThreePos: {
      if (val < cfg.effectiveLow()) return 0;
      if (val < cfg.effectiveHigh()) return 1;
      return 2;
    }
    default:
      return 0;
  }
}

// Steady-state classification with hysteresis around thresholds relative to `cur`.
inline uint8_t classifyWithHysteresis(const SlotConfig &cfg, uint16_t val, uint8_t cur) {
  switch ((Mode)cfg.mode) {
    case Mode::kMomentary: {
      uint16_t m = cfg.effectiveMid();
      uint16_t hi = (m + kHysteresis <= 1000u) ? (uint16_t)(m + kHysteresis) : 1000u;
      uint16_t lo = (m >= kHysteresis) ? (uint16_t)(m - kHysteresis) : 0u;
      if (!cfg.invert) {
        if (cur == 0) return (val >= hi) ? 1 : 0;
        return (val <= lo) ? 0 : 1;
      } else {
        if (cur == 0) return (val <= lo) ? 1 : 0;
        return (val >= hi) ? 0 : 1;
      }
    }
    case Mode::kTwoPos: {
      uint16_t m = cfg.effectiveMid();
      uint16_t hi = (m + kHysteresis <= 1000u) ? (uint16_t)(m + kHysteresis) : 1000u;
      uint16_t lo = (m >= kHysteresis) ? (uint16_t)(m - kHysteresis) : 0u;
      if (cur == 0) return (val >= hi) ? 1 : 0;
      return (val <= lo) ? 0 : 1;
    }
    case Mode::kThreePos: {
      uint16_t lo = cfg.effectiveLow();
      uint16_t hi = cfg.effectiveHigh();
      uint16_t loDown = (lo >= kHysteresis) ? (uint16_t)(lo - kHysteresis) : 0u;
      uint16_t loUp   = (uint16_t)(lo + kHysteresis);
      uint16_t hiDown = (uint16_t)(hi - kHysteresis);
      uint16_t hiUp   = (hi + kHysteresis <= 1000u) ? (uint16_t)(hi + kHysteresis) : 1000u;
      if (cur == 0) {
        if (val >= hiUp) return 2;
        if (val >= loUp) return 1;
        return 0;
      }
      if (cur == 1) {
        if (val <= loDown) return 0;
        if (val >= hiUp) return 2;
        return 1;
      }
      if (val <= loDown) return 0;
      if (val <= hiDown) return 1;
      return 2;
    }
    default:
      return 0;
  }
}

class SwitchProcessor {
public:
  void reset() {
    for (uint8_t i = 0; i < kMaxSlots; i++) resetSlot(i);
  }

  void resetSlot(uint8_t slot) {
    if (slot >= kMaxSlots) return;
    fSlots[slot] = SlotState{};
  }

  // Failsafe clears sync & held state so lost RC signal neither fires a fake
  // release nor replays transitions when the receiver comes back.
  void onFailsafe() { reset(); }

  bool isSynced(uint8_t slot) const {
    return slot < kMaxSlots && fSlots[slot].synced;
  }

  uint8_t stablePos(uint8_t slot) const {
    return slot < kMaxSlots ? fSlots[slot].stablePos : 0;
  }

  template <typename Driver>
  void update(uint8_t slot, const SlotConfig &cfg, uint16_t value0to1000,
              uint32_t now, uint32_t longPressMs, Driver &driver, int mutebtn = 0) {
    if (slot >= kMaxSlots) return;
    if (cfg.mode == (uint8_t)Mode::kOff) {
      resetSlot(slot);
      return;
    }

    SlotState &st = fSlots[slot];
    // Re-sync cleanly on boot, mode change, or invert change without firing.
    if (!st.synced || st.mode != cfg.mode ||
        (cfg.mode == (uint8_t)Mode::kMomentary && st.momInvert != cfg.invert)) {
      uint8_t initPos = classifyInitial(cfg, value0to1000);
      st = SlotState{};
      st.synced = true;
      st.mode = cfg.mode;
      st.stablePos = initPos;
      st.activeMom = (cfg.mode == (uint8_t)Mode::kMomentary);
      st.momInvert = cfg.invert;
      st.momHeld = false;
      st.momIgnoreRelease = st.activeMom && (initPos == 1);
      return;
    }

    uint8_t rawPos = classifyWithHysteresis(cfg, value0to1000, st.stablePos);
    bool down = false;
    bool up = false;

    if (rawPos == st.stablePos) {
      st.pendingActive = false;
    } else if (!st.pendingActive || st.pendingPos != rawPos) {
      st.pendingPos = rawPos;
      st.pendingSince = now;
      st.pendingActive = true;
    } else if ((uint32_t)(now - st.pendingSince) >= kDebounceMs) {
      uint8_t prev = st.stablePos;
      st.stablePos = st.pendingPos;
      st.pendingActive = false;
      if (cfg.mode == (uint8_t)Mode::kMomentary) {
        if (st.stablePos == 1 && prev == 0) {
          down = true;
          st.momHeld = true;
          st.momIgnoreRelease = false;
        } else if (st.stablePos == 0 && prev == 1) {
          if (st.momIgnoreRelease) {
            st.momIgnoreRelease = false;
            st.momHeld = false;
          } else {
            up = true;
            st.momHeld = false;
          }
        }
      } else {
        driver.processButton(buttonForPos(slot, st.stablePos));
      }
    }

    if (cfg.mode == (uint8_t)Mode::kMomentary) {
      unsigned btn = buttonForPos(slot, 0);
      ButtonLongPress::Result r = st.longPress.update(down, up, st.momHeld, now, longPressMs);
      dispatchButtonPress(driver, btn, r.up, r.longUp, 0, false, mutebtn);
    }
  }

  // Advances long-press timers between PPM frames so holding a momentary
  // switch fires Long Press on time even while waiting for the next frame.
  template <typename Driver>
  void tickTimers(uint32_t now, uint32_t longPressMs, Driver &driver, int mutebtn = 0) {
    for (uint8_t i = 0; i < kMaxSlots; i++) {
      SlotState &st = fSlots[i];
      if (!st.synced || !st.activeMom || !st.momHeld) continue;
      ButtonLongPress::Result r = st.longPress.update(false, false, true, now, longPressMs);
      if (r.longUp) {
        dispatchButtonPress(driver, buttonForPos(i, 0), false, true, 0, false, mutebtn);
      }
    }
  }

private:
  struct SlotState {
    bool synced = false;
    uint8_t mode = 0;
    uint8_t stablePos = 0;
    uint8_t pendingPos = 0;
    bool pendingActive = false;
    uint32_t pendingSince = 0;
    ButtonLongPress longPress;
    bool activeMom = false;
    bool momHeld = false;
    bool momInvert = false;
    bool momIgnoreRelease = false;
  };

  SlotState fSlots[kMaxSlots];
};

}  // namespace rcaux
