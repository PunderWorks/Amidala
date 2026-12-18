// can_commands.h
// Sends Amidala's text commands to boards over CAN (V2 and later), with
// PunderCAN's TextCommandSender (punderworks.command.Text), and reports what
// happened to each for the Serial Monitor. Which commands go where is
// can_routes.h.
//
// A command goes only to a node that's online, and is never resent (a late
// "open the door" must not run twice). The board answers with a result; a
// failure or a text reply is logged, a plain OK isn't.
//
// Plain C++ on PunderCAN's node, so it's natively testable.
#pragma once

#include <stdint.h>
#include <string.h>

#include "punder_can/node.h"
#include "punder_can/text_command.h"

class CanCommands {
public:
  // How long a board has to answer. Short, so a lost answer frees its slot
  // quickly when a trigger streams ~20 commands a second.
  static constexpr uint32_t kTimeoutMs = 250;
  static constexpr uint8_t kLogText = 32;  // how much of a command a log line keeps

  // `outcome` is nullptr when the command was sent; otherwise what came of
  // it ("no answer", "unknown command", or the board's reply).
  typedef void (*Log)(void *ctx, uint8_t node, const char *text, const char *outcome);

  void setLog(Log log, void *ctx) {
    fLog = log;
    fLogCtx = ctx;
  }

  // Sends `text` to `dest`. False if it wasn't sent: Amidala isn't on the
  // bus, the node isn't online, the text is too long, or every slot is
  // waiting for an answer.
  bool send(punder_can::Node &node, uint8_t dest, const char *text) {
    if (node.state() != punder_can::Node::State::kOnline) return false;
    const punder_can::NodeInfo *n = node.find(dest);
    if (!n || !n->online) return false;
    Pending *p = nullptr;
    for (Pending &s : fPending) {
      if (!s.used) {
        p = &s;
        break;
      }
    }
    if (!p) return false;
    p->owner = this;
    p->node = dest;
    strncpy(p->text, text, kLogText - 1);
    p->text[kLogText - 1] = '\0';
    p->used = true;
    if (!fSender.send(node, dest, text, kTimeoutMs, onAnswer, p)) {
      p->used = false;
      return false;
    }
    if (fLog) fLog(fLogCtx, dest, p->text, nullptr);
    return true;
  }

  // What a board's result code means, for the log.
  static const char *resultName(uint8_t result) {
    switch (result) {
    case punder_can::text::kOk: return "ok";
    case punder_can::text::kUnknown: return "unknown command";
    case punder_can::text::kBusy: return "busy";
    case punder_can::text::kRefused: return "refused";
    case punder_can::text::kInvalid: return "invalid";
    default: return "unknown result";
    }
  }

  const punder_can::TextCommandSender &sender() const { return fSender; }

private:
  struct Pending {
    CanCommands *owner = nullptr;
    uint8_t node = 0;
    char text[kLogText] = {};
    bool used = false;
  };

  static void onAnswer(void *ctx, punder_can::CallStatus status, uint8_t result, const char *reply) {
    Pending *p = static_cast<Pending *>(ctx);
    CanCommands *self = p->owner;
    p->used = false;
    if (!self->fLog) return;
    if (status != punder_can::CallStatus::kOk) {
      self->fLog(self->fLogCtx, p->node, p->text, "no answer");
    } else if (result != punder_can::text::kOk) {
      self->fLog(self->fLogCtx, p->node, p->text, resultName(result));
    } else if (reply && *reply) {
      self->fLog(self->fLogCtx, p->node, p->text, reply);
    }
  }

  punder_can::TextCommandSender fSender;
  Pending fPending[punder_can::TextCommandSender::kSlots];
  Log fLog = nullptr;
  void *fLogCtx = nullptr;
};
