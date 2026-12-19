// capi_axes.h
// Amidala's per-board cache and command queue for the Capabilities API
// AXIS capability (v0.5.0): encoder-tracked motors, lifters (periscope),
// and rotary axes.
//
// Pure, heap-free, no Arduino/CAN dependencies.
#pragma once

#include <stdint.h>
#include <string.h>

#include <CapabilitiesAPI.h>

#include "core/json_text.h"

namespace capi_axes {

namespace cap = capabilities;

constexpr uint8_t kMaxAxesPerBoard = 16;
constexpr uint8_t kOpQueueSize = 16;

struct AxisItem {
  uint8_t index;
  char group[cap::kMaxGroupLength + 1];
  char label[cap::kMaxLabelLength + 1];
  cap::AxisUnit unit;
  int32_t min;
  int32_t max;
  bool hasPos;
  int32_t pos;
  cap::AxisState state;
  bool canHome;
  bool canRel;
  bool canVel;
  bool wraps;
  bool isManaged;
};

struct PendingOp {
  uint32_t seq;
  cap::Verb verb;
  uint8_t index;   // 0..254, or kAllItems for '*'
  int32_t target;  // MOVE target, REL delta, or VEL speed (-100..100)
  bool hasSpeed;
  uint8_t speed;   // 0..100 for MOVE/REL
};

struct OpResult {
  uint32_t seq;
  bool ok;
  cap::ErrorReason reason;
  bool timedOut;
  cap::Verb verb;
  uint8_t index;
};

class BoardAxes {
public:
  BoardAxes() { clear(); }

  void clear() {
    fLoaded = false;
    fLoading = false;
    fCount = 0;
    memset(fItems, 0, sizeof(fItems));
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
    memset(fItems, 0, sizeof(fItems));
    fLoading = true;
  }

  void addRecord(const cap::AxisRecord &rec) {
    if (!fLoading || fCount >= kMaxAxesPerBoard) return;
    AxisItem &item = fItems[fCount++];
    item.index = rec.index;
    copySpan(item.group, sizeof(item.group), rec.group);
    copySpan(item.label, sizeof(item.label), rec.label);
    item.unit = rec.unit;
    item.min = rec.min;
    item.max = rec.max;
    item.hasPos = rec.hasPos;
    item.pos = rec.pos;
    item.state = rec.state;
    item.canHome = rec.flags.contains('H');
    item.canRel = rec.flags.contains('R');
    item.canVel = rec.flags.contains('V');
    item.wraps = rec.flags.contains('W');
    item.isManaged = rec.flags.contains('M');
  }

  void finishList(bool ok) {
    fLoading = false;
    if (ok) fLoaded = true;
  }

