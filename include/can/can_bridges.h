// can_bridges.h
// The DroidCANBridge boards on the bus (V2 and later; see AMIDALA_HAS_CAN in
// board.h). A bridge gives a serial-only device (AstroPixels, a PSI Pro, a
// Maestro, ...) its own CAN node: one SerialBridge port, port 0, whose bytes
// pass through untouched (PunderCAN's serial bridging, docs/design.md).
//
// Each bridge has a node ID in PunderCAN's bridge block (node_ids.h, 70-99),
// a profile (what's attached, which sets its default baud) and a label its
// builder chose, e.g. "dome-front-psi". All three are set by the bridge's
// own installer; Amidala only reads them, with punderworks.serial.GetPortInfo,
// so the rest of Amidala can name a bridge by its label.
//
// A node that identifies as kNodeName is asked for port 0's info, and asked
// again each time it identifies again (the node re-asks GetNodeInfo after
// every restart and every return from silence). A request that can't be
// sent yet goes out on a later tick(); one that goes unanswered (SerialHost
// already tries twice) is retried kRetryMs later, kRounds times in all.
//
// A bridge in its bootloader (NodeStatus mode maintenance or software
// update: its app is being replaced, or an update was cut short) has no
// port to ask about, so it isn't asked; it's listed as kBootloader until it
// identifies again running its app.
//
// Vocalizer CAN (an HCR with a CAN wrapper, node 50, named kVocalizerName)
// shows the bus the same one HCR-profile port, so it's tracked here too, in
// a slot of its own (bridge_slots.h). So is MaestroCAN, a shield for a Pololu
// Maestro (nodes 100-119, one of four names by the Maestro's size), whose one
// port has the Maestro profile. It may change its node ID, so it's only ever
// found by its label. Anything else at an ID is ignored.
//
// Labels are matched ignoring case: "Dome-Front-PSI" and "dome-front-psi"
// are the same label, and two bridges that have it are a duplicate, which
// find() reports rather than picking one.
//
// Free of any Arduino dependency, so it's unit-testable natively.
#pragma once

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>

#include "can/bridge_slots.h"
#include "punder_can/node.h"
#include "punder_can/node_ids.h"
#include "punder_can/serial_link.h"

// The serial host on Amidala's node: a link for every bridge slot. (The
// node's table has 48 rows and 32 pins, fewer than there are IDs to track. A
// droid with that many boards is not a real one, and an online node's row is
// never given away.)
typedef punder_can::StaticSerialHost<bridge_slots::kCount, 8> CanBridgeHost;

class CanBridges {
public:
  static constexpr const char *kNodeName = bridge_slots::kBridgeName;
  static constexpr const char *kVocalizerName = bridge_slots::kVocalizerName;
  static constexpr uint8_t kPort = 0;  // a bridge has one port
  static constexpr uint8_t kMaxBridges = bridge_slots::kCount;
  static constexpr uint32_t kRetryMs = 2000;
  static constexpr uint8_t kRounds = 3;

  enum class Info : uint8_t {
    kNone,     // not a bridge we know of (or forgotten)
    kAsking,   // GetPortInfo wanted or in flight, never answered
    kKnown,    // answered: the fields below are valid
    kNoAnswer, // kRounds requests went unanswered
    kNoPort,   // answered, but it has no port 0
    kBootloader, // in its bootloader: not asked
  };

  struct Bridge {
    uint8_t id = 0;  // 0: unused
    Info info = Info::kNone;
    // Known, but asking again after a restart or a return. The fields below
    // are kept until the answer replaces them.
    bool refreshing = false;
    uint8_t profile = 0;   // serial::kProfile*
    uint32_t baud = 0;     // in use now
    uint8_t format = 0;    // serial::kFormat*
    uint8_t host = 0;      // the port's host; 0: none
    uint8_t channels = 0;  // a MaestroCAN's Maestro's; 0: size not known
    char label[punder_can::serial::kMaxLabel + 1] = {};  // "": none
  };

  // What changed, for the log: a bridge's info arrived (kKnown), it stopped
  // answering (kNoAnswer), or it went offline.
  enum class Event : uint8_t { kKnown, kNoAnswer, kNoPort, kOffline, kBootloader };
  typedef void (*Logger)(void *ctx, const Bridge &b, Event ev);

  enum class Find : uint8_t { kFound, kNotFound, kDuplicate };

  CanBridges() {
    for (uint8_t i = 0; i < kMaxBridges; i++) {
      fSlots[i].owner = this;
      fSlots[i].index = i;
    }
  }
  CanBridges(const CanBridges &) = delete;
  CanBridges &operator=(const CanBridges &) = delete;

  // Registers a node listener (1). Once, at boot, after host.attach(node).
  // False if the node's listener table is full.
  bool attach(punder_can::Node &node, punder_can::SerialHostBase &host) {
    fNode = &node;
    fHost = &host;
    punder_can::NodeListener l;
    l.onEvent = onNodeEvent;
    l.ctx = this;
    return node.listen(l);
  }

