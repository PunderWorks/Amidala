// dps_serial.h
// The DroidPowerSense serial protocol: assembling lines from a byte stream,
// checking and parsing board-to-host lines, and formatting host-to-board
// commands. See PunderWorks/DroidPowerSense docs/firmware-design.md, "Serial".
//
// Board to host: $DPS,<type>,<fields...>*HH, where HH is the XOR of every byte
// between '$' and '*' as two uppercase hex digits. Voltages in mV, currents in
// mA, status flags as 4-digit hex. Host to board: plain words ending in '\n'.
//
// Deliberately free of any Arduino dependency so it's unit-testable natively.
#pragma once

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "power/power_model.h"

namespace dps {
namespace serial {

// Longest line accepted. The longest the spec can produce (a B line with a
// 31-character preset name and every number at its widest) is under 130.
constexpr size_t kMaxLine = 160;
constexpr uint8_t kMaxFields = 12;

// ---- Line assembly ----------------------------------------------------------

// Collects bytes into lines. '\r' or '\n' ends a line, and the empty line
// between a "\r\n" pair is skipped: the board ends its lines with '\n', and
// a WCB forwarding them (?MAP,SERIAL) ends each with '\r' alone. A line too
// long to be valid is dropped whole (through its line end), so its tail can't
// be mistaken for a line of its own.
class LineBuffer {
public:
  // Returns true when `c` completed a non-empty line, now in line().
  bool feed(char c) {
    if (c == '\r' || c == '\n') {
      // Nothing since the last line end (the '\n' of a "\r\n"): leave the
      // line just completed in place.
      if (fLen == 0 && !fOverflow) return false;
      bool complete = !fOverflow && fLen > 0;
      fBuf[fLen] = '\0';
      fLen = 0;
      fOverflow = false;
      if (!complete && fBuf[0] != '\0') fDropped++;
      if (!complete) fBuf[0] = '\0';
      return complete;
    }
    if (fOverflow) return false;
    if (fLen >= kMaxLine) {
      fOverflow = true;
      fBuf[0] = 'x';  // counted as dropped at the '\n'
      return false;
    }
    fBuf[fLen++] = c;
    return false;
  }

  const char *line() const { return fBuf; }
  uint32_t dropped() const { return fDropped; }

private:
  char fBuf[kMaxLine + 1] = {0};
  size_t fLen = 0;
  bool fOverflow = false;
  uint32_t fDropped = 0;
};

// ---- Checksum ---------------------------------------------------------------

inline uint8_t checksum(const char *begin, const char *end) {
  uint8_t x = 0;
  for (const char *p = begin; p < end; p++) x ^= (uint8_t)*p;
  return x;
}

inline int hexDigit(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  return -1;
}

// ---- Parsed lines -------------------------------------------------------------

enum class LineType : uint8_t {
  kInvalid,
  kStatus,   // S
  kBattery,  // B
  kEvent,    // E
  kPreset,   // P
  kParam,    // PARAM
  kInfo,     // INFO
  kOk,       // OK
  kErr,      // ERR
};

enum class ParseError : uint8_t {
  kNone,
  kFormat,    // not $DPS,...*HH
  kChecksum,  // HH doesn't match
  kType,      // a line type this firmware doesn't know
  kFields,    // wrong field count or a field that doesn't parse
};

struct ParsedLine {
  LineType type = LineType::kInvalid;
  ParseError error = ParseError::kNone;

  // S and B: the fields, as a model reading. presetName points into name.
  Reading reading;
  uint32_t uptimeMs = 0;  // S and E

  // E
  uint8_t circuit = 0;  // also INFO
  uint8_t eventCode = 0;  // 0 when the name isn't one this firmware knows
  uint16_t eventArg = 0;

  // P
  uint8_t presetIndex = 0;
  uint8_t presetCount = 0;
  Preset preset = {};

  // PARAM
  Param param = {};

  // INFO
  uint8_t nodeId = 0;
  char fwVersion[24] = {0};
  char hwVersion[16] = {0};
  char uniqueId[40] = {0};

