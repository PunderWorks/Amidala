// capi_hub.h
// Amidala's side of the Capabilities API (CAPI, PunderWorks/CapabilitiesAPI):
// finds the daughter boards on its links with the roll call, keeps the ones
// the user registers, pings them, and reads what each one can do (#361).
//
// The library's CapiClient does the protocol. This adds what Amidala needs
// around it:
// - three ports: the main serial port (through the WCB), the WCB Client
//   mesh, and CAN (V2, #363). A board heard on the mesh is sent its requests
//   by unicast to the mesh node it answered from, so a WCB never copies them
//   onto a serial port too (docs/boards.md: one path per board). During a
//   roll call, identical HERE replies bridged across main serial and the WCB
//   mesh are deduplicated so a single board isn't flagged as a duplicate ID.
//   On CAN the library's PunderCanClientPort does the per-node calls; the
//   transport hands it the lines.
// - which boards are registered: once discovered and registered, Amidala
//   caches each board's link, capabilities, prefixes, commands, servos, axes,
//   lights, telemetry, and params locally (/capi_cache.txt) and assumes the
//   board stays present without noisy periodic WHO? pings. Roll calls and
//   re-reads run only when the user asks (or once at startup for legacy
//   uncached registry entries whose port isn't known yet).
// - each board's capabilities, read with CAPS? when it's new, reflashed or
//   the user asks.
// - the registry file (one board per line, see registryLine()) and the JSON
//   the Network page reads.
//
// Pure: no Arduino calls. The firmware gives it a Transport, feeds it lines
// and calls tick(); tests do the same with fakes.
#pragma once

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <CapabilitiesAPI.h>

#include "capi/capi_axes.h"
#include "capi/capi_commands.h"
#include "capi/capi_lights.h"
#include "capi/capi_params.h"
#include "capi/capi_servos.h"
#include "capi/capi_telem.h"
#include "core/json_text.h"

namespace capi_hub {

namespace cap = capabilities;

enum Port : uint8_t { kMainPort = 0, kMeshPort = 1, kCanPort = 2, kPortCount = 3 };

// How long between pings of each registered board.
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
  bool dirty;      // unsaved settings on the board (HDR)
  bool hidden;     // forgotten while offline; omitted from /api/capi until seen again
  bool unresponsive;  // last request/ping timed out (advisory only; does not lock out ops)
  uint8_t cachedCanNode;  // CAN node restored from cache before CAN traffic learns it
  bool pingDue;
  uint32_t lastPingMs;

  bool readingCaps() const { return inFlight == InFlight::kCaps; }
};

class Hub : private cap::ClientLink, private cap::ClientListener {
public:
  Hub(Transport &t, uint32_t nonceSeed)
      : fTransport(t), fClient(kPortCount, *this, *this, nonceSeed) {
    memset(fExtra, 0, sizeof(fExtra));
  }

  // ---- Lines in ----

  // A byte from the main serial port. Lines that aren't CAPI replies are
  // ignored here (they still go wherever they went before).
  void feedMain(char c, uint32_t nowMs) {
    if (fMainLines.feed(c)) receivePortLine(kMainPort, fMainLines.line(), fMainLines.size(), nowMs);
  }

  // A whole line from WCB Client mesh node `node`.
  void feedMesh(uint8_t node, const char *line, uint32_t nowMs) {
    if (!line || strncmp(line, "CAPI,", 5) != 0) return;
    size_t n = strlen(line);
    while (n > 0 && (line[n - 1] == '\r' || line[n - 1] == '\n')) n--;
    fMeshNode = node;
    fMeshNodeValid = true;
    receivePortLine(kMeshPort, line, n, nowMs);
    fMeshNodeValid = false;
  }

  // ---- Driving ----

  // Call every loop: ends roll call rounds, times out requests, pings
  // registered boards when they're due, and reads capabilities.
  void tick(uint32_t nowMs) {
    fClient.tick(nowMs);
    if (fTransport.motionStopped()) {
      dropServoMoves();
      dropAxisMotion();
    }
    if (fClient.rollCallRunning()) return;  // its traffic first
    for (uint8_t i = 0; i < fClient.boardCount(); i++) {
      BoardExtra &x = fExtra[i];
      const cap::KnownBoard &b = fClient.board(i);
      if (!x.registered || b.busy || b.status == cap::BoardStatus::kDuplicate) continue;
      bool usable = boardUsable(i);
      if (x.wantCaps && usable) {
        sendCaps(i, nowMs);
        continue;
      }
      if (x.wantSysOp && usable) {
        sendSysOp(i, nowMs);
        continue;
      }
      if (x.wifiAp.wantSet && usable) {
        sendWifiApSet(i, nowMs);
        continue;
      }
      if (x.wifiAp.wantStatus && usable) {
        sendWifiApStatus(i, nowMs);
        continue;
      }
      if (fAxes[i].hasPendingOp() && usable) {
        sendNextAxisOp(i, nowMs);
        continue;
      }
      if (fLights[i].hasPendingOp() && usable) {
        sendNextLightOp(i, nowMs);
        continue;
      }
      if (fParams[i].hasPendingOp() && usable) {
        sendNextParamOp(i, nowMs);
        continue;
      }
      if (fServos[i].hasPendingOp() && usable) {
        sendNextServoOp(i, nowMs);
        continue;
      }
      if (x.wantServoList && x.capsRead && usable) {
        sendServoList(i, nowMs);
        continue;
      }
      if (x.wantAxisList && x.capsRead && usable) {
        sendAxisList(i, nowMs);
        continue;
      }
      if (x.wantLightList && x.capsRead && usable) {
        sendLightList(i, nowMs);
        continue;
      }
      if (x.capsRead && fLights[i].loaded() && usable) {
        uint8_t modeZone = 0;
        if (fLights[i].nextUnloadedModesZone(modeZone)) {
          sendLightModes(i, modeZone, nowMs);
          continue;
        }
      }
      if (x.wantCmdList && x.capsRead && usable) {
        sendCmdList(i, nowMs);
        continue;
      }
      if (x.wantTelemList && x.capsRead && usable) {
        sendTelemList(i, nowMs);
        continue;
      }
      if (x.wantParamList && x.capsRead && usable) {
        sendParamList(i, nowMs);
        continue;
      }
      if (x.capsRead && fParams[i].loaded() && usable) {
        uint8_t optParam = 0;
        if (fParams[i].nextUnloadedOptsParam(optParam)) {
          sendParamOpts(i, optParam, nowMs);
          continue;
        }
      }
      if (x.wantTelemPoll && x.capsRead && fTelem[i].loaded() && usable) {
        sendTelemPoll(i, nowMs);
        continue;
      }
      if (x.pingDue) {
        if (fClient.ping(i, nowMs)) {
          x.pingDue = false;
          x.lastPingMs = nowMs;
        }
      }
    }
  }

  // Asks every board on every port to answer (the Network page's Find
  // boards). False while one is already running.
  bool startRollCall(uint32_t nowMs) {
    if (fClient.rollCallRunning()) return false;
    clearRollCallTracking();
    fClient.startRollCall(nowMs);
    return true;
  }
  bool rollCallRunning() const { return fClient.rollCallRunning(); }

  // Registers a board a roll call found. Reads its capabilities and caches
  // them locally. False if no board has that id.
  bool registerBoard(const char *id, uint32_t nowMs) {
    int i = find(id);
    if (i < 0) return false;
    BoardExtra &x = fExtra[i];
    if (!x.registered) {
      x.registered = true;
      fRegistryChanged = true;
      fCacheChanged = true;
    }
    x.hidden = false;
    x.unresponsive = false;
    x.wantCaps = true;
    x.pingDue = !fClient.board(i).portKnown;
    (void)nowMs;
    syncClashLogs();
    return true;
  }

  // Removes a board (even while offline or unresponsive) from the registry,
  // clears its local cache, and hides it from the Network page until a roll
  // call finds it again.
  bool forgetBoard(const char *id) {
    int i = find(id);
    if (i < 0 || !fExtra[i].registered) return false;
    BoardExtra &x = fExtra[i];
    x.registered = false;
    x.hidden = true;
    x.unresponsive = false;
    x.pingDue = false;
    x.capsRead = false;
    x.capCount = 0;
    x.cachedCanNode = 0;
    x.wantCaps = false;
    x.wantServoList = false;
    x.wantAxisList = false;
    x.wantLightList = false;
    x.wantTelemList = false;
    x.wantTelemPoll = false;
    x.wantParamList = false;
    x.wantCmdList = false;
    x.wantSysOp = false;
    x.prefixCount = 0;
    memset(x.prefixFlags, 0, sizeof(x.prefixFlags));
    x.wifiAp.clear();
    fServos[i].clear();
    fAxes[i].clear();
    fLights[i].clear();
    fTelem[i].clear();
    fParams[i].clear();
    fCommands[i].clear();
    fRegistryChanged = true;
    fCacheChanged = true;
    syncClashLogs();
    return true;
  }

  // Reads a registered board's capabilities again (the page's Re-read).
  bool reread(const char *id, uint32_t nowMs) {
    int i = find(id);
    if (i < 0 || !fExtra[i].registered) return false;
    fExtra[i].unresponsive = false;
    fExtra[i].wantCaps = true;
    fExtra[i].pingDue = !fClient.board(i).portKnown;  // ping first only if its port isn't known
    (void)nowMs;
    return true;
  }

  // Sends a single WHO? ping to one registered, non-duplicate board (the
  // Network page's Ping button).
  bool pingBoard(const char *id, uint32_t nowMs) {
    int i = find(id);
    if (i < 0 || !fExtra[i].registered || fClient.board(i).status == cap::BoardStatus::kDuplicate) {
      return false;
    }
    fExtra[i].pingDue = true;
    tick(nowMs);
    return true;
  }

  // ---- The registry file ----

  // One registered board from the file: "id,name,firmware,date,rev", rev
  // empty when the board doesn't track one. Pinged at the first tick.
  // False for a malformed line, which is skipped.
  bool loadRegistryLine(const char *line) {
    char f[5][cap::kMaxFirmwareLength + 1];
    if (!splitFields(line, f)) return false;
    bool hasRev = f[4][0] != '\0';
    uint16_t rev = 0;
    if (hasRev) {
      cap::Span s = cap::Span::of(f[4]);
      uint32_t v;
      if (cap::parseDecimal(s, 65535, v) != cap::NumberStatus::kOk) return false;
      rev = (uint16_t)v;
    }
    int i = fClient.remember(f[0], f[1], f[2], f[3], hasRev, rev);
    if (i < 0) return false;
    fExtra[i].registered = true;
    fExtra[i].hidden = false;
    fExtra[i].unresponsive = false;
    fExtra[i].wantCaps = true;  // cleared by cache load if cached
    fExtra[i].pingDue = !fClient.board(i).portKnown;
    return true;
  }

  // The registered boards, one line each, for the file.
  uint8_t registeredCount() const {
    uint8_t n = 0;
    for (uint8_t i = 0; i < fClient.boardCount(); i++) n += fExtra[i].registered ? 1 : 0;
    return n;
  }
  // The n-th registered board's line, without a line ending.
  bool registryLine(uint8_t n, char *out, size_t size) const {
    for (uint8_t i = 0; i < fClient.boardCount(); i++) {
      if (!fExtra[i].registered) continue;
      if (n-- != 0) continue;
      const cap::KnownBoard &b = fClient.board(i);
      char rev[8] = "";
      if (b.hasConfigRev) snprintf(rev, sizeof(rev), "%u", (unsigned)b.configRev);
      int w = snprintf(out, size, "%s,%s,%s,%s,%s", b.id, b.name, b.firmware, b.firmwareDate, rev);
      return w > 0 && (size_t)w < size;
    }
    return false;
  }
  // Something the file holds changed since the last call; the caller saves.
  bool takeRegistryChanged() {
    bool c = fRegistryChanged;
    fRegistryChanged = false;
    return c;
  }

  // ---- Local board cache (/capi_cache.txt) ----

  bool hasCachedData() const {
    for (uint8_t i = 0; i < fClient.boardCount(); i++) {
      if (fExtra[i].registered && (fClient.board(i).portKnown || fExtra[i].capsRead)) return true;
    }
    return false;
  }

  bool discoveryBusy() const {
    if (fClient.rollCallRunning()) return true;
    for (uint8_t i = 0; i < fClient.boardCount(); i++) {
      const BoardExtra &x = fExtra[i];
      if (!x.registered) continue;
      if (x.wantCaps || x.wantServoList || x.wantAxisList || x.wantLightList || x.wantTelemList ||
          x.wantParamList || x.wantCmdList) {
        return true;
      }
      switch (x.inFlight) {
      case InFlight::kCaps:
      case InFlight::kServoList:
      case InFlight::kAxisList:
      case InFlight::kLightList:
      case InFlight::kLightModes:
      case InFlight::kTelemList:
      case InFlight::kParamList:
      case InFlight::kParamOpts:
      case InFlight::kCmdList:
        return true;
      default:
        break;
      }
      if (x.capsRead) {
        uint8_t dummy = 0;
        if (fLights[i].loaded() && fLights[i].nextUnloadedModesZone(dummy)) return true;
        if (fParams[i].loaded() && fParams[i].nextUnloadedOptsParam(dummy)) return true;
      }
    }
    return false;
  }

  bool takeCacheChanged() {
    if (!fCacheChanged || discoveryBusy()) return false;
    fCacheChanged = false;
    return true;
  }

  void beginCacheLoad() {
    memset(fCacheStartedMask, 0, sizeof(fCacheStartedMask));
  }

