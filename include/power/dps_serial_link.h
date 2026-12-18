// dps_serial_link.h
// The DroidPowerSense serial link: one board per UART, up to two (slots 1
// and 2, the dpsport1/dpsport2 settings). Turns the board's lines into power
// model updates (power_system.h) and replies to the Power page's operations
// (power_manager.h), and sends its commands.
//
// The firmware feeds received bytes to feed() and calls tick() every loop;
// SerialTx is the only thing it needs to write. Deliberately free of any
// Arduino dependency so it's unit-testable natively.
//
// Discovery: an attached slot sends INFO every kInfoIntervalMs until the
// board answers, then reads its catalog (PRESETS) and parameters (PARAMS).
// It reads them again when the board comes back after going quiet or
// restarts (its uptime goes backwards, or it reports BOOT).
//
// Lines that don't carry the circuit (P, PARAM, OK, ERR) belong to the
// circuit the slot's board last reported; they're dropped until it has.
//
// Baud rate: the board switches to a new SERIAL_BAUD as soon as its reply
// to the SET has gone out, and back to the default after DEFAULTS or ERASE.
// The slot follows (SerialTx::setBaud(), which the firmware also saves as
// dpsbaud1/dpsbaud2), whichever link the change came over, and holds what it
// sends for kBaudSettleMs while the board reconfigures its UART.
//
// Behind a WCB (attachWcb(), dps_wcb_route.h): the WCB wired to Serial 0
// forwards the board's lines (?MAP,SERIAL), so both boards can share Serial 0
// and its one stream (feedWcb()). That stream can't say which board a line
// came from, so:
// - a slot behind a WCB is its circuit (power board 1 is circuit 1, set by
//   the board's IO7 jumper), and a line that carries a circuit goes to it;
// - lines that don't (P, PARAM, OK, ERR) are only ever replies, so requests
//   go out one at a time and a reply belongs to the board last asked. A
//   request ends at its OK/ERR (or, for SET, its PARAM line), or times out;
// - before anything else, the board at the slot's route must answer INFO
//   with the slot's circuit. One that answers with another is reported
//   (wcbWrongCircuit()) and gets nothing else;
// - a WCB port's baud is set on the WCB, so the slot never follows the
//   board to a new SERIAL_BAUD, and setting one is refused (paramRefusal()).
// Lines on Serial 0 that aren't the board's ($DPS) are other WCB traffic and
// are ignored.
//
// Over the WCB mesh (setMesh(), Amidala a WCB Client): a board on another
// WCB ("W2S3") gets its commands sent straight to that WCB while the mesh is
// up, and through the WCB on Serial 0 otherwise. Its lines may come either
// way, and join the same stream (feedWcbMesh()). A mesh message says which
// WCB sent it, so a reply over the mesh is only the asked board's if it
// came from that board's WCB.
#pragma once

#include <stdint.h>
#include <string.h>
#include "power/dps_serial.h"
#include "power/dps_wcb_route.h"
#include "power/power_manager.h"
#include "power/power_system.h"

namespace dps {

class SerialTx {
public:
  virtual ~SerialTx() {}
  // Writes a whole command line (with its '\n'). False if it wasn't sent.
  virtual bool write(const char *line) = 0;
  // Moves the port to a new baud rate, keeping it open. False if it can't.
  virtual bool setBaud(uint32_t baud) = 0;
};

// Sends a command to a WCB over the mesh, when Amidala is on it.
class WcbMeshTx {
public:
  virtual ~WcbMeshTx() {}
  // Whether the mesh connection is up.
  virtual bool live() const = 0;
  virtual bool send(uint8_t wcb, const char *command) = 0;
};

class DpsSerialLinks : public PowerLink, public BoardBaudObserver {
public:
  static constexpr uint8_t kSlots = 2;
  static constexpr uint32_t kInfoIntervalMs = 2000;
  static constexpr uint32_t kBaudSettleMs = 50;
  static constexpr uint8_t kQueueLines = 4;
  // Behind a WCB: requests waiting for the shared stream, and how long each
  // waits for its reply. Lists (PRESETS, PARAMS) are a burst of lines that
  // may cross the mesh, at the WCB link's baud.
  static constexpr uint8_t kWcbQueue = 8;
  static constexpr uint32_t kWcbInfoTimeoutMs = 750;
  static constexpr uint32_t kWcbReplyTimeoutMs = 2500;

