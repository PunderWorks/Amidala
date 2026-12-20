// capi_params.h
// Amidala's per-board cache and command queue for the Capabilities API
// PARAM capability (v0.5.0): generic typed remote configuration parameters
// (LIST?, OPTS?, SET, SAVE, RESET).
//
// Pure, heap-free, no Arduino/CAN dependencies.
#pragma once

#include <stdint.h>
#include <string.h>

#include <CapabilitiesAPI.h>

#include "core/json_text.h"

namespace capi_params {

namespace cap = capabilities;

constexpr uint8_t kMaxParamsPerBoard = 24;
constexpr uint8_t kMaxParamOptsPerBoard = 64;
constexpr uint8_t kOpQueueSize = 12;

struct ParamItem {
  uint8_t index;
  char group[cap::kMaxGroupLength + 1];
  char key[cap::kMaxKeyLength + 1];
  char label[cap::kMaxLabelLength + 1];
  cap::ParamType type;
  bool isReadonly;
  bool isAdmin;
  bool rebootRequired;
  bool hasMin;
  bool hasMax;
  int32_t min;
  int32_t max;
  uint8_t optCount;
  bool optsLoaded;
  char value[cap::kMaxParamValueLength + 1];
};

struct ParamOptionItem {
  uint8_t paramIndex;
  uint8_t optionIndex;
  char value[cap::kMaxParamValueLength + 1];
};

struct PendingOp {
  uint32_t seq;
  cap::Verb verb;
  uint8_t index;  // 0..254, or kAllItems for RESET *
  char value[cap::kMaxParamValueLength + 1];
};

struct OpResult {
  uint32_t seq;
  bool ok;
  cap::ErrorReason reason;
  bool timedOut;
  cap::Verb verb;
  uint8_t index;
};

class BoardParams {
public:
  BoardParams() { clear(); }

  void clear() {
    fLoaded = false;
    fLoading = false;
    fLoadingOpts = false;
    fLoadingOptsParam = 0;
    fCount = 0;
    fOptCount = 0;
    memset(fItems, 0, sizeof(fItems));
    memset(fOpts, 0, sizeof(fOpts));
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
    fOptCount = 0;
    memset(fItems, 0, sizeof(fItems));
    memset(fOpts, 0, sizeof(fOpts));
    fLoading = true;
    fLoadingOpts = false;
  }

  void addRecord(const cap::ParamRecord &rec) {
    if (!fLoading || fCount >= kMaxParamsPerBoard) return;
    ParamItem &p = fItems[fCount++];
    p.index = rec.index;
    copySpan(p.group, sizeof(p.group), rec.group);
    copySpan(p.key, sizeof(p.key), rec.key);
    copySpan(p.label, sizeof(p.label), rec.label);
    p.type = rec.type;
    p.isReadonly = rec.flags.contains('R');
    p.isAdmin = rec.flags.contains('A');
    p.rebootRequired = rec.flags.contains('B');
    p.hasMin = rec.hasMin;
    p.hasMax = rec.hasMax;
    p.min = rec.min;
    p.max = rec.max;
    p.optCount = rec.optCount;
    p.optsLoaded = (rec.optCount == 0);
    copySpan(p.value, sizeof(p.value), rec.value);
  }

  void finishList(bool ok) {
    fLoading = false;
    if (ok) fLoaded = true;
  }

  bool nextUnloadedOptsParam(uint8_t &paramIdxOut) const {
    for (uint8_t i = 0; i < fCount; i++) {
      if (fItems[i].optCount > 0 && !fItems[i].optsLoaded) {
        paramIdxOut = fItems[i].index;
        return true;
      }
    }
    return false;
  }

  void beginOpts(uint8_t paramIndex) {
    uint8_t kept = 0;
    for (uint8_t i = 0; i < fOptCount; i++) {
      if (fOpts[i].paramIndex != paramIndex) {
        if (kept != i) fOpts[kept] = fOpts[i];
        kept++;
      }
    }
    fOptCount = kept;
    fLoadingOpts = true;
    fLoadingOptsParam = paramIndex;
  }

  void addOpt(const cap::ParamOptionRecord &opt) {
    if (!fLoadingOpts || fOptCount >= kMaxParamOptsPerBoard) return;
    ParamOptionItem &o = fOpts[fOptCount++];
    o.paramIndex = opt.paramIndex;
    o.optionIndex = opt.optionIndex;
    copySpan(o.value, sizeof(o.value), opt.value);
  }

  void addCachedOpt(const cap::ParamOptionRecord &opt) {
    if (fOptCount >= kMaxParamOptsPerBoard) return;
    ParamOptionItem &o = fOpts[fOptCount++];
    o.paramIndex = opt.paramIndex;
    o.optionIndex = opt.optionIndex;
    copySpan(o.value, sizeof(o.value), opt.value);
  }

  void finishCacheLoad() {
    fLoading = false;
    fLoadingOpts = false;
    fLoaded = true;
    for (uint8_t i = 0; i < fCount; i++) {
      fItems[i].optsLoaded = true;
    }
  }

  void finishOpts(bool ok) {
    fLoadingOpts = false;
    if (ParamItem *p = findByIndexMut(fLoadingOptsParam)) {
      (void)ok;
      p->optsLoaded = true;
    }
  }

