// servo_store.h
// Amidala's persistent store for non-CAPI (manual / Pololu Maestro) servos
// and Amidala-side label/group overrides (#359 part 2), saved in /servos.txt.
//
// Format (one entry per line, '#' comments and blank lines ignored):
//   override=<board>|<index>|<group>|<label>
//   servo=<id>|<kind>|<board>|<dev>|<channel>|<group>|<label>|<closed>|<open>|<speed>
//   group=<name>|<member1>,<member2>,...
//     member := [~]c:<board>:<idx> | [~]a:<idx> | [~]m:<id>  ('~' = inverted %)
//
// Pure C++ (no Arduino/SD/CAN dependencies) so it compiles and is unit-tested
// natively alongside config_restore.h.
#pragma once

#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>

#include "config/config_restore.h"
#include "servos/maestro_protocol.h"

namespace servo_store {

constexpr uint8_t kMaxManualServos = 48;
constexpr uint8_t kMaxOverrides = 64;
constexpr uint8_t kMaxNamedGroups = 32;
constexpr uint8_t kMaxGroupMembers = 24;
constexpr size_t kMaxGroupNameLen = 28;
constexpr size_t kMaxBoardLen = 16;
// A bridge Maestro's board is its DroidCANBridge's label: up to 32
// characters, as PunderCAN's serial::kMaxLabel (and sequences' bridge steps).
constexpr size_t kMaxBridgeLabelLen = 32;
constexpr size_t kMaxChannelLen = 16;
constexpr size_t kMaxLabelLen = 24;
constexpr size_t kMaxGroupLen = 28;
constexpr size_t kMaxLineLen = 384;
constexpr uint16_t kMaxPulseUs = 4095;
constexpr const char *kAmidalaBoardId = "AMIDALA";

enum class ManualKind : uint8_t {
  kMaestro = 0,
  kWcbMaestro = 1,
  kOther = 2,
  kBridgeMaestro = 3,  // a Maestro behind a DroidCANBridge, found by its label (V2+)
};

// Kinds driven with Maestro packets: a channel number, an optional device.
inline bool isMaestroKind(ManualKind k) {
  return k == ManualKind::kMaestro || k == ManualKind::kWcbMaestro || k == ManualKind::kBridgeMaestro;
}

// The longest board a kind takes.
inline size_t maxBoardLen(ManualKind k) {
  return k == ManualKind::kBridgeMaestro ? kMaxBridgeLabelLen : kMaxBoardLen;
}

inline const char *kindName(ManualKind k) {
  switch (k) {
    case ManualKind::kMaestro: return "maestro";
    case ManualKind::kWcbMaestro: return "wcb_maestro";
    case ManualKind::kOther: return "other";
    case ManualKind::kBridgeMaestro: return "bridge_maestro";
  }
  return "other";
}

inline bool kindFromName(const char *s, ManualKind &out) {
  if (!s) return false;
  if (strcmp(s, "maestro") == 0) { out = ManualKind::kMaestro; return true; }
  if (strcmp(s, "wcb_maestro") == 0) { out = ManualKind::kWcbMaestro; return true; }
  if (strcmp(s, "other") == 0) { out = ManualKind::kOther; return true; }
  if (strcmp(s, "bridge_maestro") == 0) { out = ManualKind::kBridgeMaestro; return true; }
  return false;
}

struct ManualServo {
  uint16_t id;
  ManualKind kind;
  char board[kMaxBridgeLabelLen + 1];  // kMaxBoardLen, or a bridge's label (maxBoardLen())
  bool hasDevice;
  uint8_t device;
  uint8_t channelNum;
  char channel[kMaxChannelLen + 1];
  char group[kMaxGroupLen + 1];
  char label[kMaxLabelLen + 1];
  uint16_t closedUs;
  uint16_t openUs;
  uint16_t speedMs;
};

struct LabelOverride {
  char board[kMaxBoardLen + 1];
  uint8_t index;
  char group[kMaxGroupLen + 1];
  char label[kMaxLabelLen + 1];
};

enum class MemberKind : uint8_t {
  kCapi = 0,
  kAmidala = 1,
  kManual = 2,
};

inline const char *memberKindName(MemberKind k) {
  switch (k) {
    case MemberKind::kCapi: return "capi";
    case MemberKind::kAmidala: return "amidala";
    case MemberKind::kManual: return "manual";
  }
  return "capi";
}

struct GroupMember {
  MemberKind kind = MemberKind::kCapi;
  bool invert = false;
  uint16_t id = 0;
  char board[kMaxBoardLen + 1] = {};
};

struct NamedGroup {
  char name[kMaxGroupNameLen + 1] = {};
  uint8_t memberCount = 0;
  GroupMember members[kMaxGroupMembers] = {};
};

inline bool isValidGroupName(const char *s) {
  if (!s || s[0] == '\0') return false;
  size_t n = 0;
  for (; s[n] != '\0'; n++) {
    unsigned char c = (unsigned char)s[n];
    if (c < 0x20 || c > 0x7E || c == '|' || c == ',' || c == '"' || c == '\\') return false;
    if (n >= kMaxGroupNameLen) return false;
  }
  return n > 0;
}

inline bool sameMemberTarget(const GroupMember &a, const GroupMember &b) {
  if (a.kind != b.kind || a.id != b.id) return false;
  if (a.kind == MemberKind::kCapi) return strcmp(a.board, b.board) == 0;
  return true;
}

// Printable ASCII, no pipe delimiter, and fits within maxLen.
inline bool isSafeText(const char *s, size_t maxLen) {
  if (!s) return false;
  size_t n = 0;
  for (; s[n] != '\0'; n++) {
    unsigned char c = (unsigned char)s[n];
    if (c < 0x20 || c > 0x7E || c == '|') return false;
    if (n >= maxLen) return false;
  }
  return true;
}

inline uint16_t pctToUs(uint16_t closedUs, uint16_t openUs, uint8_t pct) {
  if (pct > 100) pct = 100;
  if (closedUs <= openUs) {
    uint32_t span = (uint32_t)(openUs - closedUs);
    return (uint16_t)(closedUs + (span * pct + 50u) / 100u);
  }
  uint32_t span = (uint32_t)(closedUs - openUs);
  return (uint16_t)(closedUs - (span * pct + 50u) / 100u);
}

inline uint16_t pctToMaestroTarget(uint16_t closedUs, uint16_t openUs, uint8_t pct) {
  uint32_t q = (uint32_t)pctToUs(closedUs, openUs, pct) * 4u;
  return q > maestro::kMax14Bit ? maestro::kMax14Bit : (uint16_t)q;
}

// Converts travel time (ms for full closed<->open stroke) into Pololu Maestro
// speed units of (0.25 us) / (10 ms). Returns 0 (unlimited) when speedMs == 0
// or endpoints match.
inline uint16_t speedMsToMaestro(uint16_t closedUs, uint16_t openUs, uint16_t speedMs) {
  if (speedMs == 0 || closedUs == openUs) return 0;
  uint32_t span = closedUs < openUs ? (uint32_t)(openUs - closedUs) : (uint32_t)(closedUs - openUs);
  uint32_t spd = (span * 40u + (uint32_t)(speedMs / 2u)) / (uint32_t)speedMs;
  if (spd < 1u) spd = 1u;
  if (spd > maestro::kMax14Bit) spd = maestro::kMax14Bit;
  return (uint16_t)spd;
}

inline bool formatWcbMaestroSpeed(uint8_t maestroNum, uint8_t channel, uint16_t maestroSpeed,
                                  char *out, size_t cap) {
  if (!out || cap == 0 || maestroNum < 1 || maestroNum > 9 ||
      channel > maestro::kMaxChannel || maestroSpeed > maestro::kMax14Bit) {
    return false;
  }
  int n = snprintf(out, cap, ";M%u,setSpeed,%u,%u",
                   (unsigned)maestroNum, (unsigned)channel, (unsigned)maestroSpeed);
  return n > 0 && (size_t)n < cap;
}

inline bool formatWcbMaestroTarget(uint8_t maestroNum, uint8_t channel, uint16_t targetQuarterUs,
                                   char *out, size_t cap) {
  if (!out || cap == 0 || maestroNum < 1 || maestroNum > 9 ||
      channel > maestro::kMaxChannel || targetQuarterUs > maestro::kMax14Bit) {
    return false;
  }
  int n = snprintf(out, cap, ";M%u,setTarget,%u,%u",
                   (unsigned)maestroNum, (unsigned)channel, (unsigned)targetQuarterUs);
  return n > 0 && (size_t)n < cap;
}

namespace detail {

inline bool parseUintRange(const char *s, uint32_t minVal, uint32_t maxVal, uint32_t &out) {
  if (!s || s[0] == '\0') return false;
  uint32_t v = 0;
  for (size_t i = 0; s[i] != '\0'; i++) {
    if (s[i] < '0' || s[i] > '9' || i >= 10) return false;
    uint32_t d = (uint32_t)(s[i] - '0');
    if (v > (maxVal - d) / 10u) return false;
    v = v * 10u + d;
  }
  if (v < minVal || v > maxVal) return false;
  out = v;
  return true;
}

inline bool splitPipes(const char *s, char *buf, size_t bufCap,
                       const char **fields, size_t expectedCount) {
  if (!s) return false;
  size_t len = strlen(s);
  if (len >= bufCap) return false;
  memcpy(buf, s, len + 1);
  size_t n = 0;
  char *p = buf;
  while (true) {
    if (n >= expectedCount) return false;
    fields[n++] = p;
    char *bar = strchr(p, '|');
    if (!bar) break;
    *bar = '\0';
    p = bar + 1;
  }
  return n == expectedCount;
}

inline void copyStr(char *dst, size_t cap, const char *src) {
  if (!dst || cap == 0 || dst == src) return;
  if (!src) { dst[0] = '\0'; return; }
  size_t len = strlen(src);
  if (len >= cap) len = cap - 1;
  memmove(dst, src, len);
  dst[len] = '\0';
}

}  // namespace detail

class ServoStore {
public:
  ServoStore() { clear(); }

