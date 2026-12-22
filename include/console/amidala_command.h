// amidala_command.h
// Amidala's own text commands (#339):
// "AM,DOME,90" and the like, from another board (the main serial port, the
// WCB mesh, CAN) or from Amidala itself (a button or saved command that
// sends one runs it here instead of sending it out).
//
// An allowlist: the dome and the audio. Nothing here changes a setting, so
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
//   AM,AUDIO,PLAY,<sound>    play a sound now ("beep", "happy/chirp"), or a
//                            random one from a folder ("happy"); the rest of
//                            the line is the name, commas and all. Amidala's
//                            own player only (full V2).
//   AM,AUDIO,STOP            stop what's playing
//   AM,AUDIO,VOL,<0-100>     set the volume (the volume wheel's channels)
//   AM,AUDIO,VOL,+<n> / -<n> turn it up or down by n (1-100)
//   AM,AUDIO,MUTE,ON / OFF / TOGGLE
//   AM,AUDIO,MUSE,ON / OFF / TOGGLE
//
//   AM,SEQ,<name>            run a saved timeline sequence (#351)
//   AM,SEQ,STOP              stop the running sequence
//
//   AM,I2C,<1-127>,<text>    send printable ASCII text to an I2C address (#148)
//   AM,I2C,BYTE,<1-127>,<0-255>  send a single byte to an I2C address (#148)
//
//   AM,BRIDGE,<label>,<text> send text to the DroidCANBridge with that label
//                            (V2, CAN on): the label is matched ignoring
//                            case; the text runs to the end of the line,
//                            commas and all, and gets the bridge's own line
//                            ending (CR, or none for an HCR or a Maestro).
//                            Refused while the e-stop is on.
//
// The volume isn't a setting: it's live, as the volume wheel's is.
//
// Words are case-insensitive. Plain C++, natively tested
// (test/test_amidala_command).
#pragma once

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "console/command_split.h"
#include "core/motor_lock.h"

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
  kAudioPlay,
  kAudioStop,
  kAudioVolume,
  kAudioVolumeStep,
  kAudioMuteOn,
  kAudioMuteOff,
  kAudioMuteToggle,
  kAudioMuseOn,
  kAudioMuseOff,
  kAudioMuseToggle,
  kSeqRun,
  kSeqStop,
  kI2cSend,
  kI2cByte,
  kBridgeSend,
};

inline bool isAudio(Op op) { return op >= Op::kAudioPlay && op <= Op::kAudioMuseToggle; }
inline bool isSequence(Op op) { return op == Op::kSeqRun || op == Op::kSeqStop; }
inline bool isI2c(Op op) { return op == Op::kI2cSend || op == Op::kI2cByte; }
inline bool isBridge(Op op) { return op == Op::kBridgeSend; }

constexpr size_t kMaxRef = 80;  // "folder/name": SoundLibrary's 31 + 1 + 47, and a NUL
constexpr size_t kMaxBridgeLabel = 32;  // PunderCAN's serial::kMaxLabel

