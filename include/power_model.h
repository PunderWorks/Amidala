// power_model.h
// What Amidala knows about each DroidPowerSense (DPS) board, one entry per
// droid power circuit (1 or 2). The protocol is PunderWorks/DroidPowerSense
// docs/firmware-design.md; the field meanings below follow it.
//
// Both links (DroneCAN and serial) feed this one model through apply() and
// addEvent(), so the Power page and the safety reactions
// (power_safety_policy.h) never care which link the data came from. A board
// seen on both links at once shows both, and commands prefer CAN.
//
// Deliberately free of any Arduino dependency so it's unit-testable natively.
#pragma once

#include <stdint.h>
#include <string.h>

namespace dps {

constexpr uint8_t kCircuitCount = 2;
constexpr uint8_t kEventLogSize = 16;
constexpr uint8_t kMaxPresets = 16;
constexpr uint8_t kMaxParams = 16;
constexpr uint8_t kNameLen = 32;       // preset names are uint8[<=31] in DSDL
constexpr uint8_t kParamNameLen = 24;  // longest spec name is 19 chars
// A board is offline after this long without status. Matches DroneCAN's
// NodeStatus offline timeout.
constexpr uint32_t kOfflineMs = 3000;
// A board's default DroneCAN node ID is this + its circuit (61 or 62).
constexpr uint8_t kDefaultNodeBase = 60;
// SERIAL_BAUD's default, for when the board hasn't reported its own.
constexpr uint32_t kDefaultSerialBaud = 115200;

// ---- Status flags (16-bit, the same on CAN and serial) ----------------------

enum StatusFlag : uint16_t {
  kFlagLoadOn             = 1u << 0,
  kFlagCutoff             = 1u << 1,
  kFlagHwFault            = 1u << 2,
  kFlagRegen              = 1u << 3,
  kFlagCutoffPendingRegen = 1u << 4,
  kFlagLowBattWarning     = 1u << 5,
  kFlagLowBattCritical    = 1u << 6,
  kFlagUnconfigured       = 1u << 7,
  kFlagSensorFault        = 1u << 8,
  kFlagCapacityLearned    = 1u << 9,  // the reported capacity was learned this boot
};

// Bits 12-15 of the status flags.
enum class CutoffReason : uint8_t {
  kNone = 0,
  kOvercurrent = 1,
  kLowBattery = 2,
  kCommand = 3,
  kLm5060 = 4,
};

inline uint8_t cutoffReasonCode(uint16_t flags) { return (uint8_t)((flags >> 12) & 0x0F); }

inline const char *cutoffReasonName(uint8_t code) {
  switch (code) {
  case 0: return "none";
  case 1: return "overcurrent";
  case 2: return "low battery";
  case 3: return "command";
  case 4: return "LM5060 fault";
  default: return "unknown";
  }
}

// ---- Events -----------------------------------------------------------------

enum EventCode : uint8_t {
  kEventBoot              = 1,
  kEventOvercurrentCutoff = 2,
  kEventLowBattWarning    = 3,
  kEventLowBattCritical   = 4,
  kEventLowBattRecovered  = 5,
  kEventLowBattCutoff     = 6,
  kEventCommandCutoff     = 7,
  kEventCutoffHeldRegen   = 8,
  kEventHwFault           = 9,
  kEventRestored          = 10,
  kEventPresetChanged     = 11,
};

// The spec's event names, which the serial E line carries. Index = code.
static const char *const kEventNames[] = {
  nullptr,
  "BOOT",
  "OVERCURRENT_CUTOFF",
  "LOW_BATT_WARNING",
  "LOW_BATT_CRITICAL",
  "LOW_BATT_RECOVERED",
  "LOW_BATT_CUTOFF",
  "COMMAND_CUTOFF",
  "CUTOFF_HELD_REGEN",
  "HW_FAULT",
  "RESTORED",
  "PRESET_CHANGED",
};
constexpr uint8_t kEventNameCount = sizeof(kEventNames) / sizeof(kEventNames[0]);

// nullptr for a code this firmware doesn't know (a newer DPS may add some).
inline const char *eventName(uint8_t code) {
  return code < kEventNameCount ? kEventNames[code] : nullptr;
}

inline bool eventFromName(const char *name, uint8_t *code) {
  for (uint8_t i = 1; i < kEventNameCount; i++) {
    if (strcmp(name, kEventNames[i]) == 0) { *code = i; return true; }
  }
  return false;
}

// ---- Links ------------------------------------------------------------------

enum class LinkType : uint8_t { kNone, kCan, kSerial };

// Where a reading came from: a DroneCAN node ID, or a serial slot (1 or 2,
// the dpsport1/dpsport2 settings).
struct LinkRef {
  LinkType type;
  uint8_t id;
};

// ---- Readings ---------------------------------------------------------------

// A field the message didn't carry. Each link message carries a different
// subset (NodeStatus only the flags, CircuitStatus only VOUT and current,
// serial S most of the fast fields...), so apply() updates only the
// fields that are present.
constexpr int32_t kAbsent = INT32_MIN;
// state_of_charge_pct when the board has no preset (127 in DroneCAN, "-" on
// serial).
constexpr int32_t kSocUnknown = 127;

struct Reading {
  uint8_t circuit = 0;  // 1 or 2; anything else is ignored
  int32_t flags = kAbsent;
  int32_t vbatMv = kAbsent;
  int32_t voutMv = kAbsent;
  int32_t currentMa = kAbsent;
  int32_t socPct = kAbsent;  // 0-100 or kSocUnknown
  int32_t presetId = kAbsent;
  int32_t restMv = kAbsent;
  int32_t capacityMah = kAbsent;
  int32_t usedMah = kAbsent;
  int32_t rMohm = kAbsent;
  int32_t boardTempC = kAbsent;
  const char *presetName = nullptr;
};

// ---- Catalog and parameters --------------------------------------------------

enum class Chemistry : uint8_t { kUnknown = 0, kLiIon = 1, kLiPo = 2, kLiFePO4 = 3 };

inline const char *chemistryName(Chemistry c) {
  switch (c) {
  case Chemistry::kLiIon: return "Li-ion";
  case Chemistry::kLiPo: return "LiPo";
  case Chemistry::kLiFePO4: return "LiFePO4";
  default: return "unknown";
  }
}

struct Preset {
  uint8_t id;
  Chemistry chemistry;
  uint8_t cells;
  uint16_t fullMv;
  uint16_t emptyMv;
  char name[kNameLen];
};

struct Param {
  char name[kParamNameLen];
  bool isReal;
  double value;
  double def;
  double min;
  double max;
};

// ---- Per-circuit state --------------------------------------------------------

struct EventEntry {
  uint32_t rxMs;  // Amidala millis() when it arrived
  uint8_t code;
  uint16_t arg;
};

struct CircuitState {
  // Link bookkeeping: last time each link delivered anything, and which node
  // or slot.
  uint32_t lastCanMs = 0;
  uint32_t lastSerialMs = 0;
  uint8_t canNode = 0;
  uint8_t serialSlot = 0;
  bool everSeen = false;
  bool hasCan = false;
  bool hasSerial = false;
  // Set when two boards on the same link claim this circuit (a jumper
  // mistake); holds until kOfflineMs after the last clash.
  bool conflictActive = false;
  uint32_t conflictAtMs = 0;

