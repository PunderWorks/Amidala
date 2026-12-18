// command_split.h
// Shared delimiter-splitting helper for serial command routers (amcmd,
// maestro, can_routes, capi_routes). Splits `cmd` on `delim` and rejoins
// unconsumed non-empty pieces into `rest` separated by `delim`.
#pragma once

#include <stddef.h>
#include <string.h>

namespace cmd_split {

// Calls `onPiece(piecePtr, pieceLen)` for each non-empty segment of `cmd`
// separated by `delim`. Whenever `onPiece` returns false, the segment is
// appended to `rest` (rejoined with `delim`) if it fits within `restCap`.
template <typename PieceFn>
inline void routePieces(const char *cmd, char delim, char *rest, size_t restCap,
                        PieceFn onPiece) {
  if (restCap) rest[0] = '\0';
  if (!cmd) return;
  size_t out = 0;
  const char *p = cmd;
  while (true) {
    const char *end = strchr(p, delim);
    size_t len = end ? (size_t)(end - p) : strlen(p);
    if (len > 0 && !onPiece(p, len)) {
      if (out + len + (out ? 1 : 0) < restCap) {
        if (out) rest[out++] = delim;
        memcpy(rest + out, p, len);
        out += len;
        rest[out] = '\0';
      }
    }
    if (!end) break;
    p = end + 1;
  }
}

}  // namespace cmd_split
