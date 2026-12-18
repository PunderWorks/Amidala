// sound_library_sd.h
// Fills a SoundLibrary (sound_library.h) from the SD card: /sounds and one
// level of folders below it. A thin adapter with no logic of its own; the
// rules (extensions, names, limits) are in SoundLibrary.
//
// Firmware only, and only on boards with Amidala's own audio player.

#pragma once

#include "core/board.h"

#if AMIDALA_HAS_NATIVE_AUDIO && !defined(UNIT_TEST)

#include <SD.h>
#include "audio/sound_library.h"
#include "audio/wav_duration.h"
#include "core/loop_watchdog.h"

inline uint32_t probeWavDurationMs(File &f, const char *fileName) {
  const char *dot = fileName ? strrchr(fileName, '.') : nullptr;
  if (!dot || strcasecmp(dot, ".wav") != 0) return 0;
  uint8_t hdr[256];
  size_t n = f.read(hdr, sizeof(hdr));
  return wav_duration::parseHeaderMs(hdr, n);
}

inline void scanSoundLibrary(SoundLibrary &lib) {
  lib.clear();
  File root = SD.open(SoundLibrary::kRoot);
  if (root && root.isDirectory()) {
    for (File f = root.openNextFile(); f; f = root.openNextFile()) {
      loop_watchdog::feed();  // a big card takes a while (a rescan runs in loop())
      if (!f.isDirectory()) {
        uint32_t dur = probeWavDurationMs(f, f.name());
        lib.add("", f.name(), (uint32_t)f.size(), dur);
      } else if (f.name()[0] != '.') {
        lib.addFolder(f.name());  // listed even while it's empty
        for (File g = f.openNextFile(); g; g = f.openNextFile()) {
          loop_watchdog::feed();
          if (g.isDirectory()) lib.noteSkipped();   // deeper than one folder
          else {
            uint32_t dur = probeWavDurationMs(g, g.name());
            lib.add(f.name(), g.name(), (uint32_t)g.size(), dur);
          }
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
