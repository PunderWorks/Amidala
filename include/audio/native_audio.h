// native_audio.h
// NativeAudio: Amidala's own audio player (the PCM5102A DAC on the full V2)
// as an AudioBackend.
//
// Plays the sound library's files (sound_library.h), one at a time: a sound
// asked for while another plays waits in a short queue, unless it's played
// "now", which stops the current one and clears the queue. A folder name picks
// a random sound from that folder when it's queued. One volume (params.volume)
// for every wheel, and mute.
//
// Muse (native_muse.h): random sounds from a folder while nothing else is
// playing, run by museTick().
//
// Each sound can carry a Tag (who asked for it: a CAN node and its token),
// and the player remembers the last sound that ended and why, so a board
// can wait for its sound (PunderCAN's audio.Status). Sounds Amidala starts
// itself have the empty tag.
//
// The decoding and I2S output sit behind NativePlayerPort, so this is
// unit-testable natively; src/native_player.cpp is the real player.
#pragma once

#include <stdint.h>
#include <stdio.h>  // sound_library.h uses snprintf
#include <string.h>

#include "audio/audio_backend.h"
#include "audio/native_muse.h"
#include "audio/sound_library.h"

// What NativeAudio needs from the player.
class NativePlayerPort {
public:
  virtual ~NativePlayerPort() {}
  // Starts playing the file at `path` ("/sounds/happy/chirp.wav"), stopping
  // whatever was playing. False if it can't be opened or isn't a format the
  // player decodes; nothing plays then.
  virtual bool start(const char *path) = 0;
  virtual void stop() = 0;
  // True from start() until the file ends or stop().
  virtual bool playing() = 0;
  // 0-100; 0 is silent.
  virtual void setVolume(uint8_t percent) = 0;
  // Any value, for a random sound from a folder.
  virtual uint32_t random() = 0;
};

// Who asked for a sound: node 0 / token 0 for Amidala's own.
struct NativeSoundTag {
  uint8_t node = 0;
  uint8_t token = 0;
};

class NativeAudio : public AudioBackend {
public:
  static const uint8_t kQueueLen = 8;

  enum Result : uint8_t {
    kPlaying,    // started now
    kQueued,     // will play after what's playing and queued
    kNotFound,   // no sound or folder by that name
    kQueueFull,
    kFailed,     // the player couldn't play the file
  };

  typedef NativeSoundTag Tag;

  // Why the last sound ended. The numbers are audio.Status's REASON_*.
  enum Finish : uint8_t {
    kNothingYet = 0,   // nothing has ended since begin()
    kCompleted = 1,    // played to the end
    kStopped = 2,      // stop(), or the backend was switched off
    kInterrupted = 3,  // a sound played "now" replaced it
    kError = 4,        // couldn't be opened or decoded
  };

  explicit NativeAudio(NativePlayerPort &port) : fPort(port) {}

  // The library to play from. Null (no card, or before the scan) finds nothing.
  void setLibrary(const SoundLibrary *lib) { fLib = lib; }
  void setInitialVolume(uint8_t volume) { fVolume = volume > 100 ? 100 : volume; }

  void begin() override {
    fMuted = false;
    fQueued = 0;
    fCurrent[0] = '\0';
    fFinish = kNothingYet;
    fFinishedTag = Tag();
    fPort.setVolume(fVolume);
  }

  void end() override { stop(); }

  // Starts the next queued sound once the last one has finished.
  void process() override {
    if (fPort.playing()) return;
    if (fCurrent[0]) finish(kCompleted);
    while (fQueued) {
      Entry e = fQueue[0];
      for (uint8_t i = 1; i < fQueued; i++) fQueue[i - 1] = fQueue[i];
      fQueued--;
      if (startPath(e.path, e.tag)) return;
    }
  }