  bool loadCacheLine(const char *line) {
    if (!line) return false;
    while (*line == ' ' || *line == '\t') line++;
    size_t len = strlen(line);
    while (len > 0 && (line[len - 1] == '\r' || line[len - 1] == '\n' ||
                       line[len - 1] == ' ' || line[len - 1] == '\t')) {
      len--;
    }
    if (len == 0 || line[0] == '#') return true;
    if (len == 3 && memcmp(line, "V,1", 3) == 0) return true;

    if (len > 5 && memcmp(line, "LINK,", 5) == 0) {
      char id[cap::kMaxBoardIdLength + 1];
      char link[8];
      char nodeStr[8];
      cap::FieldReader fr(line + 5, len - 5);
      cap::Span sId, sLink, sNode;
      if (!fr.next(sId) || !fr.next(sLink) || !fr.next(sNode)) return false;
      copySpan(id, sizeof(id), sId);
      copySpan(link, sizeof(link), sLink);
      copySpan(nodeStr, sizeof(nodeStr), sNode);
      int i = find(id);
      if (i < 0 || !fExtra[i].registered) return true;  // registry is authoritative
      Port port = kMainPort;
      if (strcmp(link, "mesh") == 0) port = kMeshPort;
      else if (strcmp(link, "can") == 0) port = kCanPort;
      else if (strcmp(link, "main") != 0) return false;
      uint32_t node = 0;
      if (cap::parseDecimal(cap::Span::of(nodeStr), 255, node) != cap::NumberStatus::kOk) return false;
      BoardExtra &x = fExtra[i];
      x.capCount = 0;
      x.prefixCount = 0;
      memset(x.prefixFlags, 0, sizeof(x.prefixFlags));
      x.boardType[0] = '\0';
      x.dirty = false;
      x.capsRead = false;
      fServos[i].clear();
      fAxes[i].clear();
      fLights[i].clear();
      fTelem[i].clear();
      fParams[i].clear();
      fCommands[i].clear();
      fCacheStartedMask[i] = 0;
      primeBoardPort((uint8_t)i, port, (uint8_t)node);
      return true;
    }

    if (len > 5 && memcmp(line, "DONE,", 5) == 0) {
      char id[cap::kMaxBoardIdLength + 1];
      cap::FieldReader fr(line + 5, len - 5);
      cap::Span sId, sMask;
      if (!fr.next(sId) || !fr.next(sMask)) return false;
      uint32_t mask = 0;
      if (cap::parseDecimal(sMask, 255, mask) != cap::NumberStatus::kOk) return false;
      copySpan(id, sizeof(id), sId);
      int i = find(id);
      if (i < 0 || !fExtra[i].registered) return true;
      BoardExtra &x = fExtra[i];
      if (mask & kCacheCapsBit) {
        x.capsRead = true;
        x.wantCaps = false;
        x.pingDue = false;
        if (capabilityVersion((uint8_t)i, "WIFIAP") >= 2) {
          x.wifiAp.wantStatus = false;  // avoid unsolicited boot traffic
        }
      }
      if (mask & kCacheCmdBit) {
        fCommands[i].finishList(true);
        x.wantCmdList = false;
      }
      if (mask & kCacheServoBit) {
        fServos[i].finishList(true);
        x.wantServoList = false;
      }
      if (mask & kCacheAxisBit) {
        fAxes[i].finishList(true);
        x.wantAxisList = false;
      }
      if (mask & kCacheLightBit) {
        fLights[i].finishCacheLoad();
        x.wantLightList = false;
      }
      if (mask & kCacheTelemBit) {
        fTelem[i].finishList(true, 0);
        x.wantTelemList = false;
      }
      if (mask & kCacheParamBit) {
        fParams[i].finishCacheLoad();
        x.wantParamList = false;
      }
      return true;
    }

    if (len > 5 && memcmp(line, "CAPI,", 5) == 0) {
      cap::Reply reply;
      if (!cap::parseReply(line, len, reply)) return false;
      char id[cap::kMaxBoardIdLength + 1];
      copySpan(id, sizeof(id), reply.board);
      int i = find(id);
      if (i < 0 || !fExtra[i].registered) return true;
      BoardExtra &x = fExtra[i];
      if (reply.capability == cap::Capability::kCaps) {
        if (reply.kind == cap::ReplyKind::kHeader) {
          copySpan(x.boardType, sizeof(x.boardType), reply.info.boardType);
          x.dirty = reply.info.dirty;
        } else if (reply.kind == cap::ReplyKind::kCapability && x.capCount < kMaxCaps) {
          CapEntry &e = x.caps[x.capCount++];
          copySpan(e.name, sizeof(e.name), reply.entry.name);
          e.version = reply.entry.version;
          e.hasCount = reply.entry.hasCount;
          e.count = reply.entry.count;
        } else if (reply.kind == cap::ReplyKind::kPrefix && x.prefixCount < cap::kMaxPrefixes &&
                   cap::isValidPrefix(reply.text)) {
          char px[cap::kMaxPrefixLength + 1];
          copySpan(px, sizeof(px), reply.text);
          uint8_t flags = parsePrefixFlags(reply.flags);
          bool ci = (flags & kPrefixCaseInsensitive) != 0;
          if (!boardHasPrefix((uint8_t)i, px, ci)) {
            uint8_t idx = x.prefixCount++;
            memcpy(x.prefixes[idx], px, sizeof(px));
            x.prefixFlags[idx] = flags;
          }
        }
        return true;
      }
      if (reply.capability == cap::Capability::kCmd) {
        if (!(fCacheStartedMask[i] & kCacheCmdBit)) {
          fCommands[i].beginList();
          fCacheStartedMask[i] |= kCacheCmdBit;
        }
        if (reply.kind == cap::ReplyKind::kRecord) fCommands[i].addRecord(reply.command);
        else if (reply.kind == cap::ReplyKind::kArg) fCommands[i].addArg(reply.arg);
        else if (reply.kind == cap::ReplyKind::kDescription && reply.hasIndex)
          fCommands[i].setDescription(reply.index, reply.text);
        return true;
      }
      if (reply.capability == cap::Capability::kServo && reply.kind == cap::ReplyKind::kRecord) {
        if (!(fCacheStartedMask[i] & kCacheServoBit)) {
          fServos[i].beginList();
          fCacheStartedMask[i] |= kCacheServoBit;
        }
        fServos[i].addRecord(reply.servo);
        return true;
      }
      if (reply.capability == cap::Capability::kAxis && reply.kind == cap::ReplyKind::kRecord) {
        if (!(fCacheStartedMask[i] & kCacheAxisBit)) {
          fAxes[i].beginList();
          fCacheStartedMask[i] |= kCacheAxisBit;
        }
        fAxes[i].addRecord(reply.axis);
        return true;
      }
      if (reply.capability == cap::Capability::kLight) {
        if (!(fCacheStartedMask[i] & kCacheLightBit)) {
          fLights[i].beginList();
          fCacheStartedMask[i] |= kCacheLightBit;
        }
        if (reply.kind == cap::ReplyKind::kRecord) fLights[i].addRecord(reply.light);
        else if (reply.kind == cap::ReplyKind::kMode) fLights[i].addCachedMode(reply.lightMode);
        return true;
      }
      if (reply.capability == cap::Capability::kTelem && reply.kind == cap::ReplyKind::kRecord) {
        if (!(fCacheStartedMask[i] & kCacheTelemBit)) {
          fTelem[i].beginList();
          fCacheStartedMask[i] |= kCacheTelemBit;
        }
        fTelem[i].addRecord(reply.telem);
        return true;
      }
      if (reply.capability == cap::Capability::kParam) {
        if (!(fCacheStartedMask[i] & kCacheParamBit)) {
          fParams[i].beginList();
          fCacheStartedMask[i] |= kCacheParamBit;
        }
        if (reply.kind == cap::ReplyKind::kRecord) fParams[i].addRecord(reply.param);
        else if (reply.kind == cap::ReplyKind::kOpt) fParams[i].addCachedOpt(reply.paramOpt);
        return true;
      }
      return false;
    }

    return false;
  }

  void finishCacheLoad() {
    for (uint8_t i = 0; i < fClient.boardCount(); i++) {
      if (fCommands[i].loading()) fCommands[i].finishList(false);
      if (fServos[i].loading()) fServos[i].finishList(false);
      if (fAxes[i].loading()) fAxes[i].finishList(false);
      if (fLights[i].loading()) fLights[i].finishList(false);
      if (fTelem[i].loading()) fTelem[i].finishList(false, 0);
      if (fParams[i].loading()) fParams[i].finishList(false);
    }
    memset(fCacheStartedMask, 0, sizeof(fCacheStartedMask));
    fCacheChanged = false;
    syncClashLogs();
  }