  void clear() {
    fManualCount = 0;
    fOverrideCount = 0;
    fGroupCount = 0;
    fNextId = 1;
    memset(fManuals, 0, sizeof(fManuals));
    memset(fOverrides, 0, sizeof(fOverrides));
    memset(fGroups, 0, sizeof(fGroups));
  }

  bool empty() const { return fManualCount == 0 && fOverrideCount == 0 && fGroupCount == 0; }

  static bool validateOverride(const LabelOverride &o) {
    if (o.board[0] == '\0' || !isSafeText(o.board, kMaxBoardLen)) return false;
    if (o.index > 254) return false;
    if (!isSafeText(o.group, kMaxGroupLen) || !isSafeText(o.label, kMaxLabelLen)) return false;
    if (o.group[0] == '\0' && o.label[0] == '\0') return false;
    return true;
  }

  static bool validateManual(ManualServo &m) {
    if (!isMaestroKind(m.kind) && m.kind != ManualKind::kOther) return false;
    if (m.board[0] == '\0') {
      if (m.kind == ManualKind::kMaestro) detail::copyStr(m.board, sizeof(m.board), "Maestro");
      else if (m.kind == ManualKind::kWcbMaestro) detail::copyStr(m.board, sizeof(m.board), "WCB Maestro");
      else return false;  // other, and a bridge Maestro: it's the bridge's label
    }
    if (!isSafeText(m.board, maxBoardLen(m.kind))) return false;
    if (m.kind == ManualKind::kMaestro || m.kind == ManualKind::kBridgeMaestro) {
      if (m.hasDevice && m.device > maestro::kMaxDevice) return false;
      if (m.channelNum > maestro::kMaxChannel) return false;
      snprintf(m.channel, sizeof(m.channel), "CH%u", (unsigned)m.channelNum);
    } else if (m.kind == ManualKind::kWcbMaestro) {
      if (!m.hasDevice || m.device < 1 || m.device > 9) return false;
      if (m.channelNum > maestro::kMaxChannel) return false;
      snprintf(m.channel, sizeof(m.channel), "CH%u", (unsigned)m.channelNum);
    } else {
      m.hasDevice = false;
      m.device = 0;
      m.channelNum = 0;
      if (m.channel[0] == '\0' || !isSafeText(m.channel, kMaxChannelLen)) return false;
    }
    if (!isSafeText(m.group, kMaxGroupLen)) return false;
    if (m.label[0] == '\0' || !isSafeText(m.label, kMaxLabelLen)) return false;
    if (m.closedUs > kMaxPulseUs || m.openUs > kMaxPulseUs) return false;
    return true;
  }

