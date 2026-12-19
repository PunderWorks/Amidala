// button_axis.h
// ButtonAction::kAxisCmd: a button or gesture that controls a CAPI AXIS v1
// actuator (periscope, lifter, rotary axis).
//
// Specs live in params.axisCmdRefs (identical specs share a slot, and unused
// slots are reclaimed automatically when reassigned).
//
// In config.txt and the web API, after the type (23):
//   <serialid>,<spec>
// where <spec> is:
//   <BOARD>:<idx|*>:<toggle|move|rel|vel|home|stop>[:<val>[:<speed>]]
//
// Plain C++ on AmidalaParameters, unit-tested natively.
#pragma once

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "buttons/button_slot_pool.h"
#include "config/params.h"

namespace button_axis {

enum class Op : uint8_t {
  kInvalid = 0,
  kToggle,
  kMove,
  kRel,
  kVel,
  kHome,
  kStop,
};

struct Spec {
  Op op = Op::kInvalid;
  char board[17] = {};
  uint8_t index = 0;      // 0..254, or 255 for '*'
  int32_t value = 0;      // MOVE target, REL delta, VEL speed (-100..100)
  bool hasSpeed = false;
  uint8_t speed = 0;      // 0..100 for MOVE/REL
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

inline bool parseIntStrict(const char *s, int32_t minVal, int32_t maxVal, int32_t &out) {
  if (!s || !s[0]) return false;
  bool neg = false;
  size_t i = 0;
  if (s[0] == '-') { neg = true; i = 1; }
  else if (s[0] == '+') { i = 1; }
  if (!s[i]) return false;
  uint64_t mag = 0;
  uint64_t limit = neg ? 2147483648ULL : 2147483647ULL;
  for (; s[i]; i++) {
    if (s[i] < '0' || s[i] > '9' || i > 11) return false;
    mag = mag * 10ULL + (uint64_t)(s[i] - '0');
    if (mag > limit) return false;
  }
  int64_t val = neg ? -(int64_t)mag : (int64_t)mag;
  if (val < minVal || val > maxVal) return false;
  out = (int32_t)val;
  return true;
}

inline bool parseSpec(const char *s, Spec &out) {
  out = Spec();
  if (!s || !s[0]) return false;
  size_t len = strlen(s);
  if (len >= kAxisCmdSpecLen) return false;
  char buf[kAxisCmdSpecLen];
  memcpy(buf, s, len + 1);

  char *parts[6] = {};
  uint8_t n = 0;
  char *p = buf;
  while (true) {
    if (n >= 6) return false;
    parts[n++] = p;
    char *colon = strchr(p, ':');
    if (!colon) break;
    *colon = '\0';
    p = colon + 1;
  }
  if (n < 3) return false;

  size_t bLen = strlen(parts[0]);
  if (bLen == 0 || bLen > 16) return false;
  for (size_t i = 0; i < bLen; i++) {
    char c = parts[0][i];
    if (c <= ' ' || c > '~' || c == ',' || c == '|' || c == '"' || c == '\\') return false;
  }
  memcpy(out.board, parts[0], bLen + 1);

  if (strcmp(parts[1], "*") == 0) {
    out.index = 255;
  } else {
    uint32_t idx = 0;
    if (!parseUintStrict(parts[1], 0, 254, idx)) return false;
    out.index = (uint8_t)idx;
  }

  if (strcmp(parts[2], "toggle") == 0) out.op = Op::kToggle;
  else if (strcmp(parts[2], "move") == 0) out.op = Op::kMove;
  else if (strcmp(parts[2], "rel") == 0) out.op = Op::kRel;
  else if (strcmp(parts[2], "vel") == 0) out.op = Op::kVel;
  else if (strcmp(parts[2], "home") == 0) out.op = Op::kHome;
  else if (strcmp(parts[2], "stop") == 0) out.op = Op::kStop;
  else return false;

  if ((out.op == Op::kToggle || out.op == Op::kMove || out.op == Op::kRel || out.op == Op::kVel) &&
      out.index == 255) {
    return false;
  }

  if (out.op == Op::kToggle || out.op == Op::kHome || out.op == Op::kStop) {
    return n == 3;
  }

  if (n < 4) return false;
  if (out.op == Op::kVel) {
    if (n != 4) return false;
    return parseIntStrict(parts[3], -100, 100, out.value);
  }

  // kMove or kRel: optional 5th part is speed 0..100
  if (n > 5) return false;
  if (!parseIntStrict(parts[3], INT32_MIN, INT32_MAX, out.value)) return false;
  if (n == 5) {
    uint32_t spd = 0;
    if (!parseUintStrict(parts[4], 0, 100, spd)) return false;
    out.hasSpeed = true;
    out.speed = (uint8_t)spd;
  }
  return true;
}

inline bool validSpec(const char *s) {
  Spec sp;
  return parseSpec(s, sp);
}

inline bool isAxisCmd(const ButtonAction &b) {
  return b.action == ButtonAction::kAxisCmd;
}

inline const char *ref(const AmidalaParameters &p, const ButtonAction &b) {
  if (!isAxisCmd(b) || b.axiscmd.slot >= kAxisCmdSlots) return nullptr;
  const char *r = p.axisCmdRefs[b.axiscmd.slot].spec;
  return r[0] ? r : nullptr;
}

inline void markUsed(const AmidalaParameters &p, bool used[kAxisCmdSlots]) {
  button_slot_pool::markUsed<kAxisCmdSlots>(
      p, used, [](const ButtonAction &b) { return isAxisCmd(b); },
      [](const ButtonAction &b) { return b.axiscmd.slot; });
}

inline int acquire(AmidalaParameters &p, const char *spec) {
  return button_slot_pool::acquire<kAxisCmdSlots>(
      p,
      [spec](AmidalaParameters &params) {
        for (uint8_t i = 0; i < kAxisCmdSlots; i++) {
          if (strcmp(params.axisCmdRefs[i].spec, spec) == 0) return (int)i;
        }
        return -1;
      },
      [spec](AmidalaParameters &params, uint8_t i) {
        strcpy(params.axisCmdRefs[i].spec, spec);
      },
      [](const ButtonAction &b) { return isAxisCmd(b); },
      [](const ButtonAction &b) { return b.axiscmd.slot; });
}

using Parse = button_slot_pool::Parse;
using button_slot_pool::readUint;

inline Parse parse(AmidalaParameters &p, ButtonAction &b, const char *args) {
  memset(&b, 0, sizeof(b));
  uint32_t id = 0;
  const char *s = args ? readUint(args, 0xFFFF, id) : nullptr;
  if (!s || *s != ',') return Parse::kBad;
  s++;
  while (*s == ' ') s++;

  size_t n = button_slot_pool::trimmedLength(s);
  if (n == 0 || n >= kAxisCmdSpecLen) return Parse::kBad;

  char spec[kAxisCmdSpecLen];
  memcpy(spec, s, n);
  spec[n] = '\0';
  if (!validSpec(spec)) return Parse::kBad;

  int slot = acquire(p, spec);
  if (slot < 0) return Parse::kFull;
  b.action = ButtonAction::kAxisCmd;
  b.axiscmd.slot = (uint8_t)slot;
  b.serialid = (uint16_t)id;
  return Parse::kOk;
}

inline bool format(const AmidalaParameters &p, const ButtonAction &b, char *out, size_t len) {
  const char *spec = ref(p, b);
  if (!spec || !out || !len) return false;
  int n = snprintf(out, len, "%u,%s", (unsigned)b.serialid, spec);
  return n > 0 && (size_t)n < len;
}

static const size_t kFormatLen = 8 + kAxisCmdSpecLen;

inline const char *refusal(Parse r) {
  switch (r) {
    case Parse::kFull:
      return "Buttons and gestures already use 32 different axis actions. Reuse an existing action.";
    case Parse::kBad:
      return "That isn't a valid axis action.";
    default:
      return "";
  }
}

}  // namespace button_axis
