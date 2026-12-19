// button_servo_toggle.h
// ButtonAction::kServoToggle: a button or gesture that toggles a servo or
// named servo group between 0% (closed) and 100% (open).
//
// Targets live in params.servoToggleRefs (identical targets share a slot, and
// unused slots are reclaimed automatically when reassigned).
//
// In config.txt and the web API, after the type (21):
//   <serialid>,<target>
// where <target> is one of:
//   g:<group>        named servo group (1..28 printable ASCII, no | , " \)
//   c:<BOARD>:<idx>  CAPI servo (board 1..16 non-space no : , | " \, idx 0..254)
//   a:<idx>          Amidala local servo index (0..254)
//   m:<id>           manual / Maestro servo ID (1..65535)
//
// Plain C++ on AmidalaParameters, unit-tested natively.
#pragma once

#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>

#include "buttons/button_slot_pool.h"
#include "config/params.h"

namespace button_servo_toggle {

enum class TargetKind : uint8_t {
  kInvalid = 0,
  kGroup,
  kCapi,
  kAmidala,
  kManual,
};

inline bool parseUintStrict(const char *s, uint32_t minVal, uint32_t maxVal, uint32_t &out) {
  if (!s || !s[0]) return false;
  uint32_t v = 0;
  for (size_t i = 0; s[i]; i++) {
    if (s[i] < '0' || s[i] > '9' || i >= 10) return false;
    uint32_t d = (uint32_t)(s[i] - '0');
    if (v > (maxVal - d) / 10u) return false;
    v = v * 10u + d;
  }
  if (v < minVal || v > maxVal) return false;
  out = v;
  return true;
}

// Parses a target string into its kind, name (group name or CAPI board id),
// and numeric index/id (CAPI idx, Amidala idx, or manual servo id).
inline TargetKind parseTarget(const char *s, char *nameOut, size_t nameCap, uint16_t &numOut) {
  numOut = 0;
  if (nameOut && nameCap > 0) nameOut[0] = '\0';
  if (!s || s[0] == '\0' || s[1] != ':' || s[2] == '\0') return TargetKind::kInvalid;
  if (strlen(s) >= kServoToggleTargetLen) return TargetKind::kInvalid;
  const char *rest = s + 2;

  if (s[0] == 'g') {
    size_t len = strlen(rest);
    if (len == 0 || len > 28) return TargetKind::kInvalid;
    for (size_t i = 0; i < len; i++) {
      char c = rest[i];
      if (c < ' ' || c > '~' || c == '|' || c == ',' || c == '"' || c == '\\') {
        return TargetKind::kInvalid;
      }
    }
    if (nameOut && nameCap > 0) {
      size_t cp = len < nameCap - 1 ? len : nameCap - 1;
      memcpy(nameOut, rest, cp);
      nameOut[cp] = '\0';
    }
    return TargetKind::kGroup;
  }

  if (s[0] == 'c') {
    const char *colon = strchr(rest, ':');
    if (!colon || colon == rest || colon[1] == '\0') return TargetKind::kInvalid;
    size_t bLen = (size_t)(colon - rest);
    if (bLen > 16) return TargetKind::kInvalid;
    for (size_t i = 0; i < bLen; i++) {
      char c = rest[i];
      if (c <= ' ' || c > '~' || c == ':' || c == ',' || c == '|' || c == '"' || c == '\\') {
        return TargetKind::kInvalid;
      }
    }
    uint32_t idx = 0;
    if (!parseUintStrict(colon + 1, 0, 254, idx)) return TargetKind::kInvalid;
    if (nameOut && nameCap > 0) {
      size_t cp = bLen < nameCap - 1 ? bLen : nameCap - 1;
      memcpy(nameOut, rest, cp);
      nameOut[cp] = '\0';
    }
    numOut = (uint16_t)idx;
    return TargetKind::kCapi;
  }

  if (s[0] == 'a') {
    uint32_t idx = 0;
    if (!parseUintStrict(rest, 0, 254, idx)) return TargetKind::kInvalid;
    numOut = (uint16_t)idx;
    return TargetKind::kAmidala;
  }

  if (s[0] == 'm') {
    uint32_t id = 0;
    if (!parseUintStrict(rest, 1, 65535, id)) return TargetKind::kInvalid;
    numOut = (uint16_t)id;
    return TargetKind::kManual;
  }

  return TargetKind::kInvalid;
}

inline bool validTarget(const char *s) {
  uint16_t num = 0;
  return parseTarget(s, nullptr, 0, num) != TargetKind::kInvalid;
}

inline bool isServoToggle(const ButtonAction &b) {
  return b.action == ButtonAction::kServoToggle;
}

inline const char *ref(const AmidalaParameters &p, const ButtonAction &b) {
  if (!isServoToggle(b) || b.servotoggle.slot >= kServoToggleSlots) return nullptr;
  const char *r = p.servoToggleRefs[b.servotoggle.slot].target;
  return r[0] ? r : nullptr;
}

inline void markUsed(const AmidalaParameters &p, bool used[kServoToggleSlots]) {
  button_slot_pool::markUsed<kServoToggleSlots>(
      p, used, [](const ButtonAction &b) { return isServoToggle(b); },
      [](const ButtonAction &b) { return b.servotoggle.slot; });
}

inline int acquire(AmidalaParameters &p, const char *target) {
  return button_slot_pool::acquire<kServoToggleSlots>(
      p,
      [target](AmidalaParameters &params) {
        for (uint8_t i = 0; i < kServoToggleSlots; i++) {
          const char *cur = params.servoToggleRefs[i].target;
          if (!cur[0]) continue;
          bool same = (target[0] == 'g' && cur[0] == 'g')
                          ? (strcasecmp(cur, target) == 0)
                          : (strcmp(cur, target) == 0);
          if (same) {
            strcpy(params.servoToggleRefs[i].target, target);
            return (int)i;
          }
        }
        return -1;
      },
      [target](AmidalaParameters &params, uint8_t i) {
        strcpy(params.servoToggleRefs[i].target, target);
      },
      [](const ButtonAction &b) { return isServoToggle(b); },
      [](const ButtonAction &b) { return b.servotoggle.slot; });
}

using Parse = button_slot_pool::Parse;
using button_slot_pool::readUint;

// Sets `b` from what follows "21," ("<serialid>,<target>"). `b` is cleared
// first and stays cleared (kNone) if the text is refused.
inline Parse parse(AmidalaParameters &p, ButtonAction &b, const char *args) {
  memset(&b, 0, sizeof(b));
  uint32_t id = 0;
  const char *s = args ? readUint(args, 0xFFFF, id) : nullptr;
  if (!s || *s != ',') return Parse::kBad;
  s++;
  while (*s == ' ') s++;

  size_t n = button_slot_pool::trimmedLength(s);
  if (n == 0 || n >= kServoToggleTargetLen) return Parse::kBad;

  char target[kServoToggleTargetLen];
  memcpy(target, s, n);
  target[n] = '\0';
  if (!validTarget(target)) return Parse::kBad;

  int slot = acquire(p, target);
  if (slot < 0) return Parse::kFull;
  b.action = ButtonAction::kServoToggle;
  b.servotoggle.slot = (uint8_t)slot;
  b.serialid = (uint16_t)id;
  return Parse::kOk;
}

inline bool format(const AmidalaParameters &p, const ButtonAction &b, char *out, size_t len) {
  const char *target = ref(p, b);
  if (!target || !out || !len) return false;
  int n = snprintf(out, len, "%u,%s", (unsigned)b.serialid, target);
  return n > 0 && (size_t)n < len;
}

static const size_t kFormatLen = 8 + kServoToggleTargetLen;

inline const char *refusal(Parse r) {
  switch (r) {
    case Parse::kFull:
      return "Buttons and gestures already use 32 different servo toggles. Pick a target another button toggles.";
    case Parse::kBad:
      return "That isn't a valid servo or group toggle target.";
    default:
      return "";
  }
}

// Tracks open/closed state per slot for kServoToggle and kSeqToggle.
template <uint8_t N>
class ToggleStateTracker {
public:
  // Advances the toggle for `slot` and returns true when it should run the
  // open/100% side, false for the close/0% side.
  bool nextIsOpen(uint8_t slot) {
    if (slot >= N) return true;
    bool open = !fIsOpen[slot];
    fIsOpen[slot] = open;
    return open;
  }

  bool isOpen(uint8_t slot) const {
    return slot < N ? fIsOpen[slot] : false;
  }

  void set(uint8_t slot, bool open) {
    if (slot < N) fIsOpen[slot] = open;
  }

  void reset() {
    memset(fIsOpen, 0, sizeof(fIsOpen));
  }

private:
  bool fIsOpen[N] = {};
};

}  // namespace button_servo_toggle
