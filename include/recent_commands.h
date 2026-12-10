// recent_commands.h
// The last few commands Amidala sent out (serial strings from buttons,
// gestures and the web pages), with when. Used to say what was running when
// a power peak happened (power_peaks.h).
//
// Amidala only knows when it sent a command, not when the sequence it
// started ends (that runs on another board), so a peak is attributed to
// every command started within a look-back window before it.
//
// Deliberately free of any Arduino dependency so it's unit-testable natively.
#pragma once

#include <stdint.h>
#include <stdio.h>
#include <string.h>

class RecentCommands {
public:
  static constexpr uint8_t kSize = 4;
  static constexpr uint8_t kNameLen = 24;

  // An empty name is ignored.
  void note(const char *name, uint32_t nowMs) {
    if (!name || !*name) return;
    Entry &e = fEntries[fHead];
    snprintf(e.name, sizeof(e.name), "%s", name);
    e.atMs = nowMs;
    fHead = (uint8_t)((fHead + 1) % kSize);
    if (fCount < kSize) fCount++;
  }

  // The i-th most recent (0 = newest) started within windowMs before nowMs,
  // or nullptr past the last one. *agoMs is how long before nowMs it started.
  const char *within(uint8_t i, uint32_t nowMs, uint32_t windowMs, uint32_t *agoMs) const {
    uint8_t found = 0;
    for (uint8_t k = 0; k < fCount; k++) {
      const Entry &e = fEntries[(fHead + kSize - 1 - k) % kSize];
      uint32_t ago = nowMs - e.atMs;
      if (ago > windowMs) break;  // older ones are older still
      if (found++ == i) {
        if (agoMs) *agoMs = ago;
        return e.name;
      }
    }
    return nullptr;
  }

private:
  struct Entry {
    char name[kNameLen] = {0};
    uint32_t atMs = 0;
  };
  Entry fEntries[kSize];
  uint8_t fHead = 0;
  uint8_t fCount = 0;
};