  void setLogger(Logger log, void *ctx) {
    fLog = log;
    fLogCtx = ctx;
  }

  void tick(uint32_t nowMs) {
    fNowMs = nowMs;
    if (!fNode || fNode->state() == punder_can::Node::State::kOff) {
      forgetAll();  // the node left the bus: its table is gone too
      return;
    }
    for (Bridge &b : fBridges) {
      Slot &s = slot(b);
      if (!b.id || !s.want || s.pending) continue;
      if (s.waiting && (uint32_t)(nowMs - s.lastTryMs) < kRetryMs) continue;
      ask(b);
    }
  }

  // The bridge at this node ID, or null.
  const Bridge *bridge(uint8_t id) const {
    if (!bridge_slots::has(id)) return nullptr;
    const Bridge &b = fBridges[bridge_slots::slot(id)];
    return b.id ? &b : nullptr;
  }

  // Bridges Amidala knows of (online or not), for listing.
  uint8_t count() const {
    uint8_t n = 0;
    for (const Bridge &b : fBridges)
      if (b.id) n++;
    return n;
  }
  const Bridge &at(uint8_t i) const { return fBridges[i]; }  // i < kMaxBridges; id 0 is unused

  // The online bridge labelled `label` (ignoring case). With two or more,
  // kDuplicate, and *id is the lowest of them, for the message.
  Find find(const char *label, uint8_t *id) const {
    *id = 0;
    if (!label || !*label) return Find::kNotFound;
    uint8_t found = 0;
    for (const Bridge &b : fBridges) {
      if (!usable(b) || strcasecmp(b.label, label) != 0) continue;
      if (found) return Find::kDuplicate;
      found = b.id;
      *id = b.id;
    }
    return found ? Find::kFound : Find::kNotFound;
  }

  // The channels of the Maestro behind `label`, or 0 when that isn't known:
  // no such bridge online, two of them, or not a MaestroCAN.
  uint8_t maestroChannels(const char *label) const {
    uint8_t id;
    return find(label, &id) == Find::kFound ? bridge(id)->channels : 0;
  }

  // Whether b is online and has said what's attached: what find() looks at.
  bool online(const Bridge &b) const { return usable(b); }

  // Another online bridge with b's label (ignoring case), or 0.
  uint8_t sharesLabel(const Bridge &b) const {
    if (!b.label[0]) return 0;
    for (const Bridge &o : fBridges)
      if (o.id != b.id && usable(o) && strcasecmp(o.label, b.label) == 0) return o.id;
    return 0;
  }

  // Requests that couldn't be sent (no free call slot, or the node refused).
  uint32_t deferred() const { return fDeferred; }

  // HCR Vocalizer: in GetPortInfo from PunderCAN v0.5.1 (PROFILE_HCR); the
  // wire format is unchanged, so it's named here ahead of the constant.
  static constexpr uint8_t kProfileHcr = 4;
  // A profile's name; one this firmware doesn't know is "profile <n>",
  // written into buf (a newer bridge may report it).
  static const char *profileName(uint8_t p, char *buf, size_t cap) {
    using namespace punder_can::serial;
    switch (p) {
    case kProfileCustom: return "Custom";
    case kProfileAstroPixels: return "AstroPixels";
    case kProfilePsiPro: return "PSI Pro";
    case kProfileMaestro: return "Maestro";
    case kProfileHcr: return "HCR Vocalizer";
    default: snprintf(buf, cap, "profile %u", (unsigned)p); return buf;
    }
  }
  static const char *formatName(uint8_t f) {
    using namespace punder_can::serial;
    switch (f) {
    case kFormat8N1: return "8N1";
    case kFormat8E1: return "8E1";
    case kFormat8O1: return "8O1";
    case kFormat8N2: return "8N2";
    default: return "?";
    }
  }
  static const char *infoName(Info i) {
    switch (i) {
    case Info::kAsking: return "asking";
    case Info::kKnown: return "known";
    case Info::kNoAnswer: return "no answer";
    case Info::kNoPort: return "no port";
    case Info::kBootloader: return "bootloader";
    default: return "none";
    }
  }

private:
  // Request bookkeeping, beside each Bridge so Bridge stays plain data.
  struct Slot {
    CanBridges *owner = nullptr;
    uint8_t index = 0;
    bool want = false;      // a GetPortInfo is due
    bool pending = false;   // one is in flight
    bool stale = false;     // the bridge identified again while one was in flight
    bool waiting = false;   // the last round went unanswered: wait kRetryMs
    uint8_t rounds = 0;     // unanswered rounds since it last identified
    uint32_t lastTryMs = 0;
  };

