// capi_lights.h
// Amidala's per-board cache and command queue for the Capabilities API
// LIGHT capability (v0.5.0): lighting zones with power/blackout, brightness,
// RGB color, named modes, and random mode selection.
//
// Pure, heap-free, no Arduino/CAN dependencies.
#pragma once

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <CapabilitiesAPI.h>

#include "core/json_text.h"

namespace capi_lights {

namespace cap = capabilities;

constexpr uint8_t kMaxLightZonesPerBoard = 16;
constexpr uint8_t kMaxLightModesPerBoard = 48;
constexpr uint8_t kOpQueueSize = 16;

struct LightItem {
  uint8_t index;
  char group[cap::kMaxGroupLength + 1];
  char label[cap::kMaxLabelLength + 1];
  cap::LightState state;
  bool hasBrightness;
  uint8_t brightness;  // 0..100
  bool hasColor;
  uint32_t color;      // 0x000000..0xFFFFFF
  bool hasMode;
  uint8_t mode;
  uint8_t modeCount;
  bool canPower;
  bool canBright;
  bool canColor;
  bool canMode;
  bool canRandom;
  bool modesLoaded;
};

struct LightModeItem {
  uint8_t zoneIndex;
  uint8_t modeIndex;
  char label[cap::kMaxLabelLength + 1];
};

struct PendingOp {
  uint32_t seq;
  cap::Verb verb;
  uint8_t index;    // 0..254, or kAllItems for '*' (POWER/BRIGHT/COLOR)
  uint8_t value;    // POWER: 0|1, BRIGHT: 0..100, MODE: 0..254
  uint32_t color;   // COLOR: 0x000000..0xFFFFFF
  bool randomMode;  // MODE: R
};

struct OpResult {
  uint32_t seq;
  bool ok;
  cap::ErrorReason reason;
  bool timedOut;
  cap::Verb verb;
  uint8_t index;
};

class BoardLights {
public:
  BoardLights() { clear(); }

  void clear() {
    fLoaded = false;
    fLoading = false;
    fLoadingModes = false;
    fLoadingModesZone = 0;
    fCount = 0;
    fModeCount = 0;
    memset(fItems, 0, sizeof(fItems));
    memset(fModes, 0, sizeof(fModes));
    memset(fQueue, 0, sizeof(fQueue));
    fQHead = 0;
    fQCount = 0;
    fOpInFlight = false;
    memset(&fActiveOp, 0, sizeof(fActiveOp));
    memset(&fLastOp, 0, sizeof(fLastOp));
    fLastOp.ok = true;
  }

  void beginList() {
    fCount = 0;
    fModeCount = 0;
    memset(fItems, 0, sizeof(fItems));
    memset(fModes, 0, sizeof(fModes));
    fLoading = true;
    fLoadingModes = false;
  }

  void addRecord(const cap::LightRecord &rec) {
    if (!fLoading || fCount >= kMaxLightZonesPerBoard) return;
    LightItem &item = fItems[fCount++];
    item.index = rec.index;
    copySpan(item.group, sizeof(item.group), rec.group);
    copySpan(item.label, sizeof(item.label), rec.label);
    item.state = rec.state;
    item.hasBrightness = rec.hasBrightness;
    item.brightness = rec.brightness;
    item.hasColor = rec.hasColor;
    item.color = rec.color & 0xFFFFFFu;
    item.hasMode = rec.hasMode;
    item.mode = rec.mode;
    item.modeCount = rec.modeCount;
    item.canPower = rec.flags.contains('P');
    item.canBright = rec.flags.contains('B');
    item.canColor = rec.flags.contains('C');
    item.canMode = rec.flags.contains('M');
    item.canRandom = rec.flags.contains('R');
    item.modesLoaded = (rec.modeCount == 0);
  }

  void finishList(bool ok) {
    fLoading = false;
    if (ok) fLoaded = true;
  }

  bool nextUnloadedModesZone(uint8_t &zoneIdxOut) const {
    for (uint8_t i = 0; i < fCount; i++) {
      if (fItems[i].modeCount > 0 && !fItems[i].modesLoaded) {
        zoneIdxOut = fItems[i].index;
        return true;
      }
    }
    return false;
  }

  void beginModes(uint8_t zoneIndex) {
    // Drop any previous modes for this zone while keeping other zones intact.
    uint8_t kept = 0;
    for (uint8_t i = 0; i < fModeCount; i++) {
      if (fModes[i].zoneIndex != zoneIndex) {
        if (kept != i) fModes[kept] = fModes[i];
        kept++;
      }
    }
    fModeCount = kept;
    fLoadingModes = true;
    fLoadingModesZone = zoneIndex;
  }

  void addMode(const cap::LightModeRecord &rec) {
    if (!fLoadingModes || fModeCount >= kMaxLightModesPerBoard) return;
    LightModeItem &m = fModes[fModeCount++];
    m.zoneIndex = rec.zoneIndex;
    m.modeIndex = rec.modeIndex;
    copySpan(m.label, sizeof(m.label), rec.label);
  }

