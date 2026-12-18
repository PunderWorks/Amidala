// dps_wcb_route.h
// Where a DroidPowerSense board sits when it reaches Amidala through a WCB
// (Wireless Communication Board) instead of a serial port of its own: a WCB
// serial port, on the WCB wired to Amidala's Serial 0 ("S3") or on another
// WCB in the mesh ("W2S3"). The dpswcb1/dpswcb2 settings.
//
// The WCB forwards the board's lines to Amidala with ?MAP,SERIAL (one line
// at a time, ended with '\r'), and takes commands for it as ";S3,<cmd>", or
// ";W2,;S3,<cmd>" for a port on another WCB. ';' is the WCB's default
// command character (?CMDCHAR).
//
// Over the WCB mesh instead (Amidala on it as a WCB Client): a WCB whose
// ?MAP sends the board's port to Amidala's WCB number delivers each line as
// ";S<n>" (the port it names on Amidala) and the line; Amidala sends the
// WCB ";S3,<cmd>" itself.
//
// Deliberately free of any Arduino dependency so it's unit-testable natively.
#pragma once

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

namespace dps {

struct WcbRoute {
  uint8_t wcb = 0;   // 0: the WCB wired to Serial 0; else another WCB's number
  uint8_t port = 0;  // its serial port, 1-5; 0 = no route
  bool valid() const { return port >= 1 && port <= 5; }
};

constexpr uint8_t kWcbMaxNumber = 20;  // WCB's MAX_WCB_COUNT
constexpr size_t kWcbRouteLen = 8;     // "W20S5" and its NUL, with room

// "S3" or "W2S3", either case, nothing else. False (leaving *out untouched)
// for anything that isn't one.
inline bool parseWcbRoute(const char *s, WcbRoute *out) {
  if (!s || !out) return false;
  WcbRoute r;
  const char *p = s;
  if (*p == 'W' || *p == 'w') {
    p++;
    unsigned n = 0;
    int digits = 0;
    while (*p >= '0' && *p <= '9' && digits < 3) n = n * 10 + (unsigned)(*p++ - '0'), digits++;
    if (digits == 0 || n < 1 || n > kWcbMaxNumber) return false;
    r.wcb = (uint8_t)n;
  }
  if (*p != 'S' && *p != 's') return false;
  p++;
  if (*p < '1' || *p > '5' || p[1] != '\0') return false;
  r.port = (uint8_t)(*p - '0');
  *out = r;
  return true;
}

// The route as the settings and the page write it: "S3" or "W2S3".
inline void formatWcbRoute(char *out, size_t n, WcbRoute r) {
  if (!out || n == 0) return;
  if (!r.valid()) { out[0] = '\0'; return; }
  if (r.wcb) snprintf(out, n, "W%uS%u", (unsigned)r.wcb, (unsigned)r.port);
  else snprintf(out, n, "S%u", (unsigned)r.port);
}

// Wraps one board command (with or without its '\n') for the WCB wired to
// Serial 0: ";S3,SAVE\n" or ";W2,;S3,SAVE\n". False if it doesn't fit or
// the route isn't set.
inline bool wrapForWcb(char *out, size_t n, WcbRoute r, const char *line) {
  if (!out || !line || !r.valid()) return false;
  size_t len = strlen(line);
  while (len && (line[len - 1] == '\n' || line[len - 1] == '\r')) len--;
  int w = r.wcb ? snprintf(out, n, ";W%u,;S%u,%.*s\n", (unsigned)r.wcb, (unsigned)r.port, (int)len, line)
                : snprintf(out, n, ";S%u,%.*s\n", (unsigned)r.port, (int)len, line);
  return w > 0 && (size_t)w < n;
}

// Wraps one board command for a WCB reached over the mesh: ";S3,SAVE", the
// command it runs on its own port (no line end: the mesh carries whole
// commands). False if it doesn't fit or the port isn't set.
inline bool wrapForWcbMesh(char *out, size_t n, WcbRoute r, const char *line) {
  WcbRoute local;
  local.port = r.port;
  if (!wrapForWcb(out, n, local, line)) return false;
  out[strlen(out) - 1] = '\0';  // the '\n' wrapForWcb ends with
  return true;
}

// The board's line in a command a WCB sent over the mesh (";S1$DPS,...", or
// ";S1,$DPS,..."), or nullptr if it isn't one.
inline const char *wcbMeshPayload(const char *command) {
  if (!command || command[0] != ';' || (command[1] != 'S' && command[1] != 's') ||
      command[2] < '0' || command[2] > '9')
    return nullptr;
  const char *p = command + 3;
  if (*p == ',') p++;
  return strncmp(p, "$DPS,", 5) == 0 ? p : nullptr;
}

}  // namespace dps
