// capi_cache.h
// Local persistent cache encoder/decoder for registered Capabilities API
// boards (/capi_cache.txt). Reuses CapabilitiesAPI's formatReply() and
// parseReply() (with CRC-8 checks) so cached capabilities, prefixes, commands,
// servos, axes, lights, telemetry, and params survive reboots with zero wire
// traffic.
//
// Pure, heap-free, no Arduino/hardware dependencies.
#pragma once

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <CapabilitiesAPI.h>

#include "capi/capi_axes.h"
#include "capi/capi_commands.h"
#include "capi/capi_hub_types.h"
#include "capi/capi_lights.h"
#include "capi/capi_params.h"
#include "capi/capi_servos.h"
#include "capi/capi_telem.h"

namespace capi_hub {
namespace capi_cache {

constexpr uint8_t kCapsBit = 1 << 0;
constexpr uint8_t kCmdBit = 1 << 1;
constexpr uint8_t kServoBit = 1 << 2;
constexpr uint8_t kAxisBit = 1 << 3;
constexpr uint8_t kLightBit = 1 << 4;
constexpr uint8_t kTelemBit = 1 << 5;
constexpr uint8_t kParamBit = 1 << 6;

struct BoardStores {
  capi_servos::BoardServos &servos;
  capi_axes::BoardAxes &axes;
  capi_lights::BoardLights &lights;
  capi_telem::BoardTelem &telem;
  capi_params::BoardParams &params;
  capi_commands::BoardCommands &commands;

  void clear() {
    servos.clear();
    axes.clear();
    lights.clear();
    telem.clear();
    params.clear();
    commands.clear();
  }

