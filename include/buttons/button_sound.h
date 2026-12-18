// button_sound.h
// ButtonAction::kPlaySound: a button or gesture that plays a sound
// (#349).
//
// What it plays depends on the audio board it was set up for:
//   - Amidala's own player: a sound from the sound library ("happy/chirp"),
//     or a folder ("happy") for a random sound from it each press.
//   - An HCR: one of its WAVs by number, on channel A or B.
//
// An action has two bytes for this, play.code: the source (ButtonAction::
// PlaySource) in the top two bits and a number in the rest. For an HCR WAV
// the number is the WAV's; a sound library name doesn't fit, so it lives in
// params.soundRefs and the number is its slot. Slots are shared by the same
// name and reused once no action points at them, so there's nothing to free.
//
// In config.txt and the web API, after the type (17):
//   0,<serialid>,<name>        a sound library name (last: names may hold commas)
//   1,<wav>[,<serialid>]       HCR WAV on channel A (2 for channel B)
//
// The older kSound (sound bank + file) stays as it was, so old configs still
// load; no audio board Amidala supports today plays sound banks.
//
// Plain C++ on AmidalaParameters, unit-tested natively.
#pragma once

#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>

#include "buttons/button_slot_pool.h"

#include "audio/audio_backend.h"
#include "config/params.h"