  explicit DpsSerialLinks(PowerSystem &sys) : fSys(sys) { sys.setBaudObserver(this); }

  // nullptr detaches the slot (its port set to none). A board on a newly
  // attached slot is discovered from scratch. baud: the rate the port is
  // open at.
  void attach(uint8_t slot, SerialTx *tx, uint32_t baud = 0) {
    Slot *s = slotFor(slot);
    if (!s) return;
    forgetWcbRequests(slot);
    *s = Slot();
    s->tx = tx;
    s->baud = baud;
  }

  // The board for `slot` is behind a WCB at `route`; tx writes to Serial 0
  // (both slots may share it). The slot is circuit `slot`. An invalid route
  // detaches the slot.
  void attachWcb(uint8_t slot, SerialTx *tx, WcbRoute route) {
    Slot *s = slotFor(slot);
    if (!s) return;
    forgetWcbRequests(slot);
    *s = Slot();
    if (!tx || !route.valid()) return;
    s->tx = tx;
    s->wcb = true;
    s->route = route;
    s->circuit = slot;
  }

  bool viaWcb(uint8_t slot) const {
    return slot >= 1 && slot <= kSlots && fSlots[slot - 1].wcb;
  }

  // The mesh connection, or nullptr for none.
  void setMesh(WcbMeshTx *mesh) { fMesh = mesh; }

  // Whether a slot's commands go over the mesh now (not through Serial 0).
  bool viaMesh(uint8_t slot) const {
    return slot >= 1 && slot <= kSlots && fSlots[slot - 1].wcb && meshFor(fSlots[slot - 1]);
  }

  // A command from WCB `sender` over the mesh. True if it was a board's
  // line (taken here); false for anything else.
  bool feedWcbMesh(uint8_t sender, const char *command, uint32_t nowMs) {
    const char *line = wcbMeshPayload(command);
    if (!line) return false;
    fNowMs = nowMs;
    handleWcbLine(line, nowMs, sender);
    return true;
  }

  // The circuit the board at a WCB slot's route says it is, when that isn't
  // the slot's; 0 otherwise.
  uint8_t wcbWrongCircuit(uint8_t slot) const {
    return (slot >= 1 && slot <= kSlots) ? fSlots[slot - 1].wrongCircuit : 0;
  }

  // Bytes from Serial 0, for the boards behind a WCB.
  void feedWcb(const char *data, size_t len, uint32_t nowMs) {
    fNowMs = nowMs;
    for (size_t i = 0; i < len; i++) {
      if (fWcbLines.feed(data[i])) handleWcbLine(fWcbLines.line(), nowMs);
    }
  }

  uint32_t baud(uint8_t slot) const {
    return (slot >= 1 && slot <= kSlots) ? fSlots[slot - 1].baud : 0;
  }

  // ---- BoardBaudObserver -----------------------------------------------------

  void onBoardBaud(uint8_t circuit, uint32_t baud, uint32_t nowMs) override {
    for (Slot &s : fSlots) {
      // A WCB port's baud is the WCB's to set.
      if (!s.tx || s.wcb || s.circuit != circuit || s.baud == baud) continue;
      if (!s.tx->setBaud(baud)) continue;
      s.baud = baud;
      s.holdUntilMs = nowMs + kBaudSettleMs;
      if (s.holdUntilMs == 0) s.holdUntilMs = 1;  // 0 means no hold
      s.lines = serial::LineBuffer();  // a half line at the old rate is junk
    }
  }

  bool attached(uint8_t slot) const {
    return slot >= 1 && slot <= kSlots && fSlots[slot - 1].tx != nullptr;
  }

