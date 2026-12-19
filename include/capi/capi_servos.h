// capi_servos.h
// Amidala's per-board cache and command queue for the Capabilities API
// SERVO capability (#359).
//
// Each registered board with the SERVO capability gets a BoardServos entry:
// - Stores up to kMaxServosPerBoard servos read from SERVO,LIST?.
// - Tracks per-servo readonly fields learned from ERR readonly, preserved
//   across list re-reads.
// - Queues serialized write/move requests (one CAPI request in flight per
//   board at a time), coalescing rapid slider moves for the same servo.
// - Updates cached values immediately on SET OK, tracks board dirty/unsaved
//   state across SET/SAVE, and triggers a list reload on RESET OK.
//
// Pure, heap-free, no Arduino/CAN dependencies.
#pragma once

#include <stdint.h>
#include <string.h>

#include <CapabilitiesAPI.h>

#include "core/json_text.h"
#include "servos/servo_store.h"

namespace capi_servos {

namespace cap = capabilities;

constexpr uint8_t kMaxServosPerBoard = 32;
constexpr uint8_t kOpQueueSize = 24;

struct ServoItem {
  uint8_t index;
  char channel[cap::kMaxChannelLength + 1];
  char group[cap::kMaxGroupLength + 1];
  char label[cap::kMaxLabelLength + 1];
  uint16_t closedUs;
  uint16_t openUs;
  uint16_t speedMs;
  bool hasAccel;
  uint8_t accel;
  bool isPanel;
  bool isManaged;
  cap::ServoState state;
  uint8_t readonlyMask;
};

struct PendingOp {
  uint32_t seq;
  cap::Verb verb;
  bool hasIndex;
  uint8_t index;
  uint32_t mask;
  cap::ServoField field;
  bool hasValue;
  uint16_t value;
  cap::MoveUnit unit;
  bool hasMs;
  uint16_t ms;
  cap::MoveEasing easing;
  char text[cap::kMaxGroupLength + 1];
};

struct OpResult {
  uint32_t seq;
  bool ok;
  cap::ErrorReason reason;
  bool timedOut;
  cap::Verb verb;
  uint8_t index;
  cap::ServoField field;
};

class BoardServos {
public:
  BoardServos() { clear(); }

  void clear() {
    fLoaded = false;
    fLoading = false;
    fCount = 0;
    memset(fItems, 0, sizeof(fItems));
    memset(fSavedReadonly, 0, sizeof(fSavedReadonly));
    memset(fQueue, 0, sizeof(fQueue));
    fQHead = 0;
    fQCount = 0;
    fOpInFlight = false;
    fMovesUnsupported = false;
    fEasingUnsupported = false;
    memset(&fActiveOp, 0, sizeof(fActiveOp));
    memset(&fLastOp, 0, sizeof(fLastOp));
    fLastOp.ok = true;
  }

  void resetCompatFlags() {
    fMovesUnsupported = false;
    fEasingUnsupported = false;
  }

  bool movesUnsupported() const { return fMovesUnsupported; }
  bool easingUnsupported() const { return fEasingUnsupported; }

  void beginList() {
    for (uint8_t i = 0; i < fCount; i++) {
      if (fItems[i].index < kMaxServosPerBoard) {
        fSavedReadonly[fItems[i].index] = fItems[i].readonlyMask;
      }
    }
    fCount = 0;
    memset(fItems, 0, sizeof(fItems));
    fLoading = true;
  }

  void addRecord(const cap::ServoRecord &rec) {
    if (!fLoading || fCount >= kMaxServosPerBoard) return;
    ServoItem &item = fItems[fCount++];
    item.index = rec.index;
    copySpan(item.channel, sizeof(item.channel), rec.channel);
    copySpan(item.group, sizeof(item.group), rec.group);
    copySpan(item.label, sizeof(item.label), rec.label);
    item.closedUs = rec.closedUs;
    item.openUs = rec.openUs;
    item.speedMs = rec.speedMs;
    item.hasAccel = rec.hasAccel;
    item.accel = rec.accel;
    item.isPanel = rec.flags.contains('P');
    item.isManaged = rec.flags.contains('M');
    item.state = rec.state;
    item.readonlyMask = rec.index < kMaxServosPerBoard ? fSavedReadonly[rec.index] : 0;
  }