  template <typename Writer>
  bool writeCacheTo(Writer writeFn) const {
    static const char kHeader[] = "# Amidala CAPI board cache (/capi_cache.txt)\nV,1\n";
    if (!writeFn(kHeader, sizeof(kHeader) - 1)) return false;

    for (uint8_t i = 0; i < fClient.boardCount(); i++) {
      const BoardExtra &x = fExtra[i];
      const cap::KnownBoard &b = fClient.board(i);
      if (!x.registered || (!b.portKnown && !x.capsRead)) continue;

      const char *linkStr = !b.portKnown ? "main"
                          : b.port == kMeshPort ? "mesh"
                          : b.port == kCanPort ? "can"
                                               : "main";
      uint8_t node = (b.portKnown && b.port == kMeshPort && x.meshKnown) ? x.meshNode
                   : (b.portKnown && b.port == kCanPort) ? canNodeFor(b.id)
                                                         : 0;
      char meta[64];
      int mw = snprintf(meta, sizeof(meta), "LINK,%s,%s,%u\n", b.id, linkStr, (unsigned)node);
      if (mw <= 0 || (size_t)mw >= sizeof(meta) || !writeFn(meta, (size_t)mw)) return false;

      if (x.boardType[0] != '\0') {
        cap::Reply r = {};
        r.board = cap::Span::of(b.id);
        r.capability = cap::Capability::kCaps;
        r.kind = cap::ReplyKind::kHeader;
        r.info.protocol = cap::kProtocolVersion;
        r.info.boardType = cap::Span::of(x.boardType);
        r.info.firmware = cap::Span::of(b.firmware[0] ? b.firmware : "0");
        r.info.firmwareDate = cap::Span::of(b.firmwareDate);
        r.info.hasConfigRev = b.hasConfigRev;
        r.info.configRev = b.configRev;
        r.info.dirty = x.dirty;
        r.info.name = cap::Span::of(b.name[0] ? b.name : b.id);
        if (!writeReplyLine(r, writeFn)) return false;
      }

      for (uint8_t c = 0; c < x.capCount; c++) {
        cap::Reply r = {};
        r.board = cap::Span::of(b.id);
        r.capability = cap::Capability::kCaps;
        r.kind = cap::ReplyKind::kCapability;
        r.entry.name = cap::Span::of(x.caps[c].name);
        r.entry.version = x.caps[c].version;
        r.entry.hasCount = x.caps[c].hasCount;
        r.entry.count = x.caps[c].count;
        if (!writeReplyLine(r, writeFn)) return false;
      }

      for (uint8_t p = 0; p < x.prefixCount; p++) {
        char flags[4];
        size_t fn = 0;
        if (x.prefixFlags[p] & kPrefixCaseInsensitive) flags[fn++] = 'I';
        if (x.prefixFlags[p] & kPrefixWholeWord) flags[fn++] = 'W';
        flags[fn] = '\0';
        cap::Reply r = {};
        r.board = cap::Span::of(b.id);
        r.capability = cap::Capability::kCaps;
        r.kind = cap::ReplyKind::kPrefix;
        r.text = cap::Span::of(x.prefixes[p]);
        r.flags = cap::Span::of(flags, fn);
        if (!writeReplyLine(r, writeFn)) return false;
      }

      if (fCommands[i].loaded()) {
        for (uint8_t c = 0; c < fCommands[i].count(); c++) {
          const capi_commands::CommandItem &ci = fCommands[i].item(c);
          char flags[4];
          size_t fn = 0;
          if (ci.isAdmin) flags[fn++] = 'A';
          if (ci.isDestructive) flags[fn++] = 'D';
          if (ci.isTemplate) flags[fn++] = 'T';
          flags[fn] = '\0';
          cap::Reply r = {};
          r.board = cap::Span::of(b.id);
          r.capability = cap::Capability::kCmd;
          r.kind = cap::ReplyKind::kRecord;
          r.command.index = ci.index;
          r.command.hasDuration = ci.hasDuration;
          r.command.durationMs = ci.durationMs;
          r.command.command = cap::Span::of(ci.command);
          r.command.group = cap::Span::of(ci.group);
          r.command.flags = cap::Span::of(flags, fn);
          if (!writeReplyLine(r, writeFn)) return false;
          if (ci.description[0] != '\0') {
            cap::Reply d = {};
            d.board = cap::Span::of(b.id);
            d.capability = cap::Capability::kCmd;
            d.kind = cap::ReplyKind::kDescription;
            d.hasIndex = true;
            d.index = ci.index;
            d.text = cap::Span::of(ci.description);
            if (!writeReplyLine(d, writeFn)) return false;
          }
        }
        for (uint8_t a = 0; a < fCommands[i].argCount(); a++) {
          const capi_commands::CommandArgItem &ai = fCommands[i].argItem(a);
          if (ai.type == cap::ArgType::kUnknown) continue;
          cap::Reply r = {};
          r.board = cap::Span::of(b.id);
          r.capability = cap::Capability::kCmd;
          r.kind = cap::ReplyKind::kArg;
          r.arg.commandIndex = ai.commandIndex;
          r.arg.argIndex = ai.argIndex;
          r.arg.name = cap::Span::of(ai.name);
          r.arg.type = ai.type;
          r.arg.flags = ai.optional ? cap::Span::of("O") : cap::Span();
          r.arg.hasMin = ai.hasMin;
          r.arg.min = ai.min;
          r.arg.hasMax = ai.hasMax;
          r.arg.max = ai.max;
          r.arg.defaultValue = cap::Span::of(ai.defaultValue);
          r.arg.detail = cap::Span::of(ai.detail);
          if (!writeReplyLine(r, writeFn)) return false;
        }
      }

      if (fServos[i].loaded()) {
        for (uint8_t s = 0; s < fServos[i].count(); s++) {
          const capi_servos::ServoItem &si = fServos[i].item(s);
          char flags[4];
          size_t fn = 0;
          if (si.isManaged) flags[fn++] = 'M';
          if (si.isPanel) flags[fn++] = 'P';
          flags[fn] = '\0';
          cap::Reply r = {};
          r.board = cap::Span::of(b.id);
          r.capability = cap::Capability::kServo;
          r.kind = cap::ReplyKind::kRecord;
          r.servo.index = si.index;
          r.servo.channel = cap::Span::of(si.channel);
          r.servo.group = cap::Span::of(si.group);
          r.servo.legacyMask = 0;
          r.servo.flags = cap::Span::of(flags, fn);
          r.servo.closedUs = si.closedUs;
          r.servo.openUs = si.openUs;
          r.servo.speedMs = si.speedMs;
          r.servo.hasAccel = si.hasAccel;
          r.servo.accel = si.accel;
          r.servo.state = (si.state == cap::ServoState::kUnknown) ? cap::ServoState::kIdle : si.state;
          r.servo.label = cap::Span::of(si.label);
          if (!writeReplyLine(r, writeFn)) return false;
        }
      }

      if (fAxes[i].loaded()) {
        for (uint8_t a = 0; a < fAxes[i].count(); a++) {
          const capi_axes::AxisItem &ai = fAxes[i].item(a);
          if (ai.unit == cap::AxisUnit::kUnknown) continue;
          char flags[8];
          size_t fn = 0;
          if (ai.canHome) flags[fn++] = 'H';
          if (ai.canRel) flags[fn++] = 'R';
          if (ai.canVel) flags[fn++] = 'V';
          if (ai.wraps) flags[fn++] = 'W';
          if (ai.isManaged) flags[fn++] = 'M';
          flags[fn] = '\0';
          cap::Reply r = {};
          r.board = cap::Span::of(b.id);
          r.capability = cap::Capability::kAxis;
          r.kind = cap::ReplyKind::kRecord;
          r.axis.index = ai.index;
          r.axis.group = cap::Span::of(ai.group);
          r.axis.flags = cap::Span::of(flags, fn);
          r.axis.unit = ai.unit;
          r.axis.min = ai.min;
          r.axis.max = ai.max;
          r.axis.hasPos = ai.hasPos;
          r.axis.pos = ai.pos;
          r.axis.state = (ai.state == cap::AxisState::kUnknown) ? cap::AxisState::kIdle : ai.state;
          r.axis.label = cap::Span::of(ai.label);
          if (!writeReplyLine(r, writeFn)) return false;
        }
      }

      if (fLights[i].loaded()) {
        for (uint8_t z = 0; z < fLights[i].count(); z++) {
          const capi_lights::LightItem &zi = fLights[i].item(z);
          char flags[8];
          size_t fn = 0;
          if (zi.canPower) flags[fn++] = 'P';
          if (zi.canBright) flags[fn++] = 'B';
          if (zi.canColor) flags[fn++] = 'C';
          if (zi.canMode) flags[fn++] = 'M';
          if (zi.canRandom) flags[fn++] = 'R';
          flags[fn] = '\0';
          cap::Reply r = {};
          r.board = cap::Span::of(b.id);
          r.capability = cap::Capability::kLight;
          r.kind = cap::ReplyKind::kRecord;
          r.light.index = zi.index;
          r.light.group = cap::Span::of(zi.group);
          r.light.flags = cap::Span::of(flags, fn);
          r.light.state = (zi.state == cap::LightState::kUnknown) ? cap::LightState::kOff : zi.state;
          r.light.hasBrightness = zi.hasBrightness;
          r.light.brightness = zi.brightness;
          r.light.hasColor = zi.hasColor;
          r.light.color = zi.color;
          r.light.hasMode = zi.hasMode;
          r.light.mode = zi.mode;
          r.light.modeCount = zi.modeCount;
          r.light.label = cap::Span::of(zi.label);
          if (!writeReplyLine(r, writeFn)) return false;
        }
        for (uint8_t m = 0; m < fLights[i].modeCountTotal(); m++) {
          const capi_lights::LightModeItem &mi = fLights[i].modeItem(m);
          cap::Reply r = {};
          r.board = cap::Span::of(b.id);
          r.capability = cap::Capability::kLight;
          r.kind = cap::ReplyKind::kMode;
          r.lightMode.zoneIndex = mi.zoneIndex;
          r.lightMode.modeIndex = mi.modeIndex;
          r.lightMode.label = cap::Span::of(mi.label);
          if (!writeReplyLine(r, writeFn)) return false;
        }
      }

      if (fTelem[i].loaded()) {
        for (uint8_t t = 0; t < fTelem[i].count(); t++) {
          const capi_telem::TelemItem &ti = fTelem[i].item(t);
          if (ti.type == cap::TelemType::kUnknown) continue;
          char flags[4];
          size_t fn = 0;
          if (ti.fault) flags[fn++] = 'F';
          if (ti.warn) flags[fn++] = 'W';
          flags[fn] = '\0';
          cap::Reply r = {};
          r.board = cap::Span::of(b.id);
          r.capability = cap::Capability::kTelem;
          r.kind = cap::ReplyKind::kRecord;
          r.telem.index = ti.index;
          r.telem.group = cap::Span::of(ti.group);
          r.telem.key = cap::Span::of(ti.key);
          r.telem.type = ti.type;
          r.telem.unit = cap::Span::of(ti.unit);
          r.telem.flags = cap::Span::of(flags, fn);
          r.telem.value = cap::Span::of(ti.value);
          r.telem.label = cap::Span::of(ti.label);
          if (!writeReplyLine(r, writeFn)) return false;
        }
      }

      if (fParams[i].loaded()) {
        for (uint8_t p = 0; p < fParams[i].count(); p++) {
          const capi_params::ParamItem &pi = fParams[i].item(p);
          if (pi.type == cap::ParamType::kUnknown) continue;
          char flags[4];
          size_t fn = 0;
          if (pi.isReadonly) flags[fn++] = 'R';
          if (pi.isAdmin) flags[fn++] = 'A';
          if (pi.rebootRequired) flags[fn++] = 'B';
          flags[fn] = '\0';
          cap::Reply r = {};
          r.board = cap::Span::of(b.id);
          r.capability = cap::Capability::kParam;
          r.kind = cap::ReplyKind::kRecord;
          r.param.index = pi.index;
          r.param.group = cap::Span::of(pi.group);
          r.param.key = cap::Span::of(pi.key);
          r.param.type = pi.type;
          r.param.flags = cap::Span::of(flags, fn);
          r.param.hasMin = pi.hasMin;
          r.param.min = pi.min;
          r.param.hasMax = pi.hasMax;
          r.param.max = pi.max;
          r.param.optCount = pi.optCount;
          r.param.value = cap::Span::of(pi.value);
          r.param.label = cap::Span::of(pi.label);
          if (!writeReplyLine(r, writeFn)) return false;
        }
        for (uint8_t o = 0; o < fParams[i].optCountTotal(); o++) {
          const capi_params::ParamOptionItem &oi = fParams[i].optItem(o);
          cap::Reply r = {};
          r.board = cap::Span::of(b.id);
          r.capability = cap::Capability::kParam;
          r.kind = cap::ReplyKind::kOpt;
          r.paramOpt.paramIndex = oi.paramIndex;
          r.paramOpt.optionIndex = oi.optionIndex;
          r.paramOpt.value = cap::Span::of(oi.value);
          if (!writeReplyLine(r, writeFn)) return false;
        }
      }

      uint8_t mask = 0;
      if (x.capsRead) mask |= kCacheCapsBit;
      if (fCommands[i].loaded()) mask |= kCacheCmdBit;
      if (fServos[i].loaded()) mask |= kCacheServoBit;
      if (fAxes[i].loaded()) mask |= kCacheAxisBit;
      if (fLights[i].loaded()) mask |= kCacheLightBit;
      if (fTelem[i].loaded()) mask |= kCacheTelemBit;
      if (fParams[i].loaded()) mask |= kCacheParamBit;
      mw = snprintf(meta, sizeof(meta), "DONE,%s,%u\n", b.id, (unsigned)mask);
      if (mw <= 0 || (size_t)mw >= sizeof(meta) || !writeFn(meta, (size_t)mw)) return false;
    }
    return true;
  }

  // ---- What the page shows ----

  // {"rollcall":bool,"boards":[{...}]}
  void appendJson(String &json) const {
    json += "{\"rollcall\":";
    json += fClient.rollCallRunning() ? "true" : "false";
    json += ",\"boards\":[";
    bool first = true;
    for (uint8_t i = 0; i < fClient.boardCount(); i++) {
      const cap::KnownBoard &b = fClient.board(i);
      const BoardExtra &x = fExtra[i];
      if (!x.registered && x.hidden) continue;
      if (!first) json += ',';
      first = false;
      json += "{\"id\":";
      json_text::appendString(json, b.id);
      json += ",\"name\":";
      json_text::appendString(json, b.name);
      json += ",\"type\":";
      json_text::appendString(json, x.boardType);
      json += ",\"firmware\":";
      json_text::appendString(json, b.firmware);
      json += ",\"date\":";
      json_text::appendString(json, b.firmwareDate);
      json += ",\"status\":\"";
      json += statusName(effectiveStatus(i));
      json += "\",";
      appendLinkAndNode(json, b, x);
      json += ",\"registered\":";
      json += x.registered ? "true" : "false";
      json += ",\"unsaved\":";
      json += x.dirty ? "true" : "false";
      json += ",\"capsRead\":";
      json += x.capsRead ? "true" : "false";
      json += ",\"caps\":[";
      for (uint8_t c = 0; c < x.capCount; c++) {
        if (c) json += ',';
        json += "{\"name\":";
        json_text::appendString(json, x.caps[c].name);
        json += ",\"version\":";
        json += String((unsigned)x.caps[c].version);
        json += ",\"count\":";
        json += x.caps[c].hasCount ? String((unsigned)x.caps[c].count) : String("null");
        json += '}';
      }
      json += "],\"prefixes\":[";
      for (uint8_t p = 0; p < x.prefixCount; p++) {
        if (p) json += ',';
        json_text::appendString(json, x.prefixes[p]);
      }
      json += "],\"wifiAp\":";
      if (capabilityVersion(i, "WIFIAP") >= 2) {
        bool busy = x.wifiAp.wantSet || x.inFlight == InFlight::kWifiApSet;
        json += "{\"controllable\":true,\"known\":";
        json += x.wifiAp.known ? "true" : "false";
        json += ",\"busy\":";
        json += busy ? "true" : "false";
        json += ",\"state\":\"";
        const char *sn = cap::wifiApStateName(x.wifiAp.state);
        json += (sn && *sn) ? sn : "unknown";
        json += "\",\"ssid\":";
        json_text::appendString(json, x.wifiAp.ssid);
        json += ",\"ip\":";
        json_text::appendString(json, x.wifiAp.ip);
        json += ",\"error\":";
        json_text::appendString(json, x.wifiAp.error);
        json += '}';
      } else {
        json += "null";
      }
      json += ",\"telemFaults\":";
      json += String((unsigned)fTelem[i].faultCount());
      json += ",\"telemWarnings\":";
      json += String((unsigned)fTelem[i].warnCount());
      json += '}';
    }
    json += "],\"clashes\":[";
    bool firstClash = true;
    for (uint8_t i = 0; i < fClient.boardCount(); i++) {
      if (!hasActivePrefixes(i)) continue;
      for (uint8_t p = 0; p < fExtra[i].prefixCount; p++) {
        const char *px = fExtra[i].prefixes[p];
        bool pxCI = (fExtra[i].prefixFlags[p] & kPrefixCaseInsensitive) != 0;
        bool seen = false;
        for (uint8_t j = 0; j < i && !seen; j++)
          if (hasActivePrefixes(j) && boardHasPrefix(j, px, pxCI)) seen = true;
        if (seen || !prefixClashed(px, pxCI)) continue;
        if (!firstClash) json += ',';
        firstClash = false;
        json += "{\"prefix\":";
        json_text::appendString(json, px);
        json += ",\"boards\":[";
        bool firstBoard = true;
        for (uint8_t k = i; k < fClient.boardCount(); k++) {
          if (!hasActivePrefixes(k) || !boardHasPrefix(k, px, pxCI)) continue;
          if (!firstBoard) json += ',';
          firstBoard = false;
          json_text::appendString(json, fClient.board(k).id);
        }
        json += "]}";
      }
    }
    json += "]}";
  }

  // Log lines for the Serial Monitor ("CAPI: ..."), one per call, oldest
  // first. nullptr when there's nothing new.
  const char *takeLog() {
    if (fLogCount == 0) return nullptr;
    memcpy(fLogOut, fLog[fLogHead], sizeof(fLogOut));
    fLogHead = (fLogHead + 1) % kLogSlots;
    fLogCount--;
    return fLogOut;
  }

  const cap::CapiClient &client() const { return fClient; }
  // For the CAN client port, which passes the board's answers straight to
  // the client (receive() with kCanPort).
  cap::CapiClient &clientForCan() { return fClient; }
  const BoardExtra &extra(uint8_t i) const { return fExtra[i]; }
  const capi_servos::BoardServos &servos(uint8_t i) const { return fServos[i]; }
  const capi_axes::BoardAxes &axes(uint8_t i) const { return fAxes[i]; }
  const capi_lights::BoardLights &lights(uint8_t i) const { return fLights[i]; }
  const capi_telem::BoardTelem &telem(uint8_t i) const { return fTelem[i]; }
  const capi_params::BoardParams &params(uint8_t i) const { return fParams[i]; }
  int find(const char *id) const { return fClient.find(cap::Span::of(id)); }
  bool hasCapability(uint8_t i, const char *name) const {
    return capabilityVersion(i, name) != 0;
  }
  uint8_t capabilityVersion(uint8_t i, const char *name) const {
    for (uint8_t c = 0; c < fExtra[i].capCount; c++) {
      if (strcmp(fExtra[i].caps[c].name, name) == 0) return fExtra[i].caps[c].version;
    }
    return 0;
  }

