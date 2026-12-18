// hcr_wav_list.h
// The WAV files on the HCR vocalizer's SD card, read one entry at a time
// with its <QLn> query (vocalizer firmware v7 and later, HCR API 1.1.0).
//
//   Amidala -> HCR:  <QL0>
//   HCR -> Amidala:  <QL,0,12,1500,0012 beep.wav>   index, file number, length
//                                                    in ms (-1 if unknown), name
//   ...one request per reply, until a reply with file number -1 (past the end).
//
// The replies arrive on Amidala's main serial port, which other readers share
// (the Serial Monitor tap, AM,... commands, a power board behind a WCB). So
// nothing reads the port for the HCR: every byte read from it is offered to
// HcrFrameReader, which picks out "<...>" frames.
//
// Pure logic, so it's unit tested natively (test/test_hcr_wav_list).
#pragma once

#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include <vector>

// Picks "<...>" frames out of a byte stream that also carries other traffic.
class HcrFrameReader {
public:
  static const size_t kMax = 127;  // longer frames are dropped

  // True when b completes a frame; frame() is then its text, without the
  // angle brackets, until the next feed().
  bool feed(uint8_t b) {
    if (b == '<') {
      fLen = 0;
      fIn = true;
      fOverflow = false;
      return false;
    }
    if (!fIn) return false;
    if (b == '>') {
      fIn = false;
      if (fOverflow) return false;
      fBuf[fLen] = '\0';
      return true;
    }
    if (b == '\r' || b == '\n') {  // frames never span lines
      fIn = false;
      return false;
    }
    if (fLen < kMax) fBuf[fLen++] = (char)b;
    else fOverflow = true;
    return false;
  }
  const char *frame() const { return fBuf; }

private:
  char fBuf[kMax + 1] = {0};
  size_t fLen = 0;
  bool fIn = false;
  bool fOverflow = false;
};

struct HcrWav {
  static const size_t kNameMax = 63;  // longer names are cut short
  int number = -1;                    // the number PlayWAV takes (0012 -> 12)
  long durationMs = -1;               // -1 if the HCR couldn't read it
  char name[kNameMax + 1] = {0};
};

// Reads a decimal integer (optionally negative) up to the next comma; returns
// just past the comma, or nullptr if the field is empty or not a number.
inline const char *hcrQlIntField(const char *s, long &value) {
  bool negative = (*s == '-');
  if (negative) s++;
  if (*s < '0' || *s > '9') return nullptr;
  long v = 0;
  while (*s >= '0' && *s <= '9') {
    if (v < 100000000L) v = v * 10 + (*s - '0');
    s++;
  }
  if (*s != ',') return nullptr;
  value = negative ? -v : v;
  return s + 1;
}

// Parses a <QL> reply, given without its brackets ("QL,0,12,1500,0012 beep.wav").
// The name is everything after the fourth comma: names may hold commas.
// Same format as HCR API 1.1.0's hcrParseWAVInfo().
inline bool hcrParseQl(const char *frame, long &index, HcrWav &out) {
  if (!frame || strncmp(frame, "QL,", 3) != 0) return false;
  long idx, number, duration;
  const char *p = hcrQlIntField(frame + 3, idx);
  if (p) p = hcrQlIntField(p, number);
  if (p) p = hcrQlIntField(p, duration);
  if (!p) return false;
  index = idx;
  out.number = (int)number;
  out.durationMs = duration;
  strncpy(out.name, p, HcrWav::kNameMax);
  out.name[HcrWav::kNameMax] = '\0';
  return true;
}

// Steps through the list: one <QLn> request per reply, so the HCR's
// 9600-baud link is never flooded. A request with no reply is sent again;
// when retries run out the list stops where it got to.
class HcrWavList {
public:
  enum State {
    kIdle,        // not read yet
    kReading,
    kDone,        // the whole list
    kNoReply,     // nothing came back: firmware before v7, or no route back
    kIncomplete,  // replies stopped partway
  };
  static const uint32_t kReplyTimeoutMs = 1500;
  static const uint8_t kRetries = 2;
  static const size_t kMaxWavs = 255;  // more and the list stops (truncated())

  typedef void (*Request)(void *ctx, long index);
  void setRequest(Request r, void *ctx) {
    fRequest = r;
    fCtx = ctx;
  }

  // Starts (or restarts) reading the list from the first entry.
  void start(uint32_t nowMs) {
    fWavs.clear();
    fTruncated = false;
    fState = kReading;
    fNext = 0;
    fTries = 0;
    send(nowMs);
  }

  // Stops reading, e.g. when the HCR stops being the audio board.
  void reset() {
    fWavs.clear();
    fWavs.shrink_to_fit();
    fTruncated = false;
    fState = kIdle;
  }

  // A frame from the HCR (HcrFrameReader). Anything but the awaited QL
  // reply is ignored, so stray or repeated replies can't skip an entry.
  void onFrame(const char *frame, uint32_t nowMs) {
    if (fState != kReading) return;
    long index;
    HcrWav w;
    if (!hcrParseQl(frame, index, w) || index != fNext) return;
    if (w.number < 0) {  // past the end of the list
      fState = kDone;
      return;
    }
    fWavs.push_back(w);
    if (fWavs.size() >= kMaxWavs) {
      fTruncated = true;
      fState = kDone;
      return;
    }
    fNext++;
    fTries = 0;
    send(nowMs);
  }

  void tick(uint32_t nowMs) {
    if (fState != kReading || nowMs - fSentMs < kReplyTimeoutMs) return;
    if (fTries < kRetries) {
      fTries++;
      send(nowMs);
      return;
    }
    fState = fWavs.empty() ? kNoReply : kIncomplete;
  }

  State state() const { return fState; }
  size_t count() const { return fWavs.size(); }
  const HcrWav &at(size_t i) const { return fWavs[i]; }
  bool truncated() const { return fTruncated; }

  static const char *stateName(State s) {
    switch (s) {
    case kReading: return "reading";
    case kDone: return "done";
    case kNoReply: return "noreply";
    case kIncomplete: return "incomplete";
    default: return "idle";
    }
  }

private:
  void send(uint32_t nowMs) {
    fSentMs = nowMs;
    if (fRequest) fRequest(fCtx, fNext);
  }

  std::vector<HcrWav> fWavs;
  State fState = kIdle;
  long fNext = 0;
  uint8_t fTries = 0;
  uint32_t fSentMs = 0;
  bool fTruncated = false;
  Request fRequest = nullptr;
  void *fCtx = nullptr;
};