  void finishList(bool ok) {
    fLoading = false;
    if (ok) fLoaded = true;
  }

  bool enqueue(const PendingOp &op) {
    // Coalesce queued slider/button moves for the same servo index or mask so fast
    // drags don't flood the serial/CAN link with stale intermediate positions.
    if (op.verb == cap::Verb::kMove && op.hasIndex) {
      for (uint8_t k = 0; k < fQCount; k++) {
        uint8_t pos = (fQHead + k) % kOpQueueSize;
        if (fQueue[pos].verb == cap::Verb::kMove && fQueue[pos].hasIndex &&
            fQueue[pos].index == op.index) {
          fQueue[pos] = op;
          return true;
        }
      }
    } else if (op.verb == cap::Verb::kMoves && op.mask != 0) {
      for (uint8_t k = 0; k < fQCount; k++) {
        uint8_t pos = (fQHead + k) % kOpQueueSize;
        if (fQueue[pos].verb == cap::Verb::kMoves && fQueue[pos].mask == op.mask) {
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

  // Drops every queued MOVE / MOVES (an e-stop or power stop): other ops stay, in
  // order. The last one dropped is reported as failed with "stopped".
  // Returns how many were dropped.
  uint8_t dropMoves() {
    uint8_t kept = 0, dropped = 0;
    for (uint8_t k = 0; k < fQCount; k++) {
      const PendingOp &op = fQueue[(fQHead + k) % kOpQueueSize];
      if (op.verb == cap::Verb::kMove || op.verb == cap::Verb::kMoves) {
        dropped++;
        fLastOp = OpResult();
        fLastOp.seq = op.seq;
        fLastOp.ok = false;
        fLastOp.reason = cap::ErrorReason::kStopped;
        fLastOp.verb = op.verb;
        fLastOp.index = op.hasIndex ? op.index : 0;
        continue;
      }
      // kept <= k, so this never overwrites an op not yet looked at.
      fQueue[(fQHead + kept) % kOpQueueSize] = op;
      kept++;
    }
    fQCount = kept;
    return dropped;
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
    reqOut.capability = cap::Capability::kServo;
    reqOut.verb = fActiveOp.verb;
    reqOut.hasIndex = fActiveOp.hasIndex;
    reqOut.index = fActiveOp.index;
    reqOut.mask = fActiveOp.mask;
    reqOut.field = fActiveOp.field;
    reqOut.hasValue = fActiveOp.hasValue;
    reqOut.value = fActiveOp.value;
    reqOut.unit = fActiveOp.unit;
    reqOut.hasMs = fActiveOp.hasMs;
    reqOut.ms = fActiveOp.ms;
    reqOut.easing = fEasingUnsupported ? cap::MoveEasing::kLinear : fActiveOp.easing;
    if (fActiveOp.verb == cap::Verb::kSet &&
        (fActiveOp.field == cap::ServoField::kLabel || fActiveOp.field == cap::ServoField::kGroup)) {
      reqOut.text = cap::Span::of(fActiveOp.text);
    }
    return true;
  }

  void cancelStart() { fOpInFlight = false; }

  void finishOp(bool ok, cap::ErrorReason reason, bool timedOut, bool &boardDirty, bool &wantReload) {
    fOpInFlight = false;
    fLastOp.seq = fActiveOp.seq;
    fLastOp.ok = ok;
    fLastOp.reason = reason;
    fLastOp.timedOut = timedOut;
    fLastOp.verb = fActiveOp.verb;
    fLastOp.index = fActiveOp.hasIndex ? fActiveOp.index : 0;
    fLastOp.field = fActiveOp.field;

    if (ok) {
      if (fActiveOp.verb == cap::Verb::kSet && fActiveOp.hasIndex) {
        boardDirty = true;
        ServoItem *item = findByIndexMut(fActiveOp.index);
        if (item) applySetToItem(*item, fActiveOp);
      } else if (fActiveOp.verb == cap::Verb::kSave) {
        boardDirty = false;
      } else if (fActiveOp.verb == cap::Verb::kReset) {
        wantReload = true;
      }
      return;
    }

    if (!timedOut) {
      if (fActiveOp.verb == cap::Verb::kMoves && reason == cap::ErrorReason::kSyntax &&
          fActiveOp.easing != cap::MoveEasing::kLinear && !fEasingUnsupported) {
        fEasingUnsupported = true;
        PendingOp retry = fActiveOp;
        retry.easing = cap::MoveEasing::kLinear;
        enqueue(retry);
        return;
      }
      if (fActiveOp.verb == cap::Verb::kMoves &&
          (reason == cap::ErrorReason::kUnknown || reason == cap::ErrorReason::kSyntax)) {
        fMovesUnsupported = true;
        cap::MoveEasing ease = fEasingUnsupported ? cap::MoveEasing::kLinear : fActiveOp.easing;
        for (uint8_t bit = 0; bit < 32; bit++) {
          if ((fActiveOp.mask & (1u << bit)) == 0) continue;
          PendingOp single = {};
          single.seq = fActiveOp.seq;
          single.verb = cap::Verb::kMove;
          single.hasIndex = true;
          single.index = bit;
          single.hasValue = fActiveOp.hasValue;
          single.value = fActiveOp.value;
          single.unit = fActiveOp.unit;
          single.hasMs = fActiveOp.hasMs;
          single.ms = fActiveOp.ms;
          single.easing = ease;
          if (!enqueue(single)) break;
        }
        return;
      }
      if (fActiveOp.verb == cap::Verb::kMove && reason == cap::ErrorReason::kSyntax &&
          fActiveOp.easing != cap::MoveEasing::kLinear && !fEasingUnsupported) {
        fEasingUnsupported = true;
        PendingOp retry = fActiveOp;
        retry.easing = cap::MoveEasing::kLinear;
        enqueue(retry);
        return;
      }
    }

    if (!timedOut && fActiveOp.verb == cap::Verb::kSet && reason == cap::ErrorReason::kReadonly &&
        fActiveOp.hasIndex) {
      uint8_t bit = fieldBit(fActiveOp.field);
      if (fActiveOp.index < kMaxServosPerBoard) fSavedReadonly[fActiveOp.index] |= bit;
      ServoItem *item = findByIndexMut(fActiveOp.index);
      if (item) item->readonlyMask |= bit;
    }
  }

  bool loaded() const { return fLoaded; }
  bool loading() const { return fLoading; }
  uint8_t count() const { return fCount; }
  const ServoItem &item(uint8_t i) const { return fItems[i]; }
  const OpResult &lastOp() const { return fLastOp; }

  const ServoItem *findByIndex(uint8_t index) const {
    for (uint8_t i = 0; i < fCount; i++) {
      if (fItems[i].index == index) return &fItems[i];
    }
    return nullptr;
  }

  static uint8_t fieldBit(cap::ServoField f) { return (uint8_t)(1u << (uint8_t)f); }

  static const char *stateName(cap::ServoState s) {
    switch (s) {
    case cap::ServoState::kIdle: return "idle";
    case cap::ServoState::kMoving: return "moving";
    case cap::ServoState::kHeld: return "held";
    case cap::ServoState::kFault: return "fault";
    default: return "unknown";
    }
  }

  static const char *reasonName(cap::ErrorReason r, bool timedOut) {
    if (timedOut) return "timeout";
    switch (r) {
    case cap::ErrorReason::kStopped: return "stopped";
    case cap::ErrorReason::kReadonly: return "readonly";
    case cap::ErrorReason::kManaged: return "managed";
    case cap::ErrorReason::kRange: return "range";
    case cap::ErrorReason::kIndex: return "index";
    case cap::ErrorReason::kStorage: return "storage";
    case cap::ErrorReason::kSyntax: return "syntax";
    default: return "error";
    }
  }

  static const char *errorMessage(cap::ErrorReason r, bool timedOut) {
    if (timedOut) return "board didn't answer";
    switch (r) {
    case cap::ErrorReason::kStopped: return "board is stopped (emergency stop)";
    case cap::ErrorReason::kReadonly: return "read-only on this board";
    case cap::ErrorReason::kManaged: return "managed by the board";
    case cap::ErrorReason::kRange: return "value out of range";
    case cap::ErrorReason::kIndex: return "invalid servo index";
    case cap::ErrorReason::kStorage: return "board couldn't save to storage";
    case cap::ErrorReason::kSyntax: return "invalid request syntax";
    default: return "request refused by board";
    }
  }

  // Appends: "loaded":bool,"loading":bool,"lastOp":{...},"servos":[...]
  void appendJsonFields(String &json, const char *boardId = nullptr,
                        const servo_store::ServoStore *store = nullptr) const {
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
    json += "},\"servos\":[";
    for (uint8_t i = 0; i < fCount; i++) {
      const ServoItem &s = fItems[i];
      const servo_store::LabelOverride *ov =
          (store && boardId) ? store->findOverride(boardId, s.index) : nullptr;
      const bool hasGroupOv = ov && ov->group[0] != '\0';
      const bool hasLabelOv = ov && ov->label[0] != '\0';
      const char *effGroup = hasGroupOv ? ov->group : s.group;
      const char *effLabel = hasLabelOv ? ov->label : s.label;
      if (i) json += ',';
      json += "{\"index\":";
      json += String((unsigned)s.index);
      json += ",\"channel\":";
      json_text::appendString(json, s.channel);
      json += ",\"group\":";
      json_text::appendString(json, effGroup);
      json += ",\"label\":";
      json_text::appendString(json, effLabel);
      json += ",\"orig_group\":";
      json_text::appendString(json, s.group);
      json += ",\"orig_label\":";
      json_text::appendString(json, s.label);
      json += ",\"group_override\":";
      json += hasGroupOv ? "true" : "false";
      json += ",\"label_override\":";
      json += hasLabelOv ? "true" : "false";
      json += ",\"closed\":";
      json += String((unsigned)s.closedUs);
      json += ",\"open\":";
      json += String((unsigned)s.openUs);
      json += ",\"speed\":";
      json += String((unsigned)s.speedMs);
      json += ",\"accel\":";
      json += s.hasAccel ? String((unsigned)s.accel) : String("null");
      json += ",\"panel\":";
      json += s.isPanel ? "true" : "false";
      json += ",\"managed\":";
      json += s.isManaged ? "true" : "false";
      json += ",\"state\":\"";
      json += stateName(s.state);
      json += "\",\"readonly\":[";
      static const cap::ServoField kFields[] = {
          cap::ServoField::kClosed, cap::ServoField::kOpen,  cap::ServoField::kSpeed,
          cap::ServoField::kAccel,  cap::ServoField::kLabel, cap::ServoField::kGroup,
      };
      bool firstRo = true;
      for (cap::ServoField f : kFields) {
        if ((s.readonlyMask & fieldBit(f)) == 0) continue;
        if (!firstRo) json += ',';
        firstRo = false;
        json_text::appendString(json, cap::servoFieldName(f));
      }
      json += "]}";
    }
    json += "]";
  }

private:
  ServoItem *findByIndexMut(uint8_t index) {
    for (uint8_t i = 0; i < fCount; i++) {
      if (fItems[i].index == index) return &fItems[i];
    }
    return nullptr;
  }

  static void applySetToItem(ServoItem &item, const PendingOp &op) {
    switch (op.field) {
    case cap::ServoField::kClosed:
      item.closedUs = op.value;
      break;
    case cap::ServoField::kOpen:
      item.openUs = op.value;
      break;
    case cap::ServoField::kSpeed:
      item.speedMs = op.value;
      break;
    case cap::ServoField::kAccel:
      item.hasAccel = op.hasValue;
      item.accel = op.hasValue ? (uint8_t)op.value : 0;
      break;
    case cap::ServoField::kLabel:
      strncpy(item.label, op.text, sizeof(item.label) - 1);
      item.label[sizeof(item.label) - 1] = '\0';
      break;
    case cap::ServoField::kGroup:
      strncpy(item.group, op.text, sizeof(item.group) - 1);
      item.group[sizeof(item.group) - 1] = '\0';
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
  uint8_t fCount;
  ServoItem fItems[kMaxServosPerBoard];
  uint8_t fSavedReadonly[kMaxServosPerBoard];
  PendingOp fQueue[kOpQueueSize];
  uint8_t fQHead;
  uint8_t fQCount;
  bool fOpInFlight;
  bool fMovesUnsupported;
  bool fEasingUnsupported;
  PendingOp fActiveOp;
  OpResult fLastOp;
};

}  // namespace capi_servos
