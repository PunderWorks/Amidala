// button_slot_pool.h
// Shared reference-slot pool and integer/string parsing helpers for button and
// gesture actions that store string/struct references out-of-line in
// AmidalaParameters (soundRefs, capiCmdRefs, seqRefs).
#pragma once

#include <stdint.h>
#include <string.h>

#include "config/params.h"

namespace button_slot_pool {

enum class Parse : uint8_t { kOk, kBad, kFull };

// Reads digits up to `stop` ('\0' or ','); nullptr if there are none or the
// value passes `max`. Returns where it stopped.
inline const char *readUint(const char *s, uint32_t max, uint32_t &out) {
  uint32_t v = 0;
  const char *start = s;
  while (*s >= '0' && *s <= '9') {
    v = v * 10 + (uint32_t)(*s - '0');
    if (v > max) return nullptr;
    s++;
  }
  if (s == start) return nullptr;
  out = v;
  return s;
}

// Length of `s` excluding trailing CR, LF, spaces, and tabs.
inline size_t trimmedLength(const char *s) {
  size_t n = strlen(s);
  while (n && (s[n - 1] == '\r' || s[n - 1] == '\n' ||
               s[n - 1] == ' ' || s[n - 1] == '\t')) {
    n--;
  }
  return n;
}

template <uint8_t N, typename MatchAction, typename SlotOf>
inline void markUsed(const AmidalaParameters &p, bool used[N],
                     MatchAction matchAction, SlotOf slotOf) {
  for (uint8_t i = 0; i < N; i++) used[i] = false;
  const ButtonAction *layers[] = {p.B, p.LB, p.AB, p.DB};
  for (const ButtonAction *layer : layers) {
    for (unsigned i = 0; i < MAX_BUTTONS; i++) {
      if (matchAction(layer[i])) {
        uint8_t slot = slotOf(layer[i]);
        if (slot < N) used[slot] = true;
      }
    }
  }
  for (unsigned i = 0; i < MAX_GESTURES; i++) {
    if (matchAction(p.G[i].action)) {
      uint8_t slot = slotOf(p.G[i].action);
      if (slot < N) used[slot] = true;
    }
  }
}

template <uint8_t N, typename FindExisting, typename WriteSlot,
          typename MatchAction, typename SlotOf>
inline int acquire(AmidalaParameters &p, FindExisting findExisting,
                   WriteSlot writeSlot, MatchAction matchAction, SlotOf slotOf) {
  int existing = findExisting(p);
  if (existing >= 0) return existing;
  bool used[N];
  markUsed<N>(p, used, matchAction, slotOf);
  for (uint8_t i = 0; i < N; i++) {
    if (!used[i]) {
      writeSlot(p, i);
      return i;
    }
  }
  return -1;
}

}  // namespace button_slot_pool
