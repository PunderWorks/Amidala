// capi_hub_types.h
// Shared types, constants, transport interface, and prefix/text helpers for
// Amidala's Capabilities API hub (capi_hub.h).
//
// Pure, heap-free, no Arduino/hardware dependencies.
#pragma once

#include <stdint.h>
#include <string.h>

#include <CapabilitiesAPI.h>

namespace capi_hub {

namespace cap = capabilities;

enum Port : uint8_t { kMainPort = 0, kMeshPort = 1, kCanPort = 2, kPortCount = 3 };

// Historical ping interval kept for tests and reference (periodic pings are disabled).
constexpr uint32_t kPingMs = 30000;
// Boards the hub can keep: registered ones plus what a roll call finds.
constexpr uint8_t kMaxBoards = 12;
// Capabilities kept per board for the page.
constexpr uint8_t kMaxCaps = 16;
// Prefix matching flags (CAPS,PREFIX,<prefix>[,<flags>]).
constexpr uint8_t kPrefixCaseInsensitive = 1 << 0;  // 'I'
constexpr uint8_t kPrefixWholeWord = 1 << 1;        // 'W'
// The registry file's longest line: id, name, firmware, date and rev.
constexpr size_t kRegistryLineSize = 96;

inline char toLowerAscii(char c) {
  return (c >= 'A' && c <= 'Z') ? static_cast<char>(c + ('a' - 'A')) : c;
}

inline bool isWordChar(char c) {
  return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_';
}

inline bool strEqualsFold(const char *a, const char *b) {
  while (*a && *b) {
    if (toLowerAscii(*a) != toLowerAscii(*b)) return false;
    ++a;
    ++b;
  }
  return *a == *b;
}

inline void copySpan(char *out, size_t size, cap::Span s) {
  if (size == 0) return;
  size_t n = s.size < size - 1 ? s.size : size - 1;
  if (n) memcpy(out, s.data, n);
  out[n] = '\0';
}

inline uint8_t parsePrefixFlags(cap::Span flags) {
  uint8_t out = 0;
  for (size_t i = 0; i < flags.size; i++) {
    if (flags.data[i] == 'I') out |= kPrefixCaseInsensitive;
    else if (flags.data[i] == 'W') out |= kPrefixWholeWord;
  }
  return out;
}

inline bool prefixStartsWith(const char *text, const char *prefix, uint8_t flags) {
  if (!text || !prefix || !prefix[0]) return false;
  bool ci = (flags & kPrefixCaseInsensitive) != 0;
  size_t i = 0;
  for (; prefix[i]; i++) {
    if (!text[i]) return false;
    char a = ci ? toLowerAscii(text[i]) : text[i];
    char b = ci ? toLowerAscii(prefix[i]) : prefix[i];
    if (a != b) return false;
  }
  if ((flags & kPrefixWholeWord) != 0 && text[i] != '\0' && isWordChar(text[i])) return false;
  return true;
}

inline const char *statusName(cap::BoardStatus s) {
  switch (s) {
  case cap::BoardStatus::kReporting: return "reporting";
  case cap::BoardStatus::kNotReporting: return "not reporting";
  case cap::BoardStatus::kDuplicate: return "duplicate";
  default: return "unknown";
  }
}

// What the hub sends with. Implemented over SERIAL and WCBClientController in
// the firmware.
class Transport {
public:
  // The main serial port can carry CAPI now (false while the Maestro owns it).
  virtual bool mainReady() = 0;
  // One line on the main serial port; the transport adds the line ending.
  virtual void writeMain(const char *line) = 0;
  virtual bool meshReady() = 0;
  virtual bool meshBroadcast(const char *line) = 0;
  virtual bool meshSend(uint8_t node, const char *line) = 0;
  // CAN, on boards that have it: Amidala's node is on the bus.
  virtual bool canReady() { return false; }
  // True while an e-stop or power stop holds motion (MotorLock): queued
  // servo moves are dropped and new ones refused, since a board on serial
  // or the mesh never hears the CAN motion permit.
  virtual bool motionStopped() { return false; }
  // One request line to the CAN client port, which calls the node(s).
  virtual bool canSend(const char *line, size_t size) { (void)line, (void)size; return false; }
  // The CAN node a board answered from, or 0.
  virtual uint8_t canNodeFor(const char *id) { (void)id; return 0; }

protected:
  ~Transport() {}
};

struct CapEntry {
  char name[cap::kMaxCapabilityNameLength + 1];
  uint8_t version;
  bool hasCount;
  uint8_t count;
};

enum class InFlight : uint8_t {
  kNone,
  kCaps,
  kServoList,
  kServoOp,
  kAxisList,
  kAxisOp,
  kLightList,
  kLightModes,
  kLightOp,
  kTelemList,
  kTelemPoll,
  kParamList,
  kParamOpts,
  kParamOp,
  kCmdList,
  kWifiApStatus,
  kWifiApSet,
  kSysOp,
};

struct WifiApInfo {
  bool known;
  bool wantStatus;
  bool wantSet;
  bool targetOn;
  bool statSeen;
  cap::WifiApState state;
  char ssid[cap::kMaxWifiApSsidLength + 1];
  char ip[cap::kMaxWifiApIpLength + 1];
  char error[24];

