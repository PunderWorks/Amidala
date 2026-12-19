// hcr_audio.h
// HcrAudio: the Human Cyborg Relations vocalizer as an AudioBackend.
//
// Holds the HCR logic that used to live in AmidalaAudio: per-channel volume
// with its throttle and pacing, mute (all channels to 0, restored on unmute),
// muse, emotes, and the delayed start-up (volumes, muse, startup emote) sent
// kInitDelayMs after begin(), once the HCR board has booted.
//
// Also the vocalizer's WAV file list (hcr_wav_list.h), read after start-up
// and on request, and playing or stopping one of its WAVs.
//
// The HCR driver itself sits behind HcrPort, so this is unit-testable
// natively; src/audio.cpp adapts HCRVocalizer to it.
#pragma once

#include <stdint.h>

#include "audio/audio_backend.h"
#include "audio/hcr_wav_list.h"

// What HcrAudio needs from the HCR driver.
class HcrPort {
public:
  virtual ~HcrPort() {}
  // Starts the driver. Called once, the first time HCR becomes active: it
  // opens the HCR's serial port, which must not be reopened while running.
  virtual void start() = 0;
  // There's no update(): HCRVocalizer::update() would read the main serial
  // port, which other readers share. The HCR's replies reach onByte()
  // instead, from whatever reads that port.
  virtual void setVolume(uint8_t channel, uint8_t volume) = 0;
  virtual void trigger(uint8_t emotion, uint8_t level) = 0;
  virtual void overload() = 0;
  // The muse interval, in seconds.
  virtual void museRange(uint32_t minS, uint32_t maxS) = 0;
  virtual void setMuse(bool on) = 0;
  // <QLn>: asks for entry `index` of the SD card's WAV list.
  virtual void requestWavInfo(long index) = 0;
  // Channel is kChannelA or kChannelB; file is the WAV's number.
  virtual void playWav(uint8_t channel, int file) = 0;
  virtual void stopWav(uint8_t channel) = 0;
  virtual void stopEmote() {}
  virtual uint32_t nowMs() = 0;
  // Blocks for ms (pacing between back-to-back commands).
  virtual void waitMs(uint32_t ms) = 0;
  // Random value for delayed muse resume after sequences.
  virtual uint32_t randomVal() { return 0; }
};

class HcrAudio : public AudioBackend {
public:
  // HCR channel numbers (hcr.h's CH_V, CH_A, CH_B).
  static const uint8_t kChannelV = 0;
  static const uint8_t kChannelA = 1;
  static const uint8_t kChannelB = 2;
  // hcr.h's OVERLOAD emotion, sent with overload() rather than trigger().
  static const uint8_t kOverload = 4;

  // Minimum time between volume changes: a volume wheel moving fast would
  // otherwise flood the HCR's 9600-baud link.
  static const uint32_t kVolumeThrottleMs = 80;
  // Gap between back-to-back SetVolume commands, so the HCR finishes
  // parsing one before the next arrives.
  static const uint32_t kInterCommandMs = 50;
  // From begin() until the start-up commands go out: the HCR board boots
  // more slowly than Amidala.
  static const uint32_t kInitDelayMs = 5000;

  // Read by begin(); set with configure() before it.
  struct Settings {
    uint8_t volumeV = 50;
    uint8_t volumeA = 50;
    uint8_t volumeB = 50;
    bool muse = true;
    uint32_t museMinS = 60;
    uint32_t museMaxS = 120;
    bool startup = true;
    uint8_t startupEmotion = 0;
    uint8_t startupLevel = 0;
  };

  explicit HcrAudio(HcrPort &port) : fPort(port) {
    fWavs.setRequest([](void *ctx, long index) { static_cast<HcrPort *>(ctx)->requestWavInfo(index); },
                     &fPort);
  }

  void configure(const Settings &s) { fSettings = s; }

