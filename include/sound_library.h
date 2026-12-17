// sound_library.h
// The sounds Amidala's own audio player can play: the MP3 and WAV files in
// /sounds on the SD card, addressed by name, never by number.
//
//   /sounds/beep.mp3          -> "beep"
//   /sounds/happy/chirp.wav   -> "happy/chirp"
//   "happy" (no file of that name at the top) -> a random sound from happy/
//
// One level of folders. Names compare case-insensitively (FAT does too), and
// keep their case for display. Hidden files (a leading '.', like the "._x.mp3"
// files macOS writes), other extensions and deeper folders are ignored;
// names too long to store, duplicates (beep.mp3 and beep.wav) and files past
// kMaxSounds are counted as skipped so the UI can say so.
//
// Plain C++ with no Arduino dependency: the SD walk is a thin adapter
// (sound_library_sd.h) that calls add() for each file, then finish().

#pragma once

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

enum class SoundFormat : uint8_t { kMp3, kWav };

inline const char *soundFormatName(SoundFormat f) { return f == SoundFormat::kWav ? "wav" : "mp3"; }

struct SoundEntry {
  static constexpr size_t kFolderLen = 32;   // with the NUL
  static constexpr size_t kNameLen = 48;     // with the NUL, without the extension
  char folder[kFolderLen];                   // "" for a file at the top of /sounds
  char name[kNameLen];
  SoundFormat format;
  uint32_t bytes;
  uint32_t durationMs;
};

class SoundLibrary {
public:
  static constexpr const char *kRoot = "/sounds";
  static constexpr uint16_t kMaxSounds = 1024;
  static constexpr uint16_t kMaxFolders = 128;

  enum class AddResult : uint8_t {
    kAdded,
    kIgnored,      // not a sound: hidden, or another extension
    kTooLong,      // folder or name doesn't fit
    kDuplicate,    // same folder and name already added
    kFull,         // kMaxSounds reached
  };

  void clear() {
    fCount = 0;
    fSkipped = 0;
    fFolderCount = 0;
  }

  // A folder in /sounds, with sounds in it or not (so an empty one is still
  // listed). add() notes each sound's folder too. Names compare ignoring
  // case and keep the first spelling seen. False for a name that can't be a
  // folder, or past kMaxFolders.
  bool addFolder(const char *name) {
    if (!name || !name[0] || name[0] == '.' || strchr(name, '/') || strlen(name) >= SoundEntry::kFolderLen)
      return false;
    if (folderNamed(name)) return true;
    if (fFolderCount >= kMaxFolders) return false;
    strcpy(fFolders[fFolderCount++], name);
    return true;
  }

  // The folder's name as listed (its first spelling), or nullptr.
  const char *folderNamed(const char *name) const {
    if (!name) return nullptr;
    for (uint16_t k = 0; k < fFolderCount; k++)
      if (strcasecmp(fFolders[k], name) == 0) return fFolders[k];
    return nullptr;
  }

  // Takes a folder off the list. Only an empty one: false if sounds are in it.
  bool removeFolder(const char *name) {
    if (soundsIn(name)) return false;
    for (uint16_t k = 0; k < fFolderCount; k++) {
      if (strcasecmp(fFolders[k], name) != 0) continue;
      for (uint16_t j = k + 1; j < fFolderCount; j++) strcpy(fFolders[j - 1], fFolders[j]);
      fFolderCount--;
      return true;
    }
    return false;
  }

  uint16_t folderCount() const { return fFolderCount; }
  const char *folderAt(uint16_t i) const { return i < fFolderCount ? fFolders[i] : ""; }

  // How many sounds are in `folder` ("" for the top of /sounds).
  uint16_t soundsIn(const char *folder) const {
    uint16_t n = 0;
    for (uint16_t k = 0; k < fCount; k++)
      if (strcasecmp(fSounds[k].folder, folder ? folder : "") == 0) n++;
    return n;
  }

  // Puts sound i in another folder ("" for the top; one on the list), after
  // its file has moved. Call finish() after, to sort again.
  bool setFolder(uint16_t i, const char *folder) {
    if (i >= fCount || !folder) return false;
    if (folder[0]) {
      folder = folderNamed(folder);
      if (!folder) return false;
    }
    strcpy(fSounds[i].folder, folder);
    return true;
  }

