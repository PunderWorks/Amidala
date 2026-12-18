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

#include "buttons/button_slot_pool.h"
#include "config/params.h"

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
  button_slot_pool::markUsed<kSeqRefSlots>(
      p, used, [](const ButtonAction &b) { return isSequence(b); },
      [](const ButtonAction &b) { return b.seq.slot; });
}

inline int acquire(AmidalaParameters &p, const char *name) {
  return button_slot_pool::acquire<kSeqRefSlots>(
      p,
      [name](AmidalaParameters &params) {
        for (uint8_t i = 0; i < kSeqRefSlots; i++) {
          if (strcasecmp(params.seqRefs[i], name) == 0) {
            strcpy(params.seqRefs[i], name);
            return (int)i;
          }
        }
        return -1;
      },
      [name](AmidalaParameters &params, uint8_t i) { strcpy(params.seqRefs[i], name); },
      [](const ButtonAction &b) { return isSequence(b); },
      [](const ButtonAction &b) { return b.seq.slot; });
}

using Parse = button_slot_pool::Parse;
using button_slot_pool::readUint;

// Sets `b` from what follows "19," ("<serialid>,<name>"). `b` is cleared first
// and stays cleared (kNone) if the text is refused.
inline Parse parse(AmidalaParameters &p, ButtonAction &b, const char *args) {
  memset(&b, 0, sizeof(b));
  uint32_t id = 0;
  const char *s = args ? readUint(args, 0xFFFF, id) : nullptr;
  if (!s || *s != ',') return Parse::kBad;
  s++;
  while (*s == ' ') s++;

  size_t n = button_slot_pool::trimmedLength(s);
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