  // ---- Wi-Fi AP (WIFIAP v2) ----

  bool requestWifiApStatus(const char *boardId, uint32_t nowMs) {
    int i = wifiApTarget(boardId);
    if (i < 0) return false;
    fExtra[i].wifiAp.wantStatus = true;
    tick(nowMs);
    return true;
  }

  bool setWifiAp(const char *boardId, bool on, uint32_t nowMs) {
    int i = wifiApTarget(boardId);
    if (i < 0) return false;
    fExtra[i].wifiAp.wantSet = true;
    fExtra[i].wifiAp.targetOn = on;
    fExtra[i].wifiAp.error[0] = '\0';
    tick(nowMs);
    return true;
  }

  // ---- System control (SYS v1) ----

  // Silent emergency-stop broadcast to every SYS-capable board on every ready
  // transport (CAPI,*,SYS,STOP), plus drops queued local CAPI servo moves.
  void broadcastSysStop() {
    cap::Request r;
    memset(&r, 0, sizeof(r));
    r.board = cap::Span::of("*");
    r.capability = cap::Capability::kSys;
    r.verb = cap::Verb::kStop;
    char buf[cap::kRequestBufferSize];
    size_t len = cap::formatRequest(r, buf, sizeof(buf));
    dropServoMoves();
    dropAxisMotion();
    if (len == 0) return;
    bool sent = false;
    if (fTransport.mainReady()) {
      fTransport.writeMain(buf);
      sent = true;
    }
    if (fTransport.meshReady()) {
      if (fTransport.meshBroadcast(buf)) sent = true;
    }
    if (fTransport.canReady()) {
      if (fTransport.canSend(buf, len)) sent = true;
    }
    if (sent) log("SYS STOP broadcast", "");
  }

  bool queueSysOp(const char *boardId, cap::Verb verb, uint32_t nowMs) {
    if (verb != cap::Verb::kStop && verb != cap::Verb::kSave && verb != cap::Verb::kReset &&
        verb != cap::Verb::kReboot) {
      return false;
    }
    if (!boardId) return false;
    int i = find(boardId);
    if (i < 0) return false;
    BoardExtra &x = fExtra[i];
    if (!x.registered || !x.capsRead || !hasCapability(i, "SYS") || !boardUsable((uint8_t)i) ||
        x.wantSysOp) {
      return false;
    }
    x.wantSysOp = true;
    x.sysOpVerb = verb;
    tick(nowMs);
    return true;
  }

  // ---- Axes (AXIS v1) ----

  bool requestAxisList(const char *boardId, uint32_t nowMs) {
    int i = axisTarget(boardId);
    if (i < 0) return false;
    fExtra[i].wantAxisList = true;
    tick(nowMs);
    return true;
  }

  uint32_t queueAxisMove(const char *boardId, uint8_t index, int32_t target,
                         bool hasSpeed, uint8_t speed, uint32_t nowMs) {
    if (fTransport.motionStopped()) return 0;
    int i = axisTarget(boardId);
    if (i < 0 || index > cap::kMaxIndex) return 0;
    if (hasSpeed && speed > 100) return 0;
    capi_axes::PendingOp op = {};
    op.verb = cap::Verb::kMove;
    op.index = index;
    op.target = target;
    op.hasSpeed = hasSpeed;
    op.speed = speed;
    return enqueueAxisOp(i, op, nowMs);
  }

  uint32_t queueAxisRel(const char *boardId, uint8_t index, int32_t delta,
                        bool hasSpeed, uint8_t speed, uint32_t nowMs) {
    if (fTransport.motionStopped()) return 0;
    int i = axisTarget(boardId);
    if (i < 0 || index > cap::kMaxIndex) return 0;
    if (hasSpeed && speed > 100) return 0;
    capi_axes::PendingOp op = {};
    op.verb = cap::Verb::kRel;
    op.index = index;
    op.target = delta;
    op.hasSpeed = hasSpeed;
    op.speed = speed;
    return enqueueAxisOp(i, op, nowMs);
  }

  uint32_t queueAxisVel(const char *boardId, uint8_t index, int8_t speed, uint32_t nowMs) {
    if (speed < -100 || speed > 100) return 0;
    if (speed != 0 && fTransport.motionStopped()) return 0;
    int i = axisTarget(boardId);
    if (i < 0 || index > cap::kMaxIndex) return 0;
    capi_axes::PendingOp op = {};
    op.verb = cap::Verb::kVel;
    op.index = index;
    op.target = speed;
    return enqueueAxisOp(i, op, nowMs);
  }

  uint32_t queueAxisHome(const char *boardId, uint8_t index, uint32_t nowMs) {
    if (fTransport.motionStopped()) return 0;
    int i = axisTarget(boardId);
    if (i < 0 || (index > cap::kMaxIndex && index != cap::kAllItems)) return 0;
    capi_axes::PendingOp op = {};
    op.verb = cap::Verb::kHome;
    op.index = index;
    return enqueueAxisOp(i, op, nowMs);
  }

  uint32_t queueAxisStop(const char *boardId, uint8_t index, uint32_t nowMs) {
    int i = axisTarget(boardId);
    if (i < 0 || (index > cap::kMaxIndex && index != cap::kAllItems)) return 0;
    capi_axes::PendingOp op = {};
    op.verb = cap::Verb::kStop;
    op.index = index;
    return enqueueAxisOp(i, op, nowMs);
  }

  // Writes a JSON array of every registered board that has the AXIS capability.
  void appendAxesBoardsJson(String &json) const {
    json += '[';
    bool first = true;
    for (uint8_t i = 0; i < fClient.boardCount(); i++) {
      const BoardExtra &x = fExtra[i];
      if (!x.registered || (!hasCapability(i, "AXIS") && fAxes[i].count() == 0)) continue;
      const cap::KnownBoard &b = fClient.board(i);
      if (!first) json += ',';
      first = false;
      json += "{\"id\":";
      json_text::appendString(json, b.id);
      json += ",\"name\":";
      json_text::appendString(json, b.name);
      json += ",\"status\":\"";
      json += statusName(effectiveStatus(i));
      json += "\",";
      appendLinkAndNode(json, b, x);
      json += ',';
      fAxes[i].appendJsonFields(json);
      json += '}';
    }
    json += ']';
  }

  // ---- Lights (LIGHT v1) ----

  bool requestLightList(const char *boardId, uint32_t nowMs) {
    int i = lightTarget(boardId);
    if (i < 0) return false;
    fExtra[i].wantLightList = true;
    tick(nowMs);
    return true;
  }

  uint32_t queueLightPower(const char *boardId, uint8_t index, bool on, uint32_t nowMs) {
    int i = lightTarget(boardId);
    if (i < 0 || (index > cap::kMaxIndex && index != cap::kAllItems)) return 0;
    capi_lights::PendingOp op = {};
    op.verb = cap::Verb::kPower;
    op.index = index;
    op.value = on ? 1 : 0;
    return enqueueLightOp(i, op, nowMs);
  }

  uint32_t queueLightBright(const char *boardId, uint8_t index, uint8_t pct, uint32_t nowMs) {
    if (pct > 100) return 0;
    int i = lightTarget(boardId);
    if (i < 0 || (index > cap::kMaxIndex && index != cap::kAllItems)) return 0;
    capi_lights::PendingOp op = {};
    op.verb = cap::Verb::kBright;
    op.index = index;
    op.value = pct;
    return enqueueLightOp(i, op, nowMs);
  }

  uint32_t queueLightColor(const char *boardId, uint8_t index, uint32_t rgb, uint32_t nowMs) {
    int i = lightTarget(boardId);
    if (i < 0 || (index > cap::kMaxIndex && index != cap::kAllItems)) return 0;
    capi_lights::PendingOp op = {};
    op.verb = cap::Verb::kColor;
    op.index = index;
    op.color = rgb & 0xFFFFFFu;
    return enqueueLightOp(i, op, nowMs);
  }

  uint32_t queueLightMode(const char *boardId, uint8_t index, uint8_t mode, bool randomMode,
                          uint32_t nowMs) {
    int i = lightTarget(boardId);
    if (i < 0 || index > cap::kMaxIndex) return 0;
    capi_lights::PendingOp op = {};
    op.verb = cap::Verb::kMode;
    op.index = index;
    op.value = mode;
    op.randomMode = randomMode;
    return enqueueLightOp(i, op, nowMs);
  }

  // Writes a JSON array of every registered board that has the LIGHT capability.
  void appendLightsBoardsJson(String &json) const {
    json += '[';
    bool first = true;
    for (uint8_t i = 0; i < fClient.boardCount(); i++) {
      const BoardExtra &x = fExtra[i];
      if (!x.registered || (!hasCapability(i, "LIGHT") && fLights[i].count() == 0)) continue;
      const cap::KnownBoard &b = fClient.board(i);
      if (!first) json += ',';
      first = false;
      json += "{\"id\":";
      json_text::appendString(json, b.id);
      json += ",\"name\":";
      json_text::appendString(json, b.name);
      json += ",\"status\":\"";
      json += statusName(effectiveStatus(i));
      json += "\",";
      appendLinkAndNode(json, b, x);
      json += ',';
      fLights[i].appendJsonFields(json);
      json += '}';
    }
    json += ']';
  }

  // ---- Telemetry (TELEM v1) ----

  bool requestTelemPoll(const char *boardId, uint32_t nowMs, bool force = false) {
    bool queued = false;
    for (uint8_t i = 0; i < fClient.boardCount(); i++) {
      if (boardId && boardId[0] && strcmp(fClient.board(i).id, boardId) != 0) continue;
      if (telemTargetIndex(i) < 0) continue;
      if (!fTelem[i].loaded()) {
        fExtra[i].wantTelemList = true;
        queued = true;
      } else if (force || fTelem[i].canPoll(nowMs)) {
        fExtra[i].wantTelemPoll = true;
        queued = true;
      }
    }
    if (queued) tick(nowMs);
    return queued;
  }

  void appendTelemBoardsJson(String &json) const {
    json += '[';
    bool first = true;
    for (uint8_t i = 0; i < fClient.boardCount(); i++) {
      const BoardExtra &x = fExtra[i];
      if (!x.registered || (!hasCapability(i, "TELEM") && fTelem[i].count() == 0)) continue;
      const cap::KnownBoard &b = fClient.board(i);
      if (!first) json += ',';
      first = false;
      json += "{\"id\":";
      json_text::appendString(json, b.id);
      json += ",\"name\":";
      json_text::appendString(json, b.name);
      json += ",\"status\":\"";
      json += statusName(effectiveStatus(i));
      json += "\",";
      appendLinkAndNode(json, b, x);
      json += ',';
      fTelem[i].appendJsonFields(json);
      json += '}';
    }
    json += ']';
  }

  // ---- Parameters (PARAM v1) ----

  bool requestParamList(const char *boardId, uint32_t nowMs) {
    int i = paramTarget(boardId);
    if (i < 0) return false;
    fExtra[i].wantParamList = true;
    tick(nowMs);
    return true;
  }

  uint32_t queueParamSet(const char *boardId, uint8_t index, const char *value, uint32_t nowMs) {
    if (!value || !cap::isValidText(cap::Span::of(value, strlen(value)), 0, cap::kMaxParamValueLength) ||
        strchr(value, '*') != nullptr) {
      return 0;
    }
    int i = paramTarget(boardId);
    if (i < 0 || index > cap::kMaxIndex) return 0;
    capi_params::PendingOp op = {};
    op.verb = cap::Verb::kSet;
    op.index = index;
    strncpy(op.value, value, sizeof(op.value) - 1);
    return enqueueParamOp(i, op, nowMs);
  }

  uint32_t queueParamSave(const char *boardId, uint32_t nowMs) {
    int i = paramTarget(boardId);
    if (i < 0) return 0;
    capi_params::PendingOp op = {};
    op.verb = cap::Verb::kSave;
    return enqueueParamOp(i, op, nowMs);
  }

  uint32_t queueParamReset(const char *boardId, uint8_t index, uint32_t nowMs) {
    int i = paramTarget(boardId);
    if (i < 0 || (index > cap::kMaxIndex && index != cap::kAllItems)) return 0;
    capi_params::PendingOp op = {};
    op.verb = cap::Verb::kReset;
    op.index = index;
    return enqueueParamOp(i, op, nowMs);
  }

  void appendParamsBoardsJson(String &json) const {
    json += '[';
    bool first = true;
    for (uint8_t i = 0; i < fClient.boardCount(); i++) {
      const BoardExtra &x = fExtra[i];
      if (!x.registered || (!hasCapability(i, "PARAM") && fParams[i].count() == 0)) continue;
      const cap::KnownBoard &b = fClient.board(i);
      if (!first) json += ',';
      first = false;
      json += "{\"id\":";
      json_text::appendString(json, b.id);
      json += ",\"name\":";
      json_text::appendString(json, b.name);
      json += ",\"status\":\"";
      json += statusName(effectiveStatus(i));
      json += "\",\"unsaved\":";
      json += x.dirty ? "true" : "false";
      json += ',';
      appendLinkAndNode(json, b, x);
      json += ',';
      fParams[i].appendJsonFields(json);
      json += '}';
    }
    json += ']';
  }

  // ---- Servos (#359) ----

  bool requestServoList(const char *boardId, uint32_t nowMs) {
    int i = servoTarget(boardId);
    if (i < 0) return false;
    fExtra[i].wantServoList = true;
    tick(nowMs);
    return true;
  }

  bool boardSupportsEasing(const char *boardId) const {
    int i = find(boardId);
    if (i < 0) return true;
    return !fServos[i].easingUnsupported();
  }

