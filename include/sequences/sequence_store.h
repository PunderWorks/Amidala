// sequence_store.h
// Amidala's persistent timeline sequence store (/sequences.txt, #351/#353).
//
// Plain-text format (one record per line, '#' comments and blank lines ignored):
//   seq=<name>
//   opt=home_on_stop|1
//   opt=relax_on_end|1
//   track=<idx>|<audio|anim>|<name>
//   loop=<startMs>|<endMs>|<count>|<label>
//   ev=<track>|<startMs>|<durationMs>|<kind>|<fields...>
//
// Event kinds:
//   audio_native|<ref>|<label>
//   audio_hcr|<A|B>|<wavNum>|<label>
//   audio_emote|<0..4>|<0|1>|<label>
//   servo|<amidala|capi|manual>|<board>|<id>|<startPct:-1..100>|<endPct:0..100>|<easing>|<label>
//   dome|<goto|turn|front|stop|pause|resume>|<arg>|<label>
//   capi|<board>|<cmd>|<label>
//   serial|<cmd>|<label>
//   servo_op|<home|relax>|<board or * or empty>|<label>
//   servo_group|<groupName>|<startPct:-1..100>|<endPct:0..100>|<easing>|<staggerMs:0..5000>|<label>
//   axis|<board>|<index or *>|<move|rel|vel|home|stop>|<value:int32>|<speed:-1..100>|<label>
//   light|<board>|<index or *>|<power|bright|color|mode>|<value>|<label>
//   bridge|<bridge label>|<auto|none|cr|lf|crlf>|<text>|<label>
//
// A bridge event sends <text> (which may contain '|') to the DroidCANBridge
// whose builder-set label is <bridge label> (can_bridges.h, matched ignoring
// case), followed by the line ending: auto picks one from what's attached
// (can_bridge_sender.h).
//
// Tracks and events are stored in lightweight PSRAM-backed dynamic arrays
// (detail::PsramVec) so 100 sequences x 30 tracks x up to 192 events fit
// comfortably in ESP32-S3 PSRAM without wasting memory on short sequences.
//
// Pure C++ (no Arduino/SD/CAN dependencies) so it compiles and is unit-tested
// natively alongside config_restore.h.
#pragma once

#include <memory>
#include <new>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#if defined(ESP32) && !defined(UNIT_TEST)
#include <esp_heap_caps.h>
#endif

#include "config/config_restore.h"
#include "core/json_text.h"
#include "sequences/bridge_eol.h"

namespace sequence_store {

constexpr uint8_t kMaxSequences = 100;
constexpr uint8_t kMaxTracks = 30;  // track 0 = Audio, tracks 1..29 = Animation
constexpr uint8_t kMaxEvents = 192;
constexpr uint8_t kMaxLoops = 8;
constexpr uint8_t kMinLoopCount = 2;
constexpr uint8_t kMaxLoopCount = 50;
constexpr uint32_t kMinLoopSpanMs = 100;
constexpr size_t kMaxSeqNameLen = 35;
constexpr size_t kMaxTrackNameLen = 28;
constexpr size_t kMaxLabelLen = 36;
constexpr size_t kMaxArgLen = 80;
constexpr size_t kMaxBoardLen = 16;
constexpr size_t kMaxBridgeLabelLen = 32;  // a DroidCANBridge's label (PunderCAN serial::kMaxLabel)
constexpr size_t kMaxLineLen = 256;
constexpr size_t kMaxFileBytes = 512 * 1024;
constexpr uint32_t kDefaultUnknownDurationMs = 3000;
constexpr uint32_t kDefaultEmoteDurationMs = 1000;

enum class TrackKind : uint8_t { kAudio = 0, kAnim = 1 };

enum class EventType : uint8_t {
  kAudioNative = 0,
  kAudioHcrWav = 1,
  kAudioHcrEmote = 2,
  kServo = 3,
  kDome = 4,
  kCapi = 5,
  kSerial = 6,
  kServoOp = 7,
  kServoGroup = 8,
  kAxis = 9,
  kLight = 10,
  kBridge = 11,
};

enum class LightOp : uint8_t {
  kPower = 0,
  kBright = 1,
  kColor = 2,
  kMode = 3,
};

inline const char *lightOpName(LightOp op) {
  switch (op) {
    case LightOp::kPower: return "power";
    case LightOp::kBright: return "bright";
    case LightOp::kColor: return "color";
    case LightOp::kMode: return "mode";
  }
  return "power";
}

inline bool lightOpFromName(const char *s, LightOp &out) {
  if (!s) return false;
  if (strcmp(s, "power") == 0) { out = LightOp::kPower; return true; }
  if (strcmp(s, "bright") == 0) { out = LightOp::kBright; return true; }
  if (strcmp(s, "color") == 0) { out = LightOp::kColor; return true; }
  if (strcmp(s, "mode") == 0) { out = LightOp::kMode; return true; }
  return false;
}

inline bool parseHexColor24(const char *s, uint32_t &out) {
  if (!s) return false;
  if (s[0] == '#') s++;
  if (strlen(s) != 6) return false;
  uint32_t val = 0;
  for (size_t i = 0; i < 6; i++) {
    char c = s[i];
    int d = -1;
    if (c >= '0' && c <= '9') d = c - '0';
    else if (c >= 'A' && c <= 'F') d = c - 'A' + 10;
    else if (c >= 'a' && c <= 'f') d = c - 'a' + 10;
    if (d < 0) return false;
    val = (val << 4) | (uint32_t)d;
  }
  out = val;
  return true;
}

enum class AxisOp : uint8_t {
  kMove = 0,
  kRel = 1,
  kVel = 2,
  kHome = 3,
  kStop = 4,
};

inline const char *axisOpName(AxisOp op) {
  switch (op) {
    case AxisOp::kMove: return "move";
    case AxisOp::kRel: return "rel";
    case AxisOp::kVel: return "vel";
    case AxisOp::kHome: return "home";
    case AxisOp::kStop: return "stop";
  }
  return "stop";
}

inline bool axisOpFromName(const char *s, AxisOp &out) {
  if (!s) return false;
  if (strcmp(s, "move") == 0) { out = AxisOp::kMove; return true; }
  if (strcmp(s, "rel") == 0) { out = AxisOp::kRel; return true; }
  if (strcmp(s, "vel") == 0) { out = AxisOp::kVel; return true; }
  if (strcmp(s, "home") == 0) { out = AxisOp::kHome; return true; }
  if (strcmp(s, "stop") == 0) { out = AxisOp::kStop; return true; }
  return false;
}

enum class ServoKind : uint8_t { kAmidala = 0, kCapi = 1, kManual = 2 };

// BridgeEol, a bridge event's line ending: sequences/bridge_eol.h.

enum class ServoOp : uint8_t { kHome = 0, kRelax = 1 };

enum class RandMode : uint8_t { kNone = 0, kSubset = 1, kFlutter = 2 };

inline const char *randModeName(RandMode m) {
  switch (m) {
    case RandMode::kSubset: return "subset";
    case RandMode::kFlutter: return "flutter";
    default: return "none";
  }
}

inline bool randModeFromName(const char *s, RandMode &out) {
  if (!s) return false;
  if (strcmp(s, "none") == 0) { out = RandMode::kNone; return true; }
  if (strcmp(s, "subset") == 0) { out = RandMode::kSubset; return true; }
  if (strcmp(s, "flutter") == 0) { out = RandMode::kFlutter; return true; }
  return false;
}

enum class EasingKind : uint8_t {
  kLinear = 0,
  kEaseIn = 1,
  kEaseOut = 2,
  kEaseInOut = 3,
  kBounceOut = 4,
};

enum class DomeOp : uint8_t {
  kGoTo = 0,
  kTurn = 1,
  kFront = 2,
  kStop = 3,
  kPause = 4,
  kResume = 5,
};

inline const char *trackKindName(TrackKind k) {
  return k == TrackKind::kAudio ? "audio" : "anim";
}

inline bool trackKindFromName(const char *s, TrackKind &out) {
  if (!s) return false;
  if (strcmp(s, "audio") == 0) { out = TrackKind::kAudio; return true; }
  if (strcmp(s, "anim") == 0) { out = TrackKind::kAnim; return true; }
  return false;
}

inline const char *servoKindName(ServoKind k) {
  switch (k) {
    case ServoKind::kAmidala: return "amidala";
    case ServoKind::kCapi: return "capi";
    case ServoKind::kManual: return "manual";
  }
  return "amidala";
}

inline bool servoKindFromName(const char *s, ServoKind &out) {
  if (!s) return false;
  if (strcmp(s, "amidala") == 0) { out = ServoKind::kAmidala; return true; }
  if (strcmp(s, "capi") == 0) { out = ServoKind::kCapi; return true; }
  if (strcmp(s, "manual") == 0) { out = ServoKind::kManual; return true; }
  return false;
}

inline const char *servoOpName(ServoOp op) {
  return op == ServoOp::kRelax ? "relax" : "home";
}

inline bool servoOpFromName(const char *s, ServoOp &out) {
  if (!s) return false;
  if (strcmp(s, "home") == 0) { out = ServoOp::kHome; return true; }
  if (strcmp(s, "relax") == 0) { out = ServoOp::kRelax; return true; }
  return false;
}

inline const char *easingName(EasingKind e) {
  switch (e) {
    case EasingKind::kLinear: return "linear";
    case EasingKind::kEaseIn: return "ease-in";
    case EasingKind::kEaseOut: return "ease-out";
    case EasingKind::kEaseInOut: return "ease-in-out";
    case EasingKind::kBounceOut: return "bounce";
  }
  return "linear";
}

inline bool easingFromName(const char *s, EasingKind &out) {
  if (!s) return false;
  if (strcmp(s, "linear") == 0) { out = EasingKind::kLinear; return true; }
  if (strcmp(s, "ease-in") == 0) { out = EasingKind::kEaseIn; return true; }
  if (strcmp(s, "ease-out") == 0) { out = EasingKind::kEaseOut; return true; }
  if (strcmp(s, "ease-in-out") == 0) { out = EasingKind::kEaseInOut; return true; }
  if (strcmp(s, "bounce") == 0) { out = EasingKind::kBounceOut; return true; }
  return false;
}

inline const char *domeOpName(DomeOp op) {
  switch (op) {
    case DomeOp::kGoTo: return "goto";
    case DomeOp::kTurn: return "turn";
    case DomeOp::kFront: return "front";
    case DomeOp::kStop: return "stop";
    case DomeOp::kPause: return "pause";
    case DomeOp::kResume: return "resume";
  }
  return "goto";
}

inline bool domeOpFromName(const char *s, DomeOp &out) {
  if (!s) return false;
  if (strcmp(s, "goto") == 0) { out = DomeOp::kGoTo; return true; }
  if (strcmp(s, "turn") == 0) { out = DomeOp::kTurn; return true; }
  if (strcmp(s, "front") == 0) { out = DomeOp::kFront; return true; }
  if (strcmp(s, "stop") == 0) { out = DomeOp::kStop; return true; }
  if (strcmp(s, "pause") == 0) { out = DomeOp::kPause; return true; }
  if (strcmp(s, "resume") == 0) { out = DomeOp::kResume; return true; }
  return false;
}

inline const char *eventTypeName(EventType t) {
  switch (t) {
    case EventType::kAudioNative: return "audio_native";
    case EventType::kAudioHcrWav: return "audio_hcr";
    case EventType::kAudioHcrEmote: return "audio_emote";
    case EventType::kServo: return "servo";
    case EventType::kDome: return "dome";
    case EventType::kCapi: return "capi";
    case EventType::kSerial: return "serial";
    case EventType::kServoOp: return "servo_op";
    case EventType::kServoGroup: return "servo_group";
    case EventType::kAxis: return "axis";
    case EventType::kLight: return "light";
    case EventType::kBridge: return "bridge";
  }
  return "serial";
}

struct Track {
  uint8_t index = 0;
  TrackKind kind = TrackKind::kAnim;
  char name[kMaxTrackNameLen + 1] = {};
};

struct LoopRegion {
  uint32_t startMs = 0;
  uint32_t endMs = 0;
  uint8_t count = kMinLoopCount;
  char label[kMaxLabelLen + 1] = {};
};

struct Event {
  uint8_t track = 0;
  uint32_t startMs = 0;
  uint32_t durationMs = 0;
  EventType type = EventType::kSerial;
  uint8_t subKind = 0;   // HCR ch (1=A,2=B), emote (0..4), ServoKind, DomeOp, ServoOp
  uint8_t subArg = 0;    // emote level (0..1), EasingKind
  int8_t startPct = -1;  // servo: -1 = from current, 0..100
  uint8_t endPct = 0;    // servo: 0..100
  int16_t intArg = 0;    // wavNum, servo id/index, dome angle/delta/sec, servo_group staggerMinMs
  uint8_t randCount = 0;        // servo_group subset: N (0 = all shuffled, 1..24)
  uint8_t randMinPct = 0;       // servo_group random target/open min % (0..100)
  uint8_t randMaxPct = 100;     // servo_group random target/open max % (0..100)
  uint16_t randStaggerMaxMs = 0;// servo_group random stagger max ms (0..5000)
  uint16_t randSpeedMs = 0;     // subset: max slow-drift ms (0 = fixed dur); flutter: leg ms (0 = 200)
  int32_t axisValue = 0;        // axis: MOVE target, REL delta, or VEL speed (-100..100)
  int8_t axisSpeed = -1;        // axis: optional speed override 0..100 (-1 = omitted)
  int32_t lightValue = 0;       // light: power 0|1, bright 0..100, color 0..0xFFFFFF, mode 0..254 or -1 (R)
  char board[kMaxBridgeLabelLen + 1] = {};  // a board ID (kMaxBoardLen), or a bridge's label
  char text[kMaxArgLen + 1] = {};
  char label[kMaxLabelLen + 1] = {};
};

namespace detail {

inline void *psramAlloc(size_t bytes) {
  if (bytes == 0) return nullptr;
#if defined(ESP32) && !defined(UNIT_TEST)
  void *p = heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM);
  if (p) return p;
#endif
  return malloc(bytes);
}

inline void psramFree(void *p) {
  if (p) free(p);
}

// Compact dynamic array for POD structs backed by PSRAM on ESP32.
// Avoids committing worst-case fixed arrays for every sequence slot.
template <typename T>
class PsramVec {
public:
  PsramVec() = default;
  ~PsramVec() { clear(); }