  // The circuit the slot's board reported, or 0 if none yet.
  uint8_t circuitOf(uint8_t slot) const {
    return (slot >= 1 && slot <= kSlots) ? fSlots[slot - 1].circuit : 0;
  }

  void feed(uint8_t slot, const char *data, size_t len, uint32_t nowMs) {
    Slot *s = slotFor(slot);
    if (!s || !s->tx || s->wcb) return;
    fNowMs = nowMs;
    for (size_t i = 0; i < len; i++) {
      if (s->lines.feed(data[i])) handleLine(slot, *s, s->lines.line(), nowMs);
    }
  }

  void tick(uint32_t nowMs) {
    fNowMs = nowMs;
    if (fWcbOwner && PowerModel::age(nowMs, fWcbSentMs) >= fWcbTimeoutMs) {
      fWcbOwner = 0;  // no reply: the next request goes
      pumpWcb();
    }
    for (uint8_t slot = 1; slot <= kSlots; slot++) {
      Slot &s = fSlots[slot - 1];
      if (!s.tx) continue;
      if (s.wcb) {
        tickWcb(slot, s, nowMs);
        continue;
      }
      if (s.holdUntilMs && !holding(s)) {
        s.holdUntilMs = 0;
        for (uint8_t i = 0; i < s.queued; i++) s.tx->write(s.queue[i]);
        s.queued = 0;
      }
      bool quiet = s.lastRxMs == 0 || PowerModel::age(nowMs, s.lastRxMs) >= kOfflineMs;
      if ((s.circuit == 0 || quiet) &&
          (s.lastInfoMs == 0 || PowerModel::age(nowMs, s.lastInfoMs) >= kInfoIntervalMs)) {
        s.lastInfoMs = nowMs ? nowMs : 1;
        s.tx->write("INFO\n");
      }
      if (s.needRefresh && s.circuit != 0) {
        s.needRefresh = false;
        fSys.model().clearCatalog(s.circuit);
        fSys.model().beginParams(s.circuit);
        sendTo(s, "PRESETS\n");
        sendTo(s, "PARAMS\n");
      }
    }
  }

  // Lines rejected (bad checksum, garbage, too long) per slot, for
  // diagnostics.
  uint32_t badLines(uint8_t slot) const {
    if (slot < 1 || slot > kSlots) return 0;
    // Behind a WCB the boards share one stream, and so its count.
    if (fSlots[slot - 1].wcb) return fWcbBadLines + fWcbLines.dropped();
    return fSlots[slot - 1].badLines + fSlots[slot - 1].lines.dropped();
  }

  // Why a parameter can't be set on `circuit` over this link, or nullptr.
  const char *paramRefusal(uint8_t circuit, const char *name) const override {
    if (!name || !equalsNoCase(name, "SERIAL_BAUD")) return nullptr;
    for (const Slot &s : fSlots) {
      if (s.tx && s.wcb && s.circuit == circuit)
        return "this board is behind a WCB, whose port Amidala can't move to a new baud";
    }
    return nullptr;
  }

  // ---- PowerLink -------------------------------------------------------------

  LinkType type() const override { return LinkType::kSerial; }

  bool requestCatalog(uint8_t slot) override { return send(slot, "PRESETS\n"); }
  bool requestParams(uint8_t slot) override {
    Slot *s = slotFor(slot);
    if (!send(slot, "PARAMS\n")) return false;
    if (s->circuit) fSys.model().beginParams(s->circuit);
    return true;
  }

  bool setParam(uint8_t slot, const char *name, double value) override {
    Slot *s = slotFor(slot);
    char line[64];
    if (!s || !serial::formatSet(line, sizeof(line), name, value)) return false;
    if (!send(slot, line)) return false;
    strncpy(s->pendingSet, name, sizeof(s->pendingSet) - 1);
    s->pendingSet[sizeof(s->pendingSet) - 1] = '\0';
    return true;
  }

  bool saveParams(uint8_t slot) override { return send(slot, "SAVE\n"); }