  bool enqueue(const PendingOp &op) {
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
    reqOut.capability = cap::Capability::kParam;
    reqOut.verb = fActiveOp.verb;
    if (fActiveOp.verb == cap::Verb::kSet) {
      reqOut.hasIndex = true;
      reqOut.index = fActiveOp.index;
      reqOut.text = cap::Span::of(fActiveOp.value, strlen(fActiveOp.value));
    } else if (fActiveOp.verb == cap::Verb::kReset) {
      reqOut.hasIndex = true;
      reqOut.index = fActiveOp.index;
    }
    return true;
  }

  void cancelStart() { fOpInFlight = false; }

  // Returns true if the caller should refresh LIST? (e.g. after RESET).
  bool finishOp(bool ok, cap::ErrorReason reason, bool timedOut, bool &boardDirty) {
    fOpInFlight = false;
    fLastOp.seq = fActiveOp.seq;
    fLastOp.ok = ok;
    fLastOp.reason = reason;
    fLastOp.timedOut = timedOut;
    fLastOp.verb = fActiveOp.verb;
    fLastOp.index = fActiveOp.index;

    if (!ok) return false;
    if (fActiveOp.verb == cap::Verb::kSet) {
      if (ParamItem *p = findByIndexMut(fActiveOp.index)) {
        strncpy(p->value, fActiveOp.value, sizeof(p->value) - 1);
        p->value[sizeof(p->value) - 1] = '\0';
      }
      boardDirty = true;
      return false;
    }
    if (fActiveOp.verb == cap::Verb::kSave) {
      boardDirty = false;
      return false;
    }
    if (fActiveOp.verb == cap::Verb::kReset) {
      boardDirty = true;
      return true;
    }
    return false;
  }

  bool loaded() const { return fLoaded; }
  bool loading() const { return fLoading; }
  uint8_t count() const { return fCount; }
  uint8_t optCountTotal() const { return fOptCount; }
  const ParamOptionItem &optItem(uint8_t i) const { return fOpts[i]; }
  const ParamItem &item(uint8_t i) const { return fItems[i]; }
  const OpResult &lastOp() const { return fLastOp; }

  const ParamItem *findByIndex(uint8_t index) const {
    for (uint8_t i = 0; i < fCount; i++) {
      if (fItems[i].index == index) return &fItems[i];
    }
    return nullptr;
  }

  static const char *typeName(cap::ParamType t) {
    const char *n = cap::paramTypeName(t);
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
    case cap::ErrorReason::kReadonly: return "parameter is read-only";
    case cap::ErrorReason::kRange: return "value out of range";
    case cap::ErrorReason::kIndex: return "invalid parameter index";
    case cap::ErrorReason::kSyntax: return "invalid value format";
    case cap::ErrorReason::kStorage: return "board failed to save";
    default: return "request refused by board";
    }
  }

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
    json += "},\"params\":[";
    for (uint8_t i = 0; i < fCount; i++) {
      const ParamItem &p = fItems[i];
      if (i) json += ',';
      json += "{\"index\":";
      json += String((unsigned)p.index);
      json += ",\"group\":";
      json_text::appendString(json, p.group);
      json += ",\"key\":";
      json_text::appendString(json, p.key);
      json += ",\"label\":";
      json_text::appendString(json, p.label);
      json += ",\"type\":\"";
      json += typeName(p.type);
      json += "\",\"readonly\":";
      json += p.isReadonly ? "true" : "false";
      json += ",\"admin\":";
      json += p.isAdmin ? "true" : "false";
      json += ",\"rebootRequired\":";
      json += p.rebootRequired ? "true" : "false";
      json += ",\"min\":";
      json += p.hasMin ? String((long)p.min) : String("null");
      json += ",\"max\":";
      json += p.hasMax ? String((long)p.max) : String("null");
      json += ",\"optCount\":";
      json += String((unsigned)p.optCount);
      json += ",\"value\":";
      json_text::appendString(json, p.value);
      json += ",\"options\":[";
      bool firstOpt = true;
      for (uint8_t oi = 0; oi < fOptCount; oi++) {
        if (fOpts[oi].paramIndex != p.index) continue;
        if (!firstOpt) json += ',';
        firstOpt = false;
        json_text::appendString(json, fOpts[oi].value);
      }
      json += "]}";
    }
    json += ']';
  }

private:
  ParamItem *findByIndexMut(uint8_t index) {
    for (uint8_t i = 0; i < fCount; i++) {
      if (fItems[i].index == index) return &fItems[i];
    }
    return nullptr;
  }

  static void copySpan(char *out, size_t size, cap::Span s) {
    size_t n = s.size < size - 1 ? s.size : size - 1;
    if (n) memcpy(out, s.data, n);
    out[n] = '\0';
  }

  bool fLoaded;
  bool fLoading;
  bool fLoadingOpts;
  uint8_t fLoadingOptsParam;
  uint8_t fCount;
  uint8_t fOptCount;
  ParamItem fItems[kMaxParamsPerBoard];
  ParamOptionItem fOpts[kMaxParamOptsPerBoard];
  PendingOp fQueue[kOpQueueSize];
  uint8_t fQHead;
  uint8_t fQCount;
  bool fOpInFlight;
  PendingOp fActiveOp;
  OpResult fLastOp;
};

}  // namespace capi_params