  void begin() override {
    if (!fStarted) {
      fPort.start();
      fStarted = true;
    }
    fSavedV = fSettings.volumeV;
    fSavedA = fSettings.volumeA;
    fSavedB = fSettings.volumeB;
    fMusing = fSettings.muse;
    fMusePausedBySeq = false;
    fMuseResumeWaiting = false;
    fMuseResumeStartMs = 0;
    fMuseResumeDelayMs = 0;
    fMuted = false;
    uint32_t now = fPort.nowMs();
    fLastVolumeUpdate = now - kVolumeThrottleMs;
    fLastSend = now - kInterCommandMs;
    fBeganMs = now;
    fInitPending = true;
  }

  void end() override {
    fInitPending = false;
    fMusePausedBySeq = false;
    fMuseResumeWaiting = false;
    fMuseResumeStartMs = 0;
    fMuseResumeDelayMs = 0;
    fWavs.reset();
  }

  void process() override {
    if (fInitPending && fPort.nowMs() - fBeganMs >= kInitDelayMs) {
      fInitPending = false;
      sendStartup();
      fWavs.start(fPort.nowMs());
    }
    fWavs.tick(fPort.nowMs());
  }

  // A byte from the HCR's link (the main serial port, or the WCB mesh).
  void onByte(uint8_t b) {
    if (fFrames.feed(b)) fWavs.onFrame(fFrames.frame(), fPort.nowMs());
  }

  const HcrWavList &wavs() const { return fWavs; }
  void refreshWavs() { fWavs.start(fPort.nowMs()); }

  // On channel A or B only: V is the vocalizer's own voice. False otherwise.
  bool playWav(uint8_t channel, int file) {
    if ((channel != kChannelA && channel != kChannelB) || file < 0 || file > 9999) return false;
    fPort.playWav(channel, file);
    return true;
  }
  bool stopWav(uint8_t channel) {
    if (channel != kChannelA && channel != kChannelB) return false;
    fPort.stopWav(channel);
    return true;
  }
  void stopAll() {
    fPort.stopWav(kChannelA);
    fPort.stopWav(kChannelB);
    fPort.stopEmote();
  }

  void setVolume(uint8_t wheel, uint8_t volume) override {
    if (fMuted) restore();
    uint32_t now = fPort.nowMs();
    if (now - fLastVolumeUpdate < kVolumeThrottleMs) return;
    fLastVolumeUpdate = now;
    apply(wheel, volume);
  }

  uint8_t volume(uint8_t wheel) const override {
    switch (wheel) {
    case kWheelVoice: return fSavedV;
    case kWheelChA: return fSavedA;
    case kWheelChB: return fSavedB;
    case kWheelChAB: return fSavedA;  // A and B are kept equal for this wheel
    default: return fSavedV;          // kWheelAll keeps all three equal
    }
  }

  // Mute sends 0 to every channel and keeps the volumes to restore.
  void toggleMute() override {
    if (fMuted) {
      restore();
    } else {
      fMuted = true;
      sendAll(0, 0, 0);
    }
  }
  bool muted() const override { return fMuted; }

  void playEmote(uint8_t emotion, uint8_t level) override {
    if (emotion == kOverload) fPort.overload();
    else fPort.trigger(emotion, level);
  }

  void setMuse(bool on) override {
    fMusePausedBySeq = false;
    fMuseResumeWaiting = false;
    fMusing = on;
    fPort.setMuse(on);
  }
  // A local mirror: asking the HCR would need a reply round trip.
  bool musing() const override { return fMusing; }
  bool musePausedBySequence() const { return fMusePausedBySeq; }

