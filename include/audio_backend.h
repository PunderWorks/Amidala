// audio_backend.h
// AudioBackend: one kind of audio hardware behind AmidalaAudio (audio.h).
//
// AmidalaAudio keeps everything the backends share (params, console replies,
// which volume wheel a control drives) and hands the hardware work to the
// backend params.audiohw selects. Changing audiohw switches backends live:
// the old one gets end(), the new one begin(), with no restart.
//
// Free of Arduino dependencies, so every backend is unit-testable natively.
#pragma once

#include <stdint.h>

// params.audiohw values. Stored in config.txt by name (audiohw=hcr/none/
// native), so the numbers are internal only.
#define AUDIO_HW_NONE   0  // No audio hardware
#define AUDIO_HW_HCR    1  // Human Cyborg Relations board (default)
#define AUDIO_HW_NATIVE 2  // Amidala's own player (native_audio.h): full V2 only

// audiohw's name in config.txt and the web API.
inline const char *audioHwName(uint8_t hw) {
  return hw == AUDIO_HW_NONE ? "none" : hw == AUDIO_HW_NATIVE ? "native" : "hcr";
}

// Parses an audiohw value: "hcr", "none", or "native" where `nativeAudio`
// (the board has its own DAC, AMIDALA_HAS_NATIVE_AUDIO). "vmusic" is still
// accepted from an old config.txt, as HCR: VMusic support has been removed.
// False for anything else, leaving `out` unchanged.
inline bool parseAudioHw(const char *value, uint8_t &out, bool nativeAudio) {
  struct Name {
    const char *name;
    uint8_t hw;
  };
  static const Name kNames[] = {
      {"hcr", AUDIO_HW_HCR}, {"none", AUDIO_HW_NONE}, {"native", AUDIO_HW_NATIVE}, {"vmusic", AUDIO_HW_HCR}};
  if (!value) return false;
  for (const Name &n : kNames) {
    if (n.hw == AUDIO_HW_NATIVE && !nativeAudio) continue;
    const char *v = value;
    const char *m = n.name;
    while (*m && *v == *m) {
      v++;
      m++;
    }
    // The whole name, then the end of the value (or trailing whitespace).
    if (*m == '\0' && (*v == '\0' || *v == ' ' || *v == '\t' || *v == '\r' || *v == '\n')) {
      out = n.hw;
      return true;
    }
  }
  return false;
}

// The channel(s) a volume control drives (params.volumewheel's enum).
enum AudioWheel : uint8_t {
  kWheelAll = 0,
  kWheelVoice = 1,
  kWheelChA = 2,
  kWheelChB = 3,
  kWheelChAB = 4,
};

// The wheel Alt+volume drives: params.altvolumewheel, or params.volumewheel
// when that is 0 ("same as wheel").
inline uint8_t altVolumeWheel(uint8_t altWheel, uint8_t wheel) { return altWheel ? altWheel : wheel; }

class AudioBackend {
public:
  virtual ~AudioBackend() {}

  // Becomes the active backend, or stops being it.
  virtual void begin() {}
  virtual void end() {}
  // Every loop while active.
  virtual void process() {}

  // Volume 0-100 for the channel(s) `wheel` selects; unmutes first. A
  // backend with a single output treats every wheel as kWheelAll.
  virtual void setVolume(uint8_t wheel, uint8_t volume) {
    (void)wheel;
    (void)volume;
  }
  // The live volume of the channel(s) `wheel` selects (ignoring mute).
  virtual uint8_t volume(uint8_t wheel) const {
    (void)wheel;
    return 0;
  }
  virtual void toggleMute() {}
  virtual bool muted() const { return false; }

  // Plays sound `snd` (1-based; 0 = the bank's next or a random one) from
  // sound bank `bank`. False when this backend can't play sound banks.
  virtual bool playSound(int bank, int snd) {
    (void)bank;
    (void)snd;
    return false;
  }
  // An HCR-style emote (HAPPY..OVERLOAD, EMOTE_MODERATE/EMOTE_STRONG).
  virtual void playEmote(uint8_t emotion, uint8_t level) {
    (void)emotion;
    (void)level;
  }
  // Random idle chatter (the HCR calls it muse).
  virtual void setMuse(bool on) { (void)on; }
  virtual bool musing() const { return false; }
};

// No audio hardware: every call does nothing.
class NullAudio : public AudioBackend {};