namespace button_sound {

// The HCR's PlayWAV takes up to four digits.
static const uint16_t kMaxWav = 9999;

inline uint8_t source(const ButtonAction &b) { return (uint8_t)(b.play.code >> 14); }
inline uint16_t number(const ButtonAction &b) { return b.play.code & 0x3FFF; }
inline void set(ButtonAction &b, uint8_t src, uint16_t num) {
  b.action = ButtonAction::kPlaySound;
  b.play.code = (uint16_t)(((src & 3) << 14) | (num & 0x3FFF));
}

// A character a name may hold: anything the Sounds page lets a sound or
// folder be called (sound_upload.h), UTF-8 included. A quote or backslash
// can't be in one, so a name goes into JSON as it is.
inline bool refChar(char c) {
  unsigned char u = (unsigned char)c;
  return u >= 0x20 && u != 0x7F && c != '"' && c != '\\';
}

// A sound ("beep", "happy/chirp") or folder ("happy"): one level at most,
// short enough for a slot.
inline bool validRef(const char *ref) {
  if (!ref || !ref[0] || ref[0] == '/') return false;
  size_t n = strlen(ref);
  if (n >= kSoundRefLen || ref[n - 1] == '/') return false;
  int slashes = 0;
  for (size_t i = 0; i < n; i++) {
    if (!refChar(ref[i])) return false;
    if (ref[i] == '/') slashes++;
  }
  return slashes <= 1;
}

inline bool isNative(const ButtonAction &b) {
  return b.action == ButtonAction::kPlaySound && source(b) == ButtonAction::kPlayNative;
}

// The name a native action plays, or nullptr (not one, or an empty slot).
inline const char *ref(const AmidalaParameters &p, const ButtonAction &b) {
  if (!isNative(b) || number(b) >= kSoundRefSlots) return nullptr;
  const char *r = p.soundRefs[number(b)];
  return r[0] ? r : nullptr;
}

// Every slot some button layer or gesture points at.
inline void markUsed(const AmidalaParameters &p, bool used[kSoundRefSlots]) {
  button_slot_pool::markUsed<kSoundRefSlots>(
      p, used, [](const ButtonAction &b) { return isNative(b); },
      [](const ButtonAction &b) { return number(b); });
}

// A slot holding `name` (case aside, as FAT compares): one that already has
// it, else one no action uses. -1 when every slot is taken.
inline int acquire(AmidalaParameters &p, const char *name) {
  return button_slot_pool::acquire<kSoundRefSlots>(
      p,
      [name](AmidalaParameters &params) {
        for (uint8_t i = 0; i < kSoundRefSlots; i++) {
          if (strcasecmp(params.soundRefs[i], name) == 0) {
            strcpy(params.soundRefs[i], name);  // the newest spelling
            return (int)i;
          }
        }
        return -1;
      },
      [name](AmidalaParameters &params, uint8_t i) { strcpy(params.soundRefs[i], name); },
      [](const ButtonAction &b) { return isNative(b); },
      [](const ButtonAction &b) { return number(b); });
}

using Parse = button_slot_pool::Parse;
using button_slot_pool::readUint;

// Sets `b` from the text after the type (see the top of this file). `b` is
// cleared first and stays cleared (kNone) when the text is refused.
inline Parse parse(AmidalaParameters &p, ButtonAction &b, const char *args) {
  memset(&b, 0, sizeof(b));
  uint32_t src = 0, id = 0;
  const char *s = args ? readUint(args, 2, src) : nullptr;
  if (!s || *s != ',') return Parse::kBad;
  s++;
  if (src == ButtonAction::kPlayNative) {
    s = readUint(s, 0xFFFF, id);
    if (!s || *s != ',') return Parse::kBad;
    s++;
    // The name runs to the end, less any line ending or trailing space.
    char name[kSoundRefLen];
    size_t n = button_slot_pool::trimmedLength(s);
    if (n >= sizeof(name)) return Parse::kBad;
    memcpy(name, s, n);
    name[n] = '\0';
    if (!validRef(name)) return Parse::kBad;
    int slot = acquire(p, name);
    if (slot < 0) return Parse::kFull;
    set(b, ButtonAction::kPlayNative, (uint16_t)slot);
  } else {
    uint32_t wav = 0;
    s = readUint(s, kMaxWav, wav);
    if (!s) return Parse::kBad;
    if (*s == ',') {
      s = readUint(s + 1, 0xFFFF, id);
      if (!s) return Parse::kBad;
    }
    while (*s == '\r' || *s == '\n' || *s == ' ' || *s == '\t') s++;
    if (*s) return Parse::kBad;
    set(b, (uint8_t)src, (uint16_t)wav);
  }
  b.serialid = (uint16_t)id;
  return Parse::kOk;
}

// The text after the type, as parse() reads it. False if it doesn't fit,
// or `b` isn't a kPlaySound with something to play.
inline bool format(const AmidalaParameters &p, const ButtonAction &b, char *out, size_t len) {
  if (b.action != ButtonAction::kPlaySound || !out || !len) return false;
  int n;
  if (source(b) == ButtonAction::kPlayNative) {
    const char *name = ref(p, b);
    if (!name) return false;
    n = snprintf(out, len, "0,%u,%s", (unsigned)b.serialid, name);
  } else if (b.serialid) {
    n = snprintf(out, len, "%u,%u,%u", (unsigned)source(b), (unsigned)number(b), (unsigned)b.serialid);
  } else {
    n = snprintf(out, len, "%u,%u", (unsigned)source(b), (unsigned)number(b));
  }
  return n > 0 && (size_t)n < len;
}

// Room for format(): "0,65535," and a name.
static const size_t kFormatLen = 8 + kSoundRefLen;

inline const char *refusal(Parse r) {
  switch (r) {
  case Parse::kFull:
    return "Buttons and gestures already play 64 different sounds. Choose a folder, or a sound another "
           "button plays.";
  case Parse::kBad: return "That isn't a sound a button can play.";
  default: return "";
  }
}

// Why the audio board can't play what `src` names, or nullptr when it can.
inline const char *whyNot(uint8_t src, uint8_t audiohw) {
  if (audiohw == AUDIO_HW_NONE) return "There's no audio board.";
  if (src == ButtonAction::kPlayNative && audiohw != AUDIO_HW_NATIVE)
    return "That sound is from Amidala's sound library, but the audio board is an HCR.";
  if (src != ButtonAction::kPlayNative && audiohw != AUDIO_HW_HCR)
    return "That's an HCR WAV, but the HCR isn't the audio board.";
  return nullptr;
}

}  // namespace button_sound