  int32_t flags = 0;
  int32_t vbatMv = kAbsent;
  int32_t voutMv = kAbsent;
  int32_t currentMa = kAbsent;
  int32_t socPct = kAbsent;
  int32_t presetId = kAbsent;
  int32_t restMv = kAbsent;
  int32_t capacityMah = kAbsent;
  int32_t usedMah = kAbsent;
  int32_t rMohm = kAbsent;
  int32_t boardTempC = kAbsent;
  char presetName[kNameLen] = {0};

  EventEntry events[kEventLogSize] = {};
  uint8_t eventCount = 0;  // valid entries, at most kEventLogSize
  uint8_t eventHead = 0;   // where the next one goes
  uint32_t eventTotal = 0; // all events ever received, for change detection

  Preset presets[kMaxPresets] = {};
  uint8_t presetCount = 0;     // entries received so far
  uint8_t presetExpected = 0;  // the board's count, 0 until known

  Param params[kMaxParams] = {};
  uint8_t paramCount = 0;
  // Every parameter has arrived since the last read began: the board sent
  // its end-of-list marker (serial OK,PARAMS; the empty GetSet reply on CAN).
  bool paramsComplete = false;
};

inline bool hasFlag(const CircuitState &c, uint16_t flag) { return (c.flags & flag) != 0; }

// With BATT_CAPACITY_MAH = 0 the board learns a capacity each boot and reports
// it as the capacity in use, with CAPACITY_LEARNED set. Such a capacity isn't
// the configured one, so the page must not offer it back as a setting.
inline bool capacityLearned(const CircuitState &c) {
  return hasFlag(c, kFlagCapacityLearned) && c.capacityMah > 0;
}

class PowerModel {
public:
  // Valid circuits are 1 and 2; anything else returns nullptr.
  CircuitState *circuit(uint8_t id) {
    return (id >= 1 && id <= kCircuitCount) ? &fCircuits[id - 1] : nullptr;
  }
  const CircuitState *circuit(uint8_t id) const {
    return (id >= 1 && id <= kCircuitCount) ? &fCircuits[id - 1] : nullptr;
  }