  uint32_t queueServoMove(const char *boardId, uint8_t index, bool percent, uint16_t value,
                          bool hasMs, uint16_t ms, uint32_t nowMs,
                          cap::MoveEasing easing = cap::MoveEasing::kLinear) {
    if (fTransport.motionStopped()) return 0;
    int i = servoTarget(boardId);
    if (i < 0 || index > cap::kMaxIndex) return 0;
    if (percent && value > 100) return 0;
    capi_servos::PendingOp op = {};
    op.verb = cap::Verb::kMove;
    op.hasIndex = true;
    op.index = index;
    op.hasValue = true;
    op.value = value;
    op.unit = percent ? cap::MoveUnit::kPercent : cap::MoveUnit::kMicroseconds;
    op.hasMs = hasMs;
    op.ms = ms;
    op.easing = fServos[i].easingUnsupported() ? cap::MoveEasing::kLinear : easing;
    return enqueueServoOp(i, op, nowMs);
  }

  uint32_t queueServoMaskMove(const char *boardId, uint32_t mask, bool percent, uint16_t value,
                              bool hasMs, uint16_t ms, uint32_t nowMs,
                              cap::MoveEasing easing = cap::MoveEasing::kLinear) {
    if (fTransport.motionStopped()) return 0;
    int i = servoTarget(boardId);
    if (i < 0 || mask == 0) return 0;
    if (percent && value > 100) return 0;
    cap::MoveEasing effEase = fServos[i].easingUnsupported() ? cap::MoveEasing::kLinear : easing;
    if (fServos[i].movesUnsupported()) {
      uint32_t lastSeq = 0;
      for (uint8_t bit = 0; bit < 32; bit++) {
        if ((mask & (1u << bit)) == 0) continue;
        uint32_t s = queueServoMove(boardId, bit, percent, value, hasMs, ms, nowMs, effEase);
        if (s != 0) lastSeq = s;
      }
      return lastSeq;
    }
    capi_servos::PendingOp op = {};
    op.verb = cap::Verb::kMoves;
    op.mask = mask;
    op.hasValue = true;
    op.value = value;
    op.unit = percent ? cap::MoveUnit::kPercent : cap::MoveUnit::kMicroseconds;
    op.hasMs = hasMs;
    op.ms = ms;
    op.easing = effEase;
    return enqueueServoOp(i, op, nowMs);
  }

  uint32_t queueServoSet(const char *boardId, uint8_t index, cap::ServoField field,
                         bool hasValue, uint16_t value, const char *text, uint32_t nowMs) {
    int i = servoTarget(boardId);
    if (i < 0 || index > cap::kMaxIndex) return 0;
    capi_servos::PendingOp op = {};
    op.verb = cap::Verb::kSet;
    op.hasIndex = true;
    op.index = index;
    op.field = field;
    if (field == cap::ServoField::kLabel || field == cap::ServoField::kGroup) {
      if (!text) return 0;
      cap::Span s = cap::Span::of(text);
      bool ok = field == cap::ServoField::kLabel ? cap::isValidLabel(s) : cap::isValidGroup(s);
      if (!ok) return 0;
      copySpan(op.text, sizeof(op.text), s);
    } else if (field == cap::ServoField::kAccel) {
      if (hasValue && value > 255) return 0;
      op.hasValue = hasValue;
      op.value = value;
    } else {
      if (!hasValue) return 0;
      op.hasValue = true;
      op.value = value;
    }
    return enqueueServoOp(i, op, nowMs);
  }

  uint32_t queueServoSave(const char *boardId, uint32_t nowMs) {
    int i = servoTarget(boardId);
    if (i < 0) return 0;
    capi_servos::PendingOp op = {};
    op.verb = cap::Verb::kSave;
    return enqueueServoOp(i, op, nowMs);
  }

  uint32_t queueServoReset(const char *boardId, uint8_t index, uint32_t nowMs) {
    int i = servoTarget(boardId);
    if (i < 0 || (index > cap::kMaxIndex && index != cap::kAllItems)) return 0;
    capi_servos::PendingOp op = {};
    op.verb = cap::Verb::kReset;
    op.hasIndex = true;
    op.index = index;
    return enqueueServoOp(i, op, nowMs);
  }

  uint32_t queueServoHome(const char *boardId, uint32_t nowMs) {
    int i = servoTarget(boardId);
    if (i < 0) return 0;
    capi_servos::PendingOp op = {};
    op.verb = cap::Verb::kHome;
    return enqueueServoOp(i, op, nowMs);
  }

  uint32_t queueServoRelax(const char *boardId, uint8_t index, uint32_t nowMs) {
    int i = servoTarget(boardId);
    if (i < 0 || (index > cap::kMaxIndex && index != cap::kAllItems)) return 0;
    capi_servos::PendingOp op = {};
    op.verb = cap::Verb::kRelax;
    op.hasIndex = true;
    op.index = index;
    return enqueueServoOp(i, op, nowMs);
  }

  // Writes a JSON array of every registered board that has the SERVO capability.
  void appendServosBoardsJson(String &json, const servo_store::ServoStore *store = nullptr) const {
    json += '[';
    bool first = true;
    for (uint8_t i = 0; i < fClient.boardCount(); i++) {
      const BoardExtra &x = fExtra[i];
      if (!x.registered || (!hasCapability(i, "SERVO") && fServos[i].count() == 0)) continue;
      const cap::KnownBoard &b = fClient.board(i);
      if (!first) json += ',';
      first = false;
      json += "{\"id\":";
      json_text::appendString(json, b.id);
      json += ",\"name\":";
      json_text::appendString(json, b.name);
      json += ",\"status\":\"";
      json += statusName(effectiveStatus(i));
      json += "\",";
      appendLinkAndNode(json, b, x);
      json += ",\"unsaved\":";
      json += x.dirty ? "true" : "false";
      json += ',';
      fServos[i].appendJsonFields(json, b.id, store);
      json += '}';
    }
    json += ']';
  }

  const capi_commands::BoardCommands &commands(uint8_t i) const { return fCommands[i]; }

  bool requestCmdList(const char *boardId, uint32_t nowMs) {
    if (!boardId) return false;
    int i = find(boardId);
    if (i < 0) return false;
    const BoardExtra &x = fExtra[i];
    if (!x.registered || !x.capsRead || !hasCapability(i, "CMD") || !boardUsable((uint8_t)i)) {
      return false;
    }
    fExtra[i].wantCmdList = true;
    tick(nowMs);
    return true;
  }

  // Writes a JSON array of every registered board that has the CMD capability.
  void appendCommandsBoardsJson(String &json) const {
    json += '[';
    bool first = true;
    for (uint8_t i = 0; i < fClient.boardCount(); i++) {
      const BoardExtra &x = fExtra[i];
      if (!x.registered || (!hasCapability(i, "CMD") && fCommands[i].count() == 0)) continue;
      const cap::KnownBoard &b = fClient.board(i);
      if (!first) json += ',';
      first = false;
      json += "{\"id\":";
      json_text::appendString(json, b.id);
      json += ",\"name\":";
      json_text::appendString(json, b.name);
      json += ",\"status\":\"";
      json += statusName(effectiveStatus(i));
      json += "\",";
      appendLinkAndNode(json, b, x);
      json += ',';
      fCommands[i].appendJsonFields(json);
      json += '}';
    }
    json += ']';
  }
  bool prefixClashed(const char *prefix, bool caseInsensitive = false) const {
    uint8_t n = 0;
    for (uint8_t i = 0; i < fClient.boardCount(); i++) {
      if (hasActivePrefixes(i) && boardHasPrefix(i, prefix, caseInsensitive)) {
        if (++n >= 2) return true;
      }
    }
    return false;
  }
  uint8_t canNodeFor(const char *id) const {
    uint8_t live = fTransport.canNodeFor(id);
    if (live != 0) return live;
    int i = find(id);
    return i >= 0 ? fExtra[i].cachedCanNode : 0;
  }
  bool mainReady() const { return fTransport.mainReady(); }
  bool meshReady() const { return fTransport.meshReady(); }
  bool canReady() const { return fTransport.canReady(); }

  static const char *statusName(cap::BoardStatus s) {
    switch (s) {
    case cap::BoardStatus::kReporting: return "reporting";
    case cap::BoardStatus::kNotReporting: return "not reporting";
    case cap::BoardStatus::kDuplicate: return "duplicate";
    default: return "unknown";
    }
  }

private:
  // ---- ClientLink ----
  void send(uint8_t port, const char *line, size_t size) override {
    if (fSuppressSend) {
      const char *comma = nullptr;
      for (size_t k = size; k > 0; k--) {
        if (line[k - 1] == ',') {
          comma = line + (k - 1);
          break;
        }
      }
      if (comma) {
        const char *nonce = comma + 1;
        size_t len = (size_t)((line + size) - nonce);
        if (len >= 3 && nonce[len - 3] == '*') len -= 3;
        if (len > 0 && len <= cap::kMaxNonceLength) {
          memcpy(fPrimedNonce, nonce, len);
          fPrimedNonce[len] = '\0';
        }
      }
      return;
    }
    trackRollCallWho(line, size);
    char buf[cap::kRequestBufferSize];
    if (size >= sizeof(buf)) return;
    memcpy(buf, line, size);
    buf[size] = '\0';
    if (port == kMainPort) {
      if (fTransport.mainReady()) fTransport.writeMain(buf);
      return;
    }
    if (port == kCanPort) {
      if (fTransport.canReady()) fTransport.canSend(buf, size);
      return;
    }
    if (!fTransport.meshReady()) return;
    // A request for a board heard on the mesh goes to its node only.
    int i = targetIndex(buf);
    if (i >= 0 && fExtra[i].meshKnown)
      fTransport.meshSend(fExtra[i].meshNode, buf);
    else
      fTransport.meshBroadcast(buf);
  }

  // ---- ClientListener ----
  void boardSeen(uint8_t board, cap::BoardChange change) override {
    BoardExtra &x = fExtra[board];
    const cap::KnownBoard &b = fClient.board(board);
    bool wasReporting = x.wasReporting;
    bool wasUnresponsive = x.unresponsive;
    uint8_t prevMeshNode = x.meshNode;
    bool prevMeshKnown = x.meshKnown;
    x.wasReporting = (b.status == cap::BoardStatus::kReporting);
    x.hidden = false;
    x.unresponsive = false;
    if (b.port == kMeshPort && fMeshNodeValid) {
      x.meshKnown = true;
      x.meshNode = fMeshNode;
    } else if (b.port == kMainPort) {
      x.meshKnown = false;
    }
    if (fRestoringCache) return;
    if (b.port == kCanPort) {
      uint8_t cn = fTransport.canNodeFor(b.id);
      if (cn != 0) x.cachedCanNode = cn;
    }
    if (change == cap::BoardChange::kNew || change == cap::BoardChange::kReflashed) {
      x.capsRead = false;
      x.wifiAp.clear();
      fServos[board].resetCompatFlags();
      if (x.registered) x.wantCaps = true;
    } else if (x.registered && x.capsRead && b.status == cap::BoardStatus::kReporting &&
               (!wasReporting || wasUnresponsive) && capabilityVersion(board, "WIFIAP") >= 2) {
      x.wifiAp.wantStatus = true;
    }
    if (change == cap::BoardChange::kSettings && x.registered) {
      if (hasCapability(board, "SERVO")) x.wantServoList = true;
      if (hasCapability(board, "AXIS")) x.wantAxisList = true;
      if (hasCapability(board, "LIGHT")) x.wantLightList = true;
      if (hasCapability(board, "PARAM")) x.wantParamList = true;
      if (hasCapability(board, "CMD")) x.wantCmdList = true;
    }
    if (change == cap::BoardChange::kReflashed) log("%s was reflashed (%s)", b.id, b.firmware);
    // The registry keeps the firmware and config_rev it last saw, so a
    // reflash is noticed across Amidala's own restarts too.
    if (x.registered && change != cap::BoardChange::kNone) fRegistryChanged = true;
    if (x.registered && (change != cap::BoardChange::kNone || prevMeshKnown != x.meshKnown ||
                         prevMeshNode != x.meshNode)) {
      fCacheChanged = true;
    }
  }

  void duplicateId(uint8_t board) override {
    fExtra[board].wasReporting = false;
    fExtra[board].hidden = false;
    log("two boards answer as %s: nothing is sent to it until one is changed", fClient.board(board).id);
  }

  void notReporting(uint8_t board) override {
    BoardExtra &x = fExtra[board];
    x.wasReporting = false;
    x.unresponsive = true;
    if (x.inFlight == InFlight::kServoList) {
      fServos[board].finishList(false);
    } else if (x.inFlight == InFlight::kServoOp) {
      fServos[board].finishOp(false, cap::ErrorReason::kUnknown, true, x.dirty, x.wantServoList);
    } else if (x.inFlight == InFlight::kAxisList) {
      fAxes[board].finishList(false);
    } else if (x.inFlight == InFlight::kAxisOp) {
      fAxes[board].finishOp(false, cap::ErrorReason::kUnknown, true);
    } else if (x.inFlight == InFlight::kLightList) {
      fLights[board].finishList(false);
    } else if (x.inFlight == InFlight::kLightModes) {
      fLights[board].finishModes(false);
    } else if (x.inFlight == InFlight::kLightOp) {
      fLights[board].finishOp(false, cap::ErrorReason::kUnknown, true);
    } else if (x.inFlight == InFlight::kTelemList) {
      fTelem[board].finishList(false, 0);
    } else if (x.inFlight == InFlight::kTelemPoll) {
      fTelem[board].finishPoll(false, 0);
    } else if (x.inFlight == InFlight::kParamList) {
      fParams[board].finishList(false);
    } else if (x.inFlight == InFlight::kParamOpts) {
      fParams[board].finishOpts(false);
    } else if (x.inFlight == InFlight::kParamOp) {
      bool dummyDirty = x.dirty;
      fParams[board].finishOp(false, cap::ErrorReason::kUnknown, true, dummyDirty);
    } else if (x.inFlight == InFlight::kCmdList) {
      fCommands[board].finishList(false);
    } else if (x.inFlight == InFlight::kWifiApSet) {
      snprintf(x.wifiAp.error, sizeof(x.wifiAp.error), "%s", "no answer");
    } else if (x.inFlight == InFlight::kSysOp) {
      log("%s: system command got no answer", fClient.board(board).id);
    }
    x.inFlight = InFlight::kNone;
    if (x.registered) log("%s isn't answering", fClient.board(board).id);
  }