  void finishIncomplete() {
    if (commands.loading()) commands.finishList(false);
    if (servos.loading()) servos.finishList(false);
    if (axes.loading()) axes.finishList(false);
    if (lights.loading()) lights.finishList(false);
    if (telem.loading()) telem.finishList(false, 0);
    if (params.loading()) params.finishList(false);
  }
};

struct ConstBoardStores {
  const capi_servos::BoardServos &servos;
  const capi_axes::BoardAxes &axes;
  const capi_lights::BoardLights &lights;
  const capi_telem::BoardTelem &telem;
  const capi_params::BoardParams &params;
  const capi_commands::BoardCommands &commands;
};

template <typename Writer>
inline bool writeReplyLine(const cap::Reply &reply, Writer &writeFn) {
  char buf[cap::kReplyBufferSize + 2];
  size_t len = cap::formatReply(reply, buf, sizeof(buf) - 1);
  if (len == 0) return false;
  buf[len++] = '\n';
  return writeFn(buf, len);
}

template <typename Writer>
inline bool writeBoard(const cap::KnownBoard &b, const BoardExtra &x, const ConstBoardStores &s,
                       uint8_t canNode, Writer &writeFn) {
  const char *linkStr = !b.portKnown ? "main"
                      : b.port == kMeshPort ? "mesh"
                      : b.port == kCanPort ? "can"
                                           : "main";
  uint8_t node = (b.portKnown && b.port == kMeshPort && x.meshKnown) ? x.meshNode
               : (b.portKnown && b.port == kCanPort) ? canNode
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

  if (s.commands.loaded()) {
    for (uint8_t c = 0; c < s.commands.count(); c++) {
      const capi_commands::CommandItem &ci = s.commands.item(c);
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
    for (uint8_t a = 0; a < s.commands.argCount(); a++) {
      const capi_commands::CommandArgItem &ai = s.commands.argItem(a);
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

  if (s.servos.loaded()) {
    for (uint8_t idx = 0; idx < s.servos.count(); idx++) {
      const capi_servos::ServoItem &si = s.servos.item(idx);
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

  if (s.axes.loaded()) {
    for (uint8_t a = 0; a < s.axes.count(); a++) {
      const capi_axes::AxisItem &ai = s.axes.item(a);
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

  if (s.lights.loaded()) {
    for (uint8_t z = 0; z < s.lights.count(); z++) {
      const capi_lights::LightItem &zi = s.lights.item(z);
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
    for (uint8_t m = 0; m < s.lights.modeCountTotal(); m++) {
      const capi_lights::LightModeItem &mi = s.lights.modeItem(m);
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

  if (s.telem.loaded()) {
    for (uint8_t t = 0; t < s.telem.count(); t++) {
      const capi_telem::TelemItem &ti = s.telem.item(t);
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

  if (s.params.loaded()) {
    for (uint8_t p = 0; p < s.params.count(); p++) {
      const capi_params::ParamItem &pi = s.params.item(p);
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
    for (uint8_t o = 0; o < s.params.optCountTotal(); o++) {
      const capi_params::ParamOptionItem &oi = s.params.optItem(o);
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
  if (x.capsRead) mask |= kCapsBit;
  if (s.commands.loaded()) mask |= kCmdBit;
  if (s.servos.loaded()) mask |= kServoBit;
  if (s.axes.loaded()) mask |= kAxisBit;
  if (s.lights.loaded()) mask |= kLightBit;
  if (s.telem.loaded()) mask |= kTelemBit;
  if (s.params.loaded()) mask |= kParamBit;
  mw = snprintf(meta, sizeof(meta), "DONE,%s,%u\n", b.id, (unsigned)mask);
  return mw > 0 && (size_t)mw < sizeof(meta) && writeFn(meta, (size_t)mw);
}

inline bool parseLinkLine(const char *body, size_t len, char *idOut, size_t idCap, Port &portOut,
                          uint8_t &nodeOut) {
  char link[8];
  char nodeStr[8];
  cap::FieldReader fr(body, len);
  cap::Span sId, sLink, sNode;
  if (!fr.next(sId) || !fr.next(sLink) || !fr.next(sNode)) return false;
  copySpan(idOut, idCap, sId);
  copySpan(link, sizeof(link), sLink);
  copySpan(nodeStr, sizeof(nodeStr), sNode);
  if (strcmp(link, "mesh") == 0) portOut = kMeshPort;
  else if (strcmp(link, "can") == 0) portOut = kCanPort;
  else if (strcmp(link, "main") == 0) portOut = kMainPort;
  else return false;
  uint32_t node = 0;
  if (cap::parseDecimal(cap::Span::of(nodeStr), 255, node) != cap::NumberStatus::kOk) return false;
  nodeOut = (uint8_t)node;
  return true;
}

inline bool parseDoneLine(const char *body, size_t len, char *idOut, size_t idCap, uint8_t &maskOut) {
  cap::FieldReader fr(body, len);
  cap::Span sId, sMask;
  if (!fr.next(sId) || !fr.next(sMask)) return false;
  uint32_t mask = 0;
  if (cap::parseDecimal(sMask, 255, mask) != cap::NumberStatus::kOk) return false;
  copySpan(idOut, idCap, sId);
  maskOut = (uint8_t)mask;
  return true;
}

inline void applyDoneMask(BoardExtra &x, BoardStores &s, uint8_t mask) {
  if (mask & kCapsBit) {
    x.capsRead = true;
    x.wantCaps = false;
    x.pingDue = false;
    if (x.capabilityVersion("WIFIAP") >= 2) {
      x.wifiAp.wantStatus = false;  // avoid unsolicited boot traffic
    }
  }
  if (mask & kCmdBit) {
    s.commands.finishList(true);
    x.wantCmdList = false;
  }
  if (mask & kServoBit) {
    s.servos.finishList(true);
    x.wantServoList = false;
  }
  if (mask & kAxisBit) {
    s.axes.finishList(true);
    x.wantAxisList = false;
  }
  if (mask & kLightBit) {
    s.lights.finishCacheLoad();
    x.wantLightList = false;
  }
  if (mask & kTelemBit) {
    s.telem.finishList(true, 0);
    x.wantTelemList = false;
  }
  if (mask & kParamBit) {
    s.params.finishCacheLoad();
    x.wantParamList = false;
  }
}

inline bool applyCachedReply(const cap::Reply &reply, BoardExtra &x, BoardStores &s,
                             uint8_t &startedMask) {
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
      if (!x.hasPrefix(px, ci)) {
        uint8_t idx = x.prefixCount++;
        memcpy(x.prefixes[idx], px, sizeof(px));
        x.prefixFlags[idx] = flags;
      }
    }
    return true;
  }
  if (reply.capability == cap::Capability::kCmd) {
    if (!(startedMask & kCmdBit)) {
      s.commands.beginList();
      startedMask |= kCmdBit;
    }
    if (reply.kind == cap::ReplyKind::kRecord) s.commands.addRecord(reply.command);
    else if (reply.kind == cap::ReplyKind::kArg) s.commands.addArg(reply.arg);
    else if (reply.kind == cap::ReplyKind::kDescription && reply.hasIndex)
      s.commands.setDescription(reply.index, reply.text);
    return true;
  }
  if (reply.capability == cap::Capability::kServo && reply.kind == cap::ReplyKind::kRecord) {
    if (!(startedMask & kServoBit)) {
      s.servos.beginList();
      startedMask |= kServoBit;
    }
    s.servos.addRecord(reply.servo);
    return true;
  }
  if (reply.capability == cap::Capability::kAxis && reply.kind == cap::ReplyKind::kRecord) {
    if (!(startedMask & kAxisBit)) {
      s.axes.beginList();
      startedMask |= kAxisBit;
    }
    s.axes.addRecord(reply.axis);
    return true;
  }
  if (reply.capability == cap::Capability::kLight) {
    if (!(startedMask & kLightBit)) {
      s.lights.beginList();
      startedMask |= kLightBit;
    }
    if (reply.kind == cap::ReplyKind::kRecord) s.lights.addRecord(reply.light);
    else if (reply.kind == cap::ReplyKind::kMode) s.lights.addCachedMode(reply.lightMode);
    return true;
  }
  if (reply.capability == cap::Capability::kTelem && reply.kind == cap::ReplyKind::kRecord) {
    if (!(startedMask & kTelemBit)) {
      s.telem.beginList();
      startedMask |= kTelemBit;
    }
    s.telem.addRecord(reply.telem);
    return true;
  }
  if (reply.capability == cap::Capability::kParam) {
    if (!(startedMask & kParamBit)) {
      s.params.beginList();
      startedMask |= kParamBit;
    }
    if (reply.kind == cap::ReplyKind::kRecord) s.params.addRecord(reply.param);
    else if (reply.kind == cap::ReplyKind::kOpt) s.params.addCachedOpt(reply.paramOpt);
    return true;
  }
  return false;
}

}  // namespace capi_cache
}  // namespace capi_hub
