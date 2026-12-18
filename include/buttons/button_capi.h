// button_capi.h
// ButtonAction::kCapiCmd: a button or gesture that sends a command declared
// by a CAPI daughter board (CMD,LIST?, #368).
//
// Storing the command string directly in its own (board, cmd) slot means
// builders can pick any board command on a button or gesture without first
// creating a matching saved command on the Commands page. Identical pairs share
// a slot and unused slots are reclaimed automatically when reassigned.
//
// In config.txt and the web API, after the type (18):
//   <serialid>,<board>,<cmd>   e.g. "0,ASTRO,DM:LEIA" (<cmd> runs to end of
//                              line so commands with commas work)
//
// Plain C++ on AmidalaParameters, unit-tested natively.
#pragma once

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "buttons/button_slot_pool.h"
#include "config/params.h"

namespace button_capi {

static const uint8_t kMaxBoardId = 6;  // capabilities::kMaxBoardIdLength

inline bool validBoard(const char *s) {
  if (!s || !s[0]) return false;
  size_t n = strlen(s);
  if (n > kMaxBoardId || n >= kCapiBoardLen) return false;
  for (size_t i = 0; i < n; i++) {
    unsigned char u = (unsigned char)s[i];
    if (u <= 0x20 || u >= 0x7F || s[i] == ',' || s[i] == '"' || s[i] == '\\') return false;
  }
  return true;
}

inline bool validCmd(const char *s) {
  if (!s || !s[0]) return false;
  size_t n = strlen(s);
  if (n >= kCapiCmdLen) return false;
  for (size_t i = 0; i < n; i++) {
    unsigned char u = (unsigned char)s[i];
    if (u < 0x20 || u >= 0x7F || s[i] == '"' || s[i] == '\\') return false;
  }
  return true;
}

inline bool isCapi(const ButtonAction &b) {
  return b.action == ButtonAction::kCapiCmd;
}

inline const CapiCmdRef *ref(const AmidalaParameters &p, const ButtonAction &b) {
  if (!isCapi(b) || b.capi.slot >= kCapiCmdSlots) return nullptr;
  const CapiCmdRef &r = p.capiCmdRefs[b.capi.slot];
  return (r.board[0] && r.cmd[0]) ? &r : nullptr;
}

inline void markUsed(const AmidalaParameters &p, bool used[kCapiCmdSlots]) {
  button_slot_pool::markUsed<kCapiCmdSlots>(
      p, used, [](const ButtonAction &b) { return isCapi(b); },
      [](const ButtonAction &b) { return b.capi.slot; });
}

inline int acquire(AmidalaParameters &p, const char *board, const char *cmd) {
  return button_slot_pool::acquire<kCapiCmdSlots>(
      p,
      [board, cmd](AmidalaParameters &params) {
        for (uint8_t i = 0; i < kCapiCmdSlots; i++) {
          if (strcmp(params.capiCmdRefs[i].board, board) == 0 &&
              strcmp(params.capiCmdRefs[i].cmd, cmd) == 0)
            return (int)i;
        }
        return -1;
      },
      [board, cmd](AmidalaParameters &params, uint8_t i) {
        strcpy(params.capiCmdRefs[i].board, board);
        strcpy(params.capiCmdRefs[i].cmd, cmd);
      },
      [](const ButtonAction &b) { return isCapi(b); },
      [](const ButtonAction &b) { return b.capi.slot; });
}

using Parse = button_slot_pool::Parse;
using button_slot_pool::readUint;

// Sets `b` from what follows "18," ("<serialid>,<board>,<cmd>"). `b` is
// cleared first and stays cleared (kNone) if the text is refused.
inline Parse parse(AmidalaParameters &p, ButtonAction &b, const char *args) {
  memset(&b, 0, sizeof(b));
  uint32_t id = 0;
  const char *s = args ? readUint(args, 0xFFFF, id) : nullptr;
  if (!s || *s != ',') return Parse::kBad;
  s++;

  const char *comma = strchr(s, ',');
  if (!comma) return Parse::kBad;
  size_t bn = (size_t)(comma - s);
  if (bn >= kCapiBoardLen) return Parse::kBad;
  char board[kCapiBoardLen];
  memcpy(board, s, bn);
  board[bn] = '\0';
  if (!validBoard(board)) return Parse::kBad;

  const char *cmdSrc = comma + 1;
  size_t cn = button_slot_pool::trimmedLength(cmdSrc);
  if (cn >= kCapiCmdLen) return Parse::kBad;
  char cmd[kCapiCmdLen];
  memcpy(cmd, cmdSrc, cn);
  cmd[cn] = '\0';
  if (!validCmd(cmd)) return Parse::kBad;

  int slot = acquire(p, board, cmd);
  if (slot < 0) return Parse::kFull;
  b.action = ButtonAction::kCapiCmd;
  b.capi.slot = (uint8_t)slot;
  b.serialid = (uint16_t)id;
  return Parse::kOk;
}

inline bool format(const AmidalaParameters &p, const ButtonAction &b, char *out, size_t len) {
  const CapiCmdRef *r = ref(p, b);
  if (!r || !out || !len) return false;
  int n = snprintf(out, len, "%u,%s,%s", (unsigned)b.serialid, r->board, r->cmd);
  return n > 0 && (size_t)n < len;
}

// Room for format(): "65535," + board + "," + cmd.
static const size_t kFormatLen = 8 + kCapiBoardLen + kCapiCmdLen;

inline const char *refusal(Parse r) {
  switch (r) {
  case Parse::kFull:
    return "Buttons and gestures already use 64 different board commands. Reuse one or clear an unused button.";
  case Parse::kBad: return "That isn't a board command a button can send.";
  default: return "";
  }
}

}  // namespace button_capi
