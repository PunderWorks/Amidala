// sound_fs.h
// The SD card, as uploading (sound_upload.h) and organizing
// (sound_organize.h) the sound library need it: a thin adapter in the
// firmware (src/wifi_ap.cpp) and fakes in the native tests. One file is
// open for writing at a time.

#pragma once

#include <stddef.h>
#include <stdint.h>

class SoundFs {
public:
  virtual ~SoundFs() {}
  virtual bool exists(const char *path) = 0;
  virtual bool mkdir(const char *path) = 0;
  virtual bool rmdir(const char *path) = 0;       // only an empty folder
  virtual bool openWrite(const char *path) = 0;   // creates or truncates
  virtual size_t write(const uint8_t *data, size_t len) = 0;
  virtual void close() = 0;
  virtual bool remove(const char *path) = 0;
  virtual bool rename(const char *from, const char *to) = 0;
};