  bool enqueue(const PendingOp &op) {
    // Coalesce queued MOVE or VEL commands for the same axis so slider drags
    // don't flood the serial/CAN link. Never coalesce REL, HOME, or STOP.
    if (op.verb == cap::Verb::kMove || op.verb == cap::Verb::kVel) {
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

  // Drops every queued motion op (MOVE/REL/VEL/HOME) while keeping STOP ops
  // in order. Records the last dropped op as failed with kStopped.
  uint8_t dropMotion() {
    uint8_t kept = 0, dropped = 0;
    for (uint8_t k = 0; k < fQCount; k++) {
      const PendingOp &op = fQueue[(fQHead + k) % kOpQueueSize];
      if (op.verb == cap::Verb::kMove || op.verb == cap::Verb::kRel ||
          op.verb == cap::Verb::kVel || op.verb == cap::Verb::kHome) {
        dropped++;
        fLastOp = OpResult();
        fLastOp.seq = op.seq;
        fLastOp.ok = false;
        fLastOp.reason = cap::ErrorReason::kStopped;
        fLastOp.verb = op.verb;
        fLastOp.index = op.index;
        continue;
      }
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
    reqOut.capability = cap::Capability::kAxis;
    reqOut.verb = fActiveOp.verb;
    reqOut.hasIndex = true;
    reqOut.index = fActiveOp.index;
    reqOut.target = fActiveOp.target;
    reqOut.hasSpeed = fActiveOp.hasSpeed;
    reqOut.speed = fActiveOp.speed;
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
    } else if (AxisItem *item = findByIndexMut(fActiveOp.index)) {
      applyOpToItem(*item, fActiveOp);
    }
  }

  bool loaded() const { return fLoaded; }
  bool loading() const { return fLoading; }
  uint8_t count() const { return fCount; }
  const AxisItem &item(uint8_t i) const { return fItems[i]; }
  const OpResult &lastOp() const { return fLastOp; }

  const AxisItem *findByIndex(uint8_t index) const {
    for (uint8_t i = 0; i < fCount; i++) {
      if (fItems[i].index == index) return &fItems[i];
    }
    return nullptr;
  }

  static const char *unitName(cap::AxisUnit u) {
    const char *n = cap::axisUnitName(u);
    return (n && *n) ? n : "unknown";
  }

  static const char *stateName(cap::AxisState s) {
    const char *n = cap::axisStateName(s);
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
    case cap::ErrorReason::kStopped: return "board is stopped (emergency stop)";
    case cap::ErrorReason::kInterlock: return "blocked by safety interlock";
    case cap::ErrorReason::kReadonly: return "read-only on this board";
    case cap::ErrorReason::kManaged: return "managed by the board";
    case cap::ErrorReason::kRange: return "value out of range";
    case cap::ErrorReason::kIndex: return "invalid axis index";
    case cap::ErrorReason::kSyntax: return "invalid request syntax";
    default: return "request refused by board";
    }
  }

  // Appends: "loaded":bool,"loading":bool,"lastOp":{...},"axes":[...]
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
    json += "},\"axes\":[";
    for (uint8_t i = 0; i < fCount; i++) {
      const AxisItem &a = fItems[i];
      if (i) json += ',';
      json += "{\"index\":";
      json += String((unsigned)a.index);
      json += ",\"group\":";
      json_text::appendString(json, a.group);
      json += ",\"label\":";
      json_text::appendString(json, a.label);
      json += ",\"unit\":\"";
      json += unitName(a.unit);
      json += "\",\"min\":";
      json += String((long)a.min);
      json += ",\"max\":";
      json += String((long)a.max);
      json += ",\"pos\":";
      json += a.hasPos ? String((long)a.pos) : String("null");
      json += ",\"state\":\"";
      json += stateName(a.state);
      json += "\",\"canHome\":";
      json += a.canHome ? "true" : "false";
      json += ",\"canRel\":";
      json += a.canRel ? "true" : "false";
      json += ",\"canVel\":";
      json += a.canVel ? "true" : "false";
      json += ",\"wraps\":";
      json += a.wraps ? "true" : "false";
      json += ",\"managed\":";
      json += a.isManaged ? "true" : "false";
      json += '}';
    }
    json += ']';
  }

private:
  AxisItem *findByIndexMut(uint8_t index) {
    for (uint8_t i = 0; i < fCount; i++) {
      if (fItems[i].index == index) return &fItems[i];
    }
    return nullptr;
  }

  static void applyOpToItem(AxisItem &item, const PendingOp &op) {
    switch (op.verb) {
    case cap::Verb::kMove:
      item.hasPos = true;
      item.pos = op.target;
      item.state = cap::AxisState::kMoving;
      break;
    case cap::Verb::kRel:
      if (item.hasPos) {
        int64_t next = (int64_t)item.pos + (int64_t)op.target;
        if (item.wraps && item.max > item.min) {
          int64_t span = (int64_t)item.max - (int64_t)item.min;
          next = item.min + (((next - item.min) % span + span) % span);
        } else {
          if (next < item.min) next = item.min;
          if (next > item.max) next = item.max;
        }
        item.pos = (int32_t)next;
      }
      item.state = cap::AxisState::kMoving;
      break;
    case cap::Verb::kVel:
      item.state = (op.target == 0) ? cap::AxisState::kIdle : cap::AxisState::kSpinning;
      break;
    case cap::Verb::kHome:
      if (item.canHome && !item.isManaged) {
        item.state = cap::AxisState::kHoming;
        item.hasPos = true;
        item.pos = item.min;
      }
      break;
    case cap::Verb::kStop:
      item.state = cap::AxisState::kIdle;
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
  uint8_t fCount;
  AxisItem fItems[kMaxAxesPerBoard];
  PendingOp fQueue[kOpQueueSize];
  uint8_t fQHead;
  uint8_t fQCount;
  bool fOpInFlight;
  PendingOp fActiveOp;
  OpResult fLastOp;
};

}  // namespace capi_axes