  // `ref` is a sound library reference: "beep", "happy/chirp" or a folder
  // ("happy") for a random sound from it. `now` stops what's playing and
  // clears the queue first (the web UI's play button); otherwise the sound
  // waits its turn.
  Result play(const char *ref, bool now, Tag tag = Tag()) {
    char path[SoundLibrary::kMaxPathLen];
    if (!resolve(ref, path, sizeof(path))) return kNotFound;
    if (now) {
      fQueued = 0;
      if (fCurrent[0]) finish(kInterrupted);
      return startPath(path, tag) ? kPlaying : kFailed;
    }
    if (!fPort.playing() && fQueued == 0) {
      if (fCurrent[0]) finish(kCompleted);  // ended since the last process()
      return startPath(path, tag) ? kPlaying : kFailed;
    }
    if (fQueued >= kQueueLen) return kQueueFull;
    strcpy(fQueue[fQueued].path, path);
    fQueue[fQueued++].tag = tag;
    return kQueued;
  }

  // Stops what's playing and forgets the queue.
  void stop() {
    fQueued = 0;
    fPort.stop();
    if (fCurrent[0]) finish(kStopped);
  }

  // The file playing ("/sounds/beep.mp3"), or "" when nothing is.
  const char *current() const { return fCurrent; }
  uint8_t queued() const { return fQueued; }
  // Who asked for the sound playing (the empty tag when idle).
  Tag playingTag() const { return fCurrent[0] ? fCurrentTag : Tag(); }
  // The last sound that ended, and why; kept until the next one ends.
  Finish finished() const { return fFinish; }
  Tag finishedTag() const { return fFinishedTag; }

  // One output, so every wheel sets the same volume.
  void setVolume(uint8_t wheel, uint8_t volume) override {
    (void)wheel;
    fVolume = volume > 100 ? 100 : volume;
    fMuted = false;
    fPort.setVolume(fVolume);
  }
  uint8_t volume(uint8_t wheel) const override {
    (void)wheel;
    return fVolume;
  }

  void toggleMute() override {
    fMuted = !fMuted;
    fPort.setVolume(fMuted ? 0 : fVolume);
  }
  bool muted() const override { return fMuted; }

  // Muse: random sounds from a folder (native_muse.h).
  void setMuse(bool on) override { fMuse.setOn(on); }
  bool musing() const override { return fMuse.on(); }
  NativeMuse &muse() { return fMuse; }

  // Every loop, after process(): plays a muse sound when it's time. `hold`
  // keeps it quiet (an e-stop, a sequence running), as a sound playing,
  // a queue or mute do.
  void museTick(uint32_t nowMs, bool hold) {
    bool busy = hold || fMuted || fQueued || fPort.playing();
    int i = fMuse.tick(nowMs, busy, fLib, fPort);
    if (i < 0) return;
    char path[SoundLibrary::kMaxPathLen];
    if (!fLib->path((uint16_t)i, path, sizeof(path))) return;
    if (fCurrent[0]) finish(kCompleted);  // ended since the last process()
    startPath(path, Tag());
  }

private:
  bool resolve(const char *ref, char *path, size_t len) {
    if (!fLib) return false;
    int i = fLib->find(ref, fPort.random());
    return i >= 0 && fLib->path((uint16_t)i, path, len);
  }

  bool startPath(const char *path, Tag tag) {
    if (!fPort.start(path)) {
      fCurrent[0] = '\0';
      fFinish = kError;
      fFinishedTag = tag;
      return false;
    }
    strcpy(fCurrent, path);
    fCurrentTag = tag;
    return true;
  }

  void finish(Finish why) {
    fFinish = why;
    fFinishedTag = fCurrentTag;
    fCurrent[0] = '\0';
    fCurrentTag = Tag();
  }

  struct Entry {
    char path[SoundLibrary::kMaxPathLen];
    Tag tag;
  };

  NativePlayerPort &fPort;
  const SoundLibrary *fLib = nullptr;
  uint8_t fVolume = 50;
  bool fMuted = false;
  Entry fQueue[kQueueLen];
  uint8_t fQueued = 0;
  char fCurrent[SoundLibrary::kMaxPathLen] = {0};
  Tag fCurrentTag;
  Finish fFinish = kNothingYet;
  Tag fFinishedTag;
  NativeMuse fMuse;
};
