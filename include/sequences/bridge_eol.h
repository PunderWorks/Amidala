// bridge_eol.h
// A sequence bridge event's line ending (sequence_store.h): the bytes sent
// after its text. `auto` lets the sender pick from what's attached
// (can_bridge_sender.h). Plain C++, with nothing else, so the sender needn't
// pull in the sequence store.
#pragma once

#include <stdint.h>
#include <string.h>

namespace sequence_store {

// A bridge event's line ending, after its text.
enum class BridgeEol : uint8_t { kAuto = 0, kNone = 1, kCr = 2, kLf = 3, kCrLf = 4 };

inline const char *bridgeEolName(BridgeEol e) {
  switch (e) {
    case BridgeEol::kNone: return "none";
    case BridgeEol::kCr: return "cr";
    case BridgeEol::kLf: return "lf";
    case BridgeEol::kCrLf: return "crlf";
    default: return "auto";
  }
}

inline bool bridgeEolFromName(const char *s, BridgeEol &out) {
  if (!s) return false;
  static const BridgeEol kAll[] = {BridgeEol::kAuto, BridgeEol::kNone, BridgeEol::kCr, BridgeEol::kLf,
                                   BridgeEol::kCrLf};
  for (BridgeEol e : kAll) {
    if (strcmp(s, bridgeEolName(e)) == 0) {
      out = e;
      return true;
    }
  }
  return false;
}

}  // namespace sequence_store