  void clear() {
    memset(this, 0, sizeof(*this));
    state = cap::WifiApState::kUnknown;
  }
};

// What the hub keeps beside each of the client's boards, by the same index.
struct BoardExtra {
  bool registered;
  bool wasReporting;
  bool meshKnown;  // heard on the mesh, from node meshNode
  uint8_t meshNode;
  bool wantCaps;       // send CAPS? when the board is free
  bool wantServoList;  // send SERVO,LIST? when the board is free
  bool wantAxisList;   // send AXIS,LIST? when the board is free
  bool wantLightList;  // send LIGHT,LIST? when the board is free
  bool wantTelemList;  // send TELEM,LIST? when the board is free
  bool wantTelemPoll;  // send TELEM,POLL? when the board is free
  bool wantParamList;  // send PARAM,LIST? when the board is free
  bool wantCmdList;    // send CMD,LIST? when the board is free
  bool wantSysOp;      // send SYS,<sysOpVerb> when the board is free
  cap::Verb sysOpVerb;
  bool capsRead;       // caps[] holds the answer to the latest CAPS?
  bool capsClearing;   // clear old caps/prefixes on first reply line of a CAPS? read
  InFlight inFlight;
  bool opOk;
  cap::ErrorReason opReason;
  uint8_t capCount;
  CapEntry caps[kMaxCaps];
  uint8_t prefixCount;
  char prefixes[cap::kMaxPrefixes][cap::kMaxPrefixLength + 1];
  uint8_t prefixFlags[cap::kMaxPrefixes];
  WifiApInfo wifiAp;
  char boardType[cap::kMaxBoardTypeLength + 1];
  bool dirty;             // unsaved settings on the board (HDR)
  bool hidden;            // forgotten while offline; omitted from /api/capi until seen again
  uint8_t cachedCanNode;  // CAN node restored from cache before CAN traffic learns it
  bool pingDue;
  uint32_t lastPingMs;

  bool readingCaps() const { return inFlight == InFlight::kCaps; }

  bool hasPrefix(const char *prefix, bool caseInsensitive = false) const {
    for (uint8_t p = 0; p < prefixCount; p++) {
      bool ci = caseInsensitive || (prefixFlags[p] & kPrefixCaseInsensitive) != 0;
      if (ci ? strEqualsFold(prefixes[p], prefix) : (strcmp(prefixes[p], prefix) == 0)) {
        return true;
      }
    }
    return false;
  }

  uint8_t capabilityVersion(const char *name) const {
    for (uint8_t c = 0; c < capCount; c++) {
      if (strcmp(caps[c].name, name) == 0) return caps[c].version;
    }
    return 0;
  }

  bool hasCapability(const char *name) const { return capabilityVersion(name) != 0; }
};

}  // namespace capi_hub