  static bool parseOverrideLine(const char *line, LabelOverride &out) {
    if (!line || strncmp(line, "override=", 9) != 0) return false;
    char buf[kMaxLineLen + 1];
    const char *f[4];
    if (!detail::splitPipes(line + 9, buf, sizeof(buf), f, 4)) return false;
    uint32_t idx = 0;
    if (!detail::parseUintRange(f[1], 0, 254, idx)) return false;
    memset(&out, 0, sizeof(out));
    detail::copyStr(out.board, sizeof(out.board), f[0]);
    out.index = (uint8_t)idx;
    detail::copyStr(out.group, sizeof(out.group), f[2]);
    detail::copyStr(out.label, sizeof(out.label), f[3]);
    if (strlen(f[0]) > kMaxBoardLen || strlen(f[2]) > kMaxGroupLen ||
        strlen(f[3]) > kMaxLabelLen) {
      return false;
    }
    return validateOverride(out);
  }

  static bool parseManualLine(const char *line, ManualServo &out) {
    if (!line || strncmp(line, "servo=", 6) != 0) return false;
    char buf[kMaxLineLen + 1];
    const char *f[10];
    if (!detail::splitPipes(line + 6, buf, sizeof(buf), f, 10)) return false;
    uint32_t id = 0, closed = 0, open = 0, speed = 0;
    ManualKind kind;
    if (!detail::parseUintRange(f[0], 1, 65535, id)) return false;
    if (!kindFromName(f[1], kind)) return false;
    if (strlen(f[2]) == 0 || strlen(f[2]) > maxBoardLen(kind)) return false;
    if (strlen(f[5]) > kMaxGroupLen || strlen(f[6]) > kMaxLabelLen) return false;
    if (!detail::parseUintRange(f[7], 0, kMaxPulseUs, closed)) return false;
    if (!detail::parseUintRange(f[8], 0, kMaxPulseUs, open)) return false;
    if (!detail::parseUintRange(f[9], 0, 65535, speed)) return false;

    memset(&out, 0, sizeof(out));
    out.id = (uint16_t)id;
    out.kind = kind;
    detail::copyStr(out.board, sizeof(out.board), f[2]);
    if (isMaestroKind(kind)) {
      uint32_t dev = 0, ch = 0;
      if (f[3][0] != '\0') {
        uint32_t minD = (kind == ManualKind::kWcbMaestro) ? 1 : 0;
        uint32_t maxD = (kind == ManualKind::kWcbMaestro) ? 9 : maestro::kMaxDevice;
        if (!detail::parseUintRange(f[3], minD, maxD, dev)) return false;
        out.hasDevice = true;
        out.device = (uint8_t)dev;
      } else if (kind == ManualKind::kWcbMaestro) {
        return false;
      }
      if (!detail::parseUintRange(f[4], 0, maestro::kMaxChannel, ch)) return false;
      out.channelNum = (uint8_t)ch;
    } else {
      if (f[3][0] != '\0') return false;
      if (strlen(f[4]) == 0 || strlen(f[4]) > kMaxChannelLen) return false;
      detail::copyStr(out.channel, sizeof(out.channel), f[4]);
    }
    detail::copyStr(out.group, sizeof(out.group), f[5]);
    detail::copyStr(out.label, sizeof(out.label), f[6]);
    out.closedUs = (uint16_t)closed;
    out.openUs = (uint16_t)open;
    out.speedMs = (uint16_t)speed;
    return validateManual(out);
  }