  bool usable(const Bridge &b) const {
    if (!b.id || b.info != Info::kKnown) return false;
    const punder_can::NodeInfo *n = fNode ? fNode->find(b.id) : nullptr;
    return n && n->online;
  }

  Slot &slot(const Bridge &b) { return fSlots[&b - fBridges]; }

  // NodeStatus MODE_MAINTENANCE (2) or MODE_SOFTWARE_UPDATE (3): the
  // bootloader, or an app handing over to it.
  static bool inBootloader(const punder_can::NodeInfo &n) { return n.mode == 2 || n.mode == 3; }

  // Whether n gives the name its ID is for (bridge_slots::nameFits()).
  static bool isBridgeName(const punder_can::NodeInfo &n) {
    return n.info == punder_can::NodeInfo::Info::kKnown && bridge_slots::nameFits(n.id, n.name);
  }

  void ask(Bridge &b) {
    Slot &s = slot(b);
    s.lastTryMs = fNowMs;
    s.stale = false;
    if (!fHost->requestPortInfo(b.id, kPort, onPortInfo, &s)) {
      fDeferred++;  // tried again next tick
      s.waiting = false;
      return;
    }
    s.pending = true;
  }

  static void onPortInfo(void *ctx, punder_can::CallStatus status, const punder_can::SerialPortInfo *info) {
    Slot &s = *static_cast<Slot *>(ctx);
    s.owner->portInfo(s, status, info);
  }

  void portInfo(Slot &s, punder_can::CallStatus status, const punder_can::SerialPortInfo *info) {
    s.pending = false;
    Bridge &b = fBridges[s.index];
    if (!b.id || !s.want) return;  // forgotten meanwhile
    if (s.stale) return;           // identified again: tick() asks afresh
    if (status == punder_can::CallStatus::kCancelled) return;  // the node stopped
    if (!info) {
      if (++s.rounds >= kRounds) {
        s.want = false;
        b.refreshing = false;
        if (b.info != Info::kKnown) b.info = Info::kNoAnswer;
        log(b, Event::kNoAnswer);
      } else {
        s.waiting = true;
      }
      return;
    }
    s.want = false;
    s.waiting = false;
    s.rounds = 0;
    b.refreshing = false;
    if (info->result != punder_can::serial::kResultOk) {
      b.info = Info::kNoPort;
      log(b, Event::kNoPort);
      return;
    }
    b.info = Info::kKnown;
    b.profile = info->profile;
    b.baud = info->baud;
    b.format = info->format;
    b.host = info->host;
    memcpy(b.label, info->label, sizeof(b.label));
    b.label[sizeof(b.label) - 1] = 0;
    log(b, Event::kKnown);
  }

  static void onNodeEvent(void *ctx, punder_can::Node &, const punder_can::NodeInfo &info, punder_can::NodeEvent ev) {
    static_cast<CanBridges *>(ctx)->nodeEvent(info, ev);
  }

  void nodeEvent(const punder_can::NodeInfo &info, punder_can::NodeEvent ev) {
    using punder_can::NodeEvent;
    if (!bridge_slots::has(info.id)) return;
    Bridge &b = fBridges[bridge_slots::slot(info.id)];
    switch (ev) {
    case NodeEvent::kIdentified:
      if (!isBridgeName(info)) {
        forget(b);
        return;
      }
      if (!b.id) {
        b = Bridge();
        b.id = info.id;
        b.info = Info::kAsking;
      } else {
        b.refreshing = b.info == Info::kKnown;
        if (!b.refreshing) b.info = Info::kAsking;
      }
      b.channels = bridge_slots::maestroChannels(info.name);
      {
        Slot &s = slot(b);
        s.waiting = false;
        s.rounds = 0;
        if (s.pending) s.stale = true;
        if (inBootloader(info)) {
          s.want = false;
          b.refreshing = false;
          b.info = Info::kBootloader;
          log(b, Event::kBootloader);
          return;
        }
        s.want = true;
      }
      return;
    case NodeEvent::kNoInfo:
      forget(b);
      return;
    case NodeEvent::kOffline:
      if (b.id) log(b, Event::kOffline);
      return;
    default:
      return;
    }
  }

  void forget(Bridge &b) {
    Slot &s = slot(b);
    b = Bridge();
    s.want = false;
    s.waiting = false;
    s.rounds = 0;
    // An answer still in flight finds the bridge forgotten and is dropped.
  }

  void forgetAll() {
    for (Bridge &b : fBridges)
      if (b.id) forget(b);
  }

  void log(const Bridge &b, Event ev) {
    if (fLog) fLog(fLogCtx, b, ev);
  }

  punder_can::Node *fNode = nullptr;
  punder_can::SerialHostBase *fHost = nullptr;
  Logger fLog = nullptr;
  void *fLogCtx = nullptr;
  uint32_t fNowMs = 0;
  uint32_t fDeferred = 0;
  Bridge fBridges[kMaxBridges];
  Slot fSlots[kMaxBridges];
};
