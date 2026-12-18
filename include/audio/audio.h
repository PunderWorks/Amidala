// audio.h
// AmidalaAudio: the one audio API the rest of the firmware uses (volume,
// mute, sound banks, emotes, muse and the acknowledgement sound).
//
// The hardware work is done by an AudioBackend (audio_backend.h), chosen by
// params.audiohw: HcrAudio (hcr_audio.h) for the HCR vocalizer, or
// NullAudio for none. Changing audiohw switches backends on the next
// process(), with no restart. This class keeps what the backends share:
// params, console replies and which volume wheel each control drives.
//
// Method bodies are in src/audio.cpp.
//
// Depends on: AmidalaController (via forward declaration only)

#pragma once

#include <stdint.h>

#include "audio/audio_backend.h"
#include "core/board.h"
#include "audio/hcr_audio.h"
#if AMIDALA_HAS_NATIVE_AUDIO
#include "audio/native_audio.h"
#endif

class AmidalaController;
struct ButtonAction;

class AmidalaAudio {
public:
  AmidalaAudio() {}
  virtual ~AmidalaAudio() {}

  // Called from AmidalaController::setup(): starts the backend
  // params.audiohw selects.
  void init(AmidalaController *controller);

  // Called from AmidalaController::animate(): switches backend when
  // params.audiohw has changed, then services the active one.
  void process();

  // Toggle random sound playback on/off.
  void randomToggle();

  // Set volume without printing a response (0–100).
  // Routes to the channel(s) selected by params.volumewheel.
  void setVolumeNoResponse(uint8_t volume);

  // Same as setVolumeNoResponse but uses params.altvolumewheel for routing.
  // Falls through to setVolumeNoResponse when altvolumewheel == 0.
  void setAltVolumeNoResponse(uint8_t volume);

  // Set volume for a specific channel directly (0–100), bypassing the
  // volumewheel routing config.  ch uses the same enum as volumewheel:
  //   0=global, 1=voice, 2=chA, 3=chB, 4=chA+chB.
  void setChannelVolume(uint8_t ch, uint8_t volume);

  // Reads back the current live volume (0-100) for the channel(s) selected
  // by `wheel` (same enum as volumewheel/altvolumewheel), for the Snips
  // controller OLED echo-back.
  uint8_t getEffectiveVolume(uint8_t wheel) const;

  // Play a sound from the given sound bank (1-based).
  // If snd == 0, selects the next/random file based on the bank's mode.
  // Prints "Invalid" when the active backend can't play sound banks.
  void playSound(int sndbank, int snd = 0);

  // A kPlaySound button or gesture (button_sound.h): a sound library sound
  // or folder, played at once, or an HCR WAV on channel A or B. Says on the
  // console why when the audio board can't play it.
  void playButtonSound(const ButtonAction &b);

  // Trigger an emote (emotion + level).
  void playEmote(uint8_t emotion, uint8_t level);

  // Toggle muse (random idle chatter) on/off, or set it directly.
  void toggleMuse();
  void setMuse(bool on) { active().setMuse(on); }

  // Current muse and mute state, for the Snips controller status screen.
  bool isMusing() const { return active().musing(); }
  bool isMuted() const { return active().muted(); }

  // Toggle mute on/off. Unmute restores the last volumes.
  void toggleMute();

  // Trigger the configured acknowledgement emote (if ackon is enabled).
  void playAck();

  // The HCR backend while it's the audio board, else nullptr: its WAV list
  // and WAV playback (hcr_wav_list.h).
  HcrAudio *hcr();

#if AMIDALA_HAS_NATIVE_AUDIO
  // The native player while it's the audio board, else nullptr.
  NativeAudio *native();
#endif

  // A byte from the HCR's link (the main serial port or the WCB mesh): its
  // replies. Ignored unless the HCR is the audio board.
  void onHcrByte(uint8_t b) {
    if (HcrAudio *h = hcr()) h->onByte(b);
  }

  // Minimum milliseconds between volume changes. Exposed for tests.
  static const uint32_t VOLUME_THROTTLE_MS = HcrAudio::kVolumeThrottleMs;

private:
  AudioBackend &active() const { return fActive ? *fActive : fNone; }
  // Ends the active backend and begins the one for `hw`.
  void select(uint8_t hw);

  AmidalaController *fController = nullptr;
  AudioBackend *fActive = nullptr;
  uint8_t fActiveHw = 0xFF;
  mutable NullAudio fNone;  // used until init(), and for audiohw=none
};
