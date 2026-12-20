// capi_rollcall_dedup.h
// Cross-port roll-call HERE deduplication for WCB-bridged setups where
// Amidala has both a wired WCB on main serial (kMainPort) and the WCB_Client
// ESP-NOW mesh (kMeshPort). Identical HERE echoes across those two ports in
// the same roll-call round are suppressed (preferring kMeshPort in round 2
// for unicast routing), while same-port duplicates, differing BoardInfo, and
// CAN+mesh duplicates are forwarded so CapiClient flags them.
//
// Pure, heap-free, no Arduino/hardware dependencies.
#pragma once

#include <stdint.h>
#include <string.h>

#include <CapabilitiesAPI.h>

#include "capi/capi_hub_types.h"

namespace capi_hub {

template <uint8_t MaxBoards>
class RollCallDedup {
public:
  RollCallDedup() { clear(); }

  void clear() {
    memset(fEntries, 0, sizeof(fEntries));
    fNonce[0] = '\0';
  }

  void trackWho(const char *line, size_t size) {
    static const char kWhoPrefix[] = "CAPI,*,WHO?,";
    static const size_t kWhoPrefixLen = sizeof(kWhoPrefix) - 1;
    if (size <= kWhoPrefixLen || strncmp(line, kWhoPrefix, kWhoPrefixLen) != 0) return;
    const char *nonce = line + kWhoPrefixLen;
    size_t len = size - kWhoPrefixLen;
    if (len >= 3 && nonce[len - 3] == '*') len -= 3;
    if (len == 0 || len > cap::kMaxNonceLength) return;
    if (cap::Span::of(nonce, len).equals(fNonce)) return;
    memcpy(fNonce, nonce, len);
    fNonce[len] = '\0';
    for (uint8_t i = 0; i < MaxBoards; i++) {
      fEntries[i].mainCount = 0;
      fEntries[i].meshCount = 0;
      fEntries[i].forwardedInRound = false;
    }
  }

  bool shouldFilter(bool rollCallRunning, Port port, const cap::Reply &reply) {
    if (!rollCallRunning || fNonce[0] == '\0') return false;
    if (port != kMainPort && port != kMeshPort) return false;
    if (!reply.nonce.equals(fNonce)) return false;

    int found = -1;
    int freeSlot = -1;
    for (uint8_t i = 0; i < MaxBoards; i++) {
      if (fEntries[i].used) {
        if (reply.board.equals(fEntries[i].id)) {
          found = i;
          break;
        }
      } else if (freeSlot < 0) {
        freeSlot = i;
      }
    }

    if (found < 0) {
      if (freeSlot < 0) return false;
      Entry &e = fEntries[freeSlot];
      memset(&e, 0, sizeof(e));
      e.used = true;
      copySpan(e.id, sizeof(e.id), reply.board);
      storeBoardInfo(e, reply.info);
      if (port == kMeshPort) {
        e.meshCount = 1;
        e.seenOnMeshAnyRound = true;
      } else {
        e.mainCount = 1;
      }
      e.forwardedInRound = true;
      return false;
    }

    Entry &e = fEntries[found];
    if (!sameBoardInfo(e, reply.info)) {
      if (e.mainCount == 0 && e.meshCount == 0) {
        storeBoardInfo(e, reply.info);
        e.seenOnMeshAnyRound = (port == kMeshPort);
        if (port == kMeshPort) e.meshCount = 1;
        else e.mainCount = 1;
        e.forwardedInRound = true;
        return false;
      }
      return false;
    }

    if (port == kMainPort) {
      if (e.mainCount > 0) {
        if (e.mainCount < 255) e.mainCount++;
        e.forwardedInRound = true;
        return false;
      }
      e.mainCount = 1;
      if (e.meshCount == 1 && e.forwardedInRound) return true;
      if (e.meshCount == 0 && e.seenOnMeshAnyRound) return true;
      e.forwardedInRound = true;
      return false;
    }

    if (e.meshCount > 0) {
      if (e.meshCount < 255) e.meshCount++;
      e.forwardedInRound = true;
      return false;
    }
    e.meshCount = 1;
    e.seenOnMeshAnyRound = true;
    if (e.mainCount == 1 && e.forwardedInRound) return true;
    e.forwardedInRound = true;
    return false;
  }

private:
  struct Entry {
    bool used;
    char id[cap::kMaxBoardIdLength + 1];
    uint8_t protocol;
    char name[cap::kMaxNameLength + 1];
    char firmware[cap::kMaxFirmwareLength + 1];
    char firmwareDate[11];
    bool hasConfigRev;
    uint16_t configRev;
    uint8_t mainCount;
    uint8_t meshCount;
    bool seenOnMeshAnyRound;
    bool forwardedInRound;
  };

  static void storeBoardInfo(Entry &e, const cap::BoardInfo &info) {
    e.protocol = info.protocol;
    copySpan(e.name, sizeof(e.name), info.name);
    copySpan(e.firmware, sizeof(e.firmware), info.firmware);
    copySpan(e.firmwareDate, sizeof(e.firmwareDate), info.firmwareDate);
    e.hasConfigRev = info.hasConfigRev;
    e.configRev = info.configRev;
  }

  static bool sameBoardInfo(const Entry &e, const cap::BoardInfo &info) {
    if (e.protocol != info.protocol) return false;
    if (!info.name.equals(e.name)) return false;
    if (!info.firmware.equals(e.firmware)) return false;
    if (!info.firmwareDate.equals(e.firmwareDate)) return false;
    if (e.hasConfigRev != info.hasConfigRev) return false;
    if (e.hasConfigRev && e.configRev != info.configRev) return false;
    return true;
  }

  Entry fEntries[MaxBoards] = {};
  char fNonce[cap::kMaxNonceLength + 1] = "";
};

}  // namespace capi_hub
