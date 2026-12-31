// can_bridge_sender.h
// Sends text to a DroidCANBridge by its label (V2 and later; see
// AMIDALA_HAS_CAN in board.h): what a sequence's bridge event does. Also
// sends Maestro packets to a Maestro behind a bridge (sendMaestro()).
//
// The label is looked up in CanBridges (ignoring case). A label no online
// bridge has, or one two bridges share, sends nothing and says why. Found,
// the text and its line ending go to that bridge's port 0 through a
// PunderCAN SerialLink, one per tracked node ID (bridge_slots.h:
// DroidCANBridge, MaestroCAN and Vocalizer CAN), added to the serial host the
// first time it's used. The bytes pass through the bridge
// untouched, so they're whatever the device behind it expects.
//
// A link claims its port with Configure: baud 0 (the bridge keeps its
// profile's rate) and the format the bridge reported. The claim lives in the
// bridge's RAM, so it's lost when the bridge restarts or goes quiet;
// tick() claims it again for every link that has been used. Bytes written
// before the claim is answered wait in the link and go once the bridge gives
// credit.
//
// A node ID can pass to another board (a MaestroCAN picks its own, and may
// move). So bytes wait for a label, not an ID: a bridge that restarted or came
// back isn't claimed until it has said who it is again, and bytes that waited
// for a different label are dropped rather than sent to it.
//
// What a device behind a bridge sends back (an HCR query's answer, say)
// reaches Amidala only on a link whose port it has claimed, so only from
// bridges it has sent to. Those bytes go to the reply sink, if one is set
// (the controller shows them in the Serial Monitor: bridge_reply_monitor.h).
//
// While the e-stop holds, nothing is sent to any bridge, whatever's attached:
// send() refuses, and bytes still waiting in Amidala are dropped when it
// starts. (Bytes already in a bridge's own buffer still reach its device.)
//
// Free of any Arduino dependency, so it's unit-testable natively.
#pragma once

#include <new>
#include <stdint.h>
#include <string.h>
#include <strings.h>

#include "can/bridge_slots.h"
#include "can/can_bridges.h"
#include "punder_can/node_ids.h"
#include "punder_can/serial_link.h"
#include "sequences/bridge_eol.h"

class CanBridgeSender {
public:
  // Bytes each link holds while it waits for the bridge's credit: several
  // sequence steps' worth. At 2400 baud (a PSI Pro) the bridge drains about
  // 240 bytes a second.
  static constexpr uint16_t kTxBytes = 512;
  static constexpr uint8_t kLinks = CanBridges::kMaxBridges;

  enum class Result : uint8_t {
    kQueued,     // all of it waits in the link (or has gone)
    kFull,       // the link's buffer hasn't room for all of it: nothing sent
    kEstop,      // the e-stop holds: nothing sent
    kOff,        // CAN is off, or Amidala isn't on the bus yet
    kNotFound,   // no online bridge has the label
    kDuplicate,  // two or more online bridges have it
    kBadText,    // empty text or label
    kNotMaestro, // sendMaestro(): the bridge is set up for something else
    kNoChannel,  // sendMaestro(): that MaestroCAN's Maestro is too small
  };

  struct Outcome {
    Result result = Result::kOff;
    uint8_t node = 0;      // the bridge (kQueued, kFull), or the lowest of a duplicate
    uint16_t written = 0;  // bytes queued
  };

  // What Amidala has sent one bridge since it started, for the Network page.
  // A send counts against a bridge once its label found that bridge: sent
  // (queued, all of it), or refused (its buffer was full, or it isn't set up
  // for a Maestro, or its Maestro hasn't the channel).
  struct Stats {
    uint32_t sent = 0;     // sends queued
    uint32_t bytes = 0;    // their bytes, line endings included
    uint32_t refused = 0;  // sends it turned away
    uint32_t received = 0; // bytes the device sent back
  };

  // Where replies go: the bridge's node ID and the bytes, as they arrive.
  typedef void (*ReplySink)(void *ctx, uint8_t bridge, const uint8_t *data, uint8_t len);
  void setReplySink(ReplySink sink, void *ctx) {
    fReplySink = sink;
    fReplyCtx = ctx;
  }

  CanBridgeSender() {
    for (uint8_t i = 0; i < kLinks; i++) construct(i);
  }
  ~CanBridgeSender() {
    for (uint8_t i = 0; i < kLinks; i++) link(i).~SerialLink();
  }
  CanBridgeSender(const CanBridgeSender &) = delete;
  CanBridgeSender &operator=(const CanBridgeSender &) = delete;

  void attach(punder_can::Node &node, punder_can::SerialHostBase &host, const CanBridges &bridges) {
    fNode = &node;
    fHost = &host;
    fBridges = &bridges;
  }

