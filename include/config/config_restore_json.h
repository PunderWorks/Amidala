// config_restore_json.h
// JSON for POST /api/configfile: what checking a config.txt being restored
// found (config_restore.h).
//
//   {"ok":false,"canForce":true,"tooBig":false,"outOfMemory":false,"settings":120,
//    "accepted":118,"problemCount":2,
//    "problems":[{"line":7,"why":"rejected","text":"domespeed=fast"},...]}
//
// `problems` holds the first config_restore::kMaxProblems; problemCount
// counts them all. Pure, so it's natively testable; relies on String already
// being visible (Arduino's, or arduino_mock.h's in tests).
#pragma once

#include <stdio.h>
#include "config/config_restore.h"
#include "core/json_text.h"

namespace config_restore {

inline const char *whyName(Why w) {
  switch (w) {
    case Why::kRejected: return "rejected";
    case Why::kTooLong: return "tooLong";
  }
  return "rejected";
}

inline String buildReportJson(const Report &r) {
  String json;
  json.reserve(160 + (size_t)r.shown * (kProblemTextLen + 40));
  char buf[224];
  snprintf(buf, sizeof(buf),
           "{\"ok\":%s,\"canForce\":%s,\"tooBig\":%s,\"outOfMemory\":%s,\"settings\":%lu,"
           "\"accepted\":%lu,\"problemCount\":%lu,\"problems\":[",
           r.ok() ? "true" : "false", r.canForce() ? "true" : "false", r.tooBig ? "true" : "false",
           r.outOfMemory ? "true" : "false", (unsigned long)r.settings,
           (unsigned long)r.accepted, (unsigned long)r.problemCount);
  json += buf;
  for (int i = 0; i < r.shown; i++) {
    const Problem &p = r.problems[i];
    if (i) json += ',';
    snprintf(buf, sizeof(buf), "{\"line\":%lu,\"why\":\"%s\",\"text\":",
             (unsigned long)p.line, whyName(p.why));
    json += buf;
    json_text::appendString(json, p.text);
    json += '}';
  }
  json += "]}";
  return json;
}

}  // namespace config_restore