  static bool parseMemberToken(const char *tok, GroupMember &out) {
    if (!tok || tok[0] == '\0') return false;
    memset(&out, 0, sizeof(out));
    const char *p = tok;
    if (*p == '~') {
      out.invert = true;
      p++;
    }
    if (p[0] == 'c' && p[1] == ':') {
      const char *bStart = p + 2;
      const char *colon = strchr(bStart, ':');
      if (!colon || colon == bStart) return false;
      size_t bLen = (size_t)(colon - bStart);
      if (bLen > kMaxBoardLen) return false;
      memcpy(out.board, bStart, bLen);
      out.board[bLen] = '\0';
      if (!isSafeText(out.board, kMaxBoardLen)) return false;
      uint32_t idx = 0;
      if (!detail::parseUintRange(colon + 1, 0, 254, idx)) return false;
      out.kind = MemberKind::kCapi;
      out.id = (uint16_t)idx;
      return true;
    }
    if (p[0] == 'a' && p[1] == ':') {
      uint32_t idx = 0;
      if (!detail::parseUintRange(p + 2, 0, 254, idx)) return false;
      out.kind = MemberKind::kAmidala;
      out.id = (uint16_t)idx;
      return true;
    }
    if (p[0] == 'm' && p[1] == ':') {
      uint32_t id = 0;
      if (!detail::parseUintRange(p + 2, 1, 65535, id)) return false;
      out.kind = MemberKind::kManual;
      out.id = (uint16_t)id;
      return true;
    }
    return false;
  }