  bool command(uint8_t slot, BoardCommand cmd) override {
    return send(slot, cmd == BoardCommand::kCutoff ? "CUTOFF\n" : "RESTORE\n");
  }

  // DEFAULTS, then SAVE once the board has confirmed it.
  bool resetParams(uint8_t slot) override {
    Slot *s = slotFor(slot);
    if (!s || !send(slot, "DEFAULTS\n")) return false;
    s->resetting = true;
    s->resetSave = false;
    return true;
  }

  bool restart(uint8_t slot) override { return send(slot, "REBOOT\n"); }

private:
  struct Slot {
    SerialTx *tx = nullptr;
    serial::LineBuffer lines;
    uint8_t circuit = 0;
    uint32_t lastRxMs = 0;
    uint32_t lastInfoMs = 0;
    uint32_t lastUptimeMs = 0;
    bool needRefresh = false;
    uint32_t badLines = 0;
    char pendingSet[kParamNameLen] = {0};
    uint32_t baud = 0;
    // While the board changes baud: lines wait here until holdUntilMs.
    uint32_t holdUntilMs = 0;
    char queue[kQueueLines][kParamNameLen + 24] = {};
    uint8_t queued = 0;
    bool resetting = false;  // DEFAULTS sent, waiting for OK,DEFAULTS
    bool resetSave = false;  // the SAVE that follows it sent
    // Behind a WCB:
    bool wcb = false;
    WcbRoute route;
    bool verified = false;     // the board at the route answered INFO as this circuit
    uint8_t wrongCircuit = 0;  // ...or as this one instead
  };

  struct WcbRequest {
    uint8_t slot = 0;
    char line[kParamNameLen + 24] = {0};
  };

  static bool equalsNoCase(const char *a, const char *b) {
    for (; *a && *b; a++, b++) {
      char x = (*a >= 'a' && *a <= 'z') ? (char)(*a - 32) : *a;
      char y = (*b >= 'a' && *b <= 'z') ? (char)(*b - 32) : *b;
      if (x != y) return false;
    }
    return *a == *b;
  }

  // The command word of a line ("SET" of "SET OC_LIMIT_A 40\n") into out,
  // and for SET the name into name.
  static void commandWords(const char *line, char *out, size_t outLen, char *name, size_t nameLen) {
    size_t i = 0;
    while (line[i] && line[i] != ' ' && line[i] != '\n' && i + 1 < outLen) { out[i] = line[i]; i++; }
    out[i] = '\0';
    name[0] = '\0';
    if (line[i] != ' ') return;
    const char *n = line + i + 1;
    size_t j = 0;
    while (n[j] && n[j] != ' ' && n[j] != '\n' && j + 1 < nameLen) { name[j] = n[j]; j++; }
    name[j] = '\0';
  }

  bool wcbPending(uint8_t slot, const char *word) const {
    if (fWcbOwner == slot && strcmp(fWcbCmd, word) == 0) return true;
    for (uint8_t i = 0; i < fWcbQueued; i++) {
      char w[12], n[kParamNameLen];
      commandWords(fWcbQueue[i].line, w, sizeof(w), n, sizeof(n));
      if (fWcbQueue[i].slot == slot && strcmp(w, word) == 0) return true;
    }
    return false;
  }

  // Queues a request for the shared stream, and sends it if the stream is
  // free. Only INFO goes before the board has answered it.
  bool sendWcb(uint8_t slot, Slot &s, const char *line) {
    bool info = strncmp(line, "INFO", 4) == 0;
    if (!s.verified && !info) return false;
    if (fWcbQueued >= kWcbQueue || strlen(line) >= sizeof(fWcbQueue[0].line)) return false;
    WcbRequest &r = fWcbQueue[fWcbQueued++];
    r.slot = slot;
    strcpy(r.line, line);
    pumpWcb();
    return true;
  }

  // Whether to send to this slot's WCB over the mesh: it's another WCB, and
  // the mesh is up.
  bool meshFor(const Slot &s) const { return fMesh && s.route.wcb && fMesh->live(); }