  // The e-stop. Starting it drops every byte still waiting in Amidala.
  void setEstop(bool on) {
    if (on && !fEstop) {
      for (uint8_t i = 0; i < kLinks; i++)
        if (link(i).queued()) discard(i);
    }
    fEstop = on;
  }
  bool estop() const { return fEstop; }

  // The line ending `auto` means, from what's attached: none for the HCR
  // Vocalizer (its <...> commands carry their own ends) and a Maestro
  // (binary); a carriage return for everything else.
  static sequence_store::BridgeEol autoEol(uint8_t profile) {
    if (profile == CanBridges::kProfileHcr || profile == punder_can::serial::kProfileMaestro)
      return sequence_store::BridgeEol::kNone;
    return sequence_store::BridgeEol::kCr;
  }

  Outcome send(const char *label, const char *text, sequence_store::BridgeEol eol) {
    return deliver(label, (const uint8_t *)text, text ? (uint16_t)strlen(text) : 0, eol, false);
  }

  // Binary Maestro packets (a move's speed and target, say), all or none,
  // with no line ending. Refused for a bridge whose profile is a PSI Pro,
  // AstroPixels or an HCR Vocalizer: those would read the bytes as
  // commands. A Maestro or custom profile is fine. `channel` is the one the
  // packets move: refused if a MaestroCAN says its Maestro hasn't got it.
  Outcome sendMaestro(const char *label, uint8_t channel, const uint8_t *data, uint16_t len) {
    return deliver(label, data, len, sequence_store::BridgeEol::kNone, true, channel);
  }

  static bool takesMaestro(uint8_t profile) {
    return profile == punder_can::serial::kProfileMaestro || profile == punder_can::serial::kProfileCustom;
  }

  // Claims again the port of every link used, once its bridge is back.
  void tick() {
    if (!fNode || !fBridges || fNode->state() != punder_can::Node::State::kOnline) return;
    for (uint8_t i = 0; i < kLinks; i++) {
      if (!fUsed[i]) continue;
      const CanBridges::Bridge *b = fBridges->bridge(id(i));
      if (!b || b->info != CanBridges::Info::kKnown) continue;
      const punder_can::NodeInfo *n = fNode->find(id(i));
      if (!n || !n->online) continue;
      dropOthersBytes(i, *b);
      claim(i, *b);
    }
  }

  // For the Network page: what's been sent each bridge, and whether Amidala
  // holds its port now.
  Stats stats(uint8_t bridge) const {
    return bridge_slots::has(bridge) ? fStats[index(bridge)] : Stats();
  }
  bool claimed(uint8_t bridge) const { return used(bridge) && linkAt(index(bridge)).configured(); }

  // For the tests and the console.
  const punder_can::SerialLink &linkFor(uint8_t bridge) const { return linkAt(index(bridge)); }
  bool used(uint8_t bridge) const { return bridge_slots::has(bridge) && fUsed[index(bridge)]; }

  static const char *resultText(Result r) {
    switch (r) {
    case Result::kQueued: return "sent";
    case Result::kFull: return "not sent: the bridge is still busy with earlier text";
    case Result::kEstop: return "not sent: the e-stop is on";
    case Result::kOff: return "not sent: CAN is off";
    case Result::kNotFound: return "not sent: no bridge on the bus has that label";
    case Result::kDuplicate: return "not sent: two bridges have that label";
    case Result::kBadText: return "not sent: nothing to send";
    case Result::kNotMaestro: return "not sent: that bridge isn't set up for a Maestro";
    case Result::kNoChannel: return "not sent: that Maestro doesn't have that channel";
    }
    return "";
  }

private:
  Outcome deliver(const char *label, const uint8_t *data, uint16_t len, sequence_store::BridgeEol eol,
                  bool maestro, uint8_t channel = 0) {
    Outcome o;
    if (!label || !*label || !data || !len) {
      o.result = Result::kBadText;
      return o;
    }
    if (fEstop) {
      o.result = Result::kEstop;
      return o;
    }
    if (!fNode || !fHost || !fBridges || fNode->state() != punder_can::Node::State::kOnline) return o;
    switch (fBridges->find(label, &o.node)) {
    case CanBridges::Find::kNotFound: o.result = Result::kNotFound; return o;
    case CanBridges::Find::kDuplicate: o.result = Result::kDuplicate; return o;
    case CanBridges::Find::kFound: break;
    }
    const CanBridges::Bridge *b = fBridges->bridge(o.node);
    uint8_t i = index(o.node);
    if (maestro && !takesMaestro(b->profile)) {
      o.result = Result::kNotMaestro;
      fStats[i].refused++;
      return o;
    }
    if (maestro && b->channels && channel >= b->channels) {
      o.result = Result::kNoChannel;
      fStats[i].refused++;
      return o;
    }
    if (!fUsed[i]) {
      if (!fHost->add(link(i))) return o;  // no room: can't happen with a link per bridge
      fUsed[i] = true;
    }
    dropOthersBytes(i, *b);
    claim(i, *b);
    if (eol == sequence_store::BridgeEol::kAuto) eol = autoEol(b->profile);
    char end[3] = {};
    switch (eol) {
    case sequence_store::BridgeEol::kCr: end[0] = '\r'; break;
    case sequence_store::BridgeEol::kLf: end[0] = '\n'; break;
    case sequence_store::BridgeEol::kCrLf: end[0] = '\r'; end[1] = '\n'; break;
    default: break;
    }
    // All of it or none: half a command is worse than a dropped one.
    uint16_t endLen = (uint16_t)strlen(end);
    uint16_t room = (uint16_t)(kTxBytes - link(i).queued());
    if ((uint32_t)len + endLen > room) {
      o.result = Result::kFull;
      fStats[i].refused++;
      return o;
    }
    memcpy(fWaitingFor[i], b->label, sizeof(fWaitingFor[i]));
    o.written = link(i).write(data, len);
    o.written += link(i).write((const uint8_t *)end, endLen);
    o.result = Result::kQueued;
    fStats[i].sent++;
    fStats[i].bytes += o.written;
    return o;
  }

