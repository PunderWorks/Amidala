// wav_duration.h
// Pure RIFF/WAVE header duration parser (#351/#352).
// Walks RIFF/WAVE chunks inside a header buffer (typically the first 256 bytes
// of a .wav file on SD) to find "fmt " (byteRate) and "data" (dataBytes) and
// computes duration in milliseconds.
//
// Pure C++ with no Arduino dependency, natively unit-tested.
#pragma once

#include <stddef.h>
#include <stdint.h>
#include <string.h>

namespace wav_duration {

inline uint32_t readLe32(const uint8_t *p) {
  return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

// Returns duration in ms from a RIFF/WAVE header buffer, or 0 if invalid,
// truncated before "fmt " and "data" chunk headers, or byteRate == 0.
inline uint32_t parseHeaderMs(const uint8_t *buf, size_t len) {
  if (!buf || len < 12) return 0;
  if (memcmp(buf, "RIFF", 4) != 0 || memcmp(buf + 8, "WAVE", 4) != 0) return 0;

  uint32_t byteRate = 0;
  uint32_t dataBytes = 0;
  bool haveFmt = false;
  bool haveData = false;

  size_t pos = 12;
  while (pos + 8 <= len) {
    const uint8_t *id = buf + pos;
    uint32_t chunkSize = readLe32(buf + pos + 4);
    size_t payload = pos + 8;

    if (memcmp(id, "fmt ", 4) == 0) {
      if (chunkSize >= 12 && payload + 12 <= len) {
        byteRate = readLe32(buf + payload + 8);
        haveFmt = byteRate > 0;
      }
    } else if (memcmp(id, "data", 4) == 0) {
      dataBytes = chunkSize;
      haveData = true;
    }

    if (haveFmt && haveData) break;

    // RIFF chunks are padded to an even byte boundary.
    uint64_t step = (uint64_t)chunkSize + (chunkSize & 1u);
    if (step > (uint64_t)(len - payload)) break;
    pos = payload + (size_t)step;
  }

  if (!haveFmt || !haveData || byteRate == 0) return 0;
  uint64_t ms = ((uint64_t)dataBytes * 1000ULL) / (uint64_t)byteRate;
  if (ms > 0xFFFFFFFFULL) return 0xFFFFFFFFu;
  return (uint32_t)ms;
}

}  // namespace wav_duration
