// sound_upload.h
// Puts a sound file uploaded from the web UI onto the SD card, in /sounds or
// one of its folders (sound_library.h has the rules a sound's name follows).
//
//   begin("happy", "chirp.wav", replace, lib)   -> checks, opens a temp file
//   write(chunk) ...                             -> writes it
//   end()                                        -> moves it into place
//
// The file is written to a hidden temp file first (/sounds/.upload.tmp,
// which a scan ignores) and renamed only once it's all there, so a dropped
// upload never leaves half a sound in the library. Uploading a sound that's
// already there needs `replace`; it takes the old file's place even when
// the ending differs (beep.mp3 for beep.wav), since a name is one sound.
//
// Plain C++: the card is a SoundUploadFs, a thin adapter in the firmware
// (src/wifi_ap.cpp) and a fake in test/test_sound_upload.

#pragma once

#include <stdio.h>
#include <string.h>
#include <strings.h>

#include "sound_library.h"

// The SD card, as an upload needs it. One file is open for writing at a time.
class SoundUploadFs {
public:
  virtual ~SoundUploadFs() {}
  virtual bool exists(const char *path) = 0;
  virtual bool mkdir(const char *path) = 0;
  virtual bool openWrite(const char *path) = 0;   // creates or truncates
  virtual size_t write(const uint8_t *data, size_t len) = 0;
  virtual void close() = 0;
  virtual bool remove(const char *path) = 0;
  virtual bool rename(const char *from, const char *to) = 0;
};

namespace sound_upload {

constexpr const char *kTempPath = "/sounds/.upload.tmp";

// Why `name` can't be a folder's or a sound's name on the card, or nullptr.
// FAT drops a trailing dot or space, so the name on the card would differ.
inline const char *nameRefusal(const char *name, size_t maxLen, bool isFolder) {
  if (!name || !name[0]) return isFolder ? "Give the folder a name." : "The file has no name.";
  if (name[0] == '.') return "A name can't start with a dot.";
  for (const char *p = name; *p; p++) {
    unsigned char c = (unsigned char)*p;
    if (c < 0x20 || strchr("/\\:*?\"<>|", c)) return "A name can't hold / \\ : * ? \" < > | .";
  }
  char last = name[strlen(name) - 1];
  if (last == '.' || last == ' ') return "A name can't end with a dot or a space.";
  if (strlen(name) > maxLen)
    return isFolder ? "A folder name is 31 characters at most." : "A sound's name is 47 characters at most, without the ending.";
  return nullptr;
}

// Why a file called `fileName` can't go in `folder` ("" for the top of
// /sounds), or nullptr. On success, `name` gets the sound's name (no ending)
// and `ext` its ending, lowercased (".mp3" or ".wav").
inline const char *fileRefusal(const char *folder, const char *fileName, char (&name)[SoundEntry::kNameLen],
                               const char *&ext) {
  if (!folder) folder = "";
  if (folder[0]) {
    if (const char *why = nameRefusal(folder, SoundEntry::kFolderLen - 1, true)) return why;
  }
  if (!fileName || !fileName[0]) return "The file has no name.";
  const char *dot = strrchr(fileName, '.');
  if (!dot) return "Only MP3 and WAV files can be sounds.";
  if (strcasecmp(dot, ".mp3") == 0) ext = ".mp3";
  else if (strcasecmp(dot, ".wav") == 0) ext = ".wav";
  else return "Only MP3 and WAV files can be sounds.";
  size_t len = (size_t)(dot - fileName);
  if (len == 0) return "A name can't start with a dot.";
  if (len >= SoundEntry::kNameLen) return "A sound's name is 47 characters at most, without the ending.";
  memcpy(name, fileName, len);
  name[len] = '\0';
  return nameRefusal(name, SoundEntry::kNameLen - 1, false);
}

}  // namespace sound_upload

