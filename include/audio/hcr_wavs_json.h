// hcr_wavs_json.h
// JSON for GET /api/hcr/wavs: the WAV files on the HCR vocalizer's SD card
// (hcr_wav_list.h).
//
//   {"available":true,"state":"done","truncated":false,"count":1,
//    "wavs":[{"n":12,"ms":1500,"name":"0012 beep.wav"}]}
//
// `available` is false while the HCR isn't the audio board. `ms` is -1 when
// the HCR couldn't read the file's length. Pure, so it's natively testable;
// relies on String already being visible (Arduino's, or arduino_mock.h's).
#pragma once

#include <stdio.h>
#include "audio/hcr_wav_list.h"
#include "core/json_text.h"

inline String buildHcrWavsJson(const HcrWavList *list) {
  String json;
  if (!list) {
    json = "{\"available\":false,\"state\":\"idle\",\"truncated\":false,\"count\":0,\"wavs\":[]}";
    return json;
  }
  json.reserve(96 + list->count() * (HcrWav::kNameMax + 32));
  char buf[96];
  snprintf(buf, sizeof(buf), "{\"available\":true,\"state\":\"%s\",\"truncated\":%s,\"count\":%u,\"wavs\":[",
           HcrWavList::stateName(list->state()), list->truncated() ? "true" : "false",
           (unsigned)list->count());
  json += buf;
  for (size_t i = 0; i < list->count(); i++) {
    const HcrWav &w = list->at(i);
    snprintf(buf, sizeof(buf), "%s{\"n\":%d,\"ms\":%ld,\"name\":\"", i ? "," : "", w.number, w.durationMs);
    json += buf;
    json_text::appendEscaped(json, w.name);
    json += "\"}";
  }
  json += "]}";
  return json;
}