  static bool parseMemberList(const char *csv, GroupMember *out, uint8_t maxMembers, uint8_t &outCount) {
    outCount = 0;
    if (!csv || csv[0] == '\0' || !out || maxMembers == 0) return false;
    size_t len = strlen(csv);
    if (len > kMaxLineLen) return false;
    char buf[kMaxLineLen + 1];
    memcpy(buf, csv, len + 1);
    char *p = buf;
    while (true) {
      char *comma = strchr(p, ',');
      if (comma) *comma = '\0';
      if (*p == '\0' || outCount >= maxMembers) return false;
      GroupMember m;
      if (!parseMemberToken(p, m)) return false;
      for (uint8_t i = 0; i < outCount; i++) {
        if (sameMemberTarget(out[i], m)) return false;
      }
      out[outCount++] = m;
      if (!comma) break;
      p = comma + 1;
    }
    return outCount > 0;
  }

  static bool formatMember(const GroupMember &m, char *buf, size_t cap) {
    if (!buf || cap == 0) return false;
    int n = -1;
    const char *inv = m.invert ? "~" : "";
    switch (m.kind) {
      case MemberKind::kCapi:
        n = snprintf(buf, cap, "%sc:%s:%u", inv, m.board, (unsigned)m.id);
        break;
      case MemberKind::kAmidala:
        n = snprintf(buf, cap, "%sa:%u", inv, (unsigned)m.id);
        break;
      case MemberKind::kManual:
        n = snprintf(buf, cap, "%sm:%u", inv, (unsigned)m.id);
        break;
    }
    return n > 0 && (size_t)n < cap;
  }

  static bool validateGroup(const NamedGroup &g) {
    if (!isValidGroupName(g.name)) return false;
    if (g.memberCount == 0 || g.memberCount > kMaxGroupMembers) return false;
    for (uint8_t i = 0; i < g.memberCount; i++) {
      const GroupMember &m = g.members[i];
      if (m.kind == MemberKind::kCapi) {
        if (m.board[0] == '\0' || !isSafeText(m.board, kMaxBoardLen) ||
            strchr(m.board, ':') != nullptr || strchr(m.board, ',') != nullptr ||
            m.id > 254) {
          return false;
        }
      } else if (m.kind == MemberKind::kAmidala) {
        if (m.id > 254) return false;
      } else if (m.kind == MemberKind::kManual) {
        if (m.id == 0) return false;
      } else {
        return false;
      }
      for (uint8_t j = 0; j < i; j++) {
        if (sameMemberTarget(g.members[j], m)) return false;
      }
    }
    return true;
  }