  void addCachedMode(const cap::LightModeRecord &rec) {
    if (fModeCount >= kMaxLightModesPerBoard) return;
    LightModeItem &m = fModes[fModeCount++];
    m.zoneIndex = rec.zoneIndex;
    m.modeIndex = rec.modeIndex;
    copySpan(m.label, sizeof(m.label), rec.label);
  }

  void finishCacheLoad() {
    fLoading = false;
    fLoadingModes = false;
    fLoaded = true;
    for (uint8_t i = 0; i < fCount; i++) {
      fItems[i].modesLoaded = true;
    }
  }

  void finishModes(bool ok) {
    fLoadingModes = false;
    if (LightItem *item = findByIndexMut(fLoadingModesZone)) {
      // Mark loaded even on failure so a single bad zone doesn't loop forever.
      (void)ok;
      item->modesLoaded = true;
    }
  }

  bool enqueue(const PendingOp &op) {
    // Coalesce queued BRIGHT and COLOR commands for the same zone so slider
    // and color-picker drags don't flood the link. Never coalesce POWER or MODE.
    if (op.verb == cap::Verb::kBright || op.verb == cap::Verb::kColor) {
      for (uint8_t k = 0; k < fQCount; k++) {
        uint8_t pos = (fQHead + k) % kOpQueueSize;
        if (fQueue[pos].verb == op.verb && fQueue[pos].index == op.index) {
          fQueue[pos] = op;
          return true;
        }
      }
    }
    if (fQCount >= kOpQueueSize) return false;
    uint8_t tail = (fQHead + fQCount) % kOpQueueSize;
    fQueue[tail] = op;
    fQCount++;
    return true;
  }

  bool hasPendingOp() const { return fQCount > 0; }
  bool opInFlight() const { return fOpInFlight; }

  bool startNext(cap::Request &reqOut) {
    if (fQCount == 0 || fOpInFlight) return false;
    fActiveOp = fQueue[fQHead];
    fQHead = (fQHead + 1) % kOpQueueSize;
    fQCount--;
    fOpInFlight = true;

    memset(&reqOut, 0, sizeof(reqOut));
    reqOut.capability = cap::Capability::kLight;
    reqOut.verb = fActiveOp.verb;
    reqOut.hasIndex = true;
    reqOut.index = fActiveOp.index;
    if (fActiveOp.verb == cap::Verb::kPower || fActiveOp.verb == cap::Verb::kBright) {
      reqOut.hasValue = true;
      reqOut.value = fActiveOp.value;
    } else if (fActiveOp.verb == cap::Verb::kColor) {
      reqOut.color = fActiveOp.color & 0xFFFFFFu;
    } else if (fActiveOp.verb == cap::Verb::kMode) {
      reqOut.randomMode = fActiveOp.randomMode;
      if (!fActiveOp.randomMode) {
        reqOut.hasValue = true;
        reqOut.value = fActiveOp.value;
      }
    }
    return true;
  }

  void cancelStart() { fOpInFlight = false; }

  void finishOp(bool ok, cap::ErrorReason reason, bool timedOut) {
    fOpInFlight = false;
    fLastOp.seq = fActiveOp.seq;
    fLastOp.ok = ok;
    fLastOp.reason = reason;
    fLastOp.timedOut = timedOut;
    fLastOp.verb = fActiveOp.verb;
    fLastOp.index = fActiveOp.index;

    if (!ok) return;
    if (fActiveOp.index == cap::kAllItems) {
      for (uint8_t i = 0; i < fCount; i++) applyOpToItem(fItems[i], fActiveOp);
    } else if (LightItem *item = findByIndexMut(fActiveOp.index)) {
      applyOpToItem(*item, fActiveOp);
    }
  }

  bool loaded() const { return fLoaded; }
  bool loading() const { return fLoading; }
  uint8_t count() const { return fCount; }
  const LightItem &item(uint8_t i) const { return fItems[i]; }
  const OpResult &lastOp() const { return fLastOp; }
  uint8_t modeCountTotal() const { return fModeCount; }
  const LightModeItem &modeItem(uint8_t i) const { return fModes[i]; }

  const LightItem *findByIndex(uint8_t index) const {
    for (uint8_t i = 0; i < fCount; i++) {
      if (fItems[i].index == index) return &fItems[i];
    }
    return nullptr;
  }

  static const char *stateName(cap::LightState s) {
    const char *n = cap::lightStateName(s);
    return (n && *n) ? n : "unknown";
  }

  static const char *reasonName(cap::ErrorReason r, bool timedOut) {
    if (timedOut) return "timeout";
    const char *n = cap::errorReasonName(r);
    return (n && *n) ? n : "error";
  }

  static const char *errorMessage(cap::ErrorReason r, bool timedOut) {
    if (timedOut) return "board didn't answer";
    switch (r) {
    case cap::ErrorReason::kReadonly: return "read-only on this board";
    case cap::ErrorReason::kRange: return "value out of range";
    case cap::ErrorReason::kIndex: return "invalid zone index";
    case cap::ErrorReason::kSyntax: return "invalid request syntax";
    case cap::ErrorReason::kUnknown: return "not supported by this zone";
    default: return "request refused by board";
    }
  }