  PsramVec(const PsramVec &other) { copyFrom(other); }
  PsramVec &operator=(const PsramVec &other) {
    if (this != &other) {
      clear();
      copyFrom(other);
    }
    return *this;
  }

  PsramVec(PsramVec &&other) noexcept
      : fData(other.fData), fSize(other.fSize), fCap(other.fCap) {
    other.fData = nullptr;
    other.fSize = 0;
    other.fCap = 0;
  }

  PsramVec &operator=(PsramVec &&other) noexcept {
    if (this != &other) {
      clear();
      fData = other.fData;
      fSize = other.fSize;
      fCap = other.fCap;
      other.fData = nullptr;
      other.fSize = 0;
      other.fCap = 0;
    }
    return *this;
  }

  void clear() {
    psramFree(fData);
    fData = nullptr;
    fSize = 0;
    fCap = 0;
  }

  size_t size() const { return fSize; }
  bool empty() const { return fSize == 0; }
  T &operator[](size_t i) { return fData[i]; }
  const T &operator[](size_t i) const { return fData[i]; }

  bool reserve(size_t newCap) {
    if (newCap <= fCap) return true;
    if (newCap > ((size_t)-1) / sizeof(T)) return false;
    T *buf = static_cast<T *>(psramAlloc(newCap * sizeof(T)));
    if (!buf) return false;
    if (fSize > 0 && fData != nullptr) {
      memcpy(buf, fData, fSize * sizeof(T));
    }
    psramFree(fData);
    fData = buf;
    fCap = newCap;
    return true;
  }

  bool push_back(const T &val) {
    if (fSize == fCap) {
      size_t nextCap = fCap == 0 ? 4 : fCap * 2;
      if (!reserve(nextCap)) return false;
    }
    fData[fSize++] = val;
    return true;
  }

  bool resize(size_t newSize) {
    if (newSize > fCap && !reserve(newSize)) return false;
    for (size_t i = fSize; i < newSize; i++) {
      fData[i] = T();
    }
    fSize = newSize;
    return true;
  }

private:
  void copyFrom(const PsramVec &other) {
    if (other.fSize == 0 || other.fData == nullptr) return;
    if (!reserve(other.fSize)) return;
    memcpy(fData, other.fData, other.fSize * sizeof(T));
    fSize = other.fSize;
  }