  static bool parseGroupLine(const char *line, NamedGroup &out) {
    if (!line || strncmp(line, "group=", 6) != 0) return false;
    char buf[kMaxLineLen + 1];
    const char *f[2];
    if (!detail::splitPipes(line + 6, buf, sizeof(buf), f, 2)) return false;
    if (!isValidGroupName(f[0])) return false;
    memset(&out, 0, sizeof(out));
    detail::copyStr(out.name, sizeof(out.name), f[0]);
    if (!parseMemberList(f[1], out.members, kMaxGroupMembers, out.memberCount)) return false;
    return validateGroup(out);
  }

  static bool checkLine(const char *line) {
    LabelOverride ov;
    if (parseOverrideLine(line, ov)) return true;
    ManualServo sv;
    if (parseManualLine(line, sv)) return true;
    NamedGroup gr;
    return parseGroupLine(line, gr);
  }

  static void checkTextInto(const char *text, size_t len, config_restore::Report &out) {
    config_restore::checkInto(text, len, kMaxLineLen, checkLine, out);
  }

  static config_restore::Report checkText(const char *text, size_t len) {
    config_restore::Report out;
    checkTextInto(text, len, out);
    return out;
  }

  void loadText(const char *text, size_t len) {
    clear();
    if (!text || len == 0) return;
    char buf[kMaxLineLen + 1];
    size_t i = 0;
    uint16_t maxId = 0;
    while (i < len) {
      size_t start = i;
      while (i < len && text[i] != '\n' && text[i] != '\r') i++;
      size_t n = i - start;
      if (i < len && text[i] == '\r') {
        i++;
        if (i < len && text[i] == '\n') i++;
      } else if (i < len) {
        i++;
      }
      size_t s = start;
      while (s < start + n && (text[s] == ' ' || text[s] == '\t')) s++;
      if (s == start + n || text[s] == '#') continue;
      if (n > kMaxLineLen) continue;
      memcpy(buf, text + start, n);
      buf[n] = '\0';

      LabelOverride ov;
      if (parseOverrideLine(buf, ov)) {
        setOverride(ov.board, ov.index, ov.group, ov.label);
        continue;
      }
      ManualServo sv;
      if (parseManualLine(buf, sv)) {
        insertOrReplaceManual(sv);
        if (sv.id > maxId) maxId = sv.id;
        continue;
      }
      NamedGroup gr;
      if (parseGroupLine(buf, gr)) {
        upsertGroup(gr);
      }
    }
    fNextId = (uint16_t)(maxId + 1);
    if (fNextId == 0) fNextId = 1;
  }

  String serialize() const {
    String out;
    out.reserve(128 + (size_t)fOverrideCount * 64 + (size_t)fManualCount * 96 + (size_t)fGroupCount * 96);
    out += "# Amidala servos (/servos.txt)\n";
    for (uint8_t i = 0; i < fOverrideCount; i++) {
      const LabelOverride &o = fOverrides[i];
      out += "override=";
      out += o.board;
      out += '|';
      out += String((unsigned)o.index);
      out += '|';
      out += o.group;
      out += '|';
      out += o.label;
      out += '\n';
    }
    for (uint8_t i = 0; i < fManualCount; i++) {
      const ManualServo &m = fManuals[i];
      out += "servo=";
      out += String((unsigned)m.id);
      out += '|';
      out += kindName(m.kind);
      out += '|';
      out += m.board;
      out += '|';
      if (m.hasDevice) out += String((unsigned)m.device);
      out += '|';
      if (isMaestroKind(m.kind)) {
        out += String((unsigned)m.channelNum);
      } else {
        out += m.channel;
      }
      out += '|';
      out += m.group;
      out += '|';
      out += m.label;
      out += '|';
      out += String((unsigned)m.closedUs);
      out += '|';
      out += String((unsigned)m.openUs);
      out += '|';
      out += String((unsigned)m.speedMs);
      out += '\n';
    }
    char mBuf[40];
    for (uint8_t i = 0; i < fGroupCount; i++) {
      const NamedGroup &g = fGroups[i];
      out += "group=";
      out += g.name;
      out += '|';
      for (uint8_t j = 0; j < g.memberCount; j++) {
        if (j > 0) out += ',';
        if (formatMember(g.members[j], mBuf, sizeof(mBuf))) out += mBuf;
      }
      out += '\n';
    }
    return out;
  }