  // OK and ERR: the command, and its detail or reason (may be empty)
  char cmd[12] = {0};
  char detail[24] = {0};

  // Event names (E) and the preset name (B) live here.
  char name[kNameLen] = {0};
};

// ---- Field parsing -------------------------------------------------------------

// long long throughout: on the ESP32 a long is 32 bits, too small for an
// unsigned 32-bit uptime.
inline bool parseInt(const char *s, long long minV, long long maxV, long long *out) {
  if (!s || !*s) return false;
  char *end = nullptr;
  long long v = strtoll(s, &end, 10);
  if (*end != '\0' || v < minV || v > maxV) return false;
  *out = v;
  return true;
}

inline bool parseHex16(const char *s, uint16_t *out) {
  if (!s || strlen(s) != 4) return false;
  uint16_t v = 0;
  for (int i = 0; i < 4; i++) {
    int d = hexDigit(s[i]);
    if (d < 0) return false;
    v = (uint16_t)((v << 4) | d);
  }
  *out = v;
  return true;
}

inline bool parseReal(const char *s, double *out, bool *hasPoint) {
  if (!s || !*s) return false;
  char *end = nullptr;
  double v = strtod(s, &end);
  if (*end != '\0' || v != v) return false;
  *out = v;
  if (hasPoint) *hasPoint = strpbrk(s, ".eE") != nullptr;
  return true;
}

// state_of_charge: 0-100, or "-" when unconfigured.
inline bool parseSoc(const char *s, int32_t *out) {
  if (s && strcmp(s, "-") == 0) { *out = kSocUnknown; return true; }
  long long v = 0;
  if (!parseInt(s, 0, 100, &v)) return false;
  *out = (int32_t)v;
  return true;
}

inline bool copyField(char *dst, size_t size, const char *src) {
  size_t n = strlen(src);
  if (n >= size) return false;
  memcpy(dst, src, n + 1);
  return true;
}

inline bool chemistryFromName(const char *s, Chemistry *out) {
  if (strcmp(s, "LIION") == 0) { *out = Chemistry::kLiIon; return true; }
  if (strcmp(s, "LIPO") == 0) { *out = Chemistry::kLiPo; return true; }
  if (strcmp(s, "LIFEPO4") == 0) { *out = Chemistry::kLiFePO4; return true; }
  return false;
}

// ---- Line parsing --------------------------------------------------------------

namespace detail {

inline bool fail(ParsedLine *out, ParseError e) {
  out->type = LineType::kInvalid;
  out->error = e;
  return false;
}

// Fields after "$DPS,<type>,": f[0] is the first one.
inline bool parseStatus(char **f, uint8_t n, ParsedLine *out) {
  long long circuit, uptime, vbat, vout, ma;
  uint16_t flags;
  int32_t soc;
  if (n != 7 || !parseInt(f[0], 1, 255, &circuit) || !parseInt(f[1], 0, 0xFFFFFFFFLL, &uptime) ||
      !parseInt(f[2], 0, 100000, &vbat) || !parseInt(f[3], 0, 100000, &vout) ||
      !parseInt(f[4], -1000000, 1000000, &ma) || !parseSoc(f[5], &soc) || !parseHex16(f[6], &flags))
    return false;
  Reading &r = out->reading;
  r.circuit = (uint8_t)circuit;
  r.vbatMv = (int32_t)vbat;
  r.voutMv = (int32_t)vout;
  r.currentMa = (int32_t)ma;
  r.socPct = soc;
  r.flags = flags;
  out->uptimeMs = (uint32_t)uptime;
  return true;
}

inline bool parseBattery(char **f, uint8_t n, ParsedLine *out) {
  long long circuit, preset, rest, cap, used, r, temp;
  int32_t soc;
  if (n != 9 || !parseInt(f[0], 1, 255, &circuit) || !parseInt(f[1], 0, 255, &preset) ||
      !copyField(out->name, sizeof(out->name), f[2]) || !parseSoc(f[3], &soc) ||
      !parseInt(f[4], 0, 100000, &rest) || !parseInt(f[5], 0, 100000, &cap) ||
      !parseInt(f[6], 0, 10000000, &used) || !parseInt(f[7], 0, 100000, &r) ||
      !parseInt(f[8], -128, 255, &temp))
    return false;
  Reading &rd = out->reading;
  rd.circuit = (uint8_t)circuit;
  rd.presetId = (int32_t)preset;
  // An unconfigured board sends "-" for the name (it has no preset).
  if (strcmp(out->name, "-") == 0) out->name[0] = '\0';
  rd.presetName = out->name;
  rd.socPct = soc;
  rd.restMv = (int32_t)rest;
  rd.capacityMah = (int32_t)cap;
  rd.usedMah = (int32_t)used;
  rd.rMohm = (int32_t)r;
  rd.boardTempC = (int32_t)temp;
  return true;
}

inline bool parseEvent(char **f, uint8_t n, ParsedLine *out) {
  long long circuit, uptime, arg;
  if (n != 4 || !parseInt(f[0], 1, 255, &circuit) || !parseInt(f[1], 0, 0xFFFFFFFFLL, &uptime) ||
      !copyField(out->name, sizeof(out->name), f[2]) || f[2][0] == '\0' ||
      !parseInt(f[3], 0, 65535, &arg))
    return false;
  out->circuit = (uint8_t)circuit;
  out->uptimeMs = (uint32_t)uptime;
  out->eventArg = (uint16_t)arg;
  uint8_t code = 0;
  out->eventCode = eventFromName(out->name, &code) ? code : 0;
  return true;
}

inline bool parsePreset(char **f, uint8_t n, ParsedLine *out) {
  long long index, count, id, cells, full, empty;
  Chemistry chem;
  if (n != 8 || !parseInt(f[0], 0, 255, &index) || !parseInt(f[1], 0, 255, &count) ||
      !parseInt(f[2], 0, 255, &id) || !chemistryFromName(f[3], &chem) ||
      !parseInt(f[4], 1, 255, &cells) || !parseInt(f[5], 0, 65535, &full) ||
      !parseInt(f[6], 0, 65535, &empty) || !copyField(out->preset.name, sizeof(out->preset.name), f[7]))
    return false;
  out->presetIndex = (uint8_t)index;
  out->presetCount = (uint8_t)count;
  out->preset.id = (uint8_t)id;
  out->preset.chemistry = chem;
  out->preset.cells = (uint8_t)cells;
  out->preset.fullMv = (uint16_t)full;
  out->preset.emptyMv = (uint16_t)empty;
  return true;
}

inline bool parseParam(char **f, uint8_t n, ParsedLine *out) {
  Param &p = out->param;
  bool pv = false, pd = false, pmin = false, pmax = false;
  if (n != 5 || f[0][0] == '\0' || !copyField(p.name, sizeof(p.name), f[0]) ||
      !parseReal(f[1], &p.value, &pv) || !parseReal(f[2], &p.def, &pd) ||
      !parseReal(f[3], &p.min, &pmin) || !parseReal(f[4], &p.max, &pmax))
    return false;
  // The line doesn't say int or real; a decimal point anywhere means real.
  p.isReal = pv || pd || pmin || pmax;
  return true;
}

inline bool parseInfo(char **f, uint8_t n, ParsedLine *out) {
  long long circuit, node;
  if (n != 5 || !parseInt(f[0], 1, 255, &circuit) || !parseInt(f[1], 0, 127, &node) ||
      !copyField(out->fwVersion, sizeof(out->fwVersion), f[2]) ||
      !copyField(out->hwVersion, sizeof(out->hwVersion), f[3]) ||
      !copyField(out->uniqueId, sizeof(out->uniqueId), f[4]))
    return false;
  out->circuit = (uint8_t)circuit;
  out->nodeId = (uint8_t)node;
  return true;
}

inline bool parseReply(char **f, uint8_t n, bool err, ParsedLine *out) {
  if (n < 1 || n > 2 || f[0][0] == '\0' || (err && n != 2)) return false;
  if (!copyField(out->cmd, sizeof(out->cmd), f[0])) return false;
  if (n == 2 && !copyField(out->detail, sizeof(out->detail), f[1])) return false;
  return true;
}

}  // namespace detail

// Parses one line (without its '\n'). Returns false with out->error set when
// it isn't a valid DPS line.
inline bool parseLine(const char *line, ParsedLine *out) {
  *out = ParsedLine();
  size_t len = line ? strlen(line) : 0;
  if (len < 8 || len > kMaxLine || strncmp(line, "$DPS,", 5) != 0)
    return detail::fail(out, ParseError::kFormat);
  const char *star = strrchr(line, '*');
  if (!star || line + len - star != 3) return detail::fail(out, ParseError::kFormat);
  int hi = hexDigit(star[1]), lo = hexDigit(star[2]);
  if (hi < 0 || lo < 0) return detail::fail(out, ParseError::kFormat);
  if (checksum(line + 1, star) != (uint8_t)((hi << 4) | lo)) return detail::fail(out, ParseError::kChecksum);

  // Split "<type>,<fields...>" (between "$DPS," and '*') in a copy.
  char body[kMaxLine + 1];
  size_t bodyLen = (size_t)(star - (line + 5));
  memcpy(body, line + 5, bodyLen);
  body[bodyLen] = '\0';
  char *parts[kMaxFields + 1];
  uint8_t count = 0;
  char *p = body;
  parts[count++] = p;
  for (; *p; p++) {
    if (*p != ',') continue;
    if (count > kMaxFields) return detail::fail(out, ParseError::kFields);
    *p = '\0';
    parts[count++] = p + 1;
  }
  const char *type = parts[0];
  char **f = parts + 1;
  uint8_t n = (uint8_t)(count - 1);

  struct Kind { const char *name; LineType type; };
  static const Kind kKinds[] = {
    {"S", LineType::kStatus}, {"B", LineType::kBattery}, {"E", LineType::kEvent},
    {"P", LineType::kPreset}, {"PARAM", LineType::kParam}, {"INFO", LineType::kInfo},
    {"OK", LineType::kOk}, {"ERR", LineType::kErr},
  };
  LineType t = LineType::kInvalid;
  for (const Kind &k : kKinds)
    if (strcmp(type, k.name) == 0) t = k.type;

  bool ok = false;
  switch (t) {
  case LineType::kStatus: ok = detail::parseStatus(f, n, out); break;
  case LineType::kBattery: ok = detail::parseBattery(f, n, out); break;
  case LineType::kEvent: ok = detail::parseEvent(f, n, out); break;
  case LineType::kPreset: ok = detail::parsePreset(f, n, out); break;
  case LineType::kParam: ok = detail::parseParam(f, n, out); break;
  case LineType::kInfo: ok = detail::parseInfo(f, n, out); break;
  case LineType::kOk: ok = detail::parseReply(f, n, false, out); break;
  case LineType::kErr: ok = detail::parseReply(f, n, true, out); break;
  default: return detail::fail(out, ParseError::kType);
  }
  if (!ok) {
    // Leave no half-filled reading behind.
    ParseError e = ParseError::kFields;
    *out = ParsedLine();
    return detail::fail(out, e);
  }
  out->type = t;
  return true;
}

// ---- Commands ----------------------------------------------------------------

// "SET <name> <value>\n": an integer when the value is whole, else up to six
// significant digits. Returns false if it doesn't fit or the name is unusable
// (empty, or containing a space or line break).
inline bool formatSet(char *buf, size_t size, const char *name, double value) {
  if (!name || !*name || strpbrk(name, " \r\n,")) return false;
  int n;
  if (value == (double)(long long)value && value > -1e15 && value < 1e15)
    n = snprintf(buf, size, "SET %s %lld\n", name, (long long)value);
  else
    n = snprintf(buf, size, "SET %s %.6g\n", name, value);
  return n > 0 && (size_t)n < size;
}

}  // namespace serial
}  // namespace dps