  T *fData = nullptr;
  size_t fSize = 0;
  size_t fCap = 0;
};

inline void copyStr(char *dst, size_t cap, const char *src) {
  if (!dst || cap == 0 || dst == src) return;
  if (!src) { dst[0] = '\0'; return; }
  size_t n = strlen(src);
  if (n >= cap) n = cap - 1;
  memmove(dst, src, n);
  dst[n] = '\0';
}

inline char up(char c) { return (c >= 'a' && c <= 'z') ? (char)(c - 'a' + 'A') : c; }

inline bool startsWithCI(const char *s, const char *prefix) {
  while (*prefix) {
    if (up(*s) != up(*prefix)) return false;
    s++;
    prefix++;
  }
  return true;
}

inline bool isSafeText(const char *s, size_t maxLen, bool allowPipe = false) {
  if (!s) return false;
  size_t n = 0;
  for (; s[n] != '\0'; n++) {
    unsigned char c = (unsigned char)s[n];
    if (c < 0x20 || c == 0x7F) return false;
    if (!allowPipe && c == '|') return false;
    if (n >= maxLen) return false;
  }
  return true;
}

inline bool parseUintRange(const char *s, uint32_t minVal, uint32_t maxVal, uint32_t &out) {
  if (!s || s[0] == '\0') return false;
  uint32_t v = 0;
  for (size_t i = 0; s[i] != '\0'; i++) {
    if (s[i] < '0' || s[i] > '9' || i >= 10) return false;
    uint32_t d = (uint32_t)(s[i] - '0');
    if (v > (maxVal - d) / 10u) return false;
    v = v * 10u + d;
  }
  if (v < minVal || v > maxVal) return false;
  out = v;
  return true;
}

inline bool parseIntRange(const char *s, int32_t minVal, int32_t maxVal, int32_t &out) {
  if (!s || s[0] == '\0') return false;
  bool neg = false;
  size_t i = 0;
  if (s[0] == '-') { neg = true; i = 1; }
  else if (s[0] == '+') { i = 1; }
  if (s[i] == '\0') return false;
  uint32_t mag = 0;
  uint32_t lim = neg ? (uint32_t)(-(int64_t)minVal) : (uint32_t)maxVal;
  for (; s[i] != '\0'; i++) {
    if (s[i] < '0' || s[i] > '9' || i > 11) return false;
    uint32_t d = (uint32_t)(s[i] - '0');
    if (mag > (lim - d) / 10u) return false;
    mag = mag * 10u + d;
  }
  int64_t signedVal = neg ? -(int64_t)mag : (int64_t)mag;
  if (signedVal < minVal || signedVal > maxVal) return false;
  out = (int32_t)signedVal;
  return true;
}

inline size_t splitPipesFlex(const char *s, char *buf, size_t bufCap, const char **fields, size_t maxFields) {
  if (!s) return 0;
  size_t len = strlen(s);
  if (len >= bufCap) return 0;
  memcpy(buf, s, len + 1);
  size_t n = 0;
  char *p = buf;
  while (true) {
    if (n >= maxFields) return 0;
    fields[n++] = p;
    char *bar = strchr(p, '|');
    if (!bar) break;
    *bar = '\0';
    p = bar + 1;
  }
  return n;
}

}  // namespace detail

struct Sequence {
  char name[kMaxSeqNameLen + 1] = {};
  bool homeOnStop = false;
  bool relaxOnEnd = false;
  uint8_t trackCount = 0;
  detail::PsramVec<Track> tracks;
  uint8_t loopCount = 0;
  detail::PsramVec<LoopRegion> loops;
  uint8_t eventCount = 0;
  detail::PsramVec<Event> events;

  void clear() {
    name[0] = '\0';
    homeOnStop = false;
    relaxOnEnd = false;
    trackCount = 0;
    tracks.clear();
    loopCount = 0;
    loops.clear();
    eventCount = 0;
    events.clear();
  }

  void ensureDefaultTracks() {
    if (trackCount == 0 || tracks.empty()) {
      tracks.resize(2);
      trackCount = (uint8_t)tracks.size();
      if (trackCount >= 1) {
        tracks[0].index = 0;
        tracks[0].kind = TrackKind::kAudio;
        strcpy(tracks[0].name, "Audio");
      }
      if (trackCount >= 2) {
        tracks[1].index = 1;
        tracks[1].kind = TrackKind::kAnim;
        strcpy(tracks[1].name, "Animation 1");
      }
    }
  }

  // Ensures track `idx` exists if valid (0 = audio, 1..kMaxTracks-1 = anim).
  bool ensureTrackForEvent(uint8_t idx, bool isAudio) {
    if (idx >= kMaxTracks) return false;
    if (isAudio && idx != 0) return false;
    if (!isAudio && idx == 0) return false;
    if (idx < trackCount && idx < tracks.size()) return true;
    uint8_t oldCount = (uint8_t)tracks.size();
    if (!tracks.resize((size_t)idx + 1)) return false;
    for (uint8_t i = oldCount; i <= idx; i++) {
      tracks[i].index = i;
      tracks[i].kind = (i == 0) ? TrackKind::kAudio : TrackKind::kAnim;
      if (i == 0) strcpy(tracks[i].name, "Audio");
      else snprintf(tracks[i].name, sizeof(tracks[i].name), "Animation %u", (unsigned)i);
    }
    trackCount = (uint8_t)tracks.size();
    return true;
  }

  bool addEvent(const Event &ev) {
    if (eventCount >= kMaxEvents) return false;
    if (!events.push_back(ev)) return false;
    eventCount = (uint8_t)events.size();
    return true;
  }

  // Stable insertion sort by startMs (preserves authoring order for simultaneous events).
  void sortEvents() {
    uint8_t n = (uint8_t)events.size();
    eventCount = n;
    for (uint8_t i = 1; i < n; i++) {
      Event key = events[i];
      int j = (int)i - 1;
      while (j >= 0 && events[j].startMs > key.startMs) {
        events[j + 1] = events[j];
        j--;
      }
      events[j + 1] = key;
    }
  }

  bool addLoop(const LoopRegion &lp) {
    if (loopCount >= kMaxLoops) return false;
    if (lp.endMs <= lp.startMs || (lp.endMs - lp.startMs) < kMinLoopSpanMs) return false;
    if (lp.count < kMinLoopCount || lp.count > kMaxLoopCount) return false;
    for (size_t i = 0; i < loops.size(); i++) {
      const LoopRegion &ex = loops[i];
      if (lp.startMs < ex.endMs && lp.endMs > ex.startMs) return false;
    }
    if (!loops.push_back(lp)) return false;
    sortLoops();
    return true;
  }

  void sortLoops() {
    uint8_t n = (uint8_t)loops.size();
    loopCount = n;
    for (uint8_t i = 1; i < n; i++) {
      LoopRegion key = loops[i];
      int j = (int)i - 1;
      while (j >= 0 && loops[j].startMs > key.startMs) {
        loops[j + 1] = loops[j];
        j--;
      }
      loops[j + 1] = key;
    }
  }

  uint32_t wallShiftBefore(uint32_t timelineMs) const {
    uint64_t extra = 0;
    size_t n = loops.size();
    for (size_t i = 0; i < n; i++) {
      const LoopRegion &l = loops[i];
      if (l.endMs <= timelineMs) {
        extra += (uint64_t)(l.count - 1u) * (uint64_t)(l.endMs - l.startMs);
      }
    }
    return extra > 0xFFFFFFFFULL ? 0xFFFFFFFFu : (uint32_t)extra;
  }

  uint32_t timelineDurationMs() const {
    uint32_t maxEnd = 0;
    for (size_t i = 0; i < events.size(); i++) {
      uint64_t end = (uint64_t)events[i].startMs + (uint64_t)events[i].durationMs;
      uint32_t clamped = end > 0xFFFFFFFFULL ? 0xFFFFFFFFu : (uint32_t)end;
      if (clamped > maxEnd) maxEnd = clamped;
    }
    for (size_t i = 0; i < loops.size(); i++) {
      if (loops[i].endMs > maxEnd) maxEnd = loops[i].endMs;
    }
    return maxEnd;
  }

  uint32_t totalDurationMs() const {
    uint64_t maxEnd = 0;
    size_t nLoops = loops.size();
    for (size_t i = 0; i < nLoops; i++) {
      const LoopRegion &l = loops[i];
      uint64_t span = (uint64_t)(l.endMs - l.startMs);
      uint64_t lEnd = (uint64_t)l.startMs + (uint64_t)wallShiftBefore(l.startMs) +
                      (uint64_t)l.count * span;
      if (lEnd > maxEnd) maxEnd = lEnd;
    }
    size_t n = events.size();
    for (size_t i = 0; i < n; i++) {
      const Event &e = events[i];
      uint64_t wallStart = 0;
      bool inLoop = false;
      for (size_t li = 0; li < nLoops; li++) {
        const LoopRegion &l = loops[li];
        if (e.startMs >= l.startMs && e.startMs < l.endMs) {
          uint64_t prior = (uint64_t)wallShiftBefore(l.startMs);
          uint64_t repOffset = (e.track == 0)
                                   ? 0ULL
                                   : (uint64_t)(l.count - 1u) * (uint64_t)(l.endMs - l.startMs);
          wallStart = (uint64_t)l.startMs + prior + repOffset + (uint64_t)(e.startMs - l.startMs);
          inLoop = true;
          break;
        }
      }
      if (!inLoop) {
        wallStart = (uint64_t)e.startMs + (uint64_t)wallShiftBefore(e.startMs);
      }
      uint64_t end = wallStart + (uint64_t)e.durationMs;
      if (end > maxEnd) maxEnd = end;
    }
    return maxEnd > 0xFFFFFFFFULL ? 0xFFFFFFFFu : (uint32_t)maxEnd;
  }
};