  // ---- Label & group overrides ----

  const LabelOverride *findOverride(const char *board, uint8_t index) const {
    if (!board) return nullptr;
    for (uint8_t i = 0; i < fOverrideCount; i++) {
      if (fOverrides[i].index == index && strcmp(fOverrides[i].board, board) == 0) {
        return &fOverrides[i];
      }
    }
    return nullptr;
  }

  bool setOverride(const char *board, uint8_t index, const char *group, const char *label) {
    if (!board || board[0] == '\0' || !isSafeText(board, kMaxBoardLen) || index > 254) return false;
    const char *g = group ? group : "";
    const char *l = label ? label : "";
    if (!isSafeText(g, kMaxGroupLen) || !isSafeText(l, kMaxLabelLen)) return false;
    if (g[0] == '\0' && l[0] == '\0') {
      removeOverride(board, index);
      return true;
    }
    for (uint8_t i = 0; i < fOverrideCount; i++) {
      if (fOverrides[i].index == index && strcmp(fOverrides[i].board, board) == 0) {
        detail::copyStr(fOverrides[i].group, sizeof(fOverrides[i].group), g);
        detail::copyStr(fOverrides[i].label, sizeof(fOverrides[i].label), l);
        return true;
      }
    }
    if (fOverrideCount >= kMaxOverrides) return false;
    LabelOverride &o = fOverrides[fOverrideCount++];
    memset(&o, 0, sizeof(o));
    detail::copyStr(o.board, sizeof(o.board), board);
    o.index = index;
    detail::copyStr(o.group, sizeof(o.group), g);
    detail::copyStr(o.label, sizeof(o.label), l);
    return true;
  }

  bool setOverrideField(const char *board, uint8_t index, bool isGroup, const char *val) {
    const LabelOverride *cur = findOverride(board, index);
    char curG[kMaxGroupLen + 1] = {};
    char curL[kMaxLabelLen + 1] = {};
    if (cur) {
      detail::copyStr(curG, sizeof(curG), cur->group);
      detail::copyStr(curL, sizeof(curL), cur->label);
    }
    return setOverride(board, index, isGroup ? val : curG, isGroup ? curL : val);
  }

  bool removeOverride(const char *board, uint8_t index) {
    if (!board) return false;
    for (uint8_t i = 0; i < fOverrideCount; i++) {
      if (fOverrides[i].index == index && strcmp(fOverrides[i].board, board) == 0) {
        for (uint8_t j = i; j + 1 < fOverrideCount; j++) fOverrides[j] = fOverrides[j + 1];
        fOverrideCount--;
        memset(&fOverrides[fOverrideCount], 0, sizeof(fOverrides[fOverrideCount]));
        return true;
      }
    }
    return false;
  }

  uint8_t overrideCount() const { return fOverrideCount; }
  const LabelOverride &overrideAt(uint8_t i) const { return fOverrides[i]; }

  // ---- Manual / Maestro servos ----

  const ManualServo *findManual(uint16_t id) const {
    for (uint8_t i = 0; i < fManualCount; i++) {
      if (fManuals[i].id == id) return &fManuals[i];
    }
    return nullptr;
  }

