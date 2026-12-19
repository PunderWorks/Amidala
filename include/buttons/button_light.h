// button_light.h
// ButtonAction::kLightCmd: a button or gesture that controls a CAPI LIGHT v1
// zone (power/blackout, brightness, RGB color, mode or random mode).
//
// Specs live in params.lightCmdRefs (identical specs share a slot, and unused
// slots are reclaimed automatically when reassigned).
//
// In config.txt and the web API, after the type (24):
//   <serialid>,<spec>
// where <spec> is:
//   <BOARD>:<idx|*>:<toggle|power|bright|color|mode>[:<val>]
//
// Plain C++ on AmidalaParameters, unit-tested natively.
#pragma once

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "buttons/button_slot_pool.h"
#include "config/params.h"

namespace button_light {

enum class Op : uint8_t {
  kInvalid = 0,
  kToggle,
  kPower,
  kBright,
  kColor,
  kMode,
};

struct Spec {
  Op op = Op::kInvalid;
  char board[17] = {};
  uint8_t index = 0;      // 0..254, or 255 for '*'
  uint8_t value = 0;      // POWER: 0|1, BRIGHT: 0..100, MODE: 0..254
  uint32_t color = 0;     // COLOR: 0x000000..0xFFFFFF
  bool randomMode = false;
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

inline int hexNibble(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  return -1;
}

inline bool parseHexColor(const char *s, uint32_t &out) {
  if (!s) return false;
  if (s[0] == '#') s++;
  if (strlen(s) != 6) return false;
  uint32_t val = 0;
  for (size_t i = 0; i < 6; i++) {
    int d = hexNibble(s[i]);
    if (d < 0) return false;
    val = (val << 4) | (uint32_t)d;
  }
  out = val;
  return true;
}

inline bool parseSpec(const char *s, Spec &out) {
  out = Spec();
  if (!s || !s[0]) return false;
  size_t len = strlen(s);
  if (len >= kLightCmdSpecLen) return false;
  char buf[kLightCmdSpecLen];
  memcpy(buf, s, len + 1);

  char *parts[5] = {};
  uint8_t n = 0;
  char *p = buf;
  while (true) {
    if (n >= 5) return false;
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
  else if (strcmp(parts[2], "power") == 0) out.op = Op::kPower;
  else if (strcmp(parts[2], "bright") == 0) out.op = Op::kBright;
  else if (strcmp(parts[2], "color") == 0) out.op = Op::kColor;
  else if (strcmp(parts[2], "mode") == 0) out.op = Op::kMode;
  else return false;

  if (out.op == Op::kToggle) {
    return n == 3;
  }

  if (n != 4) return false;
  if (out.op == Op::kPower) {
    uint32_t v = 0;
    if (!parseUintStrict(parts[3], 0, 1, v)) return false;
    out.value = (uint8_t)v;
    return true;
  }
  if (out.op == Op::kBright) {
    uint32_t v = 0;
    if (!parseUintStrict(parts[3], 0, 100, v)) return false;
    out.value = (uint8_t)v;
    return true;
  }
  if (out.op == Op::kColor) {
    return parseHexColor(parts[3], out.color);
  }
  if (out.op == Op::kMode) {
    if (out.index == 255) return false;  // MODE does not support '*'
    if (strcmp(parts[3], "R") == 0 || strcmp(parts[3], "r") == 0) {
      out.randomMode = true;
      return true;
    }
    uint32_t m = 0;
    if (!parseUintStrict(parts[3], 0, 254, m)) return false;
    out.value = (uint8_t)m;
    return true;
  }
  return false;
}

inline bool validSpec(const char *s) {
  Spec sp;
  return parseSpec(s, sp);
}

inline bool isLightCmd(const ButtonAction &b) {
  return b.action == ButtonAction::kLightCmd;
}

inline const char *ref(const AmidalaParameters &p, const ButtonAction &b) {
  if (!isLightCmd(b) || b.lightcmd.slot >= kLightCmdSlots) return nullptr;
  const char *r = p.lightCmdRefs[b.lightcmd.slot].spec;
  return r[0] ? r : nullptr;
}

inline void markUsed(const AmidalaParameters &p, bool used[kLightCmdSlots]) {
  button_slot_pool::markUsed<kLightCmdSlots>(
      p, used, [](const ButtonAction &b) { return isLightCmd(b); },
      [](const ButtonAction &b) { return b.lightcmd.slot; });
}

inline int acquire(AmidalaParameters &p, const char *spec) {
  return button_slot_pool::acquire<kLightCmdSlots>(
      p,
      [spec](AmidalaParameters &params) {
        for (uint8_t i = 0; i < kLightCmdSlots; i++) {
          if (strcmp(params.lightCmdRefs[i].spec, spec) == 0) return (int)i;
        }
        return -1;
      },
      [spec](AmidalaParameters &params, uint8_t i) {
        strcpy(params.lightCmdRefs[i].spec, spec);
      },
      [](const ButtonAction &b) { return isLightCmd(b); },
      [](const ButtonAction &b) { return b.lightcmd.slot; });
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
  if (n == 0 || n >= kLightCmdSpecLen) return Parse::kBad;

  char spec[kLightCmdSpecLen];
  memcpy(spec, s, n);
  spec[n] = '\0';
  if (!validSpec(spec)) return Parse::kBad;

  int slot = acquire(p, spec);
  if (slot < 0) return Parse::kFull;
  b.action = ButtonAction::kLightCmd;
  b.lightcmd.slot = (uint8_t)slot;
  b.serialid = (uint16_t)id;
  return Parse::kOk;
}

inline bool format(const AmidalaParameters &p, const ButtonAction &b, char *out, size_t len) {
  const char *spec = ref(p, b);
  if (!spec || !out || !len) return false;
  int n = snprintf(out, len, "%u,%s", (unsigned)b.serialid, spec);
  return n > 0 && (size_t)n < len;
}

static const size_t kFormatLen = 8 + kLightCmdSpecLen;

inline const char *refusal(Parse r) {
  switch (r) {
    case Parse::kFull:
      return "Buttons and gestures already use 32 different light actions. Reuse an existing action.";
    case Parse::kBad:
      return "That isn't a valid light action.";
    default:
      return "";
  }
}

}  // namespace button_light