  void replyLine(uint8_t board, const cap::Reply &reply) override {
    BoardExtra &x = fExtra[board];
    x.unresponsive = false;
    if (x.inFlight == InFlight::kCaps) {
      if (reply.kind == cap::ReplyKind::kHeader || reply.kind == cap::ReplyKind::kCapability ||
          reply.kind == cap::ReplyKind::kPrefix) {
        if (x.capsClearing) {
          x.capCount = 0;
          x.prefixCount = 0;
          memset(x.prefixFlags, 0, sizeof(x.prefixFlags));
          x.capsClearing = false;
        }
      }
      if (reply.kind == cap::ReplyKind::kHeader) {
        copySpan(x.boardType, sizeof(x.boardType), reply.info.boardType);
        x.dirty = reply.info.dirty;
      } else if (reply.kind == cap::ReplyKind::kCapability && x.capCount < kMaxCaps) {
        CapEntry &e = x.caps[x.capCount++];
        copySpan(e.name, sizeof(e.name), reply.entry.name);
        e.version = reply.entry.version;
        e.hasCount = reply.entry.hasCount;
        e.count = reply.entry.count;
      } else if (reply.kind == cap::ReplyKind::kPrefix && x.prefixCount < cap::kMaxPrefixes &&
                 cap::isValidPrefix(reply.text)) {
        char px[cap::kMaxPrefixLength + 1];
        copySpan(px, sizeof(px), reply.text);
        uint8_t flags = parsePrefixFlags(reply.flags);
        bool ci = (flags & kPrefixCaseInsensitive) != 0;
        if (!boardHasPrefix(board, px, ci)) {
          uint8_t idx = x.prefixCount++;
          memcpy(x.prefixes[idx], px, sizeof(px));
          x.prefixFlags[idx] = flags;
        }
      }
    } else if (x.inFlight == InFlight::kServoList) {
      if (reply.capability == cap::Capability::kServo && reply.kind == cap::ReplyKind::kRecord) {
        fServos[board].addRecord(reply.servo);
      }
    } else if (x.inFlight == InFlight::kServoOp) {
      if (reply.kind == cap::ReplyKind::kOk) {
        x.opOk = true;
      } else if (reply.kind == cap::ReplyKind::kError) {
        x.opOk = false;
        x.opReason = reply.reason;
      }
    } else if (x.inFlight == InFlight::kAxisList) {
      if (reply.capability == cap::Capability::kAxis && reply.kind == cap::ReplyKind::kRecord) {
        fAxes[board].addRecord(reply.axis);
      }
    } else if (x.inFlight == InFlight::kAxisOp) {
      if (reply.kind == cap::ReplyKind::kOk) {
        x.opOk = true;
      } else if (reply.kind == cap::ReplyKind::kError) {
        x.opOk = false;
        x.opReason = reply.reason;
      }
    } else if (x.inFlight == InFlight::kLightList) {
      if (reply.capability == cap::Capability::kLight && reply.kind == cap::ReplyKind::kRecord) {
        fLights[board].addRecord(reply.light);
      }
    } else if (x.inFlight == InFlight::kLightModes) {
      if (reply.capability == cap::Capability::kLight && reply.kind == cap::ReplyKind::kMode) {
        fLights[board].addMode(reply.lightMode);
      }
    } else if (x.inFlight == InFlight::kLightOp) {
      if (reply.kind == cap::ReplyKind::kOk) {
        x.opOk = true;
      } else if (reply.kind == cap::ReplyKind::kError) {
        x.opOk = false;
        x.opReason = reply.reason;
      }
    } else if (x.inFlight == InFlight::kTelemList) {
      if (reply.capability == cap::Capability::kTelem && reply.kind == cap::ReplyKind::kRecord) {
        fTelem[board].addRecord(reply.telem);
      }
    } else if (x.inFlight == InFlight::kTelemPoll) {
      if (reply.capability == cap::Capability::kTelem && reply.kind == cap::ReplyKind::kVal) {
        fTelem[board].applyVal(reply.telemVal);
      }
    } else if (x.inFlight == InFlight::kParamList) {
      if (reply.capability == cap::Capability::kParam && reply.kind == cap::ReplyKind::kRecord) {
        fParams[board].addRecord(reply.param);
      }
    } else if (x.inFlight == InFlight::kParamOpts) {
      if (reply.capability == cap::Capability::kParam && reply.kind == cap::ReplyKind::kOpt) {
        fParams[board].addOpt(reply.paramOpt);
      }
    } else if (x.inFlight == InFlight::kParamOp) {
      if (reply.kind == cap::ReplyKind::kOk) {
        x.opOk = true;
      } else if (reply.kind == cap::ReplyKind::kError) {
        x.opOk = false;
        x.opReason = reply.reason;
      }
    } else if (x.inFlight == InFlight::kCmdList) {
      if (reply.capability == cap::Capability::kCmd && reply.kind == cap::ReplyKind::kRecord) {
        fCommands[board].addRecord(reply.command);
      } else if (reply.capability == cap::Capability::kCmd && reply.kind == cap::ReplyKind::kArg) {
        fCommands[board].addArg(reply.arg);
      } else if (reply.capability == cap::Capability::kCmd && reply.kind == cap::ReplyKind::kDescription &&
                 reply.hasIndex) {
        fCommands[board].setDescription(reply.index, reply.text);
      }
    } else if (x.inFlight == InFlight::kWifiApStatus) {
      if (reply.capability == cap::Capability::kWifiAp && reply.kind == cap::ReplyKind::kStat) {
        x.wifiAp.state = reply.wifiAp.state;
        copySpan(x.wifiAp.ssid, sizeof(x.wifiAp.ssid), reply.wifiAp.ssid);
        copySpan(x.wifiAp.ip, sizeof(x.wifiAp.ip), reply.wifiAp.ip);
        x.wifiAp.statSeen = true;
      }
    } else if (x.inFlight == InFlight::kWifiApSet || x.inFlight == InFlight::kSysOp) {
      if (reply.kind == cap::ReplyKind::kOk) {
        x.opOk = true;
      } else if (reply.kind == cap::ReplyKind::kError) {
        x.opOk = false;
        x.opReason = reply.reason;
      }
    }
  }

  void requestDone(uint8_t board, cap::RequestOutcome outcome) override {
    BoardExtra &x = fExtra[board];
    InFlight done = x.inFlight;
    x.inFlight = InFlight::kNone;
    bool ok = outcome == cap::RequestOutcome::kComplete;
    if (ok) x.unresponsive = false;
    if (done == InFlight::kCaps) {
      if (ok && x.capsClearing) {
        x.capCount = 0;
        x.prefixCount = 0;
        memset(x.prefixFlags, 0, sizeof(x.prefixFlags));
      }
      x.capsClearing = false;
      if (ok) x.capsRead = true;
      if (ok && x.registered) {
        if (hasCapability(board, "SERVO")) x.wantServoList = true;
        else fServos[board].clear();
        if (hasCapability(board, "AXIS")) x.wantAxisList = true;
        else fAxes[board].clear();
        if (hasCapability(board, "LIGHT")) x.wantLightList = true;
        else fLights[board].clear();
        if (hasCapability(board, "TELEM")) x.wantTelemList = true;
        else fTelem[board].clear();
        if (hasCapability(board, "PARAM")) x.wantParamList = true;
        else fParams[board].clear();
        if (hasCapability(board, "CMD")) x.wantCmdList = true;
        else fCommands[board].clear();
        if (capabilityVersion(board, "WIFIAP") >= 2) x.wifiAp.wantStatus = true;
        else x.wifiAp.clear();
        fCacheChanged = true;
      }
      syncClashLogs();
      // A board whose firmware or config_rev the HDR changed is saved with
      // the new values.
      if (x.registered) fRegistryChanged = true;
    } else if (done == InFlight::kServoList) {
      fServos[board].finishList(ok);
      if (ok && x.registered) fCacheChanged = true;
    } else if (done == InFlight::kServoOp) {
      bool opSuccess = ok && x.opOk;
      fServos[board].finishOp(opSuccess, x.opReason, !ok, x.dirty, x.wantServoList);
      if (opSuccess && x.registered) {
        cap::Verb v = fServos[board].lastOp().verb;
        if (v == cap::Verb::kSet || v == cap::Verb::kSave || v == cap::Verb::kReset) {
          fCacheChanged = true;
        }
      }
    } else if (done == InFlight::kAxisList) {
      fAxes[board].finishList(ok);
      if (ok && x.registered) fCacheChanged = true;
    } else if (done == InFlight::kAxisOp) {
      fAxes[board].finishOp(ok && x.opOk, x.opReason, !ok);
    } else if (done == InFlight::kLightList) {
      fLights[board].finishList(ok);
      if (ok && x.registered) fCacheChanged = true;
    } else if (done == InFlight::kLightModes) {
      fLights[board].finishModes(ok);
      uint8_t nextZone = 0;
      if (x.registered && !fLights[board].nextUnloadedModesZone(nextZone)) {
        fCacheChanged = true;
      }
    } else if (done == InFlight::kLightOp) {
      fLights[board].finishOp(ok && x.opOk, x.opReason, !ok);
    } else if (done == InFlight::kTelemList) {
      fTelem[board].finishList(ok, x.lastPingMs);
      if (ok && x.registered) fCacheChanged = true;
    } else if (done == InFlight::kTelemPoll) {
      fTelem[board].finishPoll(ok, x.lastPingMs);
    } else if (done == InFlight::kParamList) {
      fParams[board].finishList(ok);
      if (ok && x.registered) fCacheChanged = true;
    } else if (done == InFlight::kParamOpts) {
      fParams[board].finishOpts(ok);
      uint8_t nextParam = 0;
      if (x.registered && !fParams[board].nextUnloadedOptsParam(nextParam)) {
        fCacheChanged = true;
      }
    } else if (done == InFlight::kParamOp) {
      bool opSuccess = ok && x.opOk;
      if (fParams[board].finishOp(opSuccess, x.opReason, !ok, x.dirty)) {
        x.wantParamList = true;
      }
      if (opSuccess && x.registered) fCacheChanged = true;
    } else if (done == InFlight::kCmdList) {
      fCommands[board].finishList(ok);
      if (ok && x.registered) fCacheChanged = true;
    } else if (done == InFlight::kWifiApStatus) {
      if (ok && x.wifiAp.statSeen) {
        x.wifiAp.known = true;
      }
    } else if (done == InFlight::kWifiApSet) {
      if (ok && x.opOk) {
        x.wifiAp.known = true;
        x.wifiAp.state = x.wifiAp.targetOn ? cap::WifiApState::kOn : cap::WifiApState::kOff;
        x.wifiAp.error[0] = '\0';
        x.wifiAp.wantStatus = true;  // refresh SSID and IP
      } else {
        const char *why = ok ? cap::errorReasonName(x.opReason) : "no answer";
        if (!why || !*why) why = "failed";
        snprintf(x.wifiAp.error, sizeof(x.wifiAp.error), "%s", why);
        log("%s: Wi-Fi AP change failed (%s)", fClient.board(board).id, why);
      }
    } else if (done == InFlight::kSysOp) {
      if (ok && x.opOk) {
        if (x.sysOpVerb == cap::Verb::kSave) {
          x.dirty = false;
        } else if (x.sysOpVerb == cap::Verb::kReset) {
          x.dirty = true;
          x.wantCaps = true;
        } else if (x.sysOpVerb == cap::Verb::kReboot) {
          if (capabilityVersion(board, "WIFIAP") >= 2) {
            x.wifiAp.known = false;
            x.wifiAp.wantStatus = true;
          }
          log("%s: rebooting", fClient.board(board).id);
        }
      } else {
        const char *why = ok ? cap::errorReasonName(x.opReason) : "no answer";
        if (!why || !*why) why = "failed";
        log("%s: system command failed (%s)", fClient.board(board).id, why);
      }
    }
  }

  void rollCallDone() override {
    clearRollCallTracking();
    log("roll call done: %s board(s) known", (unsigned)fClient.boardCount());
  }

  void tableFull() override { log("too many boards: one wasn't kept", ""); }

  // ---- Roll-call cross-port bridge deduplication ----
  struct RollCallHere {
    bool used;
    char id[cap::kMaxBoardIdLength + 1];
    uint8_t protocol;
    char name[cap::kMaxNameLength + 1];
    char firmware[cap::kMaxFirmwareLength + 1];
    char firmwareDate[11];
    bool hasConfigRev;
    uint16_t configRev;
    uint8_t mainCount;
    uint8_t meshCount;
    bool seenOnMeshAnyRound;
    bool forwardedInRound;
  };

  void clearRollCallTracking() {
    memset(fRollCallHere, 0, sizeof(fRollCallHere));
    fRollCallNonce[0] = '\0';
  }

  void trackRollCallWho(const char *line, size_t size) {
    static const char kWhoPrefix[] = "CAPI,*,WHO?,";
    static const size_t kWhoPrefixLen = sizeof(kWhoPrefix) - 1;
    if (size <= kWhoPrefixLen || strncmp(line, kWhoPrefix, kWhoPrefixLen) != 0) return;
    const char *nonce = line + kWhoPrefixLen;
    size_t len = size - kWhoPrefixLen;
    if (len >= 3 && nonce[len - 3] == '*') len -= 3;
    if (len == 0 || len > cap::kMaxNonceLength) return;
    if (cap::Span::of(nonce, len).equals(fRollCallNonce)) return;
    memcpy(fRollCallNonce, nonce, len);
    fRollCallNonce[len] = '\0';
    for (uint8_t i = 0; i < kMaxBoards; i++) {
      fRollCallHere[i].mainCount = 0;
      fRollCallHere[i].meshCount = 0;
      fRollCallHere[i].forwardedInRound = false;
    }
  }

