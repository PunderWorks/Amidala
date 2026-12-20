// capi_hub.h
// Amidala's side of the Capabilities API (CAPI, PunderWorks/CapabilitiesAPI):
// finds the daughter boards on its links with the roll call, keeps the ones
// the user registers, caches them locally (/capi_cache.txt), and dispatches
// capability queries and commands (#361, #363).
//
// Supporting modules:
// - capi_hub_types.h       shared enums, constants, Transport, BoardExtra
// - capi_rollcall_dedup.h  cross-port WCB mesh+serial HERE deduplication
// - capi_cache.h           /capi_cache.txt encoder/decoder
// - capi_hub_json.h        JSON helpers for /api/capi and capability lists
//
// Pure: no Arduino calls. The firmware gives it a Transport, feeds it lines
// and calls tick(); tests do the same with fakes.
#pragma once

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <CapabilitiesAPI.h>

#include "capi/capi_axes.h"
#include "capi/capi_cache.h"
#include "capi/capi_commands.h"
#include "capi/capi_hub_json.h"
#include "capi/capi_hub_types.h"
#include "capi/capi_lights.h"
#include "capi/capi_params.h"
#include "capi/capi_rollcall_dedup.h"
#include "capi/capi_servos.h"
#include "capi/capi_telem.h"
#include "core/json_text.h"

namespace capi_hub {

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