// Rejects commands that would drive the feet or trigger another sequence
// recursively (sequences never touch the foot drive, #351).
inline bool isForbiddenCommand(const char *cmd) {
  if (!cmd) return true;
  while (*cmd == ' ' || *cmd == '\t') cmd++;
  if (*cmd == '\0') return true;
  if (detail::startsWithCI(cmd, "AM,SEQ") || detail::startsWithCI(cmd, "AM,DRIVE")) return true;
  return false;
}

inline bool validSeqName(const char *name) {
  if (!name || !name[0]) return false;
  return detail::isSafeText(name, kMaxSeqNameLen);
}

inline bool parseOptLine(const char *line, const char *seqName, Sequence &out) {
  if (!line || strncmp(line, "opt=", 4) != 0) return false;
  char buf[kMaxLineLen + 1];
  const char *f[3];
  if (detail::splitPipesFlex(line + 4, buf, sizeof(buf), f, 3) != 2) return false;
  const char *key = f[0];
  const char *val = f[1];
  if (strcmp(key, "pause_dome") == 0) {
    // Legacy option: random dome movement is now always paused during sequences.
    (void)seqName;
    return strcmp(val, "1") == 0 || strcmp(val, "0") == 0;
  }
  if (strcmp(key, "home_on_stop") == 0) {
    if (strcmp(val, "1") == 0) { out.homeOnStop = true; return true; }
    if (strcmp(val, "0") == 0) { out.homeOnStop = false; return true; }
    return false;
  }
  if (strcmp(key, "relax_on_end") == 0) {
    if (strcmp(val, "1") == 0) { out.relaxOnEnd = true; return true; }
    if (strcmp(val, "0") == 0) { out.relaxOnEnd = false; return true; }
    return false;
  }
  if (strcmp(key, "on_stop") == 0) {
    // Legacy option: accepted silently when reading older files.
    return val[0] == '\0' || validSeqName(val);
  }
  return false;
}

inline bool parseTrackLine(const char *line, Track &out) {
  if (!line || strncmp(line, "track=", 6) != 0) return false;
  char buf[kMaxLineLen + 1];
  const char *f[4];
  if (detail::splitPipesFlex(line + 6, buf, sizeof(buf), f, 4) != 3) return false;
  uint32_t idx = 0;
  if (!detail::parseUintRange(f[0], 0, kMaxTracks - 1, idx)) return false;
  TrackKind kind;
  if (!trackKindFromName(f[1], kind)) return false;
  if (idx == 0 && kind != TrackKind::kAudio) return false;
  if (idx > 0 && kind != TrackKind::kAnim) return false;
  if (!f[2][0] || !detail::isSafeText(f[2], kMaxTrackNameLen)) return false;
  memset(&out, 0, sizeof(out));
  out.index = (uint8_t)idx;
  out.kind = kind;
  detail::copyStr(out.name, sizeof(out.name), f[2]);
  return true;
}

inline bool parseLoopLine(const char *line, LoopRegion &out) {
  if (!line || strncmp(line, "loop=", 5) != 0) return false;
  char buf[kMaxLineLen + 1];
  const char *f[5];
  if (detail::splitPipesFlex(line + 5, buf, sizeof(buf), f, 5) != 4) return false;
  uint32_t st = 0, en = 0, cnt = 0;
  if (!detail::parseUintRange(f[0], 0, 86400000u, st)) return false;
  if (!detail::parseUintRange(f[1], 0, 86400000u, en)) return false;
  if (en <= st || (en - st) < kMinLoopSpanMs) return false;
  if (!detail::parseUintRange(f[2], kMinLoopCount, kMaxLoopCount, cnt)) return false;
  if (!detail::isSafeText(f[3], kMaxLabelLen)) return false;
  out = LoopRegion();
  out.startMs = st;
  out.endMs = en;
  out.count = (uint8_t)cnt;
  if (f[3][0]) {
    detail::copyStr(out.label, sizeof(out.label), f[3]);
  } else {
    snprintf(out.label, sizeof(out.label), "Loop x%u", (unsigned)cnt);
  }
  return true;
}

