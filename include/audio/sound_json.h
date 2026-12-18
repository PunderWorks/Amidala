// sound_json.h
// JSON for GET /api/sounds: what's in the sound library (sound_library.h).
//
//   {"available":true,"root":"/sounds","count":2,"skipped":0,
//    "folders":["happy","sad"],
//    "sounds":[{"folder":"","name":"beep","format":"mp3","bytes":1234},...]}
//
// `folders` lists every folder in /sounds, empty ones too.
//
// `available` is false on boards without Amidala's own audio player (V1,
// V2 Lite), with no sounds. Pure, so it's natively testable; relies on
// String already being visible (Arduino's, or arduino_mock.h's in tests).
#pragma once

#include <stdio.h>
#include "core/json_text.h"
#include "audio/sound_library.h"

inline String buildSoundsJson(const SoundLibrary *lib) {
  String json;
  if (!lib) {
    json = "{\"available\":false,\"root\":\"/sounds\",\"count\":0,\"skipped\":0,\"folders\":[],\"sounds\":[]}";
    return json;
  }
  json.reserve(96 + (size_t)lib->folderCount() * 24 + (size_t)lib->count() * 92);
  char buf[96];
  snprintf(buf, sizeof(buf), "{\"available\":true,\"root\":\"%s\",\"count\":%u,\"skipped\":%u,",
           SoundLibrary::kRoot, (unsigned)lib->count(), (unsigned)lib->skipped());
  json += buf;
  json += "\"folders\":[";
  for (uint16_t i = 0; i < lib->folderCount(); i++) {
    if (i) json += ',';
    json += '"';
    json_text::appendEscaped(json, lib->folderAt(i));
    json += '"';
  }
  json += "],\"sounds\":[";
  for (uint16_t i = 0; i < lib->count(); i++) {
    const SoundEntry &e = lib->at(i);
    if (i) json += ',';
    json += "{\"folder\":\"";
    json_text::appendEscaped(json, e.folder);
    json += "\",\"name\":\"";
    json_text::appendEscaped(json, e.name);
    snprintf(buf, sizeof(buf), "\",\"format\":\"%s\",\"bytes\":%lu,\"duration_ms\":", soundFormatName(e.format),
             (unsigned long)e.bytes);
    json += buf;
    if (e.durationMs > 0) json += String((unsigned long)e.durationMs);
    else json += "null";
    json += '}';
  }
  json += "]}";
  return json;
}