  static void storeBoardInfo(RollCallHere &e, const cap::BoardInfo &info) {
    e.protocol = info.protocol;
    copySpan(e.name, sizeof(e.name), info.name);
    copySpan(e.firmware, sizeof(e.firmware), info.firmware);
    copySpan(e.firmwareDate, sizeof(e.firmwareDate), info.firmwareDate);
    e.hasConfigRev = info.hasConfigRev;
    e.configRev = info.configRev;
  }

  static bool sameBoardInfo(const RollCallHere &e, const cap::BoardInfo &info) {
    if (e.protocol != info.protocol) return false;
    if (!info.name.equals(e.name)) return false;
    if (!info.firmware.equals(e.firmware)) return false;
    if (!info.firmwareDate.equals(e.firmwareDate)) return false;
    if (e.hasConfigRev != info.hasConfigRev) return false;
    if (e.hasConfigRev && e.configRev != info.configRev) return false;
    return true;
  }

  bool shouldFilterRollCallHere(Port port, const cap::Reply &reply) {
    if (!fClient.rollCallRunning() || fRollCallNonce[0] == '\0') return false;
    if (port != kMainPort && port != kMeshPort) return false;
    if (!reply.nonce.equals(fRollCallNonce)) return false;

    int found = -1;
    int freeSlot = -1;
    for (uint8_t i = 0; i < kMaxBoards; i++) {
      if (fRollCallHere[i].used) {
        if (reply.board.equals(fRollCallHere[i].id)) {
          found = i;
          break;
        }
      } else if (freeSlot < 0) {
        freeSlot = i;
      }
    }

    if (found < 0) {
      if (freeSlot < 0) return false;
      RollCallHere &e = fRollCallHere[freeSlot];
      memset(&e, 0, sizeof(e));
      e.used = true;
      copySpan(e.id, sizeof(e.id), reply.board);
      storeBoardInfo(e, reply.info);
      if (port == kMeshPort) {
        e.meshCount = 1;
        e.seenOnMeshAnyRound = true;
      } else {
        e.mainCount = 1;
      }
      e.forwardedInRound = true;
      return false;
    }

    RollCallHere &e = fRollCallHere[found];
    if (!sameBoardInfo(e, reply.info)) {
      if (e.mainCount == 0 && e.meshCount == 0) {
        storeBoardInfo(e, reply.info);
        e.seenOnMeshAnyRound = (port == kMeshPort);
        if (port == kMeshPort) e.meshCount = 1;
        else e.mainCount = 1;
        e.forwardedInRound = true;
        return false;
      }
      return false;
    }

    if (port == kMainPort) {
      if (e.mainCount > 0) {
        if (e.mainCount < 255) e.mainCount++;
        e.forwardedInRound = true;
        return false;
      }
      e.mainCount = 1;
      if (e.meshCount == 1 && e.forwardedInRound) return true;
      if (e.meshCount == 0 && e.seenOnMeshAnyRound) return true;
      e.forwardedInRound = true;
      return false;
    }

    if (e.meshCount > 0) {
      if (e.meshCount < 255) e.meshCount++;
      e.forwardedInRound = true;
      return false;
    }
    e.meshCount = 1;
    e.seenOnMeshAnyRound = true;
    if (e.mainCount == 1 && e.forwardedInRound) return true;
    e.forwardedInRound = true;
    return false;
  }

  void receivePortLine(Port port, const char *line, size_t len, uint32_t nowMs) {
    if (fClient.rollCallRunning() && (port == kMainPort || port == kMeshPort)) {
      cap::Reply reply;
      if (cap::parseReply(line, len, reply) && reply.kind == cap::ReplyKind::kHere &&
          shouldFilterRollCallHere(port, reply)) {
        return;
      }
    }
    fClient.receive(port, line, len, nowMs);
  }

  // ---- Helpers ----
  void sendCaps(uint8_t i, uint32_t nowMs) {
    cap::Request r;
    memset(&r, 0, sizeof(r));
    r.verb = cap::Verb::kCapsQuery;
    r.capability = cap::Capability::kCaps;
    BoardExtra &x = fExtra[i];
    x.capsClearing = true;
    x.inFlight = InFlight::kCaps;
    if (fClient.send(i, r, nowMs)) {
      x.wantCaps = false;
      x.pingDue = false;
      x.lastPingMs = nowMs;  // its answer shows it's there
    } else {
      x.capsClearing = false;
      x.inFlight = InFlight::kNone;
    }
  }

  void sendServoList(uint8_t i, uint32_t nowMs) {
    cap::Request r;
    memset(&r, 0, sizeof(r));
    r.capability = cap::Capability::kServo;
    r.verb = cap::Verb::kList;
    BoardExtra &x = fExtra[i];
    x.inFlight = InFlight::kServoList;
    fServos[i].beginList();
    if (fClient.send(i, r, nowMs)) {
      x.wantServoList = false;
      x.pingDue = false;
      x.lastPingMs = nowMs;
    } else {
      x.inFlight = InFlight::kNone;
      fServos[i].finishList(false);
    }
  }

  void sendCmdList(uint8_t i, uint32_t nowMs) {
    cap::Request r;
    memset(&r, 0, sizeof(r));
    r.capability = cap::Capability::kCmd;
    r.verb = cap::Verb::kList;
    BoardExtra &x = fExtra[i];
    x.inFlight = InFlight::kCmdList;
    fCommands[i].beginList();
    if (fClient.send(i, r, nowMs)) {
      x.wantCmdList = false;
      x.pingDue = false;
      x.lastPingMs = nowMs;
    } else {
      x.inFlight = InFlight::kNone;
      fCommands[i].finishList(false);
    }
  }

  void dropAxisMotion() {
    for (uint8_t i = 0; i < fClient.boardCount(); i++) {
      uint8_t n = fAxes[i].dropMotion();
      if (n) log("%s: queued axis moves dropped (%s)", fClient.board(i).id, "motion is stopped");
    }
  }

  void sendAxisList(uint8_t i, uint32_t nowMs) {
    cap::Request r;
    memset(&r, 0, sizeof(r));
    r.capability = cap::Capability::kAxis;
    r.verb = cap::Verb::kList;
    BoardExtra &x = fExtra[i];
    x.inFlight = InFlight::kAxisList;
    fAxes[i].beginList();
    if (fClient.send(i, r, nowMs)) {
      x.wantAxisList = false;
      x.pingDue = false;
      x.lastPingMs = nowMs;
    } else {
      x.inFlight = InFlight::kNone;
      fAxes[i].finishList(false);
    }
  }

  void sendNextAxisOp(uint8_t i, uint32_t nowMs) {
    if (fTransport.motionStopped()) dropAxisMotion();
    cap::Request r;
    if (!fAxes[i].startNext(r)) return;
    BoardExtra &x = fExtra[i];
    x.inFlight = InFlight::kAxisOp;
    x.opOk = false;
    x.opReason = cap::ErrorReason::kUnknown;
    if (fClient.send(i, r, nowMs)) {
      x.pingDue = false;
      x.lastPingMs = nowMs;
    } else {
      x.inFlight = InFlight::kNone;
      fAxes[i].cancelStart();
    }
  }

  int axisTarget(const char *boardId) const {
    if (!boardId) return -1;
    int i = find(boardId);
    if (i < 0) return -1;
    const BoardExtra &x = fExtra[i];
    if (!x.registered || !x.capsRead || !hasCapability(i, "AXIS") || !boardUsable((uint8_t)i)) {
      return -1;
    }
    return i;
  }

  uint32_t enqueueAxisOp(int i, capi_axes::PendingOp &op, uint32_t nowMs) {
    uint32_t seq = fNextOpSeq++;
    if (fNextOpSeq == 0) fNextOpSeq = 1;
    op.seq = seq;
    if (!fAxes[i].enqueue(op)) return 0;
    tick(nowMs);
    return seq;
  }

  void sendLightList(uint8_t i, uint32_t nowMs) {
    cap::Request r;
    memset(&r, 0, sizeof(r));
    r.capability = cap::Capability::kLight;
    r.verb = cap::Verb::kList;
    BoardExtra &x = fExtra[i];
    x.inFlight = InFlight::kLightList;
    fLights[i].beginList();
    if (fClient.send(i, r, nowMs)) {
      x.wantLightList = false;
      x.pingDue = false;
      x.lastPingMs = nowMs;
    } else {
      x.inFlight = InFlight::kNone;
      fLights[i].finishList(false);
    }
  }

  void sendLightModes(uint8_t i, uint8_t zoneIndex, uint32_t nowMs) {
    cap::Request r;
    memset(&r, 0, sizeof(r));
    r.capability = cap::Capability::kLight;
    r.verb = cap::Verb::kModes;
    r.hasIndex = true;
    r.index = zoneIndex;
    BoardExtra &x = fExtra[i];
    x.inFlight = InFlight::kLightModes;
    fLights[i].beginModes(zoneIndex);
    if (fClient.send(i, r, nowMs)) {
      x.pingDue = false;
      x.lastPingMs = nowMs;
    } else {
      x.inFlight = InFlight::kNone;
      fLights[i].finishModes(false);
    }
  }

  void sendNextLightOp(uint8_t i, uint32_t nowMs) {
    cap::Request r;
    if (!fLights[i].startNext(r)) return;
    BoardExtra &x = fExtra[i];
    x.inFlight = InFlight::kLightOp;
    x.opOk = false;
    x.opReason = cap::ErrorReason::kUnknown;
    if (fClient.send(i, r, nowMs)) {
      x.pingDue = false;
      x.lastPingMs = nowMs;
    } else {
      x.inFlight = InFlight::kNone;
      fLights[i].cancelStart();
    }
  }

  int lightTarget(const char *boardId) const {
    if (!boardId) return -1;
    int i = find(boardId);
    if (i < 0) return -1;
    const BoardExtra &x = fExtra[i];
    if (!x.registered || !x.capsRead || !hasCapability(i, "LIGHT") || !boardUsable((uint8_t)i)) {
      return -1;
    }
    return i;
  }

  uint32_t enqueueLightOp(int i, capi_lights::PendingOp &op, uint32_t nowMs) {
    uint32_t seq = fNextOpSeq++;
    if (fNextOpSeq == 0) fNextOpSeq = 1;
    op.seq = seq;
    if (!fLights[i].enqueue(op)) return 0;
    tick(nowMs);
    return seq;
  }

  int telemTargetIndex(uint8_t i) const {
    const BoardExtra &x = fExtra[i];
    if (!x.registered || !x.capsRead || !hasCapability(i, "TELEM") || !boardUsable(i)) {
      return -1;
    }
    return (int)i;
  }

  void sendTelemList(uint8_t i, uint32_t nowMs) {
    cap::Request r;
    memset(&r, 0, sizeof(r));
    r.capability = cap::Capability::kTelem;
    r.verb = cap::Verb::kList;
    BoardExtra &x = fExtra[i];
    x.inFlight = InFlight::kTelemList;
    fTelem[i].beginList();
    if (fClient.send(i, r, nowMs)) {
      x.wantTelemList = false;
      x.pingDue = false;
      x.lastPingMs = nowMs;
    } else {
      x.inFlight = InFlight::kNone;
      fTelem[i].finishList(false, nowMs);
    }
  }

  void sendTelemPoll(uint8_t i, uint32_t nowMs) {
    cap::Request r;
    memset(&r, 0, sizeof(r));
    r.capability = cap::Capability::kTelem;
    r.verb = cap::Verb::kPoll;
    BoardExtra &x = fExtra[i];
    x.inFlight = InFlight::kTelemPoll;
    fTelem[i].beginPoll();
    if (fClient.send(i, r, nowMs)) {
      x.wantTelemPoll = false;
      x.pingDue = false;
      x.lastPingMs = nowMs;
    } else {
      x.inFlight = InFlight::kNone;
      fTelem[i].finishPoll(false, nowMs);
    }
  }

  int paramTarget(const char *boardId) const {
    if (!boardId) return -1;
    int i = find(boardId);
    if (i < 0) return -1;
    const BoardExtra &x = fExtra[i];
    if (!x.registered || !x.capsRead || !hasCapability(i, "PARAM") || !boardUsable((uint8_t)i)) {
      return -1;
    }
    return i;
  }

  void sendParamList(uint8_t i, uint32_t nowMs) {
    cap::Request r;
    memset(&r, 0, sizeof(r));
    r.capability = cap::Capability::kParam;
    r.verb = cap::Verb::kList;
    BoardExtra &x = fExtra[i];
    x.inFlight = InFlight::kParamList;
    fParams[i].beginList();
    if (fClient.send(i, r, nowMs)) {
      x.wantParamList = false;
      x.pingDue = false;
      x.lastPingMs = nowMs;
    } else {
      x.inFlight = InFlight::kNone;
      fParams[i].finishList(false);
    }
  }

  void sendParamOpts(uint8_t i, uint8_t paramIndex, uint32_t nowMs) {
    cap::Request r;
    memset(&r, 0, sizeof(r));
    r.capability = cap::Capability::kParam;
    r.verb = cap::Verb::kOpts;
    r.hasIndex = true;
    r.index = paramIndex;
    BoardExtra &x = fExtra[i];
    x.inFlight = InFlight::kParamOpts;
    fParams[i].beginOpts(paramIndex);
    if (fClient.send(i, r, nowMs)) {
      x.pingDue = false;
      x.lastPingMs = nowMs;
    } else {
      x.inFlight = InFlight::kNone;
      fParams[i].finishOpts(false);
    }
  }

  void sendNextParamOp(uint8_t i, uint32_t nowMs) {
    cap::Request r;
    if (!fParams[i].startNext(r)) return;
    BoardExtra &x = fExtra[i];
    x.inFlight = InFlight::kParamOp;
    x.opOk = false;
    x.opReason = cap::ErrorReason::kUnknown;
    if (fClient.send(i, r, nowMs)) {
      x.pingDue = false;
      x.lastPingMs = nowMs;
    } else {
      x.inFlight = InFlight::kNone;
      fParams[i].cancelStart();
    }
  }