  // Appends: "loaded":bool,"loading":bool,"lastOp":{...},"zones":[...]
  void appendJsonFields(String &json) const {
    json += "\"loaded\":";
    json += fLoaded ? "true" : "false";
    json += ",\"loading\":";
    json += fLoading ? "true" : "false";
    json += ",\"lastOp\":{\"seq\":";
    json += String((unsigned long)fLastOp.seq);
    json += ",\"ok\":";
    json += fLastOp.ok ? "true" : "false";
    json += ",\"reason\":\"";
    if (fLastOp.seq != 0 && !fLastOp.ok) {
      json += reasonName(fLastOp.reason, fLastOp.timedOut);
    }
    json += "\",\"error\":";
    if (fLastOp.seq == 0 || fLastOp.ok) {
      json += "\"\"";
    } else {
      json_text::appendString(json, errorMessage(fLastOp.reason, fLastOp.timedOut));
    }
    json += "},\"zones\":[";
    for (uint8_t i = 0; i < fCount; i++) {
      const LightItem &z = fItems[i];
      if (i) json += ',';
      json += "{\"index\":";
      json += String((unsigned)z.index);
      json += ",\"group\":";
      json_text::appendString(json, z.group);
      json += ",\"label\":";
      json_text::appendString(json, z.label);
      json += ",\"state\":\"";
      json += stateName(z.state);
      json += "\",\"brightness\":";
      json += z.hasBrightness ? String((unsigned)z.brightness) : String("null");
      json += ",\"color\":";
      if (z.hasColor) {
        char hex[8];
        snprintf(hex, sizeof(hex), "%06X", (unsigned)(z.color & 0xFFFFFFu));
        json_text::appendString(json, hex);
      } else {
        json += "null";
      }
      json += ",\"mode\":";
      json += z.hasMode ? String((unsigned)z.mode) : String("null");
      json += ",\"modeCount\":";
      json += String((unsigned)z.modeCount);
      json += ",\"canPower\":";
      json += z.canPower ? "true" : "false";
      json += ",\"canBright\":";
      json += z.canBright ? "true" : "false";
      json += ",\"canColor\":";
      json += z.canColor ? "true" : "false";
      json += ",\"canMode\":";
      json += z.canMode ? "true" : "false";
      json += ",\"canRandom\":";
      json += z.canRandom ? "true" : "false";
      json += ",\"modes\":[";
      bool firstMode = true;
      for (uint8_t m = 0; m < fModeCount; m++) {
        if (fModes[m].zoneIndex != z.index) continue;
        if (!firstMode) json += ',';
        firstMode = false;
        json += "{\"index\":";
        json += String((unsigned)fModes[m].modeIndex);
        json += ",\"label\":";
        json_text::appendString(json, fModes[m].label);
        json += '}';
      }
      json += "]}";
    }
    json += ']';
  }

private:
  LightItem *findByIndexMut(uint8_t index) {
    for (uint8_t i = 0; i < fCount; i++) {
      if (fItems[i].index == index) return &fItems[i];
    }
    return nullptr;
  }

  static void applyOpToItem(LightItem &item, const PendingOp &op) {
    switch (op.verb) {
    case cap::Verb::kPower:
      if (item.canPower || op.index != cap::kAllItems) {
        item.state = op.value ? cap::LightState::kOn : cap::LightState::kOff;
      }
      break;
    case cap::Verb::kBright:
      if (item.canBright || op.index != cap::kAllItems) {
        item.hasBrightness = true;
        item.brightness = op.value;
        if (op.value > 0 && item.state == cap::LightState::kOff) {
          item.state = cap::LightState::kOn;
        }
      }
      break;
    case cap::Verb::kColor:
      if (item.canColor || op.index != cap::kAllItems) {
        item.hasColor = true;
        item.color = op.color & 0xFFFFFFu;
      }
      break;
    case cap::Verb::kMode:
      if (!op.randomMode) {
        item.hasMode = true;
        item.mode = op.value;
      }
      if (item.state == cap::LightState::kOff) {
        item.state = cap::LightState::kOn;
      }
      break;
    default:
      break;
    }
  }

  static void copySpan(char *out, size_t size, cap::Span s) {
    size_t n = s.size < size - 1 ? s.size : size - 1;
    if (n) memcpy(out, s.data, n);
    out[n] = '\0';
  }

  bool fLoaded;
  bool fLoading;
  bool fLoadingModes;
  uint8_t fLoadingModesZone;
  uint8_t fCount;
  uint8_t fModeCount;
  LightItem fItems[kMaxLightZonesPerBoard];
  LightModeItem fModes[kMaxLightModesPerBoard];
  PendingOp fQueue[kOpQueueSize];
  uint8_t fQHead;
  uint8_t fQCount;
  bool fOpInFlight;
  PendingOp fActiveOp;
  OpResult fLastOp;
};

}  // namespace capi_lights