  // Sends the next waiting request once the last one is answered.
  void pumpWcb() {
    while (!fWcbOwner && fWcbQueued) {
      WcbRequest r = fWcbQueue[0];
      memmove(&fWcbQueue[0], &fWcbQueue[1], sizeof(WcbRequest) * (size_t)(fWcbQueued - 1));
      fWcbQueued--;
      Slot *s = slotFor(r.slot);
      char wrapped[sizeof(r.line) + 16];
      if (!s || !s->tx || !s->wcb) continue;
      bool sent = meshFor(*s)
                      ? wrapForWcbMesh(wrapped, sizeof(wrapped), s->route, r.line) &&
                            fMesh->send(s->route.wcb, wrapped)
                      : wrapForWcb(wrapped, sizeof(wrapped), s->route, r.line) && s->tx->write(wrapped);
      if (!sent) continue;
      commandWords(r.line, fWcbCmd, sizeof(fWcbCmd), fWcbSetName, sizeof(fWcbSetName));
      fWcbOwner = r.slot;
      fWcbSentMs = fNowMs;
      fWcbTimeoutMs = strcmp(fWcbCmd, "INFO") == 0 ? kWcbInfoTimeoutMs : kWcbReplyTimeoutMs;
    }
  }

  // A slot leaving the stream takes its requests with it.
  void forgetWcbRequests(uint8_t slot) {
    uint8_t kept = 0;
    for (uint8_t i = 0; i < fWcbQueued; i++)
      if (fWcbQueue[i].slot != slot) fWcbQueue[kept++] = fWcbQueue[i];
    fWcbQueued = kept;
    if (fWcbOwner == slot) {
      fWcbOwner = 0;
      pumpWcb();
    }
  }

  void tickWcb(uint8_t slot, Slot &s, uint32_t nowMs) {
    bool quiet = s.lastRxMs == 0 || PowerModel::age(nowMs, s.lastRxMs) >= kOfflineMs;
    // Quiet long enough to have been rewired: ask again who's there.
    if (quiet && s.verified && s.lastRxMs != 0) s.verified = false;
    if (!s.verified) {
      if ((s.lastInfoMs == 0 || PowerModel::age(nowMs, s.lastInfoMs) >= kInfoIntervalMs) &&
          !wcbPending(slot, "INFO")) {
        s.lastInfoMs = nowMs ? nowMs : 1;
        sendWcb(slot, s, "INFO\n");
      }
      return;
    }
    if (s.needRefresh) {
      s.needRefresh = false;
      fSys.model().clearCatalog(s.circuit);
      fSys.model().beginParams(s.circuit);
      sendWcb(slot, s, "PRESETS\n");
      sendWcb(slot, s, "PARAMS\n");
    }
  }