  // One file found by the walk. `folder` is "" at the top of /sounds or the
  // subfolder's name; `fileName` is the bare file name with its extension.
  AddResult add(const char *folder, const char *fileName, uint32_t bytes, uint32_t durationMs = 0) {
    if (!folder || !fileName || fileName[0] == '.' || folder[0] == '.') return AddResult::kIgnored;
    const char *dot = strrchr(fileName, '.');
    if (!dot || dot == fileName) return AddResult::kIgnored;
    SoundFormat format;
    if (strcasecmp(dot, ".mp3") == 0) format = SoundFormat::kMp3;
    else if (strcasecmp(dot, ".wav") == 0) format = SoundFormat::kWav;
    else return AddResult::kIgnored;
    size_t nameLen = (size_t)(dot - fileName);
    if (strlen(folder) >= SoundEntry::kFolderLen || nameLen >= SoundEntry::kNameLen ||
        strchr(folder, '/')) {
      fSkipped++;
      return AddResult::kTooLong;
    }
    char name[SoundEntry::kNameLen];
    memcpy(name, fileName, nameLen);
    name[nameLen] = '\0';
    if (indexOf(folder, name) >= 0) {
      fSkipped++;
      return AddResult::kDuplicate;
    }
    if (fCount >= kMaxSounds) {
      fSkipped++;
      return AddResult::kFull;
    }
    if (folder[0]) addFolder(folder);
    SoundEntry &e = fSounds[fCount++];
    strcpy(e.folder, folder);
    strcpy(e.name, name);
    e.format = format;
    e.bytes = bytes;
    e.durationMs = durationMs;
    return AddResult::kAdded;
  }

  // Counts a file the walk passed over that can't be added at all (in a
  // folder too deep, say), so skipped() covers it.
  void noteSkipped() { fSkipped++; }

  // Sorts by folder, then name (top-level sounds first), and the folders by
  // name. Call after the walk.
  void finish() {
    qsort(fSounds, fCount, sizeof(SoundEntry), compareEntries);
    qsort(fFolders, fFolderCount, sizeof(fFolders[0]), compareFolders);
  }

  uint16_t count() const { return fCount; }
  uint16_t skipped() const { return fSkipped; }
  const SoundEntry &at(uint16_t i) const { return fSounds[i]; }

  // The sound a reference names, or -1. A reference is "name" (top level),
  // "folder/name", or "folder" alone for a random sound from that folder,
  // using `random` to pick (any value; it's taken modulo the folder size). A
  // top-level file wins over a folder of the same name.
  int find(const char *ref, uint32_t random = 0) const {
    if (!ref || !ref[0]) return -1;
    const char *slash = strchr(ref, '/');
    if (slash) {
      size_t folderLen = (size_t)(slash - ref);
      if (folderLen >= SoundEntry::kFolderLen) return -1;
      char folder[SoundEntry::kFolderLen];
      memcpy(folder, ref, folderLen);
      folder[folderLen] = '\0';
      return indexOf(folder, slash + 1);
    }
    int i = indexOf("", ref);
    if (i >= 0) return i;
    uint16_t first = 0, n = 0;
    for (uint16_t k = 0; k < fCount; k++) {
      if (strcasecmp(fSounds[k].folder, ref) != 0) continue;
      if (n == 0) first = k;
      n++;
    }
    // After finish() a folder's sounds are contiguous.
    return n ? (int)(first + random % n) : -1;
  }

  // The file's path on the card ("/sounds/happy/chirp.wav"). False if `out`
  // is too small.
  bool path(uint16_t i, char *out, size_t outLen) const {
    if (i >= fCount || !out) return false;
    const SoundEntry &e = fSounds[i];
    int n = e.folder[0]
                ? snprintf(out, outLen, "%s/%s/%s.%s", kRoot, e.folder, e.name, soundFormatName(e.format))
                : snprintf(out, outLen, "%s/%s.%s", kRoot, e.name, soundFormatName(e.format));
    return n > 0 && (size_t)n < outLen;
  }

  // The longest path() can be, with the NUL.
  static constexpr size_t kMaxPathLen =
      7 /* "/sounds" */ + 1 + SoundEntry::kFolderLen - 1 + 1 + SoundEntry::kNameLen - 1 + 4 + 1;

  // The sound with exactly this folder ("" for the top) and name, or -1.
  int indexOf(const char *folder, const char *name) const {
    for (uint16_t k = 0; k < fCount; k++)
      if (strcasecmp(fSounds[k].folder, folder) == 0 && strcasecmp(fSounds[k].name, name) == 0)
        return k;
    return -1;
  }

private:
  static int compareFolders(const void *a, const void *b) { return strcasecmp((const char *)a, (const char *)b); }

  static int compareEntries(const void *a, const void *b) {
    const SoundEntry *x = (const SoundEntry *)a, *y = (const SoundEntry *)b;
    int c = strcasecmp(x->folder, y->folder);
    return c ? c : strcasecmp(x->name, y->name);
  }

  SoundEntry fSounds[kMaxSounds];
  uint16_t fCount = 0;
  uint16_t fSkipped = 0;
  char fFolders[kMaxFolders][SoundEntry::kFolderLen];
  uint16_t fFolderCount = 0;
};