  // Records a reading. Returns false (and changes nothing) for an invalid
  // circuit or link.
  bool apply(const Reading &r, LinkRef link, uint32_t nowMs) {
    CircuitState *c = touch(r.circuit, link, nowMs);
    if (!c) return false;
    if (r.flags != kAbsent) c->flags = r.flags & 0xFFFF;
    copyIf(c->vbatMv, r.vbatMv);
    copyIf(c->voutMv, r.voutMv);
    copyIf(c->currentMa, r.currentMa);
    copyIf(c->socPct, r.socPct);
    copyIf(c->restMv, r.restMv);
    copyIf(c->capacityMah, r.capacityMah);
    copyIf(c->usedMah, r.usedMah);
    copyIf(c->rMohm, r.rMohm);
    copyIf(c->boardTempC, r.boardTempC);
    if (r.presetId != kAbsent && r.presetId != c->presetId) {
      c->presetId = r.presetId;
      // A name from an earlier preset no longer applies.
      if (!r.presetName) c->presetName[0] = '\0';
    }
    if (r.presetName) copyName(c->presetName, r.presetName, sizeof(c->presetName));
    return true;
  }

  // Records an event. The same event arriving over both links (code and
  // argument equal, from the other link, within kDuplicateMs) is kept once.
  bool addEvent(uint8_t circuitId, uint8_t code, uint16_t arg, LinkRef link, uint32_t nowMs) {
    CircuitState *c = touch(circuitId, link, nowMs);
    if (!c) return false;
    if (c->eventCount > 0) {
      const EventEntry &last = c->events[(c->eventHead + kEventLogSize - 1) % kEventLogSize];
      if (last.code == code && last.arg == arg && age(nowMs, last.rxMs) < kDuplicateMs &&
          fLastEventLink[circuitId - 1] != link.type) {
        return false;
      }
    }
    fLastEventLink[circuitId - 1] = link.type;
    c->events[c->eventHead] = {nowMs, code, arg};
    c->eventHead = (uint8_t)((c->eventHead + 1) % kEventLogSize);
    if (c->eventCount < kEventLogSize) c->eventCount++;
    c->eventTotal++;
    return true;
  }

  // The i-th most recent event (0 = newest), or nullptr past the end.
  const EventEntry *recentEvent(uint8_t circuitId, uint8_t i) const {
    const CircuitState *c = circuit(circuitId);
    if (!c || i >= c->eventCount) return nullptr;
    return &c->events[(c->eventHead + kEventLogSize - 1 - i) % kEventLogSize];
  }