  // Pauses HCR muse while a sequence is active (`hold`), and waits a random
  // [minS, maxS] interval after `hold` clears before sending M1,QM so the
  // HCR doesn't immediately chirp the moment a sequence finishes.
  void updateSequenceHold(bool hold, bool enabled, uint32_t minS, uint32_t maxS) {
    if (fInitPending) return;
    if (!enabled) {
      if (fMusePausedBySeq) {
        fMusePausedBySeq = false;
        fMuseResumeWaiting = false;
        if (fMusing) fPort.setMuse(true);
      }
      return;
    }
    if (hold) {
      if (!fMusing) return;
      if (!fMusePausedBySeq) {
        fMusePausedBySeq = true;
        fMuseResumeWaiting = false;
        fPort.setMuse(false);
      } else if (fMuseResumeWaiting) {
        // Another sequence started during cooldown; keep muse paused.
        fMuseResumeWaiting = false;
      }
      return;
    }
    if (!fMusePausedBySeq) return;
    if (!fMuseResumeWaiting) {
      uint32_t lo = minS <= 3600u ? minS : 3600u;
      uint32_t hi = maxS <= 3600u ? maxS : 3600u;
      if (lo > hi) {
        uint32_t tmp = lo;
        lo = hi;
        hi = tmp;
      }
      uint32_t delayS = lo + (fPort.randomVal() % ((hi - lo) + 1u));
      fMuseResumeDelayMs = delayS * 1000u;
      fMuseResumeStartMs = fPort.nowMs();
      if (fMuseResumeDelayMs == 0u) {
        fMusePausedBySeq = false;
        fPort.setMuse(true);
      } else {
        fMuseResumeWaiting = true;
      }
      return;
    }
    if ((uint32_t)(fPort.nowMs() - fMuseResumeStartMs) >= fMuseResumeDelayMs) {
      fMusePausedBySeq = false;
      fMuseResumeWaiting = false;
      fPort.setMuse(true);
    }
  }

private:
  // The commands the HCR needs once it has booted. Sent back to back without
  // pacing, as they always have been.
  void sendStartup() {
    fPort.setVolume(kChannelV, fSettings.volumeV);
    fPort.setVolume(kChannelA, fSettings.volumeA);
    fPort.setVolume(kChannelB, fSettings.volumeB);
    if (fSettings.muse) {
      fPort.museRange(fSettings.museMinS, fSettings.museMaxS);
      fPort.setMuse(true);
    }
    if (fSettings.startup) fPort.trigger(fSettings.startupEmotion, fSettings.startupLevel);
  }

  void apply(uint8_t wheel, uint8_t volume) {
    switch (wheel) {
    case kWheelVoice:
      fSavedV = volume;
      send(kChannelV, volume);
      break;
    case kWheelChA:
      fSavedA = volume;
      send(kChannelA, volume);
      break;
    case kWheelChB:
      fSavedB = volume;
      send(kChannelB, volume);
      break;
    case kWheelChAB:
      fSavedA = fSavedB = volume;
      send(kChannelA, volume);
      send(kChannelB, volume);
      break;
    default:
      fSavedV = fSavedA = fSavedB = volume;
      sendAll(volume, volume, volume);
      break;
    }
  }

  // Unmutes, restoring every channel, and lets the next volume change
  // through the throttle at once.
  void restore() {
    fMuted = false;
    fLastVolumeUpdate = fPort.nowMs() - kVolumeThrottleMs;
    sendAll(fSavedV, fSavedA, fSavedB);
  }

  void sendAll(uint8_t v, uint8_t a, uint8_t b) {
    send(kChannelV, v);
    send(kChannelA, a);
    send(kChannelB, b);
  }

  // Every paced SetVolume goes through here.
  void send(uint8_t channel, uint8_t volume) {
    uint32_t elapsed = fPort.nowMs() - fLastSend;
    if (elapsed < kInterCommandMs) fPort.waitMs(kInterCommandMs - elapsed);
    fPort.setVolume(channel, volume);
    fLastSend = fPort.nowMs();
  }

  HcrPort &fPort;
  Settings fSettings;
  HcrFrameReader fFrames;
  HcrWavList fWavs;
  bool fStarted = false;
  bool fInitPending = false;
  uint32_t fBeganMs = 0;
  uint8_t fSavedV = 50;
  uint8_t fSavedA = 50;
  uint8_t fSavedB = 50;
  bool fMuted = false;
  bool fMusing = false;
  bool fMusePausedBySeq = false;
  bool fMuseResumeWaiting = false;
  uint32_t fMuseResumeStartMs = 0;
  uint32_t fMuseResumeDelayMs = 0;
  uint32_t fLastVolumeUpdate = 0;
  uint32_t fLastSend = 0;
};