  static uint8_t index(uint8_t bridge) { return bridge_slots::slot(bridge); }
  static uint8_t id(uint8_t i) { return bridge_slots::id(i); }

  punder_can::SerialLink &link(uint8_t i) { return *reinterpret_cast<punder_can::SerialLink *>(fLinkMem[i]); }
  const punder_can::SerialLink &linkAt(uint8_t i) const {
    return *reinterpret_cast<const punder_can::SerialLink *>(fLinkMem[i]);
  }

  void construct(uint8_t i) {
    new (fLinkMem[i]) punder_can::SerialLink(id(i), CanBridges::kPort, fTx[i], kTxBytes);
    fSlot[i].owner = this;
    fSlot[i].index = i;
    link(i).setReceiver(onReply, &fSlot[i]);
  }

  static void onReply(void *ctx, const uint8_t *data, uint8_t len) {
    Slot &s = *static_cast<Slot *>(ctx);
    CanBridgeSender &me = *s.owner;
    me.fStats[s.index].received += len;
    if (me.fReplySink) me.fReplySink(me.fReplyCtx, id(s.index), data, len);
  }

  // Whether the board at b's ID has restarted or come back and hasn't yet
  // said who it is: b still holds what the last one there said.
  bool unconfirmed(const CanBridges::Bridge &b) const {
    const punder_can::NodeInfo *n = fNode->find(b.id);
    return b.refreshing || !n || n->refreshing;
  }

  // Drops bytes that waited for a board with another label.
  void dropOthersBytes(uint8_t i, const CanBridges::Bridge &b) {
    if (!link(i).queued() || unconfirmed(b)) return;
    if (strcasecmp(fWaitingFor[i], b.label) != 0) discard(i);
  }

  // Configure, unless the port is claimed, a claim is on its way, or the
  // board there may be a different one (tick() claims it once it's known).
  void claim(uint8_t i, const CanBridges::Bridge &b) {
    punder_can::SerialLink &l = link(i);
    if (l.configured() || fClaiming[i] || unconfirmed(b)) return;
    if (l.configure(0, b.format, onConfigured, &fSlot[i])) fClaiming[i] = true;
  }

  static void onConfigured(void *ctx, punder_can::CallStatus, uint8_t, uint32_t) {
    Slot &s = *static_cast<Slot *>(ctx);
    s.owner->fClaiming[s.index] = false;  // tick() tries again if it didn't take
  }

  // PunderCAN's SerialLink keeps queued bytes for its next session and has
  // no way to drop them, so a fresh link takes the old one's place.
  void discard(uint8_t i) {
    bool wasUsed = fUsed[i];
    if (wasUsed) fHost->remove(link(i));  // cancels a claim in flight
    fClaiming[i] = false;
    link(i).~SerialLink();
    construct(i);
    if (wasUsed && !fHost->add(link(i))) fUsed[i] = false;
  }

  struct Slot {
    CanBridgeSender *owner = nullptr;
    uint8_t index = 0;
  };

  punder_can::Node *fNode = nullptr;
  punder_can::SerialHostBase *fHost = nullptr;
  const CanBridges *fBridges = nullptr;
  bool fEstop = false;
  ReplySink fReplySink = nullptr;
  void *fReplyCtx = nullptr;
  alignas(punder_can::SerialLink) uint8_t fLinkMem[kLinks][sizeof(punder_can::SerialLink)];
  uint8_t fTx[kLinks][kTxBytes];
  char fWaitingFor[kLinks][sizeof(CanBridges::Bridge::label)] = {};  // the label the queued bytes are for
  bool fUsed[kLinks] = {};
  bool fClaiming[kLinks] = {};
  Stats fStats[kLinks];
  Slot fSlot[kLinks];
};