  // Call every loop: ends roll call rounds, times out requests, sends queued
  // manual pings, and dispatches capability reads/ops.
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
      if (x.wantCaps && usable) { sendCaps(i, nowMs); continue; }
      if (x.wantSysOp && usable) { sendSysOp(i, nowMs); continue; }
      if (x.wifiAp.wantSet && usable) { sendWifiApSet(i, nowMs); continue; }
      if (x.wifiAp.wantStatus && usable) { sendWifiApStatus(i, nowMs); continue; }
      if (fAxes[i].hasPendingOp() && usable) { sendNextOp(i, fAxes[i], InFlight::kAxisOp, nowMs); continue; }
      if (fLights[i].hasPendingOp() && usable) { sendNextOp(i, fLights[i], InFlight::kLightOp, nowMs); continue; }
      if (fParams[i].hasPendingOp() && usable) { sendNextOp(i, fParams[i], InFlight::kParamOp, nowMs); continue; }
      if (fServos[i].hasPendingOp() && usable) { sendNextServoOp(i, nowMs); continue; }
      if (x.wantServoList && x.capsRead && usable) {
        sendCapList(i, cap::Capability::kServo, InFlight::kServoList, x.wantServoList, fServos[i], nowMs);
        continue;
      }
      if (x.wantAxisList && x.capsRead && usable) {
        sendCapList(i, cap::Capability::kAxis, InFlight::kAxisList, x.wantAxisList, fAxes[i], nowMs);
        continue;
      }
      if (x.wantLightList && x.capsRead && usable) {
        sendCapList(i, cap::Capability::kLight, InFlight::kLightList, x.wantLightList, fLights[i], nowMs);
        continue;
      }
      if (x.capsRead && fLights[i].loaded() && usable) {
        uint8_t modeZone = 0;
        if (fLights[i].nextUnloadedModesZone(modeZone)) { sendLightModes(i, modeZone, nowMs); continue; }
      }
      if (x.wantCmdList && x.capsRead && usable) {
        sendCapList(i, cap::Capability::kCmd, InFlight::kCmdList, x.wantCmdList, fCommands[i], nowMs);
        continue;
      }
      if (x.wantTelemList && x.capsRead && usable) { sendTelemList(i, nowMs); continue; }
      if (x.wantParamList && x.capsRead && usable) {
        sendCapList(i, cap::Capability::kParam, InFlight::kParamList, x.wantParamList, fParams[i], nowMs);
        continue;
      }
      if (x.capsRead && fParams[i].loaded() && usable) {
        uint8_t optParam = 0;
        if (fParams[i].nextUnloadedOptsParam(optParam)) { sendParamOpts(i, optParam, nowMs); continue; }
      }
      if (x.wantTelemPoll && x.capsRead && fTelem[i].loaded() && usable) { sendTelemPoll(i, nowMs); continue; }
      if (x.pingDue && fClient.ping(i, nowMs)) {
        x.pingDue = false;
        x.lastPingMs = nowMs;
      }
    }
  }

  // Asks every board on every port to answer (the Network page's Find
  // boards). False while one is already running.
  bool startRollCall(uint32_t nowMs) {
    if (fClient.rollCallRunning()) return false;
    fRollCallDedup.clear();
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
    storesFor((uint8_t)i).clear();
    fRegistryChanged = true;
    fCacheChanged = true;
    syncClashLogs();
    return true;
  }

  // Reads a registered board's capabilities again (the page's Re-read).
  bool reread(const char *id, uint32_t nowMs) {
    int i = find(id);
    if (i < 0 || !fExtra[i].registered) return false;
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
  // empty when the board doesn't track one. Pinged only if cache lacks its port.
  // False for a malformed line, which is skipped.
  bool loadRegistryLine(const char *line) {
    char f[5][cap::kMaxFirmwareLength + 1];
    if (!splitFields(line, f)) return false;
    bool hasRev = f[4][0] != '\0';
    uint16_t rev = 0;
    if (hasRev) {
      uint32_t v;
      if (cap::parseDecimal(cap::Span::of(f[4]), 65535, v) != cap::NumberStatus::kOk) return false;
      rev = (uint16_t)v;
    }
    int i = fClient.remember(f[0], f[1], f[2], f[3], hasRev, rev);
    if (i < 0) return false;
    fExtra[i].registered = true;
    fExtra[i].hidden = false;
    fExtra[i].wantCaps = true;  // cleared by cache load if cached
    fExtra[i].pingDue = !fClient.board(i).portKnown;
    return true;
  }

  uint8_t registeredCount() const {
    uint8_t n = 0;
    for (uint8_t i = 0; i < fClient.boardCount(); i++) n += fExtra[i].registered ? 1 : 0;
    return n;
  }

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

  void beginCacheLoad() { memset(fCacheStartedMask, 0, sizeof(fCacheStartedMask)); }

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

    char id[cap::kMaxBoardIdLength + 1];
    if (len > 5 && memcmp(line, "LINK,", 5) == 0) {
      Port port = kMainPort;
      uint8_t node = 0;
      if (!capi_cache::parseLinkLine(line + 5, len - 5, id, sizeof(id), port, node)) return false;
      int i = find(id);
      if (i < 0 || !fExtra[i].registered) return true;  // registry is authoritative
      BoardExtra &x = fExtra[i];
      x.capCount = 0;
      x.prefixCount = 0;
      memset(x.prefixFlags, 0, sizeof(x.prefixFlags));
      x.boardType[0] = '\0';
      x.dirty = false;
      x.capsRead = false;
      x.hidden = false;
      x.wasReporting = true;
      x.meshKnown = (port == kMeshPort);
      x.meshNode = (port == kMeshPort) ? node : 0;
      x.cachedCanNode = (port == kCanPort) ? node : 0;
      storesFor((uint8_t)i).clear();
      fCacheStartedMask[i] = 0;
      fClient.restorePort((uint8_t)i, port);
      return true;
    }

    if (len > 5 && memcmp(line, "DONE,", 5) == 0) {
      uint8_t mask = 0;
      if (!capi_cache::parseDoneLine(line + 5, len - 5, id, sizeof(id), mask)) return false;
      int i = find(id);
      if (i < 0 || !fExtra[i].registered) return true;
      capi_cache::BoardStores s = storesFor((uint8_t)i);
      capi_cache::applyDoneMask(fExtra[i], s, mask);
      return true;
    }

    if (len > 5 && memcmp(line, "CAPI,", 5) == 0) {
      cap::Reply reply;
      if (!cap::parseReply(line, len, reply)) return false;
      copySpan(id, sizeof(id), reply.board);
      int i = find(id);
      if (i < 0 || !fExtra[i].registered) return true;
      capi_cache::BoardStores s = storesFor((uint8_t)i);
      return capi_cache::applyCachedReply(reply, fExtra[i], s, fCacheStartedMask[i]);
    }
    return false;
  }

  void finishCacheLoad() {
    for (uint8_t i = 0; i < fClient.boardCount(); i++) {
      storesFor(i).finishIncomplete();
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
      uint8_t cn = (b.portKnown && b.port == kCanPort) ? canNodeFor(b.id) : 0;
      if (!capi_cache::writeBoard(b, x, constStoresFor(i), cn, writeFn)) return false;
    }
    return true;
  }

  // ---- What the page shows ----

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
      uint8_t cn = (b.portKnown && b.port == kCanPort) ? canNodeFor(b.id) : 0;
      capi_json::appendHubBoardJson(json, b, x, effectiveStatus(i), cn,
                                    fTelem[i].faultCount(), fTelem[i].warnCount());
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
          if (hasActivePrefixes(j) && fExtra[j].hasPrefix(px, pxCI)) seen = true;
        if (seen || !prefixClashed(px, pxCI)) continue;
        if (!firstClash) json += ',';
        firstClash = false;
        json += "{\"prefix\":";
        json_text::appendString(json, px);
        json += ",\"boards\":[";
        bool firstBoard = true;
        for (uint8_t k = i; k < fClient.boardCount(); k++) {
          if (!hasActivePrefixes(k) || !fExtra[k].hasPrefix(px, pxCI)) continue;
          if (!firstBoard) json += ',';
          firstBoard = false;
          json_text::appendString(json, fClient.board(k).id);
        }
        json += "]}";
      }
    }
    json += "]}";
  }

  const char *takeLog() {
    if (fLogCount == 0) return nullptr;
    memcpy(fLogOut, fLog[fLogHead], sizeof(fLogOut));
    fLogHead = (fLogHead + 1) % kLogSlots;
    fLogCount--;
    return fLogOut;
  }

  const cap::CapiClient &client() const { return fClient; }
  cap::CapiClient &clientForCan() { return fClient; }
  const BoardExtra &extra(uint8_t i) const { return fExtra[i]; }
  const capi_servos::BoardServos &servos(uint8_t i) const { return fServos[i]; }
  const capi_axes::BoardAxes &axes(uint8_t i) const { return fAxes[i]; }
  const capi_lights::BoardLights &lights(uint8_t i) const { return fLights[i]; }
  const capi_telem::BoardTelem &telem(uint8_t i) const { return fTelem[i]; }
  const capi_params::BoardParams &params(uint8_t i) const { return fParams[i]; }
  const capi_commands::BoardCommands &commands(uint8_t i) const { return fCommands[i]; }
  int find(const char *id) const { return fClient.find(cap::Span::of(id)); }
  bool hasCapability(uint8_t i, const char *name) const { return fExtra[i].hasCapability(name); }
  uint8_t capabilityVersion(uint8_t i, const char *name) const {
    return fExtra[i].capabilityVersion(name);
  }

  // ---- Wi-Fi AP (WIFIAP v2) ----

  bool requestWifiApStatus(const char *boardId, uint32_t nowMs) {
    int i = capTarget(boardId, "WIFIAP", 2);
    if (i < 0) return false;
    fExtra[i].wifiAp.wantStatus = true;
    tick(nowMs);
    return true;
  }

  bool setWifiAp(const char *boardId, bool on, uint32_t nowMs) {
    int i = capTarget(boardId, "WIFIAP", 2);
    if (i < 0) return false;
    fExtra[i].wifiAp.wantSet = true;
    fExtra[i].wifiAp.targetOn = on;
    fExtra[i].wifiAp.error[0] = '\0';
    tick(nowMs);
    return true;
  }

  // ---- System control (SYS v1) ----

  void broadcastSysStop() {
    cap::Request r = {};
    r.board = cap::Span::of("*");
    r.capability = cap::Capability::kSys;
    r.verb = cap::Verb::kStop;
    char buf[cap::kRequestBufferSize];
    size_t len = cap::formatRequest(r, buf, sizeof(buf));
    dropServoMoves();
    dropAxisMotion();
    if (len == 0) return;
    bool sent = false;
    if (fTransport.mainReady()) { fTransport.writeMain(buf); sent = true; }
    if (fTransport.meshReady() && fTransport.meshBroadcast(buf)) sent = true;
    if (fTransport.canReady() && fTransport.canSend(buf, len)) sent = true;
    if (sent) log("SYS STOP broadcast", "");
  }

  bool queueSysOp(const char *boardId, cap::Verb verb, uint32_t nowMs) {
    if (verb != cap::Verb::kStop && verb != cap::Verb::kSave && verb != cap::Verb::kReset &&
        verb != cap::Verb::kReboot) {
      return false;
    }
    int i = capTarget(boardId, "SYS");
    if (i < 0 || fExtra[i].wantSysOp) return false;
    fExtra[i].wantSysOp = true;
    fExtra[i].sysOpVerb = verb;
    tick(nowMs);
    return true;
  }

  // ---- Axes (AXIS v1) ----

  bool requestAxisList(const char *boardId, uint32_t nowMs) {
    int i = capTarget(boardId, "AXIS");
    if (i < 0) return false;
    fExtra[i].wantAxisList = true;
    tick(nowMs);
    return true;
  }

  uint32_t queueAxisMove(const char *boardId, uint8_t index, int32_t target,
                         bool hasSpeed, uint8_t speed, uint32_t nowMs) {
    if (fTransport.motionStopped()) return 0;
    int i = capTarget(boardId, "AXIS");
    if (i < 0 || index > cap::kMaxIndex || (hasSpeed && speed > 100)) return 0;
    capi_axes::PendingOp op = {};
    op.verb = cap::Verb::kMove;
    op.index = index;
    op.target = target;
    op.hasSpeed = hasSpeed;
    op.speed = speed;
    return enqueueOp(fAxes[i], op, nowMs);
  }

  uint32_t queueAxisRel(const char *boardId, uint8_t index, int32_t delta,
                        bool hasSpeed, uint8_t speed, uint32_t nowMs) {
    if (fTransport.motionStopped()) return 0;
    int i = capTarget(boardId, "AXIS");
    if (i < 0 || index > cap::kMaxIndex || (hasSpeed && speed > 100)) return 0;
    capi_axes::PendingOp op = {};
    op.verb = cap::Verb::kRel;
    op.index = index;
    op.target = delta;
    op.hasSpeed = hasSpeed;
    op.speed = speed;
    return enqueueOp(fAxes[i], op, nowMs);
  }

  uint32_t queueAxisVel(const char *boardId, uint8_t index, int8_t speed, uint32_t nowMs) {
    if (speed < -100 || speed > 100) return 0;
    if (speed != 0 && fTransport.motionStopped()) return 0;
    int i = capTarget(boardId, "AXIS");
    if (i < 0 || index > cap::kMaxIndex) return 0;
    capi_axes::PendingOp op = {};
    op.verb = cap::Verb::kVel;
    op.index = index;
    op.target = speed;
    return enqueueOp(fAxes[i], op, nowMs);
  }

  uint32_t queueAxisHome(const char *boardId, uint8_t index, uint32_t nowMs) {
    if (fTransport.motionStopped()) return 0;
    int i = capTarget(boardId, "AXIS");
    if (i < 0 || (index > cap::kMaxIndex && index != cap::kAllItems)) return 0;
    capi_axes::PendingOp op = {};
    op.verb = cap::Verb::kHome;
    op.index = index;
    return enqueueOp(fAxes[i], op, nowMs);
  }

  uint32_t queueAxisStop(const char *boardId, uint8_t index, uint32_t nowMs) {
    int i = capTarget(boardId, "AXIS");
    if (i < 0 || (index > cap::kMaxIndex && index != cap::kAllItems)) return 0;
    capi_axes::PendingOp op = {};
    op.verb = cap::Verb::kStop;
    op.index = index;
    return enqueueOp(fAxes[i], op, nowMs);
  }

  void appendAxesBoardsJson(String &json) const {
    appendCapBoardsJson(json, "AXIS", fAxes, false);
  }

  // ---- Lights (LIGHT v1) ----

  bool requestLightList(const char *boardId, uint32_t nowMs) {
    int i = capTarget(boardId, "LIGHT");
    if (i < 0) return false;
    fExtra[i].wantLightList = true;
    tick(nowMs);
    return true;
  }

  uint32_t queueLightPower(const char *boardId, uint8_t index, bool on, uint32_t nowMs) {
    int i = capTarget(boardId, "LIGHT");
    if (i < 0 || (index > cap::kMaxIndex && index != cap::kAllItems)) return 0;
    capi_lights::PendingOp op = {};
    op.verb = cap::Verb::kPower;
    op.index = index;
    op.value = on ? 1 : 0;
    return enqueueOp(fLights[i], op, nowMs);
  }

  uint32_t queueLightBright(const char *boardId, uint8_t index, uint8_t pct, uint32_t nowMs) {
    if (pct > 100) return 0;
    int i = capTarget(boardId, "LIGHT");
    if (i < 0 || (index > cap::kMaxIndex && index != cap::kAllItems)) return 0;
    capi_lights::PendingOp op = {};
    op.verb = cap::Verb::kBright;
    op.index = index;
    op.value = pct;
    return enqueueOp(fLights[i], op, nowMs);
  }

  uint32_t queueLightColor(const char *boardId, uint8_t index, uint32_t rgb, uint32_t nowMs) {
    int i = capTarget(boardId, "LIGHT");
    if (i < 0 || (index > cap::kMaxIndex && index != cap::kAllItems)) return 0;
    capi_lights::PendingOp op = {};
    op.verb = cap::Verb::kColor;
    op.index = index;
    op.color = rgb & 0xFFFFFFu;
    return enqueueOp(fLights[i], op, nowMs);
  }

  uint32_t queueLightMode(const char *boardId, uint8_t index, uint8_t mode, bool randomMode,
                          uint32_t nowMs) {
    int i = capTarget(boardId, "LIGHT");
    if (i < 0 || index > cap::kMaxIndex) return 0;
    capi_lights::PendingOp op = {};
    op.verb = cap::Verb::kMode;
    op.index = index;
    op.value = mode;
    op.randomMode = randomMode;
    return enqueueOp(fLights[i], op, nowMs);
  }

  void appendLightsBoardsJson(String &json) const {
    appendCapBoardsJson(json, "LIGHT", fLights, false);
  }

  // ---- Telemetry (TELEM v1) ----

  bool requestTelemPoll(const char *boardId, uint32_t nowMs, bool force = false) {
    bool queued = false;
    for (uint8_t i = 0; i < fClient.boardCount(); i++) {
      if (boardId && boardId[0] && strcmp(fClient.board(i).id, boardId) != 0) continue;
      if (!fExtra[i].capsRead || !hasCapability(i, "TELEM") || !boardUsable(i)) continue;
      if (!fTelem[i].loaded()) { fExtra[i].wantTelemList = true; queued = true; }
      else if (force || fTelem[i].canPoll(nowMs)) { fExtra[i].wantTelemPoll = true; queued = true; }
    }
    if (queued) tick(nowMs);
    return queued;
  }

  void appendTelemBoardsJson(String &json) const {
    appendCapBoardsJson(json, "TELEM", fTelem, false);
  }

  // ---- Parameters (PARAM v1) ----

  bool requestParamList(const char *boardId, uint32_t nowMs) {
    int i = capTarget(boardId, "PARAM");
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
    int i = capTarget(boardId, "PARAM");
    if (i < 0 || index > cap::kMaxIndex) return 0;
    capi_params::PendingOp op = {};
    op.verb = cap::Verb::kSet;
    op.index = index;
    strncpy(op.value, value, sizeof(op.value) - 1);
    return enqueueOp(fParams[i], op, nowMs);
  }

  uint32_t queueParamSave(const char *boardId, uint32_t nowMs) {
    int i = capTarget(boardId, "PARAM");
    if (i < 0) return 0;
    capi_params::PendingOp op = {};
    op.verb = cap::Verb::kSave;
    return enqueueOp(fParams[i], op, nowMs);
  }

  uint32_t queueParamReset(const char *boardId, uint8_t index, uint32_t nowMs) {
    int i = capTarget(boardId, "PARAM");
    if (i < 0 || (index > cap::kMaxIndex && index != cap::kAllItems)) return 0;
    capi_params::PendingOp op = {};
    op.verb = cap::Verb::kReset;
    op.index = index;
    return enqueueOp(fParams[i], op, nowMs);
  }

  void appendParamsBoardsJson(String &json) const {
    appendCapBoardsJson(json, "PARAM", fParams, true);
  }

  // ---- Servos (#359) ----

  bool requestServoList(const char *boardId, uint32_t nowMs) {
    int i = capTarget(boardId, "SERVO");
    if (i < 0) return false;
    fExtra[i].wantServoList = true;
    tick(nowMs);
    return true;
  }

  bool boardSupportsEasing(const char *boardId) const {
    int i = find(boardId);
    return i < 0 || !fServos[i].easingUnsupported();
  }

  uint32_t queueServoMove(const char *boardId, uint8_t index, bool percent, uint16_t value,
                          bool hasMs, uint16_t ms, uint32_t nowMs,
                          cap::MoveEasing easing = cap::MoveEasing::kLinear) {
    if (fTransport.motionStopped()) return 0;
    int i = capTarget(boardId, "SERVO");
    if (i < 0 || index > cap::kMaxIndex || (percent && value > 100)) return 0;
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
    return enqueueOp(fServos[i], op, nowMs);
  }

  uint32_t queueServoMaskMove(const char *boardId, uint32_t mask, bool percent, uint16_t value,
                              bool hasMs, uint16_t ms, uint32_t nowMs,
                              cap::MoveEasing easing = cap::MoveEasing::kLinear) {
    if (fTransport.motionStopped()) return 0;
    int i = capTarget(boardId, "SERVO");
    if (i < 0 || mask == 0 || (percent && value > 100)) return 0;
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
    return enqueueOp(fServos[i], op, nowMs);
  }

  uint32_t queueServoSet(const char *boardId, uint8_t index, cap::ServoField field,
                         bool hasValue, uint16_t value, const char *text, uint32_t nowMs) {
    int i = capTarget(boardId, "SERVO");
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
    return enqueueOp(fServos[i], op, nowMs);
  }

  uint32_t queueServoSave(const char *boardId, uint32_t nowMs) {
    int i = capTarget(boardId, "SERVO");
    if (i < 0) return 0;
    capi_servos::PendingOp op = {};
    op.verb = cap::Verb::kSave;
    return enqueueOp(fServos[i], op, nowMs);
  }

  uint32_t queueServoReset(const char *boardId, uint8_t index, uint32_t nowMs) {
    int i = capTarget(boardId, "SERVO");
    if (i < 0 || (index > cap::kMaxIndex && index != cap::kAllItems)) return 0;
    capi_servos::PendingOp op = {};
    op.verb = cap::Verb::kReset;
    op.hasIndex = true;
    op.index = index;
    return enqueueOp(fServos[i], op, nowMs);
  }

  uint32_t queueServoHome(const char *boardId, uint32_t nowMs) {
    int i = capTarget(boardId, "SERVO");
    if (i < 0) return 0;
    capi_servos::PendingOp op = {};
    op.verb = cap::Verb::kHome;
    return enqueueOp(fServos[i], op, nowMs);
  }

  uint32_t queueServoRelax(const char *boardId, uint8_t index, uint32_t nowMs) {
    int i = capTarget(boardId, "SERVO");
    if (i < 0 || (index > cap::kMaxIndex && index != cap::kAllItems)) return 0;
    capi_servos::PendingOp op = {};
    op.verb = cap::Verb::kRelax;
    op.hasIndex = true;
    op.index = index;
    return enqueueOp(fServos[i], op, nowMs);
  }

  void appendServosBoardsJson(String &json, const servo_store::ServoStore *store = nullptr) const {
    json += '[';
    bool first = true;
    for (uint8_t i = 0; i < fClient.boardCount(); i++) {
      const BoardExtra &x = fExtra[i];
      if (!x.registered || (!hasCapability(i, "SERVO") && fServos[i].count() == 0)) continue;
      const cap::KnownBoard &b = fClient.board(i);
      if (!first) json += ',';
      first = false;
      uint8_t cn = (b.portKnown && b.port == kCanPort) ? canNodeFor(b.id) : 0;
      capi_json::appendBoardStatusHeader(json, b, x, effectiveStatus(i), cn, true);
      fServos[i].appendJsonFields(json, b.id, store);
      json += '}';
    }
    json += ']';
  }

  // ---- Commands (CMD v1) ----

  bool requestCmdList(const char *boardId, uint32_t nowMs) {
    int i = capTarget(boardId, "CMD");
    if (i < 0) return false;
    fExtra[i].wantCmdList = true;
    tick(nowMs);
    return true;
  }

  void appendCommandsBoardsJson(String &json) const {
    appendCapBoardsJson(json, "CMD", fCommands, false);
  }

  // ---- Routing & transport info ----

  bool prefixClashed(const char *prefix, bool caseInsensitive = false) const {
    uint8_t n = 0;
    for (uint8_t i = 0; i < fClient.boardCount(); i++) {
      if (hasActivePrefixes(i) && fExtra[i].hasPrefix(prefix, caseInsensitive)) {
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
  static const char *statusName(cap::BoardStatus s) { return capi_hub::statusName(s); }

private:
  // ---- ClientLink ----
  void send(uint8_t port, const char *line, size_t size) override {
    fRollCallDedup.trackWho(line, size);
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
    if (i >= 0 && fExtra[i].meshKnown) fTransport.meshSend(fExtra[i].meshNode, buf);
    else fTransport.meshBroadcast(buf);
  }

  // ---- ClientListener ----
  void boardSeen(uint8_t board, cap::BoardChange change) override {
    BoardExtra &x = fExtra[board];
    const cap::KnownBoard &b = fClient.board(board);
    bool wasReporting = x.wasReporting;
    uint8_t prevMeshNode = x.meshNode;
    bool prevMeshKnown = x.meshKnown;
    x.wasReporting = (b.status == cap::BoardStatus::kReporting);
    x.hidden = false;
    if (b.port == kMeshPort && fMeshNodeValid) {
      x.meshKnown = true;
      x.meshNode = fMeshNode;
    } else if (b.port == kMainPort) {
      x.meshKnown = false;
    }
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
               !wasReporting && capabilityVersion(board, "WIFIAP") >= 2) {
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
    switch (x.inFlight) {
    case InFlight::kServoList: fServos[board].finishList(false); break;
    case InFlight::kServoOp:
      fServos[board].finishOp(false, cap::ErrorReason::kUnknown, true, x.dirty, x.wantServoList);
      break;
    case InFlight::kAxisList: fAxes[board].finishList(false); break;
    case InFlight::kAxisOp: fAxes[board].finishOp(false, cap::ErrorReason::kUnknown, true); break;
    case InFlight::kLightList: fLights[board].finishList(false); break;
    case InFlight::kLightModes: fLights[board].finishModes(false); break;
    case InFlight::kLightOp: fLights[board].finishOp(false, cap::ErrorReason::kUnknown, true); break;
    case InFlight::kTelemList: fTelem[board].finishList(false, 0); break;
    case InFlight::kTelemPoll: fTelem[board].finishPoll(false, 0); break;
    case InFlight::kParamList: fParams[board].finishList(false); break;
    case InFlight::kParamOpts: fParams[board].finishOpts(false); break;
    case InFlight::kParamOp: {
      bool dummyDirty = x.dirty;
      fParams[board].finishOp(false, cap::ErrorReason::kUnknown, true, dummyDirty);
      break;
    }
    case InFlight::kCmdList: fCommands[board].finishList(false); break;
    case InFlight::kWifiApSet: snprintf(x.wifiAp.error, sizeof(x.wifiAp.error), "%s", "no answer"); break;
    case InFlight::kSysOp: log("%s: system command got no answer", fClient.board(board).id); break;
    default: break;
    }
    x.inFlight = InFlight::kNone;
    if (x.registered) log("%s isn't answering", fClient.board(board).id);
  }

  void replyLine(uint8_t board, const cap::Reply &reply) override {
    BoardExtra &x = fExtra[board];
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
        if (!x.hasPrefix(px, ci)) {
          uint8_t idx = x.prefixCount++;
          memcpy(x.prefixes[idx], px, sizeof(px));
          x.prefixFlags[idx] = flags;
        }
      }
      return;
    }
    switch (x.inFlight) {
    case InFlight::kServoList:
      if (reply.capability == cap::Capability::kServo && reply.kind == cap::ReplyKind::kRecord)
        fServos[board].addRecord(reply.servo);
      break;
    case InFlight::kAxisList:
      if (reply.capability == cap::Capability::kAxis && reply.kind == cap::ReplyKind::kRecord)
        fAxes[board].addRecord(reply.axis);
      break;
    case InFlight::kLightList:
      if (reply.capability == cap::Capability::kLight && reply.kind == cap::ReplyKind::kRecord)
        fLights[board].addRecord(reply.light);
      break;
    case InFlight::kLightModes:
      if (reply.capability == cap::Capability::kLight && reply.kind == cap::ReplyKind::kMode)
        fLights[board].addMode(reply.lightMode);
      break;
    case InFlight::kTelemList:
      if (reply.capability == cap::Capability::kTelem && reply.kind == cap::ReplyKind::kRecord)
        fTelem[board].addRecord(reply.telem);
      break;
    case InFlight::kTelemPoll:
      if (reply.capability == cap::Capability::kTelem && reply.kind == cap::ReplyKind::kVal)
        fTelem[board].applyVal(reply.telemVal);
      break;
    case InFlight::kParamList:
      if (reply.capability == cap::Capability::kParam && reply.kind == cap::ReplyKind::kRecord)
        fParams[board].addRecord(reply.param);
      break;
    case InFlight::kParamOpts:
      if (reply.capability == cap::Capability::kParam && reply.kind == cap::ReplyKind::kOpt)
        fParams[board].addOpt(reply.paramOpt);
      break;
    case InFlight::kCmdList:
      if (reply.capability == cap::Capability::kCmd && reply.kind == cap::ReplyKind::kRecord)
        fCommands[board].addRecord(reply.command);
      else if (reply.capability == cap::Capability::kCmd && reply.kind == cap::ReplyKind::kArg)
        fCommands[board].addArg(reply.arg);
      else if (reply.capability == cap::Capability::kCmd &&
               reply.kind == cap::ReplyKind::kDescription && reply.hasIndex)
        fCommands[board].setDescription(reply.index, reply.text);
      break;
    case InFlight::kWifiApStatus:
      if (reply.capability == cap::Capability::kWifiAp && reply.kind == cap::ReplyKind::kStat) {
        x.wifiAp.state = reply.wifiAp.state;
        copySpan(x.wifiAp.ssid, sizeof(x.wifiAp.ssid), reply.wifiAp.ssid);
        copySpan(x.wifiAp.ip, sizeof(x.wifiAp.ip), reply.wifiAp.ip);
        x.wifiAp.statSeen = true;
      }
      break;
    case InFlight::kServoOp:
    case InFlight::kAxisOp:
    case InFlight::kLightOp:
    case InFlight::kParamOp:
    case InFlight::kWifiApSet:
    case InFlight::kSysOp:
      if (reply.kind == cap::ReplyKind::kOk) {
        x.opOk = true;
      } else if (reply.kind == cap::ReplyKind::kError) {
        x.opOk = false;
        x.opReason = reply.reason;
      }
      break;
    default:
      break;
    }
  }

  void requestDone(uint8_t board, cap::RequestOutcome outcome) override {
    BoardExtra &x = fExtra[board];
    InFlight done = x.inFlight;
    x.inFlight = InFlight::kNone;
    bool ok = outcome == cap::RequestOutcome::kComplete;
    if (ok) x.wasReporting = true;
    switch (done) {
    case InFlight::kCaps:
      if (ok && x.capsClearing) {
        x.capCount = 0;
        x.prefixCount = 0;
        memset(x.prefixFlags, 0, sizeof(x.prefixFlags));
      }
      x.capsClearing = false;
      if (ok) x.capsRead = true;
      if (ok && x.registered) {
        if (hasCapability(board, "SERVO")) x.wantServoList = true; else fServos[board].clear();
        if (hasCapability(board, "AXIS")) x.wantAxisList = true; else fAxes[board].clear();
        if (hasCapability(board, "LIGHT")) x.wantLightList = true; else fLights[board].clear();
        if (hasCapability(board, "TELEM")) x.wantTelemList = true; else fTelem[board].clear();
        if (hasCapability(board, "PARAM")) x.wantParamList = true; else fParams[board].clear();
        if (hasCapability(board, "CMD")) x.wantCmdList = true; else fCommands[board].clear();
        if (capabilityVersion(board, "WIFIAP") >= 2) x.wifiAp.wantStatus = true; else x.wifiAp.clear();
        fCacheChanged = true;
      }
      syncClashLogs();
      if (x.registered) fRegistryChanged = true;
      break;
    case InFlight::kServoList:
      fServos[board].finishList(ok);
      if (ok && x.registered) fCacheChanged = true;
      break;
    case InFlight::kServoOp: {
      bool opSuccess = ok && x.opOk;
      fServos[board].finishOp(opSuccess, x.opReason, !ok, x.dirty, x.wantServoList);
      if (opSuccess && x.registered) {
        cap::Verb v = fServos[board].lastOp().verb;
        if (v == cap::Verb::kSet || v == cap::Verb::kSave || v == cap::Verb::kReset)
          fCacheChanged = true;
      }
      break;
    }
    case InFlight::kAxisList:
      fAxes[board].finishList(ok);
      if (ok && x.registered) fCacheChanged = true;
      break;
    case InFlight::kAxisOp:
      fAxes[board].finishOp(ok && x.opOk, x.opReason, !ok);
      break;
    case InFlight::kLightList:
      fLights[board].finishList(ok);
      if (ok && x.registered) fCacheChanged = true;
      break;
    case InFlight::kLightModes: {
      fLights[board].finishModes(ok);
      uint8_t nextZone = 0;
      if (x.registered && !fLights[board].nextUnloadedModesZone(nextZone)) fCacheChanged = true;
      break;
    }
    case InFlight::kLightOp:
      fLights[board].finishOp(ok && x.opOk, x.opReason, !ok);
      break;
    case InFlight::kTelemList:
      fTelem[board].finishList(ok, x.lastPingMs);
      if (ok && x.registered) fCacheChanged = true;
      break;
    case InFlight::kTelemPoll:
      fTelem[board].finishPoll(ok, x.lastPingMs);
      break;
    case InFlight::kParamList:
      fParams[board].finishList(ok);
      if (ok && x.registered) fCacheChanged = true;
      break;
    case InFlight::kParamOpts: {
      fParams[board].finishOpts(ok);
      uint8_t nextParam = 0;
      if (x.registered && !fParams[board].nextUnloadedOptsParam(nextParam)) fCacheChanged = true;
      break;
    }
    case InFlight::kParamOp: {
      bool opSuccess = ok && x.opOk;
      if (fParams[board].finishOp(opSuccess, x.opReason, !ok, x.dirty)) x.wantParamList = true;
      if (opSuccess && x.registered) fCacheChanged = true;
      break;
    }
    case InFlight::kCmdList:
      fCommands[board].finishList(ok);
      if (ok && x.registered) fCacheChanged = true;
      break;
    case InFlight::kWifiApStatus:
      if (ok && x.wifiAp.statSeen) x.wifiAp.known = true;
      break;
    case InFlight::kWifiApSet:
      if (ok && x.opOk) {
        x.wifiAp.known = true;
        x.wifiAp.state = x.wifiAp.targetOn ? cap::WifiApState::kOn : cap::WifiApState::kOff;
        x.wifiAp.error[0] = '\0';
        x.wifiAp.wantStatus = true;
      } else {
        const char *why = ok ? cap::errorReasonName(x.opReason) : "no answer";
        if (!why || !*why) why = "failed";
        snprintf(x.wifiAp.error, sizeof(x.wifiAp.error), "%s", why);
        log("%s: Wi-Fi AP change failed (%s)", fClient.board(board).id, why);
      }
      break;
    case InFlight::kSysOp:
      if (ok && x.opOk) {
        if (x.sysOpVerb == cap::Verb::kSave) x.dirty = false;
        else if (x.sysOpVerb == cap::Verb::kReset) { x.dirty = true; x.wantCaps = true; }
        else if (x.sysOpVerb == cap::Verb::kReboot) {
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
      break;
    default:
      break;
    }
  }

  void rollCallDone() override {
    fRollCallDedup.clear();
    log("roll call done: %s board(s) known", (unsigned)fClient.boardCount());
  }

  void tableFull() override { log("too many boards: one wasn't kept", ""); }

  // ---- Internal helpers ----

  void receivePortLine(Port port, const char *line, size_t len, uint32_t nowMs) {
    if (fClient.rollCallRunning() && (port == kMainPort || port == kMeshPort)) {
      cap::Reply reply;
      if (cap::parseReply(line, len, reply) && reply.kind == cap::ReplyKind::kHere &&
          fRollCallDedup.shouldFilter(true, port, reply)) {
        return;
      }
    }
    fClient.receive(port, line, len, nowMs);
  }

  capi_cache::BoardStores storesFor(uint8_t i) {
    return {fServos[i], fAxes[i], fLights[i], fTelem[i], fParams[i], fCommands[i]};
  }

  capi_cache::ConstBoardStores constStoresFor(uint8_t i) const {
    return {fServos[i], fAxes[i], fLights[i], fTelem[i], fParams[i], fCommands[i]};
  }

  bool boardUsable(uint8_t i) const {
    const cap::KnownBoard &b = fClient.board(i);
    return fExtra[i].registered && b.portKnown && b.status != cap::BoardStatus::kDuplicate;
  }

  cap::BoardStatus effectiveStatus(uint8_t i) const {
    const cap::KnownBoard &b = fClient.board(i);
    if (b.status == cap::BoardStatus::kDuplicate) return cap::BoardStatus::kDuplicate;
    if (b.status == cap::BoardStatus::kNotReporting) return cap::BoardStatus::kNotReporting;
    if (b.portKnown) return cap::BoardStatus::kReporting;
    return b.status;
  }

  int capTarget(const char *boardId, const char *capName, uint8_t minVer = 1) const {
    if (!boardId) return -1;
    int i = find(boardId);
    if (i < 0) return -1;
    const BoardExtra &x = fExtra[i];
    if (!x.registered || !x.capsRead || capabilityVersion((uint8_t)i, capName) < minVer ||
        !boardUsable((uint8_t)i)) {
      return -1;
    }
    return i;
  }

  template <typename Store, typename Op>
  uint32_t enqueueOp(Store &store, Op &op, uint32_t nowMs) {
    uint32_t seq = fNextOpSeq++;
    if (fNextOpSeq == 0) fNextOpSeq = 1;
    op.seq = seq;
    if (!store.enqueue(op)) return 0;
    tick(nowMs);
    return seq;
  }

  template <typename Store>
  void sendCapList(uint8_t i, cap::Capability capId, InFlight state, bool &wantFlag, Store &store,
                   uint32_t nowMs) {
    cap::Request r = {};
    r.capability = capId;
    r.verb = cap::Verb::kList;
    BoardExtra &x = fExtra[i];
    x.inFlight = state;
    store.beginList();
    if (fClient.send(i, r, nowMs)) {
      wantFlag = false;
      x.pingDue = false;
      x.lastPingMs = nowMs;
    } else {
      x.inFlight = InFlight::kNone;
      store.finishList(false);
    }
  }

  template <typename Store>
  void sendNextOp(uint8_t i, Store &store, InFlight state, uint32_t nowMs) {
    cap::Request r = {};
    if (!store.startNext(r)) return;
    BoardExtra &x = fExtra[i];
    x.inFlight = state;
    x.opOk = false;
    x.opReason = cap::ErrorReason::kUnknown;
    if (fClient.send(i, r, nowMs)) {
      x.pingDue = false;
      x.lastPingMs = nowMs;
    } else {
      x.inFlight = InFlight::kNone;
      store.cancelStart();
    }
  }

  template <typename Store>
  void appendCapBoardsJson(String &json, const char *capName, const Store (&stores)[kMaxBoards],
                           bool includeUnsaved) const {
    json += '[';
    bool first = true;
    for (uint8_t i = 0; i < fClient.boardCount(); i++) {
      const BoardExtra &x = fExtra[i];
      if (!x.registered || (!hasCapability(i, capName) && stores[i].count() == 0)) continue;
      const cap::KnownBoard &b = fClient.board(i);
      if (!first) json += ',';
      first = false;
      uint8_t cn = (b.portKnown && b.port == kCanPort) ? canNodeFor(b.id) : 0;
      capi_json::appendBoardStatusHeader(json, b, x, effectiveStatus(i), cn, includeUnsaved);
      stores[i].appendJsonFields(json);
      json += '}';
    }
    json += ']';
  }

  void sendCaps(uint8_t i, uint32_t nowMs) {
    cap::Request r = {};
    r.verb = cap::Verb::kCapsQuery;
    r.capability = cap::Capability::kCaps;
    BoardExtra &x = fExtra[i];
    x.capsClearing = true;
    x.inFlight = InFlight::kCaps;
    if (fClient.send(i, r, nowMs)) {
      x.wantCaps = false;
      x.pingDue = false;
      x.lastPingMs = nowMs;
    } else {
      x.capsClearing = false;
      x.inFlight = InFlight::kNone;
    }
  }

  void sendLightModes(uint8_t i, uint8_t zoneIndex, uint32_t nowMs) {
    cap::Request r = {};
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

  void sendParamOpts(uint8_t i, uint8_t paramIndex, uint32_t nowMs) {
    cap::Request r = {};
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

  void sendTelemList(uint8_t i, uint32_t nowMs) {
    cap::Request r = {};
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
    cap::Request r = {};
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

  void sendNextServoOp(uint8_t i, uint32_t nowMs) {
    if (fTransport.motionStopped()) {
      dropServoMoves();
      dropAxisMotion();
    }
    sendNextOp(i, fServos[i], InFlight::kServoOp, nowMs);
  }

  void sendWifiApStatus(uint8_t i, uint32_t nowMs) {
    cap::Request r = {};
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
    cap::Request r = {};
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
    cap::Request r = {};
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

  void dropAxisMotion() {
    for (uint8_t i = 0; i < fClient.boardCount(); i++) {
      uint8_t n = fAxes[i].dropMotion();
      if (n) log("%s: queued axis moves dropped (%s)", fClient.board(i).id, "motion is stopped");
    }
  }

  void dropServoMoves() {
    for (uint8_t i = 0; i < fClient.boardCount(); i++) {
      uint8_t n = fServos[i].dropMoves();
      if (n) log("%s: queued servo moves dropped (%s)", fClient.board(i).id, "motion is stopped");
    }
  }

  int targetIndex(const char *line) const {
    const char *p = strchr(line, ',');
    if (!p) return -1;
    p++;
    const char *e = strchr(p, ',');
    if (!e) return -1;
    return fClient.find(cap::Span::of(p, (size_t)(e - p)));
  }

  static bool splitFields(const char *line, char (&f)[5][cap::kMaxFirmwareLength + 1]) {
    if (!line) return false;
    uint8_t n = 0;
    size_t len = 0;
    for (const char *p = line;; p++) {
      char c = *p;
      bool end = c == '\0' || c == '\r' || c == '\n';
      if (c == ',' || end) {
        f[n][len] = '\0';
        n++;
        len = 0;
        if (end) break;
        if (n == 5) return false;
        continue;
      }
      if (len >= cap::kMaxFirmwareLength) return false;
      f[n][len++] = c;
    }
    return n == 5 && f[0][0] != '\0';
  }

  static constexpr uint8_t kLogSlots = 12;
  static constexpr uint8_t kMaxLoggedClashes = 16;

  bool hasActivePrefixes(uint8_t i) const {
    return fExtra[i].registered && fExtra[i].capsRead && !fExtra[i].readingCaps();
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
          if (!hasActivePrefixes(k) || !fExtra[k].hasPrefix(px, pxCI)) continue;
          const char *id = fClient.board(k).id;
          size_t n = strlen(id);
          if (pos + n + (pos ? 2 : 0) < sizeof(boards)) {
            if (pos) { boards[pos++] = ','; boards[pos++] = ' '; }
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
    if (fLogCount == kLogSlots) return;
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
  RollCallDedup<kMaxBoards> fRollCallDedup;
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