inline bool parseEventLine(const char *line, Event &out) {
  if (!line || strncmp(line, "ev=", 3) != 0) return false;
  char buf[kMaxLineLen + 1];
  const char *f[18];
  size_t nf = detail::splitPipesFlex(line + 3, buf, sizeof(buf), f, 18);
  if (nf < 4) return false;

  uint32_t track = 0, startMs = 0, durMs = 0;
  if (!detail::parseUintRange(f[0], 0, kMaxTracks - 1, track)) return false;
  if (!detail::parseUintRange(f[1], 0, 86400000u, startMs)) return false;
  if (!detail::parseUintRange(f[2], 0, 86400000u, durMs)) return false;

  memset(&out, 0, sizeof(out));
  out.track = (uint8_t)track;
  out.startMs = startMs;
  out.durationMs = durMs;
  out.startPct = -1;
  out.randMaxPct = 100;

  const char *kind = f[3];
  if (strcmp(kind, "audio_native") == 0) {
    if (nf != 6 || track != 0) return false;
    if (!f[4][0] || !detail::isSafeText(f[4], kMaxArgLen)) return false;
    if (!detail::isSafeText(f[5], kMaxLabelLen)) return false;
    out.type = EventType::kAudioNative;
    detail::copyStr(out.text, sizeof(out.text), f[4]);
    detail::copyStr(out.label, sizeof(out.label), f[5][0] ? f[5] : f[4]);
    return true;
  }
  if (strcmp(kind, "audio_hcr") == 0) {
    if (nf != 7 || track != 0) return false;
    uint8_t ch = 0;
    if (strcmp(f[4], "A") == 0) ch = 1;
    else if (strcmp(f[4], "B") == 0) ch = 2;
    else return false;
    uint32_t wav = 0;
    if (!detail::parseUintRange(f[5], 0, 9999, wav)) return false;
    if (!detail::isSafeText(f[6], kMaxLabelLen)) return false;
    out.type = EventType::kAudioHcrWav;
    out.subKind = ch;
    out.intArg = (int16_t)wav;
    detail::copyStr(out.label, sizeof(out.label), f[6]);
    return true;
  }
  if (strcmp(kind, "audio_emote") == 0) {
    if (nf != 7 || track != 0) return false;
    uint32_t emo = 0, lvl = 0;
    if (!detail::parseUintRange(f[4], 0, 4, emo)) return false;
    if (!detail::parseUintRange(f[5], 0, 1, lvl)) return false;
    if (!detail::isSafeText(f[6], kMaxLabelLen)) return false;
    out.type = EventType::kAudioHcrEmote;
    out.subKind = (uint8_t)emo;
    out.subArg = (uint8_t)lvl;
    if (out.durationMs == 0) out.durationMs = kDefaultEmoteDurationMs;
    detail::copyStr(out.label, sizeof(out.label), f[6]);
    return true;
  }
  if (strcmp(kind, "servo") == 0) {
    if (nf != 11 || track == 0) return false;
    ServoKind sk;
    if (!servoKindFromName(f[4], sk)) return false;
    if (!detail::isSafeText(f[5], kMaxBoardLen)) return false;
    if (sk == ServoKind::kCapi && f[5][0] == '\0') return false;
    uint32_t maxId = (sk == ServoKind::kManual) ? 65535u : 254u;
    uint32_t minId = (sk == ServoKind::kManual) ? 1u : 0u;
    uint32_t sid = 0;
    if (!detail::parseUintRange(f[6], minId, maxId, sid)) return false;
    int32_t sp = -1;
    uint32_t ep = 0;
    if (!detail::parseIntRange(f[7], -1, 100, sp)) return false;
    if (!detail::parseUintRange(f[8], 0, 100, ep)) return false;
    EasingKind ek;
    if (!easingFromName(f[9], ek)) return false;
    if (!detail::isSafeText(f[10], kMaxLabelLen)) return false;
    out.type = EventType::kServo;
    out.subKind = (uint8_t)sk;
    detail::copyStr(out.board, sizeof(out.board), f[5]);
    out.intArg = (int16_t)(uint16_t)sid;
    out.startPct = (int8_t)sp;
    out.endPct = (uint8_t)ep;
    out.subArg = (uint8_t)ek;
    detail::copyStr(out.label, sizeof(out.label), f[10]);
    return true;
  }
  if (strcmp(kind, "dome") == 0) {
    if (nf != 7 || track == 0) return false;
    DomeOp op;
    if (!domeOpFromName(f[4], op)) return false;
    int32_t arg = 0;
    if (!detail::parseIntRange(f[5], -359, 359, arg)) return false;
    if (op == DomeOp::kGoTo && (arg < 0 || arg > 359)) return false;
    if (op == DomeOp::kTurn && arg == 0) return false;
    if (op == DomeOp::kPause && (arg < 1 || arg > 300)) return false;
    if ((op == DomeOp::kFront || op == DomeOp::kStop || op == DomeOp::kResume) && arg != 0) return false;
    if (!detail::isSafeText(f[6], kMaxLabelLen)) return false;
    out.type = EventType::kDome;
    out.subKind = (uint8_t)op;
    out.intArg = (int16_t)arg;
    detail::copyStr(out.label, sizeof(out.label), f[6]);
    return true;
  }
  if (strcmp(kind, "capi") == 0) {
    if (nf != 7 || track == 0) return false;
    if (!f[4][0] || !detail::isSafeText(f[4], kMaxBoardLen)) return false;
    if (!f[5][0] || !detail::isSafeText(f[5], kMaxArgLen) || isForbiddenCommand(f[5])) return false;
    if (!detail::isSafeText(f[6], kMaxLabelLen)) return false;
    out.type = EventType::kCapi;
    detail::copyStr(out.board, sizeof(out.board), f[4]);
    detail::copyStr(out.text, sizeof(out.text), f[5]);
    detail::copyStr(out.label, sizeof(out.label), f[6][0] ? f[6] : f[5]);
    return true;
  }
  if (strcmp(kind, "serial") == 0) {
    if (nf < 6 || track == 0) return false;
    char cmdBuf[kMaxArgLen + 1];
    size_t pos = 0;
    for (size_t i = 4; i + 1 < nf; i++) {
      if (i > 4) {
        if (pos + 1 > kMaxArgLen) return false;
        cmdBuf[pos++] = '|';
      }
      size_t partLen = strlen(f[i]);
      if (partLen > kMaxArgLen - pos) return false;
      memcpy(cmdBuf + pos, f[i], partLen);
      pos += partLen;
    }
    cmdBuf[pos] = '\0';
    const char *lbl = f[nf - 1];
    if (!cmdBuf[0] || !detail::isSafeText(cmdBuf, kMaxArgLen, true) || isForbiddenCommand(cmdBuf)) return false;
    if (!detail::isSafeText(lbl, kMaxLabelLen)) return false;
    out.type = EventType::kSerial;
    detail::copyStr(out.text, sizeof(out.text), cmdBuf);
    if (lbl[0]) {
      detail::copyStr(out.label, sizeof(out.label), lbl);
    } else {
      size_t li = 0;
      for (size_t i = 0; cmdBuf[i] && li < kMaxLabelLen; i++) {
        if (cmdBuf[i] != '|') out.label[li++] = cmdBuf[i];
      }
      out.label[li] = '\0';
    }
    return true;
  }
  if (strcmp(kind, "bridge") == 0) {
    // bridge|<bridge label>|<eol>|<text, may contain '|'>|<label>
    if (nf < 8 || track == 0) return false;
    if (!f[4][0] || !detail::isSafeText(f[4], kMaxBridgeLabelLen)) return false;
    BridgeEol eol;
    if (!bridgeEolFromName(f[5], eol)) return false;
    char textBuf[kMaxArgLen + 1];
    size_t pos = 0;
    for (size_t i = 6; i + 1 < nf; i++) {
      if (i > 6) {
        if (pos + 1 > kMaxArgLen) return false;
        textBuf[pos++] = '|';
      }
      size_t partLen = strlen(f[i]);
      if (partLen > kMaxArgLen - pos) return false;
      memcpy(textBuf + pos, f[i], partLen);
      pos += partLen;
    }
    textBuf[pos] = '\0';
    const char *lbl = f[nf - 1];
    if (!textBuf[0] || !detail::isSafeText(textBuf, kMaxArgLen, true)) return false;
    if (!detail::isSafeText(lbl, kMaxLabelLen)) return false;
    out.type = EventType::kBridge;
    out.subKind = (uint8_t)eol;
    detail::copyStr(out.board, sizeof(out.board), f[4]);
    detail::copyStr(out.text, sizeof(out.text), textBuf);
    if (lbl[0]) {
      detail::copyStr(out.label, sizeof(out.label), lbl);
    } else {
      size_t li = 0;  // the text, without the '|' a label can't hold
      for (size_t i = 0; textBuf[i] && li < kMaxLabelLen; i++)
        if (textBuf[i] != '|') out.label[li++] = textBuf[i];
      out.label[li] = '\0';
    }
    return true;
  }
  if (strcmp(kind, "servo_op") == 0) {
    if (nf != 7 || track == 0) return false;
    ServoOp op;
    if (!servoOpFromName(f[4], op)) return false;
    if (!detail::isSafeText(f[5], kMaxBoardLen)) return false;
    if (!detail::isSafeText(f[6], kMaxLabelLen)) return false;
    out.type = EventType::kServoOp;
    out.subKind = (uint8_t)op;
    detail::copyStr(out.board, sizeof(out.board), f[5]);
    const char *fallback = op == ServoOp::kRelax ? "Relax Servos" : "Home Servos";
    detail::copyStr(out.label, sizeof(out.label), f[6][0] ? f[6] : fallback);
    return true;
  }
  if (strcmp(kind, "servo_group") == 0) {
    if ((nf != 10 && nf != 16) || track == 0) return false;
    if (!f[4][0] || !detail::isSafeText(f[4], kMaxArgLen)) return false;
    int32_t sp = -1;
    uint32_t ep = 0, stag = 0;
    if (!detail::parseIntRange(f[5], -1, 100, sp)) return false;
    if (!detail::parseUintRange(f[6], 0, 100, ep)) return false;
    EasingKind ek;
    if (!easingFromName(f[7], ek)) return false;
    if (!detail::parseUintRange(f[8], 0, 5000, stag)) return false;
    if (!detail::isSafeText(f[9], kMaxLabelLen)) return false;
    RandMode rm = RandMode::kNone;
    uint32_t rCount = 0, rMinPct = 0, rMaxPct = 100, rStagMax = 0, rSpeed = 0;
    if (nf == 16) {
      if (!randModeFromName(f[10], rm)) return false;
      if (!detail::parseUintRange(f[11], 0, 24, rCount)) return false;
      if (!detail::parseUintRange(f[12], 0, 100, rMinPct)) return false;
      if (!detail::parseUintRange(f[13], 0, 100, rMaxPct)) return false;
      if (!detail::parseUintRange(f[14], 0, 5000, rStagMax)) return false;
      if (!detail::parseUintRange(f[15], 0, 60000, rSpeed)) return false;
    }
    out.type = EventType::kServoGroup;
    detail::copyStr(out.text, sizeof(out.text), f[4]);
    out.startPct = (int8_t)sp;
    out.endPct = (uint8_t)ep;
    out.subKind = (uint8_t)rm;
    out.subArg = (uint8_t)ek;
    out.intArg = (int16_t)stag;
    out.randCount = (uint8_t)rCount;
    out.randMinPct = (uint8_t)rMinPct;
    out.randMaxPct = (uint8_t)rMaxPct;
    out.randStaggerMaxMs = (uint16_t)rStagMax;
    out.randSpeedMs = (uint16_t)rSpeed;
    detail::copyStr(out.label, sizeof(out.label), f[9][0] ? f[9] : f[4]);
    return true;
  }
  if (strcmp(kind, "axis") == 0) {
    if (nf != 10 || track == 0) return false;
    if (!f[4][0] || !detail::isSafeText(f[4], kMaxBoardLen)) return false;
    uint32_t idx = 0;
    if (strcmp(f[5], "*") == 0) {
      idx = 255;
    } else if (!detail::parseUintRange(f[5], 0, 254, idx)) {
      return false;
    }
    AxisOp op;
    if (!axisOpFromName(f[6], op)) return false;
    if ((op == AxisOp::kMove || op == AxisOp::kRel || op == AxisOp::kVel) && idx == 255) return false;
    int32_t val = 0;
    if (!detail::parseIntRange(f[7], op == AxisOp::kVel ? -100 : INT32_MIN,
                               op == AxisOp::kVel ? 100 : INT32_MAX, val)) {
      return false;
    }
    int32_t spd = -1;
    if (!detail::parseIntRange(f[8], -1, 100, spd)) return false;
    if (!detail::isSafeText(f[9], kMaxLabelLen)) return false;
    out.type = EventType::kAxis;
    out.subKind = (uint8_t)op;
    out.intArg = (int16_t)idx;
    out.axisValue = val;
    out.axisSpeed = (int8_t)spd;
    detail::copyStr(out.board, sizeof(out.board), f[4]);
    if (f[9][0]) {
      detail::copyStr(out.label, sizeof(out.label), f[9]);
    } else {
      snprintf(out.label, sizeof(out.label), "%s axis %s", f[4], axisOpName(op));
    }
    return true;
  }
  if (strcmp(kind, "light") == 0) {
    if (nf != 9 || track == 0) return false;
    if (!f[4][0] || !detail::isSafeText(f[4], kMaxBoardLen)) return false;
    uint32_t idx = 0;
    if (strcmp(f[5], "*") == 0) {
      idx = 255;
    } else if (!detail::parseUintRange(f[5], 0, 254, idx)) {
      return false;
    }
    LightOp op;
    if (!lightOpFromName(f[6], op)) return false;
    if (op == LightOp::kMode && idx == 255) return false;
    int32_t val = 0;
    if (op == LightOp::kPower) {
      uint32_t u = 0;
      if (!detail::parseUintRange(f[7], 0, 1, u)) return false;
      val = (int32_t)u;
    } else if (op == LightOp::kBright) {
      uint32_t u = 0;
      if (!detail::parseUintRange(f[7], 0, 100, u)) return false;
      val = (int32_t)u;
    } else if (op == LightOp::kColor) {
      uint32_t rgb = 0;
      if (!parseHexColor24(f[7], rgb)) return false;
      val = (int32_t)rgb;
    } else if (op == LightOp::kMode) {
      if (strcmp(f[7], "R") == 0 || strcmp(f[7], "r") == 0) {
        val = -1;
      } else {
        uint32_t m = 0;
        if (!detail::parseUintRange(f[7], 0, 254, m)) return false;
        val = (int32_t)m;
      }
    }
    if (!detail::isSafeText(f[8], kMaxLabelLen)) return false;
    out.type = EventType::kLight;
    out.subKind = (uint8_t)op;
    out.intArg = (int16_t)idx;
    out.lightValue = val;
    detail::copyStr(out.board, sizeof(out.board), f[4]);
    if (f[8][0]) {
      detail::copyStr(out.label, sizeof(out.label), f[8]);
    } else {
      snprintf(out.label, sizeof(out.label), "%s light %s", f[4], lightOpName(op));
    }
    return true;
  }
  return false;
}