  uint16_t addManual(ManualServo m) {
    if (fManualCount >= kMaxManualServos) return 0;
    if (!validateManual(m)) return 0;
    while (fNextId == 0 || findManual(fNextId) != nullptr) {
      fNextId++;
    }
    m.id = fNextId++;
    if (fNextId == 0) fNextId = 1;
    fManuals[fManualCount++] = m;
    return m.id;
  }

  bool updateManual(uint16_t id, ManualServo m) {
    for (uint8_t i = 0; i < fManualCount; i++) {
      if (fManuals[i].id == id) {
        if (!validateManual(m)) return false;
        m.id = id;
        fManuals[i] = m;
        return true;
      }
    }
    return false;
  }

  bool removeManual(uint16_t id) {
    for (uint8_t i = 0; i < fManualCount; i++) {
      if (fManuals[i].id == id) {
        for (uint8_t j = i; j + 1 < fManualCount; j++) fManuals[j] = fManuals[j + 1];
        fManualCount--;
        memset(&fManuals[fManualCount], 0, sizeof(fManuals[fManualCount]));
        return true;
      }
    }
    return false;
  }

  uint8_t manualCount() const { return fManualCount; }
  const ManualServo &manualAt(uint8_t i) const { return fManuals[i]; }

  // ---- Named Servo Groups ----

  const NamedGroup *findGroup(const char *name) const {
    if (!name || !name[0]) return nullptr;
    for (uint8_t i = 0; i < fGroupCount; i++) {
      if (strcasecmp(fGroups[i].name, name) == 0) return &fGroups[i];
    }
    return nullptr;
  }

  bool upsertGroup(const NamedGroup &g) {
    if (!validateGroup(g)) return false;
    for (uint8_t i = 0; i < fGroupCount; i++) {
      if (strcasecmp(fGroups[i].name, g.name) == 0) {
        fGroups[i] = g;
        return true;
      }
    }
    if (fGroupCount >= kMaxNamedGroups) return false;
    fGroups[fGroupCount++] = g;
    return true;
  }

  bool renameAndUpsertGroup(const char *oldName, const NamedGroup &g) {
    if (!validateGroup(g)) return false;
    if (!oldName || !oldName[0] || strcasecmp(oldName, g.name) == 0) {
      return upsertGroup(g);
    }
    int oldIdx = -1;
    for (uint8_t i = 0; i < fGroupCount; i++) {
      if (strcasecmp(fGroups[i].name, oldName) == 0) oldIdx = (int)i;
      else if (strcasecmp(fGroups[i].name, g.name) == 0) return false;  // target name exists
    }
    if (oldIdx < 0) return upsertGroup(g);
    fGroups[oldIdx] = g;
    return true;
  }

  bool removeGroup(const char *name) {
    if (!name || !name[0]) return false;
    for (uint8_t i = 0; i < fGroupCount; i++) {
      if (strcasecmp(fGroups[i].name, name) == 0) {
        for (uint8_t j = i; j + 1 < fGroupCount; j++) fGroups[j] = fGroups[j + 1];
        fGroupCount--;
        memset(&fGroups[fGroupCount], 0, sizeof(fGroups[fGroupCount]));
        return true;
      }
    }
    return false;
  }

  uint8_t groupCount() const { return fGroupCount; }
  const NamedGroup &groupAt(uint8_t i) const { return fGroups[i]; }

private:
  void insertOrReplaceManual(const ManualServo &m) {
    for (uint8_t i = 0; i < fManualCount; i++) {
      if (fManuals[i].id == m.id) {
        fManuals[i] = m;
        return;
      }
    }
    if (fManualCount < kMaxManualServos) fManuals[fManualCount++] = m;
  }

  ManualServo fManuals[kMaxManualServos];
  uint8_t fManualCount;
  LabelOverride fOverrides[kMaxOverrides];
  uint8_t fOverrideCount;
  NamedGroup fGroups[kMaxNamedGroups];
  uint8_t fGroupCount;
  uint16_t fNextId;
};

}  // namespace servo_store
