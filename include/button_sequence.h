// button_sequence.h
// ButtonAction::kRunSequence: a button or gesture that starts a saved
// timeline sequence (#351).
//
// Sequence names live in params.seqRefs (identical names share a slot, and
// unused slots are reclaimed automatically when reassigned).
//
// In config.txt and the web API, after the type (19):
//   <serialid>,<name>   e.g. "0,Scream & Panels" (<name> runs to end of line)
//
// Plain C++ on AmidalaParameters, unit-tested natively.
#pragma once

#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>

#include "params.h"

namespace button_sequence {

inline bool validName(const char *s) {
  if (!s || !s[0]) return false;
  size_t n = strlen(s);
  if (n >= kSeqRefLen) return false;
  for (size_t i = 0; i < n; i++) {
    unsigned char u = (unsigned char)s[i];
    if (u < 0x20 || u == 0x7F || s[i] == '"' || s[i] == '\\' || s[i] == '|') return false;
  }
  return true;
}

inline bool isSequence(const ButtonAction &b) {
  return b.action == ButtonAction::kRunSequence;
}

inline const char *ref(const AmidalaParameters &p, const ButtonAction &b) {
  if (!isSequence(b) || b.seq.slot >= kSeqRefSlots) return nullptr;
  const char *r = p.seqRefs[b.seq.slot];
  return r[0] ? r : nullptr;
}

inline void markUsed(const AmidalaParameters &p, bool used[kSeqRefSlots]) {
  for (uint8_t i = 0; i < kSeqRefSlots; i++) used[i] = false;
  const ButtonAction *layers[] = {p.B, p.LB, p.AB, p.DB};
  for (const ButtonAction *layer : layers)
    for (unsigned i = 0; i < MAX_BUTTONS; i++)
      if (isSequence(layer[i]) && layer[i].seq.slot < kSeqRefSlots) used[layer[i].seq.slot] = true;
  for (unsigned i = 0; i < MAX_GESTURES; i++)
    if (isSequence(p.G[i].action) && p.G[i].action.seq.slot < kSeqRefSlots)
      used[p.G[i].action.seq.slot] = true;
}

inline int acquire(AmidalaParameters &p, const char *name) {
  for (uint8_t i = 0; i < kSeqRefSlots; i++) {
    if (strcasecmp(p.seqRefs[i], name) == 0) {
      strcpy(p.seqRefs[i], name);
      return i;
    }
  }
  bool used[kSeqRefSlots];
  markUsed(p, used);
  for (uint8_t i = 0; i < kSeqRefSlots; i++) {
    if (!used[i]) {
      strcpy(p.seqRefs[i], name);
      return i;
    }
  }
  return -1;
}

enum class Parse : uint8_t { kOk, kBad, kFull };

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

// Sets `b` from what follows "19," ("<serialid>,<name>"). `b` is cleared first
// and stays cleared (kNone) if the text is refused.
inline Parse parse(AmidalaParameters &p, ButtonAction &b, const char *args) {
  memset(&b, 0, sizeof(b));
  uint32_t id = 0;
  const char *s = args ? readUint(args, 0xFFFF, id) : nullptr;
  if (!s || *s != ',') return Parse::kBad;
  s++;
  while (*s == ' ') s++;

  size_t n = strlen(s);
  while (n && (s[n - 1] == '\r' || s[n - 1] == '\n' || s[n - 1] == ' ' || s[n - 1] == '\t')) n--;
  if (n == 0 || n >= kSeqRefLen) return Parse::kBad;

  char name[kSeqRefLen];
  memcpy(name, s, n);
  name[n] = '\0';
  if (!validName(name)) return Parse::kBad;

  int slot = acquire(p, name);
  if (slot < 0) return Parse::kFull;
  b.action = ButtonAction::kRunSequence;
  b.seq.slot = (uint8_t)slot;
  b.serialid = (uint16_t)id;
  return Parse::kOk;
}

inline bool format(const AmidalaParameters &p, const ButtonAction &b, char *out, size_t len) {
  const char *name = ref(p, b);
  if (!name || !out || !len) return false;
  int n = snprintf(out, len, "%u,%s", (unsigned)b.serialid, name);
  return n > 0 && (size_t)n < len;
}

static const size_t kFormatLen = 8 + kSeqRefLen;

inline const char *refusal(Parse r) {
  switch (r) {
    case Parse::kFull:
      return "Buttons and gestures already use 64 different sequences. Pick a sequence another button runs.";
    case Parse::kBad:
      return "That isn't a valid sequence name.";
    default:
      return "";
  }
}

}  // namespace button_sequence