  // sender: the WCB a mesh message came from, or 0 (Serial 0: unknown).
  void handleWcbLine(const char *text, uint32_t nowMs, uint8_t sender = 0) {
    if (strncmp(text, "$DPS,", 5) != 0) return;  // other WCB traffic
    serial::ParsedLine p;
    if (!serial::parseLine(text, &p)) {
      fWcbBadLines++;
      return;
    }
    uint8_t circuit = 0;
    switch (p.type) {
    case serial::LineType::kStatus:
    case serial::LineType::kBattery: circuit = p.reading.circuit; break;
    case serial::LineType::kEvent:
    case serial::LineType::kInfo: circuit = p.circuit; break;
    default: break;
    }
    uint8_t owner = fWcbOwner;
    // A reply belongs to the request in flight only if it fits it: a late
    // reply to one that timed out must not land on the next board asked.
    bool fits = false;  // a line without a circuit that answers it
    bool ends = false;  // ...and is its last
    if (owner) {
      switch (p.type) {
      case serial::LineType::kInfo: ends = strcmp(fWcbCmd, "INFO") == 0; break;
      case serial::LineType::kOk:
      case serial::LineType::kErr: fits = ends = strcmp(p.cmd, fWcbCmd) == 0; break;
      case serial::LineType::kPreset: fits = strcmp(fWcbCmd, "PRESETS") == 0; break;
      case serial::LineType::kParam:
        ends = strcmp(fWcbCmd, "SET") == 0 && equalsNoCase(p.param.name, fWcbSetName);
        fits = ends || strcmp(fWcbCmd, "PARAMS") == 0;
        break;
      default: break;
      }
      // Over the mesh, a reply comes from the asked board's WCB.
      uint8_t from = fSlots[owner - 1].route.wcb;
      if (sender && from && sender != from) fits = ends = false;
    }
    if (ends && p.type == serial::LineType::kInfo) {
      Slot &o = fSlots[owner - 1];
      if (p.circuit == o.circuit) {
        if (!o.verified) o.needRefresh = true;
        o.verified = true;
        o.wrongCircuit = 0;
      } else {
        o.verified = false;
        o.wrongCircuit = p.circuit;
      }
    }
    // A line with a circuit goes to that circuit's slot; a reply to the
    // board that was asked.
    uint8_t slot = 0;
    if (circuit) {
      if (circuit <= kSlots && fSlots[circuit - 1].wcb && fSlots[circuit - 1].tx) slot = circuit;
    } else if (fits) {
      slot = owner;
    }
    if (ends) fWcbOwner = 0;
    if (slot) handleLine(slot, fSlots[slot - 1], text, p, nowMs);
    if (ends) pumpWcb();
  }

  bool holding(const Slot &s) const {
    return s.holdUntilMs && (int32_t)(s.holdUntilMs - fNowMs) > 0;
  }

  // Writes a line, or queues it while the board settles at a new baud (or,
  // behind a WCB, until the shared stream is free).
  bool sendTo(Slot &s, const char *line) {
    if (!s.tx) return false;
    if (s.wcb) return sendWcb((uint8_t)(&s - fSlots + 1), s, line);
    if (!holding(s)) return s.tx->write(line);
    if (s.queued >= kQueueLines || strlen(line) >= sizeof(s.queue[0])) return false;
    strcpy(s.queue[s.queued++], line);
    return true;
  }

  Slot *slotFor(uint8_t slot) { return (slot >= 1 && slot <= kSlots) ? &fSlots[slot - 1] : nullptr; }

  bool send(uint8_t slot, const char *line) {
    Slot *s = slotFor(slot);
    return s && sendTo(*s, line);
  }

  // The board is (back) on this slot as `circuit`: note it, and read the
  // catalog and parameters again if it's new, was quiet, or restarted.
  void seen(Slot &s, uint8_t circuit, uint32_t nowMs) {
    bool quiet = s.lastRxMs == 0 || PowerModel::age(nowMs, s.lastRxMs) >= kOfflineMs;
    if (circuit != s.circuit || quiet) s.needRefresh = true;
    s.circuit = circuit;
    s.lastRxMs = nowMs ? nowMs : 1;
  }

  void uptime(Slot &s, uint32_t uptimeMs) {
    if (uptimeMs < s.lastUptimeMs) s.needRefresh = true;  // it restarted
    s.lastUptimeMs = uptimeMs;
  }

  void handleLine(uint8_t slot, Slot &s, const char *text, uint32_t nowMs) {
    serial::ParsedLine p;
    if (!serial::parseLine(text, &p)) {
      s.badLines++;
      return;
    }
    handleLine(slot, s, text, p, nowMs);
  }

