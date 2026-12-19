// button_seq_toggle.h
// ButtonAction::kSeqToggle: a button or gesture that alternates between an
// "open" sequence and a "close" sequence on each press.
//
// Sequence pairs live in params.seqToggleRefs (identical pairs share a slot,
// and unused slots are reclaimed automatically when reassigned).
//
// In config.txt and the web API, after the type (22):
//   <serialid>,<openSeq>|<closeSeq>
//
// Plain C++ on AmidalaParameters, unit-tested natively.
#pragma once

#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>

#include "buttons/button_sequence.h"
#include "buttons/button_slot_pool.h"
#include "config/params.h"

namespace button_seq_toggle {

inline bool isSeqToggle(const ButtonAction &b) {
  return b.action == ButtonAction::kSeqToggle;
}

inline const SeqToggleRef *ref(const AmidalaParameters &p, const ButtonAction &b) {
  if (!isSeqToggle(b) || b.seqtoggle.slot >= kSeqToggleSlots) return nullptr;
  const SeqToggleRef &r = p.seqToggleRefs[b.seqtoggle.slot];
  return (r.openName[0] && r.closeName[0]) ? &r : nullptr;
}

inline void markUsed(const AmidalaParameters &p, bool used[kSeqToggleSlots]) {
  button_slot_pool::markUsed<kSeqToggleSlots>(
      p, used, [](const ButtonAction &b) { return isSeqToggle(b); },
      [](const ButtonAction &b) { return b.seqtoggle.slot; });
}

inline int acquire(AmidalaParameters &p, const char *openName, const char *closeName) {
  return button_slot_pool::acquire<kSeqToggleSlots>(
      p,
      [openName, closeName](AmidalaParameters &params) {
        for (uint8_t i = 0; i < kSeqToggleSlots; i++) {
          SeqToggleRef &r = params.seqToggleRefs[i];
          if (r.openName[0] && r.closeName[0] &&
              strcasecmp(r.openName, openName) == 0 &&
              strcasecmp(r.closeName, closeName) == 0) {
            strcpy(r.openName, openName);
            strcpy(r.closeName, closeName);
            return (int)i;
          }
        }
        return -1;
      },
      [openName, closeName](AmidalaParameters &params, uint8_t i) {
        strcpy(params.seqToggleRefs[i].openName, openName);
        strcpy(params.seqToggleRefs[i].closeName, closeName);
      },
      [](const ButtonAction &b) { return isSeqToggle(b); },
      [](const ButtonAction &b) { return b.seqtoggle.slot; });
}

using Parse = button_slot_pool::Parse;
using button_slot_pool::readUint;

// Sets `b` from what follows "22," ("<serialid>,<openSeq>|<closeSeq>").
inline Parse parse(AmidalaParameters &p, ButtonAction &b, const char *args) {
  memset(&b, 0, sizeof(b));
  uint32_t id = 0;
  const char *s = args ? readUint(args, 0xFFFF, id) : nullptr;
  if (!s || *s != ',') return Parse::kBad;
  s++;
  while (*s == ' ') s++;

  size_t n = button_slot_pool::trimmedLength(s);
  if (n == 0) return Parse::kBad;
  const char *bar = nullptr;
  for (size_t i = 0; i < n; i++) {
    if (s[i] == '|') {
      bar = s + i;
      break;
    }
  }
  if (!bar) return Parse::kBad;

  size_t openLen = (size_t)(bar - s);
  while (openLen && (s[openLen - 1] == ' ' || s[openLen - 1] == '\t')) openLen--;
  const char *closeStart = bar + 1;
  while (closeStart < s + n && (*closeStart == ' ' || *closeStart == '\t')) closeStart++;
  size_t closeLen = (size_t)((s + n) - closeStart);

  if (openLen == 0 || openLen >= kSeqRefLen || closeLen == 0 || closeLen >= kSeqRefLen) {
    return Parse::kBad;
  }

  char openName[kSeqRefLen];
  char closeName[kSeqRefLen];
  memcpy(openName, s, openLen);
  openName[openLen] = '\0';
  memcpy(closeName, closeStart, closeLen);
  closeName[closeLen] = '\0';

  if (!button_sequence::validName(openName) || !button_sequence::validName(closeName)) {
    return Parse::kBad;
  }

  int slot = acquire(p, openName, closeName);
  if (slot < 0) return Parse::kFull;
  b.action = ButtonAction::kSeqToggle;
  b.seqtoggle.slot = (uint8_t)slot;
  b.serialid = (uint16_t)id;
  return Parse::kOk;
}

inline bool format(const AmidalaParameters &p, const ButtonAction &b, char *out, size_t len) {
  const SeqToggleRef *r = ref(p, b);
  if (!r || !out || !len) return false;
  int n = snprintf(out, len, "%u,%s|%s", (unsigned)b.serialid, r->openName, r->closeName);
  return n > 0 && (size_t)n < len;
}

static const size_t kFormatLen = 8 + kSeqRefLen + 1 + kSeqRefLen;

inline const char *refusal(Parse r) {
  switch (r) {
    case Parse::kFull:
      return "Buttons and gestures already use 32 different sequence toggle pairs. Pick a pair another button uses.";
    case Parse::kBad:
      return "Pick valid open and close sequence names.";
    default:
      return "";
  }
}

}  // namespace button_seq_toggle
