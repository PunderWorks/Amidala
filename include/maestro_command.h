// maestro_command.h
// Amidala's text commands for a Maestro on one of its own serial ports
// (issue #275), and the splitter that pulls them out of a command string.
//
// The words match the WCB's own Maestro commands (;M2,setTarget,0,6000),
// so a builder who knows one knows the other:
//
//   MA,sub,4               restart the script at subroutine 4
//   MA,sub,4,2000          ... with 2000 pushed on its stack (0-16383)
//   MA,stopScript
//   MA,goHome
//   MA,setTarget,0,6000    channel 0 to 6000 quarter-µs (1500 µs); 0 = off
//   MA,setSpeed,3,10       channel 3 speed, (0.25 µs)/(10 ms); 0 = unlimited
//   MA,setAccel,3,20       channel 3 acceleration, 0-255; 0 = unlimited
//
// "MA" alone uses the Maestro device number from the settings
// (maestrodev); "MA5,..." sends to device 5 instead, for Maestros sharing
// one line. Words are case-insensitive. Commas separate the parts because
// the command delimiter (serialdelim, ':' by default) splits a command
// string into pieces before this sees them.
//
// A Maestro on a WCB doesn't come through here: the WCB's own ;M commands
// reach it (see docs/roadmap/feature-gaps-plan.md, P3.3).
//
// Pure and Arduino-free; tested in test/test_maestro.

#pragma once

#include <ctype.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "maestro_protocol.h"

namespace maestro {

enum class Parse : uint8_t {
  kNotMaestro,  // doesn't start with MA[n], -- leave it alone
  kOk,
  kBad,         // a Maestro command, but malformed or out of range
};

namespace detail {
// A whole decimal field [p, end) with no sign, at most `max`.
inline bool number(const char *p, const char *end, uint32_t max, uint32_t *out) {
  if (p == end || end - p > 6) return false;
  uint32_t v = 0;
  for (; p < end; p++) {
    if (*p < '0' || *p > '9') return false;
    v = v * 10 + (uint32_t)(*p - '0');
  }
  if (v > max) return false;
  *out = v;
  return true;
}
inline bool sameWord(const char *p, const char *end, const char *word) {
  size_t n = strlen(word);
  if ((size_t)(end - p) != n) return false;
  for (size_t i = 0; i < n; i++)
    if (tolower((unsigned char)p[i]) != tolower((unsigned char)word[i])) return false;
  return true;
}
}  // namespace detail

// Parses one piece (no delimiter in it). `defaultDevice` is used when the
// piece doesn't name one.
inline Parse parse(const char *piece, uint8_t defaultDevice, Packet *out) {
  if (piece[0] != 'M' || piece[1] != 'A') return Parse::kNotMaestro;
  const char *p = piece + 2;
  const char *devStart = p;
  while (*p >= '0' && *p <= '9') p++;
  if (*p != ',') return Parse::kNotMaestro;  // e.g. "MAGIC"
  uint32_t device = defaultDevice;
  if (p != devStart && !detail::number(devStart, p, kMaxDevice, &device)) return Parse::kBad;

  // Split the rest on commas: a word and up to three numbers.
  const char *field[5];
  const char *fieldEnd[5];
  uint8_t n = 0;
  const char *f = p + 1;
  while (true) {
    const char *comma = strchr(f, ',');
    const char *e = comma ? comma : f + strlen(f);
    if (n == 5) return Parse::kBad;
    field[n] = f;
    fieldEnd[n] = e;
    n++;
    if (!comma) break;
    f = comma + 1;
  }
  const char *w = field[0], *we = fieldEnd[0];
  uint32_t a = 0, b = 0;
  auto num = [&](uint8_t i, uint32_t max, uint32_t *v) { return detail::number(field[i], fieldEnd[i], max, v); };
  uint8_t dev = (uint8_t)device;

  if (detail::sameWord(w, we, "sub")) {
    if (n == 2 && num(1, kMaxSubroutine, &a)) { *out = restartScript(dev, (uint8_t)a); return Parse::kOk; }
    if (n == 3 && num(1, kMaxSubroutine, &a) && num(2, kMax14Bit, &b)) {
      *out = restartScript(dev, (uint8_t)a, (uint16_t)b);
      return Parse::kOk;
    }
    return Parse::kBad;
  }
  if (detail::sameWord(w, we, "stopScript")) {
    if (n != 1) return Parse::kBad;
    *out = stopScript(dev);
    return Parse::kOk;
  }
  if (detail::sameWord(w, we, "goHome")) {
    if (n != 1) return Parse::kBad;
    *out = goHome(dev);
    return Parse::kOk;
  }
  if (detail::sameWord(w, we, "setTarget") || detail::sameWord(w, we, "setSpeed") ||
      detail::sameWord(w, we, "setAccel")) {
    bool accel = detail::sameWord(w, we, "setAccel");
    if (n != 3 || !num(1, kMaxChannel, &a) || !num(2, accel ? kMaxAcceleration : kMax14Bit, &b))
      return Parse::kBad;
    if (accel) *out = setAcceleration(dev, (uint8_t)a, (uint8_t)b);
    else if (detail::sameWord(w, we, "setTarget")) *out = setTarget(dev, (uint8_t)a, (uint16_t)b);
    else *out = setSpeed(dev, (uint8_t)a, (uint16_t)b);
    return Parse::kOk;
  }
  return Parse::kBad;
}

// Sends one packet to the Maestro's port. False if it couldn't.
typedef bool (*SendFn)(void *ctx, const Packet &packet);

struct RouteResult {
  uint8_t sent = 0;  // Maestro pieces sent
  uint8_t bad = 0;   // Maestro pieces dropped: malformed, or the send failed
};

// The longest piece that can be a Maestro command ("MA127,sub,127,16383" is 19).
constexpr size_t kMaxPiece = 32;

// Sends each Maestro piece of `cmd` (split on `delim`) through `send`, and
// writes the other pieces, rejoined with `delim`, into `rest` (empty if
// every piece was for the Maestro). A Maestro piece never goes into `rest`,
// even when it's malformed: sent on as text, it would reach whatever else
// is on the line. `rest` needs strlen(cmd) + 1 bytes.
inline RouteResult route(const char *cmd, char delim, uint8_t defaultDevice, SendFn send, void *ctx,
                         char *rest, size_t restCap) {
  RouteResult r;
  size_t out = 0;
  if (restCap) rest[0] = '\0';
  const char *p = cmd;
  while (true) {
    const char *end = strchr(p, delim);
    size_t len = end ? (size_t)(end - p) : strlen(p);
    if (len > 0) {
      Parse result = Parse::kNotMaestro;
      Packet packet;
      if (len >= 2 && p[0] == 'M' && p[1] == 'A') {
        char piece[kMaxPiece + 1];
        if (len <= kMaxPiece) {
          memcpy(piece, p, len);
          piece[len] = '\0';
          result = parse(piece, defaultDevice, &packet);
        } else {
          // Too long to be well formed; still a Maestro command if it
          // starts like one.
          const char *q = p + 2;
          while (q < p + len && *q >= '0' && *q <= '9') q++;
          if (q < p + len && *q == ',') result = Parse::kBad;
        }
      }
      if (result == Parse::kOk) {
        if (send(ctx, packet)) r.sent++;
        else r.bad++;
      } else if (result == Parse::kBad) {
        r.bad++;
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
  return r;
}

}  // namespace maestro
