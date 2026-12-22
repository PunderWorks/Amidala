// wireless_can_settings.h
// The WirelessCAN settings' rules, free of Arduino so they're tested natively:
//
//   wcanenable  join the droid's WirelessCAN network (V2, with CAN).
//   wcanmode    monitor, node or gateway.
//   wcannet     the network ID: 1-8 hex digits, with or without 0x, either
//               case; 0 is refused. Shown as 0x%08X.
//   wcankey     the 128-bit network key: exactly 32 hex digits, no 0x or
//               separators; all zeros is refused. Kept in flash (NVS), never
//               in config.txt, so it's in no backup or config view, and the
//               web UI only ever says whether it's set.
//
// WCB and WirelessCAN never run at once: turning one on turns the other off
// (Jessica, 2026-12-21). A config.txt with both on keeps WCB, which was
// there first, and turns WirelessCAN off.
#pragma once

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

namespace wcan {

enum class Mode : uint8_t { kMonitor = 0, kNode = 1, kGateway = 2 };

constexpr size_t kKeyBytes = 16;
constexpr size_t kKeyHexLen = kKeyBytes * 2;

inline const char *modeName(Mode m) {
  switch (m) {
  case Mode::kMonitor: return "monitor";
  case Mode::kNode: return "node";
  case Mode::kGateway: return "gateway";
  }
  return "monitor";
}

inline bool parseMode(const char *s, Mode *out) {
  if (!s) return false;
  for (uint8_t i = 0; i <= (uint8_t)Mode::kGateway; i++) {
    if (strcmp(s, modeName((Mode)i)) == 0) {
      *out = (Mode)i;
      return true;
    }
  }
  return false;
}

inline int hexDigit(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

// "1a2b", "0x1A2B", "DEADBEEF": 1-8 hex digits, optional 0x. 0 is refused.
inline bool parseNetworkId(const char *s, uint32_t *out) {
  if (!s) return false;
  if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) s += 2;
  size_t n = strlen(s);
  if (n < 1 || n > 8) return false;
  uint32_t v = 0;
  for (size_t i = 0; i < n; i++) {
    int d = hexDigit(s[i]);
    if (d < 0) return false;
    v = (v << 4) | (uint32_t)d;
  }
  if (v == 0) return false;
  *out = v;
  return true;
}

// "0x0000BEEF"; out holds 11 characters. 0 (unset) is "".
inline void formatNetworkId(uint32_t id, char out[11]) {
  if (id == 0) {
    out[0] = '\0';
    return;
  }
  snprintf(out, 11, "0x%08lX", (unsigned long)id);
}

// Exactly 32 hex digits, either case. All zeros is refused.
inline bool parseKey(const char *s, uint8_t out[kKeyBytes]) {
  if (!s || strlen(s) != kKeyHexLen) return false;
  uint8_t k[kKeyBytes];
  bool any = false;
  for (size_t i = 0; i < kKeyBytes; i++) {
    int hi = hexDigit(s[2 * i]), lo = hexDigit(s[2 * i + 1]);
    if (hi < 0 || lo < 0) return false;
    k[i] = (uint8_t)((hi << 4) | lo);
    any = any || k[i];
  }
  if (!any) return false;
  memcpy(out, k, kKeyBytes);
  return true;
}

// 32 uppercase hex digits; out holds 33 characters. Only for showing a key
// Amidala just generated, once, to copy to the boards.
inline void formatKey(const uint8_t key[kKeyBytes], char out[kKeyHexLen + 1]) {
  for (size_t i = 0; i < kKeyBytes; i++) snprintf(out + 2 * i, 3, "%02X", key[i]);
}

inline bool keyIsZero(const uint8_t key[kKeyBytes]) {
  for (size_t i = 0; i < kKeyBytes; i++)
    if (key[i]) return false;
  return true;
}

// Turning setting `key` on turns this one off, or nullptr when it doesn't
// conflict with anything.
inline const char *turnsOff(const char *key, bool on) {
  if (!on || !key) return nullptr;
  if (strcmp(key, "wcanenable") == 0) return "wcbenable";
  if (strcmp(key, "wcbenable") == 0) return "wcanenable";
  return nullptr;
}

// After config.txt loads: both on keeps WCB. True if WirelessCAN was turned off.
inline bool sanitizeExclusive(bool wcb, bool &wirelessCan) {
  if (wcb && wirelessCan) {
    wirelessCan = false;
    return true;
  }
  return false;
}

}  // namespace wcan
