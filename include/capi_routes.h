// capi_routes.h
// Routes outbound command pieces to registered, reporting daughter boards
// using the command prefixes they declared in Capabilities API discovery
// (#363 steps 3-5):
//
// - Case-sensitive starts-with matching; longest matching prefix wins.
// - Clashed prefixes (declared by two or more active boards) route to
//   neither, and unregistered or not-reporting boards do not route.
// - Amidala's own commands ("AM,...") are never routed away.
// - Sends on the link the board answered on: CAN (node from hub), WCB mesh
//   (unicast to its mesh node), or main serial port (unless the Maestro
//   holds it). Any unmatched piece or failed send falls through to `rest`
//   for the existing mesh/serial path.
//
// Pure, hardware-free, and natively testable.
#pragma once

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "amidala_command.h"
#include "capi_hub.h"

namespace capi_routes {

constexpr size_t kMaxPiece = 200;
constexpr size_t kMaxCanText = 120;  // punderworks.command.Text / can_routes::kMaxText

struct Target {
  uint8_t boardIndex = 0;
  capi_hub::Port port = capi_hub::kMainPort;
  uint8_t node = 0;              // mesh node (kMeshPort) or CAN node (kCanPort), 0 for kMainPort
  const char *prefix = nullptr;  // matched prefix string inside hub
};

class Sender {
public:
  virtual bool sendMain(const char *piece) = 0;
  virtual bool sendMesh(uint8_t node, const char *piece) = 0;
  virtual bool sendCan(uint8_t node, const char *piece) {
    (void)node;
    (void)piece;
    return false;
  }

protected:
  ~Sender() {}
};

// Finds the registered, reporting board whose non-clashed prefix gives the
// longest case-sensitive starts-with match for `piece`.
inline bool match(const capi_hub::Hub &hub, const char *piece, Target &out) {
  if (!piece || !piece[0] || amcmd::isMine(piece)) return false;

  bool found = false;
  size_t bestLen = 0;
  for (uint8_t i = 0; i < hub.client().boardCount(); i++) {
    const capabilities::KnownBoard &b = hub.client().board(i);
    const capi_hub::BoardExtra &x = hub.extra(i);
    if (!x.registered || !x.capsRead || x.readingCaps() || !b.portKnown ||
        b.status != capabilities::BoardStatus::kReporting) {
      continue;
    }
    for (uint8_t p = 0; p < x.prefixCount; p++) {
      const char *px = x.prefixes[p];
      size_t len = strlen(px);
      if (len == 0 || len <= bestLen) continue;
      if (strncmp(piece, px, len) != 0) continue;
      if (hub.prefixClashed(px)) continue;
      bestLen = len;
      found = true;
      out.boardIndex = i;
      out.port = static_cast<capi_hub::Port>(b.port);
      out.prefix = px;
      if (out.port == capi_hub::kMeshPort) {
        out.node = x.meshKnown ? x.meshNode : 0;
      } else if (out.port == capi_hub::kCanPort) {
        out.node = hub.canNodeFor(b.id);
      } else {
        out.node = 0;
      }
    }
  }
  return found;
}

// Splits `cmd` on `delim` and routes each matching piece over its board's link.
// Unmatched pieces or failed sends are rejoined with `delim` into `rest`.
// Returns how many pieces were sent.
inline uint8_t routeCommand(const char *cmd, char delim, const capi_hub::Hub &hub, Sender &sender,
                            char *rest, size_t restCap) {
  if (restCap) rest[0] = '\0';
  if (!cmd) return 0;

  uint8_t sent = 0;
  size_t out = 0;
  const char *p = cmd;
  while (true) {
    const char *end = strchr(p, delim);
    size_t len = end ? (size_t)(end - p) : strlen(p);
    if (len > 0) {
      bool routed = false;
      if (len <= kMaxPiece) {
        char piece[kMaxPiece + 1];
        memcpy(piece, p, len);
        piece[len] = '\0';
        Target t;
        if (match(hub, piece, t)) {
          switch (t.port) {
          case capi_hub::kCanPort:
            routed = hub.canReady() && t.node != 0 && len <= kMaxCanText &&
                     sender.sendCan(t.node, piece);
            break;
          case capi_hub::kMeshPort:
            routed = hub.meshReady() && t.node != 0 && sender.sendMesh(t.node, piece);
            break;
          case capi_hub::kMainPort:
            routed = hub.mainReady() && sender.sendMain(piece);
            break;
          default:
            break;
          }
        }
      }
      if (routed) {
        sent++;
      } else if (out + len + (out ? 1 : 0) < restCap) {
        if (out) rest[out++] = delim;
        memcpy(rest + out, p, len);
        out += len;
        rest[out] = '\0';
      }
    }
    if (!end) break;
    p = end + 1;
  }
  return sent;
}

}  // namespace capi_routes