class SequenceStore {
public:
  SequenceStore() = default;

  void clear() {
    for (uint8_t i = 0; i < kMaxSequences; i++) fSeqs[i].clear();
    fCount = 0;
    fLoadCur = nullptr;
  }

  bool empty() const { return fCount == 0; }
  uint8_t count() const { return fCount; }
  const Sequence &at(uint8_t i) const { return fSeqs[i]; }

  int findIndex(const char *name) const {
    if (!name || !name[0]) return -1;
    for (uint8_t i = 0; i < fCount; i++) {
      if (strcasecmp(fSeqs[i].name, name) == 0) return (int)i;
    }
    return -1;
  }

  const Sequence *findByName(const char *name) const {
    int idx = findIndex(name);
    return idx >= 0 ? &fSeqs[idx] : nullptr;
  }

  // Adds or replaces one sequence. When `replaceName` is given and exists,
  // that slot is updated (allowing renames) unless `seq.name` collides with a
  // different existing slot.
  bool upsert(const Sequence &seq, const char *replaceName = nullptr) {
    if (!validSeqName(seq.name)) return false;
    int existingByNew = findIndex(seq.name);
    int target = -1;
    if (replaceName && replaceName[0]) {
      int existingByOld = findIndex(replaceName);
      if (existingByOld >= 0) {
        if (existingByNew >= 0 && existingByNew != existingByOld) return false;
        target = existingByOld;
      }
    }
    if (target < 0) {
      if (existingByNew >= 0) {
        target = existingByNew;
      } else {
        if (fCount >= kMaxSequences) return false;
        target = (int)fCount++;
      }
    }
    fSeqs[target] = seq;
    fSeqs[target].ensureDefaultTracks();
    fSeqs[target].sortLoops();
    fSeqs[target].sortEvents();
    return true;
  }

  bool removeByName(const char *name) {
    int idx = findIndex(name);
    if (idx < 0) return false;
    for (uint8_t i = (uint8_t)idx; i + 1 < fCount; i++) {
      fSeqs[i] = std::move(fSeqs[i + 1]);
    }
    fSeqs[fCount - 1].clear();
    fCount--;
    return true;
  }

  static void checkTextInto(const char *text, size_t len, config_restore::Report &out) {
    bool seenSeq = false;
    char curName[kMaxSeqNameLen + 1] = {};
    uint8_t seqCount = 0;
    uint8_t evCount = 0;
    LoopRegion seenLoops[kMaxLoops];
    uint8_t seenLoopCount = 0;
    config_restore::checkInto(
        text, len, kMaxLineLen,
        [&](const char *line) -> bool {
          if (strncmp(line, "seq=", 4) == 0) {
            if (!validSeqName(line + 4)) return false;
            if (seqCount >= kMaxSequences) return false;
            seenSeq = true;
            detail::copyStr(curName, sizeof(curName), line + 4);
            seqCount++;
            evCount = 0;
            seenLoopCount = 0;
            return true;
          }
          if (!seenSeq) return false;
          Sequence tmpOpt;
          if (parseOptLine(line, curName, tmpOpt)) return true;
          Track tr;
          if (parseTrackLine(line, tr)) return true;
          LoopRegion lp;
          if (parseLoopLine(line, lp)) {
            if (seenLoopCount >= kMaxLoops) return false;
            for (uint8_t li = 0; li < seenLoopCount; li++) {
              if (lp.startMs < seenLoops[li].endMs && lp.endMs > seenLoops[li].startMs) return false;
            }
            seenLoops[seenLoopCount++] = lp;
            return true;
          }
          Event ev;
          if (parseEventLine(line, ev)) {
            if (evCount >= kMaxEvents) return false;
            evCount++;
            return true;
          }
          return false;
        },
        out, kMaxFileBytes);
  }

  static config_restore::Report checkText(const char *text, size_t len) {
    config_restore::Report out;
    checkTextInto(text, len, out);
    return out;
  }

  // Streaming line-by-line load API (for SD files without holding the whole file in RAM).
  void beginLoad() {
    clear();
    fLoadCur = nullptr;
  }

  void loadLine(const char *buf) {
    if (!buf) return;
    while (*buf == ' ' || *buf == '\t') buf++;
    if (buf[0] == '\0' || buf[0] == '#') return;
    if (strncmp(buf, "seq=", 4) == 0) {
      if (!validSeqName(buf + 4)) {
        fLoadCur = nullptr;
        return;
      }
      int existing = findIndex(buf + 4);
      if (existing >= 0) {
        fLoadCur = &fSeqs[existing];
        fLoadCur->clear();
        detail::copyStr(fLoadCur->name, sizeof(fLoadCur->name), buf + 4);
        fLoadCur->ensureDefaultTracks();
      } else if (fCount < kMaxSequences) {
        fLoadCur = &fSeqs[fCount++];
        fLoadCur->clear();
        detail::copyStr(fLoadCur->name, sizeof(fLoadCur->name), buf + 4);
        fLoadCur->ensureDefaultTracks();
      } else {
        fLoadCur = nullptr;
      }
      return;
    }
    if (fLoadCur) applyBodyLine(*fLoadCur, buf);
  }

  void finishLoad() {
    fLoadCur = nullptr;
    for (uint8_t k = 0; k < fCount; k++) {
      fSeqs[k].sortLoops();
      fSeqs[k].sortEvents();
    }
  }

  void loadText(const char *text, size_t len) {
    beginLoad();
    if (!text || len == 0) return;
    forEachContentLine(text, len, [&](const char *buf) -> bool {
      loadLine(buf);
      return true;
    });
    finishLoad();
  }

  static bool parseSingleSequence(const char *text, size_t len, Sequence &out) {
    out.clear();
    if (!text || len == 0) return false;
    std::unique_ptr<config_restore::Report> rep(new (std::nothrow) config_restore::Report());
    if (!rep) return false;
    checkTextInto(text, len, *rep);
    if (rep->tooBig || rep->outOfMemory || rep->problemCount > 0 || rep->settings == 0) return false;
    bool seenSeq = false;
    bool ok = true;
    forEachContentLine(text, len, [&](const char *buf) -> bool {
      if (strncmp(buf, "seq=", 4) == 0) {
        if (seenSeq || !validSeqName(buf + 4)) {
          ok = false;
          return false;
        }
        seenSeq = true;
        out.clear();
        detail::copyStr(out.name, sizeof(out.name), buf + 4);
        out.ensureDefaultTracks();
        return true;
      }
      if (seenSeq) applyBodyLine(out, buf);
      return true;
    });
    if (!ok || !seenSeq) {
      out.clear();
      return false;
    }
    out.sortLoops();
    out.sortEvents();
    return true;
  }

