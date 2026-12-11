// sound_library_sd.h
// Fills a SoundLibrary (sound_library.h) from the SD card: /sounds and one
// level of folders below it. A thin adapter with no logic of its own; the
// rules (extensions, names, limits) are in SoundLibrary.
//
// Firmware only, and only on boards with Amidala's own audio player.

#pragma once

#include "board.h"

#if AMIDALA_HAS_NATIVE_AUDIO && !defined(UNIT_TEST)

#include <SD.h>
#include "sound_library.h"

inline void scanSoundLibrary(SoundLibrary &lib) {
  lib.clear();
  File root = SD.open(SoundLibrary::kRoot);
  if (root && root.isDirectory()) {
    for (File f = root.openNextFile(); f; f = root.openNextFile()) {
      if (!f.isDirectory()) {
        lib.add("", f.name(), (uint32_t)f.size());
      } else if (f.name()[0] != '.') {
        for (File g = f.openNextFile(); g; g = f.openNextFile()) {
          if (g.isDirectory()) lib.noteSkipped();   // deeper than one folder
          else lib.add(f.name(), g.name(), (uint32_t)g.size());
          g.close();
        }
      }
      f.close();
    }
  }
  if (root) root.close();
  lib.finish();
}

#endif
