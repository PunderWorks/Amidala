// can_audio.h
// Amidala's side of PunderCAN's audio services (punderworks.audio): what to
// do with a Play or Control request, and the Status to broadcast. Plain C++
// with no CAN types, so it's natively tested (test/test_can_audio); the
// decoding, answers and broadcasts are a thin adapter in src/controller.cpp,
// which static_asserts that the numbers below match the generated ones.
//
// Play needs Amidala's own player (full V2). Control (stop, volume, mute)
// works on any audio board, as AM,AUDIO does. Status is about the own
// player, so it's sent only while that's the audio board: on every change,
// and once a second.
#pragma once

#include <stdint.h>
#include <string.h>
#include <strings.h>

#include "audio/native_audio.h"

namespace can_audio {

// audio.Play's FLAG_* and RESULT_*.
constexpr uint8_t kFlagQueue = 1;
constexpr uint8_t kResultOk = 0;
constexpr uint8_t kResultNotFound = 1;
constexpr uint8_t kResultUnsupported = 2;
constexpr uint8_t kResultQueueFull = 3;
constexpr uint8_t kResultNoAudio = 4;
constexpr uint8_t kMaxName = 48;  // audio.Play's name, uint8[<=48]

// audio.Control's OP_*.
constexpr uint8_t kOpStop = 1;
constexpr uint8_t kOpSetVolume = 2;
constexpr uint8_t kOpMute = 3;
constexpr uint8_t kOpUnmute = 4;
constexpr uint8_t kOpToggleMute = 5;

// What a Play name means as a sound library reference: "scream",
// "scream/long", with ".mp3" or ".wav" dropped ("the extension optional").
// False for an empty name or one with control characters. `out` holds
// kMaxName + 1.
inline bool soundRef(const uint8_t *name, uint8_t len, char (&out)[kMaxName + 1]) {
  if (len == 0 || len > kMaxName) return false;
  for (uint8_t i = 0; i < len; i++)
    if (name[i] < 0x20 || name[i] == 0x7f) return false;
  memcpy(out, name, len);
  out[len] = '\0';
  if (len > 4 && (strcasecmp(out + len - 4, ".mp3") == 0 || strcasecmp(out + len - 4, ".wav") == 0))
    out[len - 4] = '\0';
  return true;
}

// The player's answer to a play, as audio.Play's result.
inline uint8_t playResult(NativeAudio::Result r) {
  switch (r) {
  case NativeAudio::kPlaying:
  case NativeAudio::kQueued: return kResultOk;
  case NativeAudio::kNotFound: return kResultNotFound;
  case NativeAudio::kQueueFull: return kResultQueueFull;
  default: return kResultUnsupported;
  }
}

// What a Control request asks for. kNone answers ok = false.
enum class Action : uint8_t { kNone, kStop, kSetVolume, kMute, kUnmute, kToggleMute };

inline Action controlAction(uint8_t op, uint8_t value, bool haveAudio) {
  if (!haveAudio) return Action::kNone;
  switch (op) {
  case kOpStop: return Action::kStop;
  case kOpSetVolume: return value <= 100 ? Action::kSetVolume : Action::kNone;
  case kOpMute: return Action::kMute;
  case kOpUnmute: return Action::kUnmute;
  case kOpToggleMute: return Action::kToggleMute;
  default: return Action::kNone;
  }
}

// audio.Status's fields.
struct Status {
  uint8_t state = 0;  // 0 idle, 1 playing
  bool muted = false;
  uint8_t finishedReason = 0;
  uint8_t volume = 0;
  uint8_t queued = 0;
  uint8_t playingNode = 0;
  uint8_t playingToken = 0;
  uint8_t finishedNode = 0;
  uint8_t finishedToken = 0;

  bool operator==(const Status &o) const {
    return state == o.state && muted == o.muted && finishedReason == o.finishedReason && volume == o.volume &&
           queued == o.queued && playingNode == o.playingNode && playingToken == o.playingToken &&
           finishedNode == o.finishedNode && finishedToken == o.finishedToken;
  }
  bool operator!=(const Status &o) const { return !(*this == o); }
};

// The own player's Status. NativeAudio::Finish's numbers are REASON_*.
inline Status statusOf(const NativeAudio &a) {
  Status s;
  s.state = a.current()[0] ? 1 : 0;
  s.muted = a.muted();
  s.finishedReason = (uint8_t)a.finished();
  s.volume = a.volume(0);
  s.queued = a.queued();
  s.playingNode = a.playingTag().node;
  s.playingToken = a.playingTag().token;
  s.finishedNode = a.finishedTag().node;
  s.finishedToken = a.finishedTag().token;
  return s;
}

// When to broadcast Status: at once when it changes, and every kPeriodMs.
// A broadcast that didn't go out (offline, pool full) is tried again next
// time, because sent() is only called for one that did.
class StatusTimer {
public:
  static constexpr uint32_t kPeriodMs = 1000;

  bool due(const Status &now, uint32_t nowMs) const {
    return !fSent || now != fLast || nowMs - fLastMs >= kPeriodMs;
  }
  void sent(const Status &s, uint32_t nowMs) {
    fLast = s;
    fLastMs = nowMs;
    fSent = true;
  }
  // Forget the last one, so the next Status goes out at once (the own
  // player was switched back on, say).
  void reset() { fSent = false; }

private:
  Status fLast;
  uint32_t fLastMs = 0;
  bool fSent = false;
};

}  // namespace can_audio
