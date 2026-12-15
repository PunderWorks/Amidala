// amidala_command.h
// Amidala's own text commands (docs/roadmap/feature-gaps-plan.md, P3.7):
// "AM,DOME,90" and the like, from another board (the main serial port, the
// WCB mesh, CAN) or from Amidala itself (a button or saved command that
// sends one runs it here instead of sending it out).
//
// An allowlist, starting with the dome. Nothing here changes a setting, so
// a stray line on a wire can't rewrite the config. Commas, no colon: a
// sender that splits commands at ':' would cut "AM:..." in two.
//
//   AM,DOME,<0-359>          go to an angle (0 is the front)
//   AM,DOME,+<n> / -<n>      turn by n degrees (1-359)
//   AM,DOME,FRONT            go to the front
//   AM,DOME,HOME             find home again
//   AM,DOME,STOP             stop
//   AM,DOME,RANDOM,ON / OFF  random dome movement
//   AM,DOME,PAUSE[,<s>]      hold automatic dome movement for s seconds
//                            (1-300, 30 when left out)
//   AM,DOME,RESUME           end the pause
//
// Words are case-insensitive. Plain C++, natively tested
// (test/test_amidala_command).
#pragma once

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "motor_lock.h"

namespace amcmd {

// What became of a command. The CAN answer's result codes are the same
// (punder_can::text::kOk...), so they map one to one.
enum class Result : uint8_t { kOk = 0, kUnknown = 1, kRefused = 3, kInvalid = 4 };

enum class Op : uint8_t {
  kDomeGoTo,
  kDomeTurn,
  kDomeFront,
  kDomeHome,
  kDomeStop,
  kDomeRandomOn,
  kDomeRandomOff,
  kDomePause,
  kDomeResume,
};

struct Command {
  Op op = Op::kDomeStop;
  int32_t arg = 0;  // degrees (kDomeGoTo, kDomeTurn) or milliseconds (kDomePause)
};

// result, and why when it isn't kOk (a static string; "" when it is).
struct Outcome {
  Result result;
  const char *why;
};

constexpr size_t kMaxLine = 120;           // longer lines aren't Amidala's
constexpr uint32_t kPauseDefaultS = 30;    // DEFAULT_DOME_SEQUENCE_PAUSE_MS
constexpr uint32_t kPauseMaxS = 300;       // DOME_SEQUENCE_PAUSE_MAX_MS

inline char upper(char c) { return (c >= 'a' && c <= 'z') ? (char)(c - 'a' + 'A') : c; }

// Whether text [p, p+len) is `word`, ignoring case.
inline bool wordIs(const char *p, size_t len, const char *word) {
  if (strlen(word) != len) return false;
  for (size_t i = 0; i < len; i++)
    if (upper(p[i]) != word[i]) return false;
  return true;
}

// Whether a line is meant for Amidala: it starts with "AM," (any case).
inline bool isMine(const char *line) {
  return line && upper(line[0]) == 'A' && upper(line[1]) == 'M' && line[2] == ',';
}

// The comma-separated fields after "AM,", trailing spaces and line ends cut.
struct Fields {
  static constexpr uint8_t kMax = 4;
  const char *at[kMax];
  size_t len[kMax];
  uint8_t count = 0;
  bool tooMany = false;
};

inline Fields split(const char *line) {
  Fields f;
  const char *p = line + 3;
  size_t n = strlen(p);
  while (n && (p[n - 1] == ' ' || p[n - 1] == '\r' || p[n - 1] == '\n' || p[n - 1] == '\t')) n--;
  const char *end = p + n;
  while (true) {
    const char *c = p;
    while (c < end && *c != ',') c++;
    if (f.count == Fields::kMax) {
      f.tooMany = true;
      break;
    }
    f.at[f.count] = p;
    f.len[f.count] = (size_t)(c - p);
    f.count++;
    if (c == end) break;
    p = c + 1;
  }
  return f;
}

// A whole number of 1-4 digits, or -1.
inline int32_t number(const char *p, size_t len) {
  if (len == 0 || len > 4) return -1;
  int32_t v = 0;
  for (size_t i = 0; i < len; i++) {
    if (p[i] < '0' || p[i] > '9') return -1;
    v = v * 10 + (p[i] - '0');
  }
  return v;
}

// Reads a line that isMine(). On kOk, *out is the command.
inline Outcome parse(const char *line, Command *out) {
  Fields f = split(line);
  if (f.count == 0 || !wordIs(f.at[0], f.len[0], "DOME")) return {Result::kUnknown, "unknown command"};
  if (f.tooMany) return {Result::kInvalid, "too many values"};
  if (f.count < 2 || f.len[1] == 0) return {Result::kInvalid, "DOME needs an angle or an action"};
  const char *a = f.at[1];
  size_t al = f.len[1];
  uint8_t extra = (uint8_t)(f.count - 2);
  Command c;
  if (a[0] == '+' || a[0] == '-') {
    int32_t n = number(a + 1, al - 1);
    if (n < 1 || n > 359) return {Result::kInvalid, "turn by 1 to 359 degrees"};
    c.op = Op::kDomeTurn;
    c.arg = a[0] == '-' ? -n : n;
  } else if (a[0] >= '0' && a[0] <= '9') {
    int32_t n = number(a, al);
    if (n < 0 || n > 359) return {Result::kInvalid, "angle 0 to 359"};
    c.op = Op::kDomeGoTo;
    c.arg = n;
  } else if (wordIs(a, al, "FRONT")) {
    c.op = Op::kDomeFront;
  } else if (wordIs(a, al, "HOME")) {
    c.op = Op::kDomeHome;
  } else if (wordIs(a, al, "STOP")) {
    c.op = Op::kDomeStop;
  } else if (wordIs(a, al, "RESUME")) {
    c.op = Op::kDomeResume;
  } else if (wordIs(a, al, "RANDOM")) {
    if (extra == 0) return {Result::kInvalid, "RANDOM needs ON or OFF"};
    if (extra > 1) return {Result::kInvalid, "too many values"};
    if (wordIs(f.at[2], f.len[2], "ON")) c.op = Op::kDomeRandomOn;
    else if (wordIs(f.at[2], f.len[2], "OFF")) c.op = Op::kDomeRandomOff;
    else return {Result::kInvalid, "RANDOM needs ON or OFF"};
    extra = 0;
  } else if (wordIs(a, al, "PAUSE")) {
    uint32_t s = kPauseDefaultS;
    if (extra == 1) {
      int32_t n = number(f.at[2], f.len[2]);
      if (n < 1 || n > (int32_t)kPauseMaxS) return {Result::kInvalid, "pause for 1 to 300 seconds"};
      s = (uint32_t)n;
      extra = 0;
    }
    c.op = Op::kDomePause;
    c.arg = (int32_t)(s * 1000);
  } else {
    return {Result::kUnknown, "unknown DOME action"};
  }
  if (extra) return {Result::kInvalid, "too many values"};
  *out = c;
  return {Result::kOk, ""};
}

// What the dome can do right now.
struct DomeState {
  bool canPosition = false;  // a RoboClaw dome (position sensing)
  bool homed = false;
  bool calibrated = false;
  const char *stopped = nullptr;  // why the dome may not move, or nullptr
};

// Why MotorLock keeps the dome still, or nullptr.
inline const char *domeStoppedReason(const MotorLock &lock) {
  if (lock.estopActive()) return "the e-stop is on";
  if (lock.powerStopDome()) return "a power stop is on";
  if (lock.domeMotorOff()) return "the dome motors are switched off";
  return nullptr;
}

// Whether `c` may run now. Stopping, random off and pausing always may:
// they only ever take movement away.
inline Outcome check(const Command &c, const DomeState &s) {
  if (!s.canPosition) return {Result::kRefused, "only a RoboClaw dome can take dome commands"};
  switch (c.op) {
  case Op::kDomeStop:
  case Op::kDomeRandomOff:
  case Op::kDomePause:
  case Op::kDomeResume:
    return {Result::kOk, ""};
  default:
    break;
  }
  if (s.stopped) return {Result::kRefused, s.stopped};
  if (c.op == Op::kDomeHome) return {Result::kOk, ""};
  if (!s.calibrated) return {Result::kRefused, "the dome isn't calibrated (dome=calibrate)"};
  if (!s.homed) return {Result::kRefused, "the dome hasn't found home yet"};
  return {Result::kOk, ""};
}

// Runs each Amidala piece of an outgoing command (split on `delim`) through
// `run` instead of sending it, and copies the other pieces to `rest` (rejoined
// with `delim`). Returns how many pieces were Amidala's.
typedef void (*RunFn)(void *ctx, const char *piece);

inline uint8_t route(const char *cmd, char delim, RunFn run, void *ctx, char *rest, size_t restCap) {
  uint8_t mine = 0;
  size_t out = 0;
  if (restCap) rest[0] = '\0';
  const char *p = cmd;
  while (true) {
    const char *end = strchr(p, delim);
    size_t len = end ? (size_t)(end - p) : strlen(p);
    if (len >= 3 && upper(p[0]) == 'A' && upper(p[1]) == 'M' && p[2] == ',') {
      char piece[kMaxLine + 1];
      if (len > kMaxLine) len = kMaxLine;  // still Amidala's, and refused as such
      memcpy(piece, p, len);
      piece[len] = '\0';
      run(ctx, piece);
      mine++;
    } else if (len > 0 && out + len + (out ? 1 : 0) < restCap) {
      if (out) rest[out++] = delim;
      memcpy(rest + out, p, len);
      out += len;
      rest[out] = '\0';
    }
    if (!end) break;
    p = end + 1;
  }
  return mine;
}

// Collects bytes into lines (ended by CR or LF). A line longer than
// kMaxLine is dropped whole, so its tail can't look like a command.
class LineReader {
public:
  // True when `b` completes a non-empty line; line() holds it until the next feed.
  bool feed(uint8_t b) {
    if (b == '\r' || b == '\n') {
      bool done = fLen > 0 && !fOverflow;
      fBuf[fLen] = '\0';
      fLen = 0;
      fOverflow = false;
      if (done) memcpy(fLine, fBuf, sizeof(fLine));
      return done;
    }
    if (fLen >= kMaxLine) {
      fOverflow = true;
      return false;
    }
    fBuf[fLen++] = (char)b;
    return false;
  }
  const char *line() const { return fLine; }

private:
  char fBuf[kMaxLine + 1] = {};
  char fLine[kMaxLine + 1] = {};
  size_t fLen = 0;
  bool fOverflow = false;
};

}  // namespace amcmd