  // A catalog entry. `count` is the board's preset count (excluding 0,
  // unconfigured). A changed count starts the catalog over.
  bool setPreset(uint8_t circuitId, uint8_t count, const Preset &p) {
    CircuitState *c = circuit(circuitId);
    if (!c || count > kMaxPresets) return false;
    if (count != c->presetExpected) {
      c->presetExpected = count;
      c->presetCount = 0;
    }
    for (uint8_t i = 0; i < c->presetCount; i++) {
      if (c->presets[i].id == p.id) { c->presets[i] = p; return true; }
    }
    if (c->presetCount >= kMaxPresets) return false;
    c->presets[c->presetCount++] = p;
    return true;
  }

  bool catalogComplete(uint8_t circuitId) const {
    const CircuitState *c = circuit(circuitId);
    return c && c->presetExpected > 0 && c->presetCount >= c->presetExpected;
  }

  void clearCatalog(uint8_t circuitId) {
    CircuitState *c = circuit(circuitId);
    if (c) { c->presetCount = 0; c->presetExpected = 0; }
  }

  // A full parameter read is starting: forget the old list, so one the
  // board no longer has doesn't linger.
  void beginParams(uint8_t circuitId) {
    CircuitState *c = circuit(circuitId);
    if (c) { c->paramCount = 0; c->paramsComplete = false; }
  }

  void endParams(uint8_t circuitId) {
    CircuitState *c = circuit(circuitId);
    if (c) c->paramsComplete = true;
  }

  // The DroneCAN node ID the circuit's board uses, or will after its next
  // boot: its CAN_NODE_ID parameter when that's set (1-125), else 60 +
  // circuit (the spec's default). The node seen on the bus wins while the
  // parameter isn't known.
  uint8_t boardNodeId(uint8_t circuitId) const {
    const CircuitState *c = circuit(circuitId);
    if (!c) return 0;
    const Param *p = param(circuitId, "CAN_NODE_ID");
    if (p && p->value >= 1 && p->value <= 125) return (uint8_t)p->value;
    if (!p && c->canNode) return c->canNode;
    return (uint8_t)(kDefaultNodeBase + circuitId);
  }

  // Why giving circuit `circuitId`'s board CAN_NODE_ID = `value` would make
  // two nodes share an ID, or nullptr if it wouldn't. amidalaNode: Amidala's
  // own node ID, or 0 when it isn't on the bus.
  const char *nodeIdClash(uint8_t circuitId, double value, uint8_t amidalaNode) const {
    if (!circuit(circuitId) || value < 0 || value > 125) return nullptr;
    uint8_t id = value >= 1 ? (uint8_t)value : (uint8_t)(kDefaultNodeBase + circuitId);
    if (amidalaNode && id == amidalaNode) return "Amidala uses that node ID";
    for (uint8_t other = 1; other <= kCircuitCount; other++) {
      if (other == circuitId || !circuit(other)->everSeen) continue;
      if (boardNodeId(other) == id) return "the other power board uses that node ID";
    }
    return nullptr;
  }

  // Which board, if any, uses node `id` (for Amidala's own node ID).
  uint8_t circuitUsingNode(uint8_t id) const {
    for (uint8_t c = 1; c <= kCircuitCount; c++) {
      if (circuit(c)->everSeen && boardNodeId(c) == id) return c;
    }
    return 0;
  }

  // Adds or replaces a parameter by name.
  bool setParam(uint8_t circuitId, const Param &p) {
    CircuitState *c = circuit(circuitId);
    if (!c || p.name[0] == '\0') return false;
    for (uint8_t i = 0; i < c->paramCount; i++) {
      if (strcmp(c->params[i].name, p.name) == 0) { c->params[i] = p; return true; }
    }
    if (c->paramCount >= kMaxParams) return false;
    c->params[c->paramCount++] = p;
    return true;
  }

  const Param *param(uint8_t circuitId, const char *name) const {
    const CircuitState *c = circuit(circuitId);
    if (!c) return nullptr;
    for (uint8_t i = 0; i < c->paramCount; i++) {
      if (strcmp(c->params[i].name, name) == 0) return &c->params[i];
    }
    return nullptr;
  }