class SoundUpload {
public:
  // Checks the upload and opens the temp file. Returns why it's refused, or
  // nullptr; a refused upload ignores its writes, and end() returns the same
  // reason.
  const char *begin(SoundUploadFs &fs, const SoundLibrary &lib, const char *folder, const char *fileName,
                    bool replace) {
    abort();
    fFs = &fs;
    fRefusal = nullptr;
    fOldPath[0] = '\0';
    if (!folder) folder = "";
    char name[SoundEntry::kNameLen];
    const char *ext = nullptr;
    if ((fRefusal = sound_upload::fileRefusal(folder, fileName, name, ext))) return fRefusal;

    int old = lib.indexOf(folder, name);
    if (old >= 0) {
      if (!replace) return fRefusal = "There's already a sound by that name.";
      lib.path((uint16_t)old, fOldPath, sizeof(fOldPath));
    } else if (lib.count() >= SoundLibrary::kMaxSounds) {
      return fRefusal = "The library is full (1024 sounds).";
    }
    int n = folder[0] ? snprintf(fDest, sizeof(fDest), "%s/%s/%s%s", SoundLibrary::kRoot, folder, name, ext)
                      : snprintf(fDest, sizeof(fDest), "%s/%s%s", SoundLibrary::kRoot, name, ext);
    if (n <= 0 || (size_t)n >= sizeof(fDest)) return fRefusal = "That name is too long.";
    // A file the library didn't list (skipped, say) is still in the way.
    if (old < 0 && !replace && fs.exists(fDest)) return fRefusal = "There's already a file by that name.";

    if (!fs.exists(SoundLibrary::kRoot)) fs.mkdir(SoundLibrary::kRoot);
    if (folder[0]) {
      char dir[SoundLibrary::kMaxPathLen];
      snprintf(dir, sizeof(dir), "%s/%s", SoundLibrary::kRoot, folder);
      if (!fs.exists(dir) && !fs.mkdir(dir)) return fRefusal = "Couldn't make the folder on the SD card.";
    }
    fs.remove(sound_upload::kTempPath);  // a dropped upload's leftovers
    if (!fs.openWrite(sound_upload::kTempPath)) return fRefusal = "Couldn't write to the SD card: is one fitted?";
    fOpen = true;
    fBytes = 0;
    return nullptr;
  }

  void write(const uint8_t *data, size_t len) {
    if (!fOpen || fRefusal || !len) return;
    if (fFs->write(data, len) != len) {
      fRefusal = "Couldn't write to the SD card: is it full?";
      discard();
      return;
    }
    fBytes += len;
  }

  // Moves the finished file into place. Returns why it failed, or nullptr.
  const char *end() {
    if (fRefusal) return fRefusal;
    if (!fOpen) return fRefusal = "No file came.";
    fFs->close();
    fOpen = false;
    if (fBytes == 0) {
      fFs->remove(sound_upload::kTempPath);
      return fRefusal = "The file is empty.";
    }
    if (fOldPath[0]) fFs->remove(fOldPath);
    if (fFs->exists(fDest)) fFs->remove(fDest);
    if (!fFs->rename(sound_upload::kTempPath, fDest)) {
      fFs->remove(sound_upload::kTempPath);
      return fRefusal = "Couldn't save the file on the SD card.";
    }
    return nullptr;
  }

  // The upload stopped part way: the temp file goes, the library is as it was.
  void abort() {
    if (fOpen) {
      if (!fRefusal) fRefusal = "The upload was interrupted.";
      discard();
    }
  }

  const char *refusal() const { return fRefusal; }
  // Where the sound went ("/sounds/happy/chirp.wav"), after end().
  const char *dest() const { return fDest; }
  size_t bytes() const { return fBytes; }

private:
  void discard() {
    fFs->close();
    fFs->remove(sound_upload::kTempPath);
    fOpen = false;
  }

  SoundUploadFs *fFs = nullptr;
  const char *fRefusal = nullptr;
  bool fOpen = false;
  size_t fBytes = 0;
  char fDest[SoundLibrary::kMaxPathLen] = "";
  char fOldPath[SoundLibrary::kMaxPathLen] = "";
};
