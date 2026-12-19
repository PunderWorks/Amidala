// servo_group_dispatch.h
// Pure C++ helper that fans a NamedGroup move out to CAPI bitmask moves
// (0 ms skew per board, split into normal vs. inverted masks), single CAPI
// moves (single bit or index >= 32), Amidala local servos, and Manual servos.
//
// No Arduino/SD/CAN dependencies; unit-tested natively.
#pragma once

#include <stdint.h>
#include <string.h>

#include "sequences/sequence_store.h"
#include "servos/servo_store.h"

namespace servo_group_dispatch {

class Sink {
public:
  virtual ~Sink() {}
  virtual bool isCapiManaged(const char *board, uint8_t idx) {
    (void)board;
    (void)idx;
    return false;
  }
  virtual void moveCapiSingle(const char *board, uint8_t idx, int8_t startPct, uint8_t endPct,
                              uint16_t durationMs, sequence_store::EasingKind easing) = 0;
  virtual void moveCapiMask(const char *board, uint32_t mask, int8_t startPct, uint8_t endPct,
                            uint16_t durationMs, sequence_store::EasingKind easing) = 0;
  virtual void moveAmidala(uint8_t idx, int8_t startPct, uint8_t endPct,
                           uint16_t durationMs, sequence_store::EasingKind easing) = 0;
  virtual void moveManual(uint16_t id, int8_t startPct, uint8_t endPct,
                          uint16_t durationMs, sequence_store::EasingKind easing) = 0;
};

inline uint8_t applyInvert(uint8_t pct, bool invert) {
  if (pct > 100) pct = 100;
  return invert ? (uint8_t)(100u - pct) : pct;
}

inline int8_t applyInvertStart(int8_t startPct, bool invert) {
  if (startPct < 0) return -1;
  uint8_t clamped = startPct > 100 ? 100 : (uint8_t)startPct;
  return (int8_t)(invert ? (100u - clamped) : clamped);
}

inline void emitMaskOrSingle(const char *board, uint32_t mask, int8_t startPct, uint8_t endPct,
                             uint16_t durationMs, sequence_store::EasingKind easing, Sink &sink) {
  if (mask == 0) return;
  if ((mask & (mask - 1u)) == 0) {
    // Exactly one bit set: emit single-servo move.
    for (uint8_t bit = 0; bit < 32; bit++) {
      if ((mask & (1u << bit)) != 0) {
        sink.moveCapiSingle(board, bit, startPct, endPct, durationMs, easing);
        return;
      }
    }
  }
  sink.moveCapiMask(board, mask, startPct, endPct, durationMs, easing);
}

inline void dispatchGroup(const servo_store::NamedGroup &g, int8_t startPct, uint8_t endPct,
                          uint16_t durationMs, sequence_store::EasingKind easing, Sink &sink) {
  struct Bucket {
    char board[servo_store::kMaxBoardLen + 1];
    uint32_t normalMask;
    uint32_t invMask;
  };
  Bucket buckets[servo_store::kMaxGroupMembers];
  uint8_t bucketCount = 0;

  for (uint8_t i = 0; i < g.memberCount; i++) {
    const servo_store::GroupMember &m = g.members[i];
    if (m.kind == servo_store::MemberKind::kCapi) {
      if (sink.isCapiManaged(m.board, (uint8_t)m.id)) continue;
      if (m.id < 32) {
        int bIdx = -1;
        for (uint8_t b = 0; b < bucketCount; b++) {
          if (strcmp(buckets[b].board, m.board) == 0) {
            bIdx = (int)b;
            break;
          }
        }
        if (bIdx < 0 && bucketCount < servo_store::kMaxGroupMembers) {
          bIdx = (int)bucketCount++;
          servo_store::detail::copyStr(buckets[bIdx].board, sizeof(buckets[bIdx].board), m.board);
          buckets[bIdx].normalMask = 0;
          buckets[bIdx].invMask = 0;
        }
        if (bIdx >= 0) {
          if (m.invert) buckets[bIdx].invMask |= (1u << m.id);
          else buckets[bIdx].normalMask |= (1u << m.id);
        }
      } else {
        sink.moveCapiSingle(m.board, (uint8_t)m.id, applyInvertStart(startPct, m.invert),
                            applyInvert(endPct, m.invert), durationMs, easing);
      }
    } else if (m.kind == servo_store::MemberKind::kAmidala) {
      sink.moveAmidala((uint8_t)m.id, applyInvertStart(startPct, m.invert),
                       applyInvert(endPct, m.invert), durationMs, easing);
    } else if (m.kind == servo_store::MemberKind::kManual) {
      sink.moveManual(m.id, applyInvertStart(startPct, m.invert),
                      applyInvert(endPct, m.invert), durationMs, easing);
    }
  }

  for (uint8_t b = 0; b < bucketCount; b++) {
    emitMaskOrSingle(buckets[b].board, buckets[b].normalMask, startPct, endPct,
                     durationMs, easing, sink);
    emitMaskOrSingle(buckets[b].board, buckets[b].invMask, applyInvertStart(startPct, true),
                     applyInvert(endPct, true), durationMs, easing, sink);
  }
}

}  // namespace servo_group_dispatch