  static void appendSequenceText(const Sequence &seq, String &out) {
    out += "seq=";
    out += seq.name;
    out += '\n';
    if (seq.homeOnStop) out += "opt=home_on_stop|1\n";
    if (seq.relaxOnEnd) out += "opt=relax_on_end|1\n";
    size_t tCount = seq.tracks.size();
    for (size_t i = 0; i < tCount; i++) {
      const Track &t = seq.tracks[i];
      out += "track=";
      out += String((unsigned)t.index);
      out += '|';
      out += trackKindName(t.kind);
      out += '|';
      out += t.name;
      out += '\n';
    }
    size_t lCount = seq.loops.size();
    for (size_t i = 0; i < lCount; i++) {
      const LoopRegion &l = seq.loops[i];
      out += "loop=";
      out += String((unsigned long)l.startMs);
      out += '|';
      out += String((unsigned long)l.endMs);
      out += '|';
      out += String((unsigned)l.count);
      out += '|';
      out += l.label;
      out += '\n';
    }
    size_t eCount = seq.events.size();
    for (size_t i = 0; i < eCount; i++) {
      const Event &e = seq.events[i];
      out += "ev=";
      out += String((unsigned)e.track);
      out += '|';
      out += String((unsigned long)e.startMs);
      out += '|';
      out += String((unsigned long)e.durationMs);
      out += '|';
      out += eventTypeName(e.type);
      out += '|';
      switch (e.type) {
        case EventType::kAudioNative:
          out += e.text;
          out += '|';
          out += e.label;
          break;
        case EventType::kAudioHcrWav:
          out += (e.subKind == 2) ? 'B' : 'A';
          out += '|';
          out += String((int)e.intArg);
          out += '|';
          out += e.label;
          break;
        case EventType::kAudioHcrEmote:
          out += String((unsigned)e.subKind);
          out += '|';
          out += String((unsigned)e.subArg);
          out += '|';
          out += e.label;
          break;
        case EventType::kServo:
          out += servoKindName((ServoKind)e.subKind);
          out += '|';
          out += e.board;
          out += '|';
          out += String((unsigned)(uint16_t)e.intArg);
          out += '|';
          out += String((int)e.startPct);
          out += '|';
          out += String((unsigned)e.endPct);
          out += '|';
          out += easingName((EasingKind)e.subArg);
          out += '|';
          out += e.label;
          break;
        case EventType::kDome:
          out += domeOpName((DomeOp)e.subKind);
          out += '|';
          out += String((int)e.intArg);
          out += '|';
          out += e.label;
          break;
        case EventType::kCapi:
          out += e.board;
          out += '|';
          out += e.text;
          out += '|';
          out += e.label;
          break;
        case EventType::kSerial:
          out += e.text;
          out += '|';
          out += e.label;
          break;
        case EventType::kBridge:
          out += e.board;
          out += '|';
          out += bridgeEolName((BridgeEol)e.subKind);
          out += '|';
          out += e.text;
          out += '|';
          out += e.label;
          break;
        case EventType::kServoOp:
          out += servoOpName((ServoOp)e.subKind);
          out += '|';
          out += e.board;
          out += '|';
          out += e.label;
          break;
        case EventType::kServoGroup:
          out += e.text;
          out += '|';
          out += String((int)e.startPct);
          out += '|';
          out += String((unsigned)e.endPct);
          out += '|';
          out += easingName((EasingKind)e.subArg);
          out += '|';
          out += String((int)e.intArg);
          out += '|';
          out += e.label;
          if ((RandMode)e.subKind != RandMode::kNone) {
            out += '|';
            out += randModeName((RandMode)e.subKind);
            out += '|';
            out += String((unsigned)e.randCount);
            out += '|';
            out += String((unsigned)e.randMinPct);
            out += '|';
            out += String((unsigned)e.randMaxPct);
            out += '|';
            out += String((unsigned)e.randStaggerMaxMs);
            out += '|';
            out += String((unsigned)e.randSpeedMs);
          }
          break;
        case EventType::kAxis:
          out += e.board;
          out += '|';
          if (e.intArg == 255) out += '*';
          else out += String((int)e.intArg);
          out += '|';
          out += axisOpName((AxisOp)e.subKind);
          out += '|';
          out += String((long)e.axisValue);
          out += '|';
          out += String((int)e.axisSpeed);
          out += '|';
          out += e.label;
          break;
        case EventType::kLight: {
          auto lop = (LightOp)e.subKind;
          out += e.board;
          out += '|';
          if (e.intArg == 255) out += '*';
          else out += String((int)e.intArg);
          out += '|';
          out += lightOpName(lop);
          out += '|';
          if (lop == LightOp::kColor) {
            char hex[8];
            snprintf(hex, sizeof(hex), "%06X", (unsigned)((uint32_t)e.lightValue & 0xFFFFFFu));
            out += hex;
          } else if (lop == LightOp::kMode && e.lightValue < 0) {
            out += 'R';
          } else {
            out += String((long)e.lightValue);
          }
          out += '|';
          out += e.label;
          break;
        }
      }
      out += '\n';
    }
  }

  static String serializeSequence(const Sequence &seq) {
    String out;
    out.reserve(256 + seq.events.size() * 80);
    appendSequenceText(seq, out);
    return out;
  }

  // Streams /sequences.txt one sequence at a time to avoid allocating the full file in RAM.
  template <typename WriteFn>
  bool writeTo(WriteFn writeChunk) const {
    static const char kHeader[] = "# Amidala sequences (/sequences.txt)\n";
    if (!writeChunk(kHeader, sizeof(kHeader) - 1)) return false;
    String chunk;
    for (uint8_t i = 0; i < fCount; i++) {
      chunk = "";
      chunk.reserve(256 + fSeqs[i].events.size() * 80);
      appendSequenceText(fSeqs[i], chunk);
      if (!writeChunk(chunk.c_str(), chunk.length())) return false;
    }
    return true;
  }

  String serialize() const {
    String out;
    out.reserve(128 + (size_t)fCount * 512);
    out += "# Amidala sequences (/sequences.txt)\n";
    for (uint8_t i = 0; i < fCount; i++) {
      appendSequenceText(fSeqs[i], out);
    }
    return out;
  }