  void handleLine(uint8_t slot, Slot &s, const char *, const serial::ParsedLine &p, uint32_t nowMs) {
    LinkRef link = {LinkType::kSerial, slot};
    PowerManager &mgr = fSys.manager();

    switch (p.type) {
    case serial::LineType::kStatus:
      seen(s, p.reading.circuit, nowMs);
      uptime(s, p.uptimeMs);
      fSys.ingest(p.reading, link, nowMs);
      return;
    case serial::LineType::kBattery:
      seen(s, p.reading.circuit, nowMs);
      fSys.ingest(p.reading, link, nowMs);
      return;
    case serial::LineType::kEvent:
      seen(s, p.circuit, nowMs);
      uptime(s, p.uptimeMs);
      if (p.eventCode == kEventBoot) s.needRefresh = true;
      // An event this firmware doesn't know has no code to log or act on.
      if (p.eventCode != 0) fSys.ingestEvent(p.circuit, p.eventCode, p.eventArg, link, nowMs);
      return;
    case serial::LineType::kInfo: {
      seen(s, p.circuit, nowMs);
      Reading r;
      r.circuit = p.circuit;
      fSys.ingest(r, link, nowMs);
      return;
    }
    default:
      break;
    }

    // The rest don't carry the circuit.
    if (s.circuit == 0) return;
    s.lastRxMs = nowMs ? nowMs : 1;
    switch (p.type) {
    case serial::LineType::kPreset:
      fSys.ingestPreset(s.circuit, p.presetCount, p.preset);
      break;
    case serial::LineType::kParam:
      fSys.ingestParam(s.circuit, p.param, nowMs);
      if (s.pendingSet[0] && strcmp(s.pendingSet, p.param.name) == 0) {
        s.pendingSet[0] = '\0';
        mgr.onSetParamReply(s.circuit, p.param.name, true, nullptr, nowMs);
      }
      break;
    case serial::LineType::kOk:
    case serial::LineType::kErr: {
      bool ok = p.type == serial::LineType::kOk;
      if (strcmp(p.cmd, "SET") == 0) {
        if (s.pendingSet[0]) {
          char name[kParamNameLen];
          memcpy(name, s.pendingSet, sizeof(name));
          s.pendingSet[0] = '\0';
          mgr.onSetParamReply(s.circuit, name, ok, p.detail, nowMs);
        }
      } else if (strcmp(p.cmd, "SAVE") == 0) {
        if (s.resetSave) {
          s.resetSave = false;
          mgr.onResetReply(s.circuit, ok, p.detail, nowMs);
        } else {
          mgr.onSaveReply(s.circuit, ok, p.detail, nowMs);
        }
      } else if (strcmp(p.cmd, "DEFAULTS") == 0) {
        if (!s.resetting) break;
        s.resetting = false;
        if (!ok) { mgr.onResetReply(s.circuit, false, p.detail, nowMs); break; }
        // The board is at the default baud now; follow it, then keep the
        // defaults.
        fSys.paramsReset(s.circuit, nowMs);
        if (sendTo(s, "SAVE\n")) s.resetSave = true;
        else mgr.onResetReply(s.circuit, false, "couldn't send SAVE", nowMs);
      } else if (strcmp(p.cmd, "PARAMS") == 0) {
        if (ok) fSys.model().endParams(s.circuit);
      } else if (strcmp(p.cmd, "REBOOT") == 0) {
        mgr.onRestartReply(s.circuit, ok, p.detail);
      } else if (strcmp(p.cmd, "CUTOFF") == 0 || strcmp(p.cmd, "RESTORE") == 0) {
        mgr.onCommandReply(s.circuit, ok, ok && strcmp(p.detail, "PENDING_REGEN") == 0, p.detail);
      }
      break;
    }
    default:
      break;
    }
  }

  PowerSystem &fSys;
  Slot fSlots[kSlots];
  uint32_t fNowMs = 0;
  WcbMeshTx *fMesh = nullptr;
  // The shared stream behind a WCB.
  serial::LineBuffer fWcbLines;
  uint32_t fWcbBadLines = 0;
  WcbRequest fWcbQueue[kWcbQueue];
  uint8_t fWcbQueued = 0;
  uint8_t fWcbOwner = 0;  // the slot whose request is in flight, or 0
  char fWcbCmd[12] = {0};
  char fWcbSetName[kParamNameLen] = {0};
  uint32_t fWcbSentMs = 0;
  uint32_t fWcbTimeoutMs = 0;
};

}  // namespace dps