struct Command {
  Op op = Op::kDomeStop;
  // degrees (kDomeGoTo, kDomeTurn), milliseconds (kDomePause), a volume
  // (kAudioVolume) or a step (kAudioVolumeStep, signed), or 7-bit I2C addr
  int32_t arg = 0;
  int32_t arg2 = 0;        // single byte value for kI2cByte
  char ref[kMaxRef] = "";  // the sound (kAudioPlay), sequence, or I2C/bridge payload
  char label[kMaxBridgeLabel + 1] = "";  // the bridge (kBridgeSend)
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

// Whether a line is a "dome=<cmd>" console/monitor shortcut (any case).
inline bool isDomeConsoleCmd(const char *line) {
  return line && strlen(line) >= 6 && wordIs(line, 4, "DOME") && line[4] == '=';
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

// AM,AUDIO,... (see the top). PLAY takes the rest of the line, since a
// sound's name may hold commas.
inline Outcome parseAudio(const char *line, const Fields &f, Command *out) {
  if (f.count < 2 || f.len[1] == 0) return {Result::kInvalid, "AUDIO needs PLAY, STOP, VOL, MUTE or MUSE"};
  const char *a = f.at[1];
  size_t al = f.len[1];
  Command c;
  if (wordIs(a, al, "PLAY")) {
    if (f.count < 3) return {Result::kInvalid, "PLAY needs a sound"};
    const char *p = f.at[2];
    const char *end = line + strlen(line);
    while (end > p && (end[-1] == ' ' || end[-1] == '\r' || end[-1] == '\n' || end[-1] == '\t')) end--;
    while (p < end && *p == ' ') p++;
    size_t n = (size_t)(end - p);
    if (n == 0) return {Result::kInvalid, "PLAY needs a sound"};
    if (n >= kMaxRef) return {Result::kInvalid, "that sound's name is too long"};
    for (size_t i = 0; i < n; i++)
      if ((unsigned char)p[i] < 0x20) return {Result::kInvalid, "a sound's name can't hold control characters"};
    memcpy(c.ref, p, n);
    c.ref[n] = '\0';
    c.op = Op::kAudioPlay;
    *out = c;
    return {Result::kOk, ""};
  }
  if (f.tooMany) return {Result::kInvalid, "too many values"};
  uint8_t extra = (uint8_t)(f.count - 2);
  if (wordIs(a, al, "STOP")) {
    c.op = Op::kAudioStop;
  } else if (wordIs(a, al, "VOL")) {
    if (extra != 1 || f.len[2] == 0) return {Result::kInvalid, "VOL needs 0 to 100, or +n / -n"};
    const char *v = f.at[2];
    size_t vl = f.len[2];
    if (v[0] == '+' || v[0] == '-') {
      int32_t n = number(v + 1, vl - 1);
      if (n < 1 || n > 100) return {Result::kInvalid, "turn the volume by 1 to 100"};
      c.op = Op::kAudioVolumeStep;
      c.arg = v[0] == '-' ? -n : n;
    } else {
      int32_t n = number(v, vl);
      if (n < 0 || n > 100) return {Result::kInvalid, "volume 0 to 100"};
      c.op = Op::kAudioVolume;
      c.arg = n;
    }
    extra = 0;
  } else if (wordIs(a, al, "MUTE")) {
    if (extra != 1) return {Result::kInvalid, "MUTE needs ON, OFF or TOGGLE"};
    if (wordIs(f.at[2], f.len[2], "ON")) c.op = Op::kAudioMuteOn;
    else if (wordIs(f.at[2], f.len[2], "OFF")) c.op = Op::kAudioMuteOff;
    else if (wordIs(f.at[2], f.len[2], "TOGGLE")) c.op = Op::kAudioMuteToggle;
    else return {Result::kInvalid, "MUTE needs ON, OFF or TOGGLE"};
    extra = 0;
  } else if (wordIs(a, al, "MUSE")) {
    if (extra != 1) return {Result::kInvalid, "MUSE needs ON, OFF or TOGGLE"};
    if (wordIs(f.at[2], f.len[2], "ON")) c.op = Op::kAudioMuseOn;
    else if (wordIs(f.at[2], f.len[2], "OFF")) c.op = Op::kAudioMuseOff;
    else if (wordIs(f.at[2], f.len[2], "TOGGLE")) c.op = Op::kAudioMuseToggle;
    else return {Result::kInvalid, "MUSE needs ON, OFF or TOGGLE"};
    extra = 0;
  } else {
    return {Result::kUnknown, "unknown AUDIO action"};
  }
  if (extra) return {Result::kInvalid, "too many values"};
  *out = c;
  return {Result::kOk, ""};
}

// AM,SEQ,<name> or AM,SEQ,STOP (#351). The sequence name runs to the end of
// the line, trimmed, since names may hold spaces or commas.
inline Outcome parseSeq(const char *line, const Fields &f, Command *out) {
  if (f.count < 2) return {Result::kInvalid, "SEQ needs a sequence name or STOP"};
  const char *p = f.at[1];
  const char *end = line + strlen(line);
  while (end > p && (end[-1] == ' ' || end[-1] == '\r' || end[-1] == '\n' || end[-1] == '\t')) end--;
  while (p < end && *p == ' ') p++;
  size_t n = (size_t)(end - p);
  if (n == 0) return {Result::kInvalid, "SEQ needs a sequence name or STOP"};
  Command c;
  if (wordIs(p, n, "STOP")) {
    c.op = Op::kSeqStop;
    *out = c;
    return {Result::kOk, ""};
  }
  if (n >= kMaxRef) return {Result::kInvalid, "that sequence's name is too long"};
  for (size_t i = 0; i < n; i++)
    if ((unsigned char)p[i] < 0x20) return {Result::kInvalid, "a sequence's name can't hold control characters"};
  memcpy(c.ref, p, n);
  c.ref[n] = '\0';
  c.op = Op::kSeqRun;
  *out = c;
  return {Result::kOk, ""};
}

// AM,I2C,<1-127>,<text> or AM,I2C,BYTE,<1-127>,<0-255> (#148).
// Text runs to end of line (commas and spaces preserved; CR/LF stripped).
inline Outcome parseI2c(const char *line, const Fields &f, Command *out) {
  if (f.count < 2 || f.len[1] == 0)
    return {Result::kInvalid, "I2C needs an address and text, or BYTE,<addr>,<val>"};
  Command c;
  if (wordIs(f.at[1], f.len[1], "BYTE")) {
    if (f.tooMany || f.count > 4) return {Result::kInvalid, "too many values"};
    if (f.count < 4 || f.len[2] == 0 || f.len[3] == 0)
      return {Result::kInvalid, "BYTE needs an address (1-127) and a value (0-255)"};
    int32_t addr = number(f.at[2], f.len[2]);
    if (addr < 1 || addr > 127) return {Result::kInvalid, "I2C address 1 to 127"};
    int32_t val = number(f.at[3], f.len[3]);
    if (val < 0 || val > 255) return {Result::kInvalid, "byte value 0 to 255"};
    c.op = Op::kI2cByte;
    c.arg = addr;
    c.arg2 = val;
    *out = c;
    return {Result::kOk, ""};
  }
  int32_t addr = number(f.at[1], f.len[1]);
  if (addr < 1 || addr > 127) return {Result::kInvalid, "I2C address 1 to 127"};
  if (f.count < 3) return {Result::kInvalid, "I2C needs text to send"};
  const char *p = f.at[2];
  const char *end = line + strlen(line);
  while (end > p && (end[-1] == '\r' || end[-1] == '\n')) end--;
  size_t n = (size_t)(end - p);
  if (n == 0) return {Result::kInvalid, "I2C needs text to send"};
  if (n >= kMaxRef) return {Result::kInvalid, "that I2C payload is too long"};
  for (size_t i = 0; i < n; i++) {
    unsigned char ch = (unsigned char)p[i];
    if (ch < 0x20 || ch > 0x7E) return {Result::kInvalid, "I2C text must be printable ASCII"};
  }
  memcpy(c.ref, p, n);
  c.ref[n] = '\0';
  c.op = Op::kI2cSend;
  c.arg = addr;
  *out = c;
  return {Result::kOk, ""};
}

// AM,BRIDGE,<label>,<text>. The text runs to the end of the line (commas
// and spaces kept, CR/LF cut), as I2C's does.
inline Outcome parseBridge(const char *line, const Fields &f, Command *out) {
  if (f.count < 2 || f.len[1] == 0) return {Result::kInvalid, "BRIDGE needs a bridge's label and text"};
  if (f.len[1] > kMaxBridgeLabel) return {Result::kInvalid, "a bridge's label is 32 characters at most"};
  for (size_t i = 0; i < f.len[1]; i++) {
    unsigned char ch = (unsigned char)f.at[1][i];
    if (ch < 0x20 || ch > 0x7E) return {Result::kInvalid, "a bridge's label is printable ASCII"};
  }
  if (f.count < 3) return {Result::kInvalid, "BRIDGE needs text to send"};
  const char *p = f.at[2];
  const char *end = line + strlen(line);
  while (end > p && (end[-1] == '\r' || end[-1] == '\n')) end--;
  size_t n = (size_t)(end - p);
  if (n == 0) return {Result::kInvalid, "BRIDGE needs text to send"};
  if (n >= kMaxRef) return {Result::kInvalid, "that text is too long"};
  for (size_t i = 0; i < n; i++)
    if ((unsigned char)p[i] < 0x20) return {Result::kInvalid, "the text can't hold control characters"};
  Command c;
  memcpy(c.label, f.at[1], f.len[1]);
  c.label[f.len[1]] = '\0';
  memcpy(c.ref, p, n);
  c.ref[n] = '\0';
  c.op = Op::kBridgeSend;
  *out = c;
  return {Result::kOk, ""};
}

// Reads a line that isMine(). On kOk, *out is the command.
inline Outcome parse(const char *line, Command *out) {
  Fields f = split(line);
  if (f.count && wordIs(f.at[0], f.len[0], "AUDIO")) return parseAudio(line, f, out);
  if (f.count && wordIs(f.at[0], f.len[0], "SEQ")) return parseSeq(line, f, out);
  if (f.count && wordIs(f.at[0], f.len[0], "I2C")) return parseI2c(line, f, out);
  if (f.count && wordIs(f.at[0], f.len[0], "BRIDGE")) return parseBridge(line, f, out);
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

// What the audio board can do.
struct AudioState {
  bool board = false;   // an audio board is set (audiohw isn't none)
  bool byName = false;  // it plays sounds by name (Amidala's own player)
};

// Whether audio command `c` may run now. Sound never moves anything, so
// MotorLock doesn't hold it back.
inline Outcome checkAudio(const Command &c, const AudioState &s) {
  if (!s.board) return {Result::kRefused, "no audio board is set"};
  if (c.op == Op::kAudioPlay && !s.byName) return {Result::kRefused, "only Amidala's own player plays sounds by name"};
  return {Result::kOk, ""};
}

// What the sequence runner can do.
struct SeqState {
  bool stopped = false;  // e-stop or power stop active
  bool exists = false;   // a sequence with c.ref exists in SequenceStore
};

// Whether sequence command `c` may run now. Stopping always succeeds.
inline Outcome checkSeq(const Command &c, const SeqState &s) {
  if (c.op == Op::kSeqStop) return {Result::kOk, ""};
  if (s.stopped) return {Result::kRefused, "motors are stopped"};
  if (!s.exists) return {Result::kInvalid, "no sequence by that name"};
  return {Result::kOk, ""};
}

// What the I2C bus can do (#148).
struct I2cState {
  bool enabled = false;
};

// Whether an I2C command may run now.
inline Outcome checkI2c(const Command &, const I2cState &s) {
  if (!s.enabled) return {Result::kRefused, "I2C is disabled (enable it in Serial & I2C)"};
  return {Result::kOk, ""};
}

// What the bridges can do.
struct BridgeState {
  bool hasCan = false;  // the board has CAN (V2 and later)
  bool canOn = false;   // and it's turned on
  bool estop = false;   // the e-stop holds: nothing goes to any bridge
};

// Whether a bridge command may run now. Whether a bridge has the label is
// for the sender to say (can_bridge_sender.h).
inline Outcome checkBridge(const Command &, const BridgeState &s) {
  if (!s.hasCan) return {Result::kRefused, "bridges need CAN (Amidala V2)"};
  if (!s.canOn) return {Result::kRefused, "CAN is off"};
  if (s.estop) return {Result::kRefused, "the e-stop is on"};
  return {Result::kOk, ""};
}

// The volume after stepping `current` by `step`, kept to 0-100.
inline uint8_t steppedVolume(uint8_t current, int32_t step) {
  int32_t v = (int32_t)current + step;
  return (uint8_t)(v < 0 ? 0 : v > 100 ? 100 : v);
}

// Runs each Amidala piece of an outgoing command (split on `delim`) through
// `run` instead of sending it, and copies the other pieces to `rest` (rejoined
// with `delim`). Returns how many pieces were Amidala's.
typedef void (*RunFn)(void *ctx, const char *piece);

inline uint8_t route(const char *cmd, char delim, RunFn run, void *ctx, char *rest, size_t restCap) {
  uint8_t mine = 0;
  cmd_split::routePieces(cmd, delim, rest, restCap, [&](const char *p, size_t len) -> bool {
    if (len >= 3 && upper(p[0]) == 'A' && upper(p[1]) == 'M' && p[2] == ',') {
      char piece[kMaxLine + 1];
      if (len > kMaxLine) len = kMaxLine;  // still Amidala's, and refused as such
      memcpy(piece, p, len);
      piece[len] = '\0';
      run(ctx, piece);
      mine++;
      return true;
    }
    return false;
  });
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
