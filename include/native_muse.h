// native_muse.h
// NativeMuse: random sounds on Amidala's own player, as the HCR's muse does
// on the HCR (docs/roadmap/feature-gaps-plan.md, P4.4).
//
// While on, it plays a random sound from a folder of the sound library (the
// whole library when no folder is set) once the player has been idle for a
// random interval between the min and max delay (params.mindelay/maxdelay,
// seconds). The interval counts from the last time the player was busy:
// a sound playing or queued, mute, an e-stop, or a sequence running all
// count as busy, so muse never talks over anything and waits a full interval
// after it. The same sound never plays twice in a row, unless it's the only
// one.
//
// Plain C++: NativeAudio (native_audio.h) runs it with the player's random
// numbers and the time it's given, so it's unit-testable natively.
#pragma once

#include <stdint.h>
#include <string.h>
#include <strings.h>

#include "sound_library.h"

// A muse folder setting (params.musefolder): "" for the whole library, or
// one folder's name: no '/', and nothing JSON would need escaped.
inline bool validMuseFolder(const char *f) {
  if (!f) return false;
  size_t n = strlen(f);
  if (n >= SoundEntry::kFolderLen) return false;
  for (size_t i = 0; i < n; i++) {
    unsigned char c = (unsigned char)f[i];
    if (c < 0x20 || c == 0x7F || c == '/' || c == '"' || c == '\\') return false;
  }
  return true;
}

class NativeMuse {
public:
  // A folder's name, with the NUL.
  static constexpr size_t kFolderLen = SoundEntry::kFolderLen;

  // On and off. Turning it on waits a full interval before the first sound.
  void setOn(bool on) {
    if (on == fOn) return;
    fOn = on;
    fRestart = true;
  }
  bool on() const { return fOn; }

  // Seconds; given the wrong way round, they're swapped.
  void setRange(uint16_t minS, uint16_t maxS) {
    if (minS > maxS) {
      uint16_t t = minS;
      minS = maxS;
      maxS = t;
    }
    if (minS != fMinS || maxS != fMaxS) fWaitMs = kNoWait;  // pick a new interval
    fMinS = minS;
    fMaxS = maxS;
  }

  // The folder to play from; "" or nullptr for the whole library.
  void setFolder(const char *folder) {
    if (!folder) folder = "";
    if (strlen(folder) >= kFolderLen) folder = "";
    strcpy(fFolder, folder);
  }
  const char *folder() const { return fFolder; }

  // Called every loop. `busy`: the player is playing or has a queue, is
  // muted, or muse is held (e-stop, sequence). Returns the library index of
  // the sound to play now, or -1. `rng` has random(), as NativePlayerPort.
  template <class Rng>
  int tick(uint32_t nowMs, bool busy, const SoundLibrary *lib, Rng &rng) {
    if (fRestart || busy || !fOn) {
      fRestart = false;
      fIdleSince = nowMs;
      return -1;
    }
    if (fWaitMs == kNoWait) fWaitMs = pickWaitMs(rng.random());
    if (nowMs - fIdleSince < fWaitMs) return -1;
    // Its time is up: play one, then wait a new interval.
    fIdleSince = nowMs;
    fWaitMs = kNoWait;
    if (!lib) return -1;
    int i = pick(*lib, rng.random());
    if (i >= 0) remember(lib->at((uint16_t)i));
    return i;
  }

  // The interval, for tests: kNoWait until one is picked.
  static const uint32_t kNoWait = 0xFFFFFFFFu;
  uint32_t waitMs() const { return fWaitMs; }

private:
  uint32_t pickWaitMs(uint32_t r) const {
    uint32_t span = (uint32_t)(fMaxS - fMinS) + 1;
    return ((uint32_t)fMinS + r % span) * 1000u;
  }

  bool inFolder(const SoundEntry &e) const { return !fFolder[0] || strcasecmp(e.folder, fFolder) == 0; }
  bool isLast(const SoundEntry &e) const {
    return fHaveLast && strcasecmp(e.folder, fLastFolder) == 0 && strcasecmp(e.name, fLastName) == 0;
  }

  // A random sound from the folder, not the last one played unless it's the
  // only one there.
  int pick(const SoundLibrary &lib, uint32_t r) const {
    uint16_t n = 0;
    bool lastHere = false;
    for (uint16_t k = 0; k < lib.count(); k++) {
      if (!inFolder(lib.at(k))) continue;
      n++;
      if (isLast(lib.at(k))) lastHere = true;
    }
    if (n == 0) return -1;
    bool skipLast = lastHere && n > 1;
    uint16_t want = (uint16_t)(r % (skipLast ? n - 1 : n));
    for (uint16_t k = 0; k < lib.count(); k++) {
      const SoundEntry &e = lib.at(k);
      if (!inFolder(e) || (skipLast && isLast(e))) continue;
      if (want-- == 0) return k;
    }
    return -1;
  }

  // By name: a rescan renumbers the library.
  void remember(const SoundEntry &e) {
    strcpy(fLastFolder, e.folder);
    strcpy(fLastName, e.name);
    fHaveLast = true;
  }

  bool fOn = false;
  bool fRestart = true;
  uint16_t fMinS = 60;
  uint16_t fMaxS = 120;
  uint32_t fIdleSince = 0;
  uint32_t fWaitMs = kNoWait;
  char fFolder[kFolderLen] = {0};
  bool fHaveLast = false;
  char fLastFolder[SoundEntry::kFolderLen] = {0};
  char fLastName[SoundEntry::kNameLen] = {0};
};
