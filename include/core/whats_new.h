// whats_new.h
// "Updated to X.Y.Z": noticing an update and showing its release notes once.
//
// The board keeps the version it last ran in NVS (src/whats_new.cpp). On a
// boot where that differs from the running version, it was updated (over
// Wi-Fi, USB or the web installer, it doesn't matter how): the notice is
// pending until someone sees it on the update page. The release notes are
// built into the firmware (scripts/release_notes.py), since the droid's
// network has no internet.
//
// Pure, so it's natively testable; the JSON builder relies on String already
// being visible (Arduino's, or arduino_mock.h's in tests).
#pragma once

#include <stdio.h>
#include <string.h>
#include "core/json_text.h"

namespace whats_new {

constexpr size_t kVersionLen = 16;  // "255.255.255" and room to spare

// What NVS holds.
struct Stored {
  char version[kVersionLen] = {};  // the version that last ran; "" before the first
  char from[kVersionLen] = {};     // the version it was updated from; "" if unknown
  bool pending = false;            // the notice hasn't been seen yet
};

inline void copyVersion(char (&out)[kVersionLen], const char *v) {
  strncpy(out, v ? v : "", kVersionLen - 1);
  out[kVersionLen - 1] = '\0';
}

// What to store after booting `current`. The same version keeps whatever
// was there (a notice not yet seen stays pending across restarts). A
// different one is an update. With nothing stored -- the first boot of a
// board, or of the first firmware that keeps this -- the old version is
// unknown, but the notice still shows, so an update onto this firmware gets
// its notes too.
inline Stored onBoot(const Stored &before, const char *current) {
  if (strncmp(before.version, current, kVersionLen - 1) == 0) return before;
  Stored after;
  copyVersion(after.version, current);
  copyVersion(after.from, before.version);
  after.pending = true;
  return after;
}

inline bool same(const Stored &a, const Stored &b) {
  return strcmp(a.version, b.version) == 0 && strcmp(a.from, b.from) == 0 && a.pending == b.pending;
}

// After the update page has shown the notice.
inline Stored seen(const Stored &before) {
  Stored after = before;
  after.pending = false;
  after.from[0] = '\0';
  return after;
}

// GET /api/whatsnew:
//   {"version":"1.5.0","from":"1.4.1","pending":true,"notes":"### Added\n- ..."}
// `notes` is the running version's release notes (Markdown), "" in a build
// that isn't a release.
inline String buildWhatsNewJson(const char *version, const Stored &s, const char *notes) {
  String json;
  json.reserve(96 + strlen(notes ? notes : "") * 11 / 10);
  json += "{\"version\":";
  json_text::appendString(json, version);
  json += ",\"from\":";
  json_text::appendString(json, s.pending ? s.from : "");
  json += ",\"pending\":";
  json += s.pending ? "true" : "false";
  json += ",\"notes\":";
  json_text::appendString(json, notes);
  json += "}";
  return json;
}

}  // namespace whats_new
