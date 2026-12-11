// can_routes.h
// Which of Amidala's commands go to a board over CAN (V2 and later). On
// serial and the WCB mesh every command is broadcast and each board picks
// out its own prefix ("BD:" for the body controller). CAN commands are
// addressed (PunderCAN's punderworks.command.Text), so Amidala needs to know
// which node each prefix belongs to: up to kMaxRoutes routes, set as
//
//   canroute1=30,BD:      node 30 gets every command starting "BD:"
//
// A compound command ("BD:STOP|:OP01") is split on the serial delimiter and
// each piece routed on its own; the longest matching prefix wins. A piece
// with no route, whose node isn't online, or that CAN couldn't take goes
// out the old way (WCB or serial), so nothing is lost when a board is off
// the bus.
//
// Pure, so it's natively testable.
#pragma once

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

namespace can_routes {

constexpr uint8_t kMaxRoutes = 8;
constexpr uint8_t kPrefixLen = 16;  // including the NUL
constexpr uint8_t kMaxText = 120;   // punderworks.command.Text's limit

struct Route {
  uint8_t node = 0;  // 0: unused
  char prefix[kPrefixLen] = {};
};

// Parses "30,BD:" (node 1-127, a non-empty prefix of at most 15
// characters, with no spaces, quotes or backslashes). An empty value clears the route. False, with
// `out` unchanged, if it's malformed.
inline bool parseRoute(const char *value, Route &out) {
  if (!value) return false;
  if (*value == '\0') {
    out = Route();
    return true;
  }
  char *end = nullptr;
  long node = strtol(value, &end, 10);
  if (end == value || *end != ',' || node < 1 || node > 127) return false;
  const char *prefix = end + 1;
  size_t len = strlen(prefix);
  if (len == 0 || len >= kPrefixLen) return false;
  for (size_t i = 0; i < len; i++)
    if (prefix[i] == ' ' || prefix[i] == '"' || prefix[i] == '\\' || (unsigned char)prefix[i] < 0x20) return false;
  Route r;
  r.node = (uint8_t)node;
  memcpy(r.prefix, prefix, len + 1);
  out = r;
  return true;
}

// "30,BD:", or "" for an unused route.
inline void formatRoute(const Route &r, char *buf, size_t cap) {
  if (!cap) return;
  if (!r.node) {
    buf[0] = '\0';
    return;
  }
  snprintf(buf, cap, "%u,%s", (unsigned)r.node, r.prefix);
}

// The route whose prefix `cmd` starts with, the longest if several do.
inline const Route *match(const Route *routes, uint8_t count, const char *cmd) {
  const Route *best = nullptr;
  size_t bestLen = 0;
  for (uint8_t i = 0; i < count; i++) {
    const Route &r = routes[i];
    if (!r.node) continue;
    size_t len = strlen(r.prefix);
    if (len > bestLen && strncmp(cmd, r.prefix, len) == 0) {
      best = &r;
      bestLen = len;
    }
  }
  return best;
}

// A canroute<N>= setting line (after any leading whitespace the config
// reader strips): sets routes[N-1]. kNotMine if it isn't one, kBad if N or
// the value is out of range (nothing changes).
enum class Setting : uint8_t { kNotMine, kOk, kBad };
inline Setting applySetting(const char *line, Route *routes) {
  static const char kKey[] = "canroute";
  if (strncmp(line, kKey, sizeof(kKey) - 1) != 0) return Setting::kNotMine;
  const char *p = line + sizeof(kKey) - 1;
  char *end = nullptr;
  long n = strtol(p, &end, 10);
  if (end == p || *end != '=') return Setting::kNotMine;
  if (n < 1 || n > kMaxRoutes) return Setting::kBad;
  return parseRoute(end + 1, routes[n - 1]) ? Setting::kOk : Setting::kBad;
}

inline bool anyRoute(const Route *routes, uint8_t count) {
  for (uint8_t i = 0; i < count; i++)
    if (routes[i].node) return true;
  return false;
}

// Sends one command to `node` over CAN. False if it couldn't (the node
// isn't online, no free slot): the command then goes out the old way.
typedef bool (*SendFn)(void *ctx, uint8_t node, const char *text);

// Sends each piece of `cmd` that has a route through `send`, and writes the
// rest, rejoined with `delim`, into `rest` (empty if every piece went over
// CAN). Returns how many pieces went over CAN. `rest` needs strlen(cmd) + 1
// bytes; a piece longer than kMaxText never goes over CAN.
inline uint8_t routeCommand(const char *cmd, char delim, const Route *routes, uint8_t count, SendFn send,
                            void *ctx, char *rest, size_t restCap) {
  uint8_t sent = 0;
  size_t out = 0;
  if (restCap) rest[0] = '\0';
  const char *p = cmd;
  while (true) {
    const char *end = strchr(p, delim);
    size_t len = end ? (size_t)(end - p) : strlen(p);
    if (len > 0) {
      bool viaCan = false;
      if (len <= kMaxText) {
        char piece[kMaxText + 1];
        memcpy(piece, p, len);
        piece[len] = '\0';
        const Route *r = match(routes, count, piece);
        viaCan = r && send(ctx, r->node, piece);
      }
      if (viaCan) {
        sent++;
      } else if (out + len + (out ? 1 : 0) < restCap) {
        if (out) rest[out++] = delim;
        memcpy(rest + out, p, len);
        out += len;
        rest[out] = '\0';
      }
    }
    if (!end) break;
    p = end + 1;
  }
  return sent;
}

}  // namespace can_routes
