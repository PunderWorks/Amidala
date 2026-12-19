// capi_telem.h
// Amidala's per-board cache for the Capabilities API TELEM capability (v0.5.0):
// read-only live telemetry channels, sensor readings, switch inputs, and
// fault/warning indicators (F/W flags), updated via LIST? and compact POLL?/VAL.
//
// Pure, heap-free, no Arduino/CAN dependencies.
#pragma once

#include <stdint.h>
#include <string.h>

#include <CapabilitiesAPI.h>

#include "core/json_text.h"

namespace capi_telem {

namespace cap = capabilities;

constexpr uint8_t kMaxTelemPerBoard = 24;
constexpr uint32_t kMinPollIntervalMs = 2000;

struct TelemItem {
  uint8_t index;
  char group[cap::kMaxGroupLength + 1];
  char key[cap::kMaxKeyLength + 1];
  char label[cap::kMaxLabelLength + 1];
  cap::TelemType type;
  char unit[cap::kMaxTelemUnitLength + 1];
  char value[cap::kMaxTelemValueLength + 1];
  bool fault;
  bool warn;
};

class BoardTelem {
public:
  BoardTelem() { clear(); }

  void clear() {
    fLoaded = false;
    fLoading = false;
    fPolling = false;
    fHasPolled = false;
    fLastPollMs = 0;
    fCount = 0;
    memset(fItems, 0, sizeof(fItems));
  }

  void beginList() {
    fCount = 0;
    memset(fItems, 0, sizeof(fItems));
    fLoading = true;
  }

  void addRecord(const cap::TelemRecord &rec) {
    if (!fLoading || fCount >= kMaxTelemPerBoard) return;
    TelemItem &item = fItems[fCount++];
    item.index = rec.index;
    copySpan(item.group, sizeof(item.group), rec.group);
    copySpan(item.key, sizeof(item.key), rec.key);
    copySpan(item.label, sizeof(item.label), rec.label);
    item.type = rec.type;
    copySpan(item.unit, sizeof(item.unit), rec.unit);
    copySpan(item.value, sizeof(item.value), rec.value);
    item.fault = rec.flags.contains('F');
    item.warn = rec.flags.contains('W');
  }

  void finishList(bool ok, uint32_t nowMs) {
    fLoading = false;
    if (ok) {
      fLoaded = true;
      fHasPolled = true;
      fLastPollMs = nowMs;
    }
  }

  void beginPoll() { fPolling = true; }

  void applyVal(const cap::TelemValRecord &val) {
    for (uint8_t i = 0; i < fCount; i++) {
      if (fItems[i].index == val.index) {
        fItems[i].fault = val.flags.contains('F');
        fItems[i].warn = val.flags.contains('W');
        copySpan(fItems[i].value, sizeof(fItems[i].value), val.value);
        return;
      }
    }
  }

  void finishPoll(bool ok, uint32_t nowMs) {
    fPolling = false;
    if (ok) {
      fHasPolled = true;
      fLastPollMs = nowMs;
    }
  }

  // Rollover-safe rate limit: returns true if enough time passed since the
  // last poll/list (or if we have never polled yet).
  bool canPoll(uint32_t nowMs, uint32_t minIntervalMs = kMinPollIntervalMs) const {
    if (!fHasPolled) return true;
    return (uint32_t)(nowMs - fLastPollMs) >= minIntervalMs;
  }

  bool loaded() const { return fLoaded; }
  bool loading() const { return fLoading; }
  bool polling() const { return fPolling; }
  bool hasPolled() const { return fHasPolled; }
  uint32_t lastPollMs() const { return fLastPollMs; }
  uint8_t count() const { return fCount; }
  const TelemItem &item(uint8_t i) const { return fItems[i]; }

  uint8_t faultCount() const {
    uint8_t n = 0;
    for (uint8_t i = 0; i < fCount; i++) if (fItems[i].fault) n++;
    return n;
  }

  uint8_t warnCount() const {
    uint8_t n = 0;
    for (uint8_t i = 0; i < fCount; i++) if (fItems[i].warn) n++;
    return n;
  }

  static const char *typeName(cap::TelemType t) {
    const char *n = cap::telemTypeName(t);
    return (n && *n) ? n : "unknown";
  }

  // Appends: "loaded":bool,"loading":bool,"faults":n,"warnings":n,"channels":[...]
  void appendJsonFields(String &json) const {
    json += "\"loaded\":";
    json += fLoaded ? "true" : "false";
    json += ",\"loading\":";
    json += (fLoading || fPolling) ? "true" : "false";
    json += ",\"faults\":";
    json += String((unsigned)faultCount());
    json += ",\"warnings\":";
    json += String((unsigned)warnCount());
    json += ",\"channels\":[";
    for (uint8_t i = 0; i < fCount; i++) {
      const TelemItem &c = fItems[i];
      if (i) json += ',';
      json += "{\"index\":";
      json += String((unsigned)c.index);
      json += ",\"group\":";
      json_text::appendString(json, c.group);
      json += ",\"key\":";
      json_text::appendString(json, c.key);
      json += ",\"label\":";
      json_text::appendString(json, c.label);
      json += ",\"type\":\"";
      json += typeName(c.type);
      json += "\",\"unit\":";
      json_text::appendString(json, c.unit);
      json += ",\"value\":";
      json_text::appendString(json, c.value);
      json += ",\"fault\":";
      json += c.fault ? "true" : "false";
      json += ",\"warn\":";
      json += c.warn ? "true" : "false";
      json += '}';
    }
    json += ']';
  }

private:
  static void copySpan(char *out, size_t size, cap::Span s) {
    size_t n = s.size < size - 1 ? s.size : size - 1;
    if (n) memcpy(out, s.data, n);
    out[n] = '\0';
  }

  bool fLoaded;
  bool fLoading;
  bool fPolling;
  bool fHasPolled;
  uint32_t fLastPollMs;
  uint8_t fCount;
  TelemItem fItems[kMaxTelemPerBoard];
};

}  // namespace capi_telem
