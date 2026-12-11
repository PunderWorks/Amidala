// can_update.h
// Updating other boards' firmware over CAN (V2 and later): the browser
// uploads an image to the Network page, Amidala holds it in memory (PSRAM on
// the board), and PunderCAN's Updater and FileServer send it to the board
// picked (docs/design.md in PunderCAN, "Firmware update").
//
// StagedImage is the upload, CanUpdate ties it to the node. Both are plain
// C++ so they're natively testable; the firmware passes PSRAM allocators.
#pragma once

#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "punder_can/file_server.h"
#include "punder_can/node.h"
#include "punder_can/updater.h"

// An uploaded firmware image, held in one growing block of memory.
class StagedImage : public punder_can::ImageSource {
public:
  // Larger than any PunderWorks board's app slot.
  static constexpr uint32_t kMaxSize = 4u * 1024u * 1024u;
  // The block starts at this and doubles, so an upload of unknown size
  // (a browser form's) copies at most its own size again while it grows.
  static constexpr uint32_t kFirstBlock = 512u * 1024u;

  typedef void *(*ReallocFn)(void *ptr, size_t size);
  typedef void (*FreeFn)(void *ptr);

  StagedImage(ReallocFn reallocFn = ::realloc, FreeFn freeFn = ::free) : fRealloc(reallocFn), fFree(freeFn) {
    fPath[0] = 'f';
    fPath[1] = '0';
    fPath[2] = 0;
  }
  ~StagedImage() override { clear(); }
  StagedImage(const StagedImage &) = delete;
  StagedImage &operator=(const StagedImage &) = delete;

  // Starts a new upload, dropping any image held.
  void begin() {
    clear();
    fUploading = true;
  }

  // Adds the upload's next bytes. Past kMaxSize, or out of memory, the
  // upload fails; the rest is ignored and end() says why.
  void append(const uint8_t *data, size_t len) {
    if (!fUploading || fError || len == 0) return;
    if ((uint64_t)fSize + len > kMaxSize) {
      fError = "the image is larger than 4 MB";
      return;
    }
    if (fSize + len > fCap) {
      uint32_t cap = fCap ? fCap : kFirstBlock;
      while (cap < fSize + len) cap *= 2;
      if (cap > kMaxSize) cap = kMaxSize;
      void *grown = fRealloc(fBuf, cap);
      if (!grown) {
        fError = "not enough memory for the image";
        return;
      }
      fBuf = (uint8_t *)grown;
      fCap = cap;
    }
    memcpy(fBuf + fSize, data, len);
    fSize += (uint32_t)len;
  }

  // Ends the upload. nullptr when the image is staged; otherwise why not,
  // and nothing is held.
  const char *end() {
    if (!fUploading) return "no upload in progress";
    fUploading = false;
    const char *why = fError;
    if (!why && fSize == 0) why = "the file is empty";
    if (!why) {
      fReady = true;  // read() serves it from here on
      if (!punder_can::Updater::readDescriptor(*this, &fDesc))
        why = "not a PunderWorks board image (it needs exactly one app descriptor)";
    }
    if (why) {
      clear();
      return why;
    }
    // A new path for every image, so a board still pulling the last one
    // can't be handed this one's bytes.
    fPath[1] = (char)('0' + (++fGeneration % 10));
    return nullptr;
  }

  // Drops the image and frees its memory.
  void clear() {
    if (fBuf) fFree(fBuf);
    fBuf = nullptr;
    fCap = fSize = 0;
    fUploading = fReady = false;
    fError = nullptr;
    fDesc = punder_can::AppDescriptor();
  }

  bool ready() const { return fReady; }
  bool uploading() const { return fUploading; }
  // Valid when ready().
  const punder_can::AppDescriptor &descriptor() const { return fDesc; }

  // ImageSource
  const char *path() const override { return fPath; }
  uint32_t size() const override { return fReady ? fSize : 0; }
  int32_t read(uint32_t offset, uint8_t *buf, uint16_t len) override {
    if (!fReady || offset > fSize) return -1;
    uint32_t n = fSize - offset < len ? fSize - offset : len;
    if (n) memcpy(buf, fBuf + offset, n);
    return (int32_t)n;
  }

private:
  ReallocFn fRealloc;
  FreeFn fFree;
  uint8_t *fBuf = nullptr;
  uint32_t fCap = 0;
  uint32_t fSize = 0;
  bool fUploading = false;
  bool fReady = false;
  const char *fError = nullptr;
  uint32_t fGeneration = 0;
  char fPath[3];
  punder_can::AppDescriptor fDesc = {};
};

// The staged image, the file server that serves it and the updater that
// sends it, on Amidala's node.
class CanUpdate {
public:
  CanUpdate(StagedImage::ReallocFn reallocFn = ::realloc, StagedImage::FreeFn freeFn = ::free)
      : fImage(reallocFn, freeFn) {}

  // Registers the file server and the updater with the node. Once, at boot.
  bool attach(punder_can::Node &node) {
    return fServer.attach(node) && fUpdater.attach(node, fServer);
  }

  // A new upload. nullptr when it may start; while an update is running the
  // image it's sending can't be replaced.
  const char *beginUpload() {
    if (busy()) return "an update is running";
    fImage.begin();
    return nullptr;
  }
  void uploadChunk(const uint8_t *data, size_t len) { fImage.append(data, len); }
  const char *endUpload() { return fImage.end(); }

  // Frees the image. False (and keeps it) while an update is running.
  bool clearImage() {
    if (busy()) return false;
    fImage.clear();
    return true;
  }

  // Starts sending the staged image to `target`. kNone when started.
  punder_can::Updater::Result start(uint8_t target, uint32_t nowMs) {
    if (!fImage.ready()) return punder_can::Updater::Result::kNoDescriptor;
    return fUpdater.start(target, fImage, nowMs);
  }

  // Every loop.
  void tick(uint32_t nowMs) { fUpdater.tick(nowMs); }

  // Through the update and the minute after, while the board may still roll
  // back: Amidala's own firmware update and restart wait meanwhile.
  bool busy() const { return fUpdater.busy(); }

  // The staged image is for this node (identified, same board, hardware in range).
  bool fits(const punder_can::NodeInfo &n) const {
    return fImage.ready() && punder_can::Updater::fits(fImage.descriptor(), n);
  }

  const StagedImage &image() const { return fImage; }
  const punder_can::Updater &updater() const { return fUpdater; }
  const punder_can::FileServer &server() const { return fServer; }

private:
  StagedImage fImage;
  punder_can::FileServer fServer;
  punder_can::Updater fUpdater;
};