  bool onlineVia(uint8_t circuitId, LinkType type, uint32_t nowMs) const {
    const CircuitState *c = circuit(circuitId);
    if (!c) return false;
    if (type == LinkType::kCan) return c->hasCan && age(nowMs, c->lastCanMs) < kOfflineMs;
    if (type == LinkType::kSerial) return c->hasSerial && age(nowMs, c->lastSerialMs) < kOfflineMs;
    return false;
  }

  // Milliseconds since `then`. A time slightly ahead of now (touch() stores
  // time 0 as 1) counts as 0, not as a wrapped-around huge age.
  static uint32_t age(uint32_t nowMs, uint32_t then) {
    uint32_t a = nowMs - then;
    return a > 0x80000000u ? 0 : a;
  }

  bool online(uint8_t circuitId, uint32_t nowMs) const {
    return onlineVia(circuitId, LinkType::kCan, nowMs) ||
           onlineVia(circuitId, LinkType::kSerial, nowMs);
  }

  // The link commands for this circuit should go over: CAN when it's up,
  // else serial, else none.
  LinkRef preferredLink(uint8_t circuitId, uint32_t nowMs) const {
    const CircuitState *c = circuit(circuitId);
    if (c && onlineVia(circuitId, LinkType::kCan, nowMs)) return {LinkType::kCan, c->canNode};
    if (c && onlineVia(circuitId, LinkType::kSerial, nowMs)) return {LinkType::kSerial, c->serialSlot};
    return {LinkType::kNone, 0};
  }

  // The lowest known state of charge among online boards, or -1 when none
  // reports one (no boards, or none configured). The droid is as charged as
  // its emptiest pack: what Snips controllers show as the droid battery.
  int lowestSocPct(uint32_t nowMs) const {
    int lowest = -1;
    for (uint8_t id = 1; id <= kCircuitCount; id++) {
      const CircuitState &c = fCircuits[id - 1];
      if (!online(id, nowMs) || c.socPct == kAbsent || c.socPct == kSocUnknown) continue;
      if (lowest < 0 || c.socPct < lowest) lowest = c.socPct;
    }
    return lowest;
  }

  bool conflict(uint8_t circuitId, uint32_t nowMs) const {
    const CircuitState *c = circuit(circuitId);
    return c && c->conflictActive && age(nowMs, c->conflictAtMs) < kOfflineMs;
  }

private:
  static constexpr uint32_t kDuplicateMs = 500;

  static void copyIf(int32_t &dst, int32_t v) {
    if (v != kAbsent) dst = v;
  }

  static void copyName(char *dst, const char *src, size_t size) {
    strncpy(dst, src, size - 1);
    dst[size - 1] = '\0';
  }

  // Marks the circuit seen on `link` and detects two boards claiming it.
  CircuitState *touch(uint8_t circuitId, LinkRef link, uint32_t nowMs) {
    CircuitState *c = circuit(circuitId);
    if (!c) return nullptr;
    if (c->conflictActive && age(nowMs, c->conflictAtMs) >= kOfflineMs)
      c->conflictActive = false;
    if (link.type == LinkType::kCan) {
      if (c->hasCan && c->canNode != link.id && age(nowMs, c->lastCanMs) < kOfflineMs) {
        c->conflictActive = true;
        c->conflictAtMs = nowMs;
      }
      c->hasCan = true;
      c->lastCanMs = nowMs;
      c->canNode = link.id;
    } else if (link.type == LinkType::kSerial) {
      if (c->hasSerial && c->serialSlot != link.id && age(nowMs, c->lastSerialMs) < kOfflineMs) {
        c->conflictActive = true;
        c->conflictAtMs = nowMs;
      }
      c->hasSerial = true;
      c->lastSerialMs = nowMs;
      c->serialSlot = link.id;
    } else {
      return nullptr;
    }
    c->everSeen = true;
    return c;
  }

  CircuitState fCircuits[kCircuitCount];
  LinkType fLastEventLink[kCircuitCount] = {LinkType::kNone, LinkType::kNone};
};

}  // namespace dps
