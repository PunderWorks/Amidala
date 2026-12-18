// sound_organize.h
// Organizes the sound library on the SD card from the web UI's Sounds page:
// make an empty folder, take away an empty one, and move a sound between
// folders. Each changes the card, then the library in place (no rescan, so
// moving many sounds stays quick), and returns why it couldn't, or nullptr.
//
// Plain C++: the card is a SoundFs (sound_fs.h); tested natively in
// test/test_sound_organize.

#pragma once

#include <stdio.h>
#include <string.h>
#include <strings.h>

#include "audio/sound_fs.h"
#include "audio/sound_library.h"
#include "audio/sound_upload.h"

namespace sound_organize {

inline void folderPath(char (&out)[SoundLibrary::kMaxPathLen], const char *folder) {
  snprintf(out, sizeof(out), "%s/%s", SoundLibrary::kRoot, folder);
}

// Makes an empty folder in /sounds.
inline const char *makeFolder(SoundFs &fs, SoundLibrary &lib, const char *name) {
  if (const char *why = sound_upload::nameRefusal(name, SoundEntry::kFolderLen - 1, true)) return why;
  if (lib.folderNamed(name)) return "There's already a folder by that name.";
  if (lib.folderCount() >= SoundLibrary::kMaxFolders) return "That's as many folders as Amidala can list (128).";
  char dir[SoundLibrary::kMaxPathLen];
  folderPath(dir, name);
  if (!fs.exists(SoundLibrary::kRoot)) fs.mkdir(SoundLibrary::kRoot);
  if (fs.exists(dir)) return "There's already a file by that name.";
  if (!fs.mkdir(dir)) return "Couldn't make the folder on the SD card.";
  lib.addFolder(name);
  lib.finish();
  return nullptr;
}

// Takes away an empty folder.
inline const char *removeFolder(SoundFs &fs, SoundLibrary &lib, const char *name) {
  const char *listed = lib.folderNamed(name);
  if (!name || !name[0] || !listed) return "No folder by that name: rescan the card?";
  if (lib.soundsIn(listed)) return "Move the folder's sounds out first.";
  char dir[SoundLibrary::kMaxPathLen];
  folderPath(dir, listed);
  if (!fs.rmdir(dir)) return "Couldn't remove the folder: it may hold files that aren't sounds (hidden ones, say).";
  lib.removeFolder(listed);
  return nullptr;
}

// Moves the sound `ref` ("beep" or "happy/chirp", never a folder's random
// pick) into `to` ("" for the top of /sounds).
inline const char *move(SoundFs &fs, SoundLibrary &lib, const char *ref, const char *to) {
  if (!ref || !ref[0]) return "No sound named.";
  if (!to) to = "";
  char folder[SoundEntry::kFolderLen] = "";
  const char *name = ref;
  if (const char *slash = strchr(ref, '/')) {
    size_t len = (size_t)(slash - ref);
    if (len >= sizeof(folder)) return "No sound by that name: rescan the card?";
    memcpy(folder, ref, len);
    folder[len] = '\0';
    name = slash + 1;
  }
  int i = lib.indexOf(folder, name);
  if (i < 0) return "No sound by that name: rescan the card?";
  if (to[0]) {
    to = lib.folderNamed(to);
    if (!to) return "No folder by that name: rescan the card?";
  }
  if (strcasecmp(folder, to) == 0) return nullptr;  // already there
  if (lib.indexOf(to, lib.at((uint16_t)i).name) >= 0) return "There's already a sound by that name there.";

  char from[SoundLibrary::kMaxPathLen], dest[SoundLibrary::kMaxPathLen];
  lib.path((uint16_t)i, from, sizeof(from));
  const SoundEntry &e = lib.at((uint16_t)i);
  if (to[0]) snprintf(dest, sizeof(dest), "%s/%s/%s.%s", SoundLibrary::kRoot, to, e.name, soundFormatName(e.format));
  else snprintf(dest, sizeof(dest), "%s/%s.%s", SoundLibrary::kRoot, e.name, soundFormatName(e.format));
  if (fs.exists(dest)) return "There's already a file by that name there.";
  if (!fs.rename(from, dest)) return "Couldn't move the file on the SD card.";
  lib.setFolder((uint16_t)i, to);
  lib.finish();
  return nullptr;
}

}  // namespace sound_organize