  uint32_t enqueueParamOp(int i, capi_params::PendingOp &op, uint32_t nowMs) {
    uint32_t seq = fNextOpSeq++;
    if (fNextOpSeq == 0) fNextOpSeq = 1;
    op.seq = seq;
    if (!fParams[i].enqueue(op)) return 0;
    tick(nowMs);
    return seq;
  }

  void dropServoMoves() {
    for (uint8_t i = 0; i < fClient.boardCount(); i++) {
      uint8_t n = fServos[i].dropMoves();
      if (n) log("%s: queued servo moves dropped (%s)", fClient.board(i).id, "motion is stopped");
    }
  }

  void sendNextServoOp(uint8_t i, uint32_t nowMs) {
    if (fTransport.motionStopped()) {
      dropServoMoves();
      dropAxisMotion();
    }
    cap::Request r;
    if (!fServos[i].startNext(r)) return;
    BoardExtra &x = fExtra[i];
    x.inFlight = InFlight::kServoOp;
    x.opOk = false;
    x.opReason = cap::ErrorReason::kUnknown;
    if (fClient.send(i, r, nowMs)) {
      x.pingDue = false;
      x.lastPingMs = nowMs;
    } else {
      x.inFlight = InFlight::kNone;
      fServos[i].cancelStart();
    }
  }

  void sendWifiApStatus(uint8_t i, uint32_t nowMs) {
    cap::Request r;
    memset(&r, 0, sizeof(r));
    r.capability = cap::Capability::kWifiAp;
    r.verb = cap::Verb::kStatus;
    BoardExtra &x = fExtra[i];
    x.wifiAp.statSeen = false;
    x.inFlight = InFlight::kWifiApStatus;
    if (fClient.send(i, r, nowMs)) {
      x.wifiAp.wantStatus = false;
      x.pingDue = false;
      x.lastPingMs = nowMs;
    } else {
      x.inFlight = InFlight::kNone;
    }
  }

  void sendWifiApSet(uint8_t i, uint32_t nowMs) {
    cap::Request r;
    memset(&r, 0, sizeof(r));
    BoardExtra &x = fExtra[i];
    r.capability = cap::Capability::kWifiAp;
    r.verb = x.wifiAp.targetOn ? cap::Verb::kOn : cap::Verb::kOff;
    x.inFlight = InFlight::kWifiApSet;
    x.opOk = false;
    x.opReason = cap::ErrorReason::kUnknown;
    if (fClient.send(i, r, nowMs)) {
      x.wifiAp.wantSet = false;
      x.pingDue = false;
      x.lastPingMs = nowMs;
    } else {
      x.inFlight = InFlight::kNone;
    }
  }

  void sendSysOp(uint8_t i, uint32_t nowMs) {
    cap::Request r;
    memset(&r, 0, sizeof(r));
    BoardExtra &x = fExtra[i];
    r.capability = cap::Capability::kSys;
    r.verb = x.sysOpVerb;
    x.inFlight = InFlight::kSysOp;
    x.opOk = false;
    x.opReason = cap::ErrorReason::kUnknown;
    if (fClient.send(i, r, nowMs)) {
      x.wantSysOp = false;
      x.pingDue = false;
      x.lastPingMs = nowMs;
    } else {
      x.inFlight = InFlight::kNone;
    }
  }

  int wifiApTarget(const char *boardId) const {
    if (!boardId) return -1;
    int i = find(boardId);
    if (i < 0) return -1;
    const BoardExtra &x = fExtra[i];
    if (!x.registered || !x.capsRead || capabilityVersion(i, "WIFIAP") < 2 ||
        !boardUsable((uint8_t)i)) {
      return -1;
    }
    return i;
  }

  int servoTarget(const char *boardId) const {
    if (!boardId) return -1;
    int i = find(boardId);
    if (i < 0) return -1;
    const BoardExtra &x = fExtra[i];
    if (!x.registered || !x.capsRead || !hasCapability(i, "SERVO") || !boardUsable((uint8_t)i)) {
      return -1;
    }
    return i;
  }

  bool boardUsable(uint8_t i) const {
    const cap::KnownBoard &b = fClient.board(i);
    return fExtra[i].registered && b.portKnown && b.status != cap::BoardStatus::kDuplicate;
  }

  cap::BoardStatus effectiveStatus(uint8_t i) const {
    const cap::KnownBoard &b = fClient.board(i);
    if (b.status == cap::BoardStatus::kDuplicate) return cap::BoardStatus::kDuplicate;
    if (fExtra[i].unresponsive) return cap::BoardStatus::kNotReporting;
    if (b.portKnown) return cap::BoardStatus::kReporting;
    return b.status;
  }

  template <typename Writer>
  static bool writeReplyLine(const cap::Reply &reply, Writer &writeFn) {
    char buf[cap::kReplyBufferSize + 2];
    size_t len = cap::formatReply(reply, buf, sizeof(buf) - 1);
    if (len == 0) return false;
    buf[len++] = '\n';
    return writeFn(buf, len);
  }

  void primeBoardPort(uint8_t i, Port port, uint8_t node) {
    fPrimedNonce[0] = '\0';
    fSuppressSend = true;
    bool pinged = fClient.ping(i, 0);
    fSuppressSend = false;
    if (!pinged || fPrimedNonce[0] == '\0') return;
    const cap::KnownBoard &b = fClient.board(i);
    cap::Reply r = {};
    r.board = cap::Span::of(b.id);
    r.capability = cap::Capability::kCaps;
    r.kind = cap::ReplyKind::kHere;
    r.nonce = cap::Span::of(fPrimedNonce);
    r.info.protocol = cap::kProtocolVersion;
    r.info.name = cap::Span::of(b.name[0] ? b.name : b.id);
    r.info.firmware = cap::Span::of(b.firmware[0] ? b.firmware : "0");
    r.info.firmwareDate = cap::Span::of(b.firmwareDate);
    r.info.hasConfigRev = b.hasConfigRev;
    r.info.configRev = b.configRev;
    char buf[cap::kReplyBufferSize];
    size_t len = cap::formatReply(r, buf, sizeof(buf));
    if (len == 0) return;
    fRestoringCache = true;
    if (port == kMeshPort) {
      fMeshNode = node;
      fMeshNodeValid = true;
    } else if (port == kCanPort) {
      fExtra[i].cachedCanNode = node;
    }
    fClient.receive(port, buf, len, 0);
    fMeshNodeValid = false;
    fRestoringCache = false;
  }

  uint32_t enqueueServoOp(int i, capi_servos::PendingOp &op, uint32_t nowMs) {
    uint32_t seq = fNextOpSeq++;
    if (fNextOpSeq == 0) fNextOpSeq = 1;
    op.seq = seq;
    if (!fServos[i].enqueue(op)) return 0;
    tick(nowMs);
    return seq;
  }

  void appendLinkAndNode(String &json, const cap::KnownBoard &b, const BoardExtra &x) const {
    json += "\"link\":\"";
    json += !b.portKnown ? "" : b.port == kMeshPort ? "mesh" : b.port == kCanPort ? "can" : "main";
    json += "\",\"node\":";
    uint8_t canNode = (b.portKnown && b.port == kCanPort) ? canNodeFor(b.id) : 0;
    if (b.portKnown && b.port == kMeshPort && x.meshKnown)
      json += String((unsigned)x.meshNode);
    else if (canNode)
      json += String((unsigned)canNode);
    else
      json += "null";
  }

  // The board a request line is for: its second field.
  int targetIndex(const char *line) const {
    const char *p = strchr(line, ',');
    if (!p) return -1;
    p++;
    const char *e = strchr(p, ',');
    if (!e) return -1;
    return fClient.find(cap::Span::of(p, (size_t)(e - p)));
  }

  static void copySpan(char *out, size_t size, cap::Span s) {
    size_t n = s.size < size - 1 ? s.size : size - 1;
    memcpy(out, s.data, n);
    out[n] = '\0';
  }

  // Splits a registry line into its five fields. Fields can't hold commas
  // (the protocol's rule for all of them).
  static bool splitFields(const char *line, char (&f)[5][cap::kMaxFirmwareLength + 1]) {
    if (!line) return false;
    uint8_t n = 0;
    size_t len = 0;
    const char *p = line;
    for (;; p++) {
      char c = *p;
      bool end = c == '\0' || c == '\r' || c == '\n';
      if (c == ',' || end) {
        f[n][len] = '\0';
        n++;
        len = 0;
        if (end) break;
        if (n == 5) return false;  // a sixth field
        continue;
      }
      if (len >= cap::kMaxFirmwareLength) return false;
      f[n][len++] = c;
    }
    return n == 5 && f[0][0] != '\0';
  }

  // Log lines wait here until the firmware prints them.
  static constexpr uint8_t kLogSlots = 12;
  static constexpr uint8_t kMaxLoggedClashes = 16;

  bool hasActivePrefixes(uint8_t i) const {
    return fExtra[i].registered && fExtra[i].capsRead && !fExtra[i].readingCaps();
  }
  bool boardHasPrefix(uint8_t i, const char *prefix, bool caseInsensitive = false) const {
    for (uint8_t p = 0; p < fExtra[i].prefixCount; p++) {
      bool ci = caseInsensitive || (fExtra[i].prefixFlags[p] & kPrefixCaseInsensitive) != 0;
      if (ci ? strEqualsFold(fExtra[i].prefixes[p], prefix)
             : (strcmp(fExtra[i].prefixes[p], prefix) == 0)) {
        return true;
      }
    }
    return false;
  }
  bool isClashLogged(const char *prefix) const {
    for (uint8_t k = 0; k < fLoggedClashCount; k++) {
      if (strcmp(fLoggedClashes[k], prefix) == 0) return true;
    }
    return false;
  }
  void syncClashLogs() {
    uint8_t kept = 0;
    for (uint8_t k = 0; k < fLoggedClashCount; k++) {
      if (prefixClashed(fLoggedClashes[k], fLoggedClashCI[k])) {
        if (kept != k) {
          memcpy(fLoggedClashes[kept], fLoggedClashes[k], sizeof(fLoggedClashes[0]));
          fLoggedClashCI[kept] = fLoggedClashCI[k];
        }
        kept++;
      }
    }
    fLoggedClashCount = kept;

    for (uint8_t i = 0; i < fClient.boardCount(); i++) {
      if (!hasActivePrefixes(i)) continue;
      for (uint8_t p = 0; p < fExtra[i].prefixCount; p++) {
        const char *px = fExtra[i].prefixes[p];
        bool pxCI = (fExtra[i].prefixFlags[p] & kPrefixCaseInsensitive) != 0;
        if (!prefixClashed(px, pxCI) || isClashLogged(px)) continue;
        char boards[64] = "";
        size_t pos = 0;
        for (uint8_t k = 0; k < fClient.boardCount(); k++) {
          if (!hasActivePrefixes(k) || !boardHasPrefix(k, px, pxCI)) continue;
          const char *id = fClient.board(k).id;
          size_t n = strlen(id);
          if (pos + n + (pos ? 2 : 0) < sizeof(boards)) {
            if (pos) {
              boards[pos++] = ',';
              boards[pos++] = ' ';
            }
            memcpy(boards + pos, id, n);
            pos += n;
            boards[pos] = '\0';
          }
        }
        log("prefix \"%s\" is declared by %s: routed to neither", px, boards);
        if (fLoggedClashCount < kMaxLoggedClashes) {
          memcpy(fLoggedClashes[fLoggedClashCount], px, sizeof(fLoggedClashes[0]));
          fLoggedClashCI[fLoggedClashCount] = pxCI;
          fLoggedClashCount++;
        }
      }
    }
  }

  void log(const char *fmt, const char *a, const char *b = "") {
    if (fLogCount == kLogSlots) return;  // the oldest ones are still unread
    snprintf(fLog[(fLogHead + fLogCount) % kLogSlots], sizeof(fLog[0]), fmt, a, b);
    fLogCount++;
  }
  void log(const char *fmt, unsigned n) {
    char num[8];
    snprintf(num, sizeof(num), "%u", n);
    log(fmt, num);
  }

  Transport &fTransport;
  cap::StaticCapiClient<kMaxBoards> fClient;
  BoardExtra fExtra[kMaxBoards];
  capi_servos::BoardServos fServos[kMaxBoards];
  capi_axes::BoardAxes fAxes[kMaxBoards];
  capi_lights::BoardLights fLights[kMaxBoards];
  capi_telem::BoardTelem fTelem[kMaxBoards];
  capi_params::BoardParams fParams[kMaxBoards];
  capi_commands::BoardCommands fCommands[kMaxBoards];
  uint32_t fNextOpSeq = 1;
  cap::ReplyLineReader fMainLines;
  uint8_t fMeshNode = 0;
  bool fMeshNodeValid = false;
  RollCallHere fRollCallHere[kMaxBoards] = {};
  char fRollCallNonce[cap::kMaxNonceLength + 1] = "";
  static constexpr uint8_t kCacheCapsBit = 1 << 0;
  static constexpr uint8_t kCacheCmdBit = 1 << 1;
  static constexpr uint8_t kCacheServoBit = 1 << 2;
  static constexpr uint8_t kCacheAxisBit = 1 << 3;
  static constexpr uint8_t kCacheLightBit = 1 << 4;
  static constexpr uint8_t kCacheTelemBit = 1 << 5;
  static constexpr uint8_t kCacheParamBit = 1 << 6;
  bool fSuppressSend = false;
  bool fRestoringCache = false;
  char fPrimedNonce[cap::kMaxNonceLength + 1] = "";
  uint8_t fCacheStartedMask[kMaxBoards] = {};
  bool fRegistryChanged = false;
  bool fCacheChanged = false;
  char fLoggedClashes[kMaxLoggedClashes][cap::kMaxPrefixLength + 1] = {};
  bool fLoggedClashCI[kMaxLoggedClashes] = {};
  uint8_t fLoggedClashCount = 0;
  char fLog[kLogSlots][128] = {};
  uint8_t fLogHead = 0;
  uint8_t fLogCount = 0;
  char fLogOut[128] = "";
};

}  // namespace capi_hub