  static void appendSequenceJson(const Sequence &s, String &json) {
    json += "{\"name\":";
    json_text::appendString(json, s.name);
    json += ",\"duration_ms\":";
    json += String((unsigned long)s.totalDurationMs());
    json += ",\"home_on_stop\":";
    json += s.homeOnStop ? "true" : "false";
    json += ",\"relax_on_end\":";
    json += s.relaxOnEnd ? "true" : "false";
    json += ",\"tracks\":[";
    size_t tCount = s.tracks.size();
    for (size_t t = 0; t < tCount; t++) {
      if (t) json += ',';
      json += "{\"index\":";
      json += String((unsigned)s.tracks[t].index);
      json += ",\"kind\":\"";
      json += trackKindName(s.tracks[t].kind);
      json += "\",\"name\":";
      json_text::appendString(json, s.tracks[t].name);
      json += '}';
    }
    json += "],\"loops\":[";
    size_t lCount = s.loops.size();
    for (size_t l = 0; l < lCount; l++) {
      if (l) json += ',';
      json += "{\"start_ms\":";
      json += String((unsigned long)s.loops[l].startMs);
      json += ",\"end_ms\":";
      json += String((unsigned long)s.loops[l].endMs);
      json += ",\"count\":";
      json += String((unsigned)s.loops[l].count);
      json += ",\"label\":";
      json_text::appendString(json, s.loops[l].label);
      json += '}';
    }
    json += "],\"events\":[";
    size_t eCount = s.events.size();
    for (size_t j = 0; j < eCount; j++) {
      if (j) json += ',';
      const Event &e = s.events[j];
      json += "{\"track\":";
      json += String((unsigned)e.track);
      json += ",\"start_ms\":";
      json += String((unsigned long)e.startMs);
      json += ",\"duration_ms\":";
      json += String((unsigned long)e.durationMs);
      json += ",\"type\":\"";
      json += eventTypeName(e.type);
      json += "\",\"label\":";
      json_text::appendString(json, e.label);
      switch (e.type) {
        case EventType::kAudioNative:
          json += ",\"ref\":";
          json_text::appendString(json, e.text);
          break;
        case EventType::kAudioHcrWav:
          json += ",\"ch\":\"";
          json += (e.subKind == 2) ? 'B' : 'A';
          json += "\",\"wav\":";
          json += String((int)e.intArg);
          break;
        case EventType::kAudioHcrEmote:
          json += ",\"emotion\":";
          json += String((unsigned)e.subKind);
          json += ",\"level\":";
          json += String((unsigned)e.subArg);
          break;
        case EventType::kServo:
          json += ",\"servo_kind\":\"";
          json += servoKindName((ServoKind)e.subKind);
          json += "\",\"board\":";
          json_text::appendString(json, e.board);
          json += ",\"id\":";
          json += String((unsigned)(uint16_t)e.intArg);
          json += ",\"start_pct\":";
          json += String((int)e.startPct);
          json += ",\"end_pct\":";
          json += String((unsigned)e.endPct);
          json += ",\"easing\":\"";
          json += easingName((EasingKind)e.subArg);
          json += '"';
          break;
        case EventType::kDome:
          json += ",\"op\":\"";
          json += domeOpName((DomeOp)e.subKind);
          json += "\",\"arg\":";
          json += String((int)e.intArg);
          break;
        case EventType::kCapi:
          json += ",\"board\":";
          json_text::appendString(json, e.board);
          json += ",\"cmd\":";
          json_text::appendString(json, e.text);
          break;
        case EventType::kSerial:
          json += ",\"cmd\":";
          json_text::appendString(json, e.text);
          break;
        case EventType::kBridge:
          json += ",\"bridge\":";
          json_text::appendString(json, e.board);
          json += ",\"eol\":\"";
          json += bridgeEolName((BridgeEol)e.subKind);
          json += "\",\"cmd\":";
          json_text::appendString(json, e.text);
          break;
        case EventType::kServoOp:
          json += ",\"op\":\"";
          json += servoOpName((ServoOp)e.subKind);
          json += "\",\"board\":";
          json_text::appendString(json, e.board);
          break;
        case EventType::kServoGroup:
          json += ",\"group\":";
          json_text::appendString(json, e.text);
          json += ",\"start_pct\":";
          json += String((int)e.startPct);
          json += ",\"end_pct\":";
          json += String((unsigned)e.endPct);
          json += ",\"easing\":\"";
          json += easingName((EasingKind)e.subArg);
          json += "\",\"stagger_ms\":";
          json += String((int)e.intArg);
          if ((RandMode)e.subKind != RandMode::kNone) {
            json += ",\"rand_mode\":\"";
            json += randModeName((RandMode)e.subKind);
            json += "\",\"rand_count\":";
            json += String((unsigned)e.randCount);
            json += ",\"rand_min_pct\":";
            json += String((unsigned)e.randMinPct);
            json += ",\"rand_max_pct\":";
            json += String((unsigned)e.randMaxPct);
            json += ",\"rand_stagger_max_ms\":";
            json += String((unsigned)e.randStaggerMaxMs);
            json += ",\"rand_speed_ms\":";
            json += String((unsigned)e.randSpeedMs);
          }
          break;
        case EventType::kAxis:
          json += ",\"board\":";
          json_text::appendString(json, e.board);
          json += ",\"index\":";
          if (e.intArg == 255) json += "\"*\"";
          else json += String((int)e.intArg);
          json += ",\"op\":\"";
          json += axisOpName((AxisOp)e.subKind);
          json += "\",\"value\":";
          json += String((long)e.axisValue);
          json += ",\"speed\":";
          json += e.axisSpeed >= 0 ? String((int)e.axisSpeed) : String("null");
          break;
        case EventType::kLight: {
          auto lop = (LightOp)e.subKind;
          json += ",\"board\":";
          json_text::appendString(json, e.board);
          json += ",\"index\":";
          if (e.intArg == 255) json += "\"*\"";
          else json += String((int)e.intArg);
          json += ",\"op\":\"";
          json += lightOpName(lop);
          json += "\",\"value\":";
          if (lop == LightOp::kColor) {
            char hex[8];
            snprintf(hex, sizeof(hex), "%06X", (unsigned)((uint32_t)e.lightValue & 0xFFFFFFu));
            json_text::appendString(json, hex);
          } else if (lop == LightOp::kMode && e.lightValue < 0) {
            json += "\"R\"";
          } else {
            json += String((long)e.lightValue);
          }
          break;
        }
      }
      json += '}';
    }
    json += "]}";
  }

  static String buildOneJson(const Sequence &s) {
    String json;
    json.reserve(256 + s.tracks.size() * 48 + s.events.size() * 160);
    appendSequenceJson(s, json);
    return json;
  }

  // Lightweight index for GET /api/sequences (fits 100 sequences in ~6-10 KB of SRAM).
  String buildIndexJson(bool active, const char *activeName, uint32_t elapsedMs,
                        uint32_t totalMs, const char *stopReason) const {
    String json;
    json.reserve(256 + (size_t)fCount * 140);
    json += "{\"running\":";
    json += active ? "true" : "false";
    json += ",\"active\":";
    json_text::appendString(json, activeName ? activeName : "");
    json += ",\"elapsed_ms\":";
    json += String((unsigned long)elapsedMs);
    json += ",\"total_ms\":";
    json += String((unsigned long)totalMs);
    json += ",\"stopped\":";
    json += (stopReason && stopReason[0]) ? "true" : "false";
    json += ",\"stop_reason\":";
    json_text::appendString(json, stopReason ? stopReason : "");
    json += ",\"sequences\":[";
    for (uint8_t i = 0; i < fCount; i++) {
      if (i) json += ',';
      const Sequence &s = fSeqs[i];
      json += "{\"name\":";
      json_text::appendString(json, s.name);
      json += ",\"duration_ms\":";
      json += String((unsigned long)s.totalDurationMs());
      json += ",\"track_count\":";
      json += String((unsigned)s.trackCount);
      json += ",\"loop_count\":";
      json += String((unsigned)s.loopCount);
      json += ",\"event_count\":";
      json += String((unsigned)s.eventCount);
      json += ",\"home_on_stop\":";
      json += s.homeOnStop ? "true" : "false";
      json += ",\"relax_on_end\":";
      json += s.relaxOnEnd ? "true" : "false";
      json += '}';
    }
    json += "]}";
    return json;
  }

  String buildJson(bool active, const char *activeName, uint32_t elapsedMs,
                   uint32_t totalMs, const char *stopReason) const {
    size_t totalEvents = 0;
    for (uint8_t i = 0; i < fCount; i++) totalEvents += fSeqs[i].events.size();
    String json;
    json.reserve(512 + (size_t)fCount * 180 + totalEvents * 160);
    json += "{\"running\":";
    json += active ? "true" : "false";
    json += ",\"active\":";
    json_text::appendString(json, activeName ? activeName : "");
    json += ",\"elapsed_ms\":";
    json += String((unsigned long)elapsedMs);
    json += ",\"total_ms\":";
    json += String((unsigned long)totalMs);
    json += ",\"stopped\":";
    json += (stopReason && stopReason[0]) ? "true" : "false";
    json += ",\"stop_reason\":";
    json_text::appendString(json, stopReason ? stopReason : "");
    json += ",\"sequences\":[";
    for (uint8_t i = 0; i < fCount; i++) {
      if (i) json += ',';
      appendSequenceJson(fSeqs[i], json);
    }
    json += "]}";
    return json;
  }

private:
  template <typename Fn>
  static void forEachContentLine(const char *text, size_t len, Fn fn) {
    char buf[kMaxLineLen + 1];
    size_t i = 0;
    while (i < len) {
      size_t start = i;
      while (i < len && text[i] != '\n' && text[i] != '\r') i++;
      size_t n = i - start;
      if (i < len && text[i] == '\r') {
        i++;
        if (i < len && text[i] == '\n') i++;
      } else if (i < len) {
        i++;
      }
      size_t s = start;
      while (s < start + n && (text[s] == ' ' || text[s] == '\t')) s++;
      if (s == start + n || text[s] == '#') continue;
      if (n > kMaxLineLen) continue;
      memcpy(buf, text + start, n);
      buf[n] = '\0';
      if (!fn(buf)) break;
    }
  }

  static void applyBodyLine(Sequence &seq, const char *buf) {
    if (parseOptLine(buf, seq.name, seq)) return;
    Track tr;
    if (parseTrackLine(buf, tr)) {
      if (seq.ensureTrackForEvent(tr.index, tr.kind == TrackKind::kAudio)) {
        detail::copyStr(seq.tracks[tr.index].name, sizeof(seq.tracks[tr.index].name), tr.name);
      }
      return;
    }
    LoopRegion lp;
    if (parseLoopLine(buf, lp)) {
      seq.addLoop(lp);
      return;
    }
    Event ev;
    if (parseEventLine(buf, ev) && seq.eventCount < kMaxEvents) {
      bool isAudio = (ev.type == EventType::kAudioNative ||
                      ev.type == EventType::kAudioHcrWav ||
                      ev.type == EventType::kAudioHcrEmote);
      if (seq.ensureTrackForEvent(ev.track, isAudio)) {
        seq.addEvent(ev);
      }
    }
  }

  uint8_t fCount = 0;
  Sequence *fLoadCur = nullptr;
  Sequence fSeqs[kMaxSequences];
};

}  // namespace sequence_store
