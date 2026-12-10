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
#pragma once

#include <stdint.h>
#include <string.h>
#include "dps_serial.h"
#include "power_manager.h"
#include "power_system.h"

namespace dps {

class SerialTx {
public:
  virtual ~SerialTx() {}
  // Writes a whole command line (with its '\n'). False if it wasn't sent.
  virtual bool write(const char *line) = 0;
  // Moves the port to a new baud rate, keeping it open. False if it can't.
  virtual bool setBaud(uint32_t baud) = 0;
};

class DpsSerialLinks : public PowerLink, public BoardBaudObserver {
public:
  static constexpr uint8_t kSlots = 2;
  static constexpr uint32_t kInfoIntervalMs = 2000;
  static constexpr uint32_t kBaudSettleMs = 50;
  static constexpr uint8_t kQueueLines = 4;

  explicit DpsSerialLinks(PowerSystem &sys) : fSys(sys) { sys.setBaudObserver(this); }

  // nullptr detaches the slot (its port set to none). A board on a newly
  // attached slot is discovered from scratch. baud: the rate the port is
  // open at.
  void attach(uint8_t slot, SerialTx *tx, uint32_t baud = 0) {
    Slot *s = slotFor(slot);
    if (!s) return;
    *s = Slot();
    s->tx = tx;
    s->baud = baud;
  }

  uint32_t baud(uint8_t slot) const {
    return (slot >= 1 && slot <= kSlots) ? fSlots[slot - 1].baud : 0;
  }

  // ---- BoardBaudObserver -----------------------------------------------------

  void onBoardBaud(uint8_t circuit, uint32_t baud, uint32_t nowMs) override {
    for (Slot &s : fSlots) {
      if (!s.tx || s.circuit != circuit || s.baud == baud) continue;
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
    if (!s || !s->tx) return;
    fNowMs = nowMs;
    for (size_t i = 0; i < len; i++) {
      if (s->lines.feed(data[i])) handleLine(slot, *s, s->lines.line(), nowMs);
    }
  }

  void tick(uint32_t nowMs) {
    fNowMs = nowMs;
    for (uint8_t slot = 1; slot <= kSlots; slot++) {
      Slot &s = fSlots[slot - 1];
      if (!s.tx) continue;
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
    return fSlots[slot - 1].badLines + fSlots[slot - 1].lines.dropped();
  }

  // ---- PowerLink -------------------------------------------------------------

  LinkType type() const override { return LinkType::kSerial; }

  bool requestCatalog(uint8_t slot) override { return send(slot, "PRESETS\n"); }
  bool requestParams(uint8_t slot) override {
    Slot *s = slotFor(slot);
    if (s && s->circuit) fSys.model().beginParams(s->circuit);
    return send(slot, "PARAMS\n");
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
  };

  bool holding(const Slot &s) const {
    return s.holdUntilMs && (int32_t)(s.holdUntilMs - fNowMs) > 0;
  }

  // Writes a line, or queues it while the board settles at a new baud.
  bool sendTo(Slot &s, const char *line) {
    if (!s.tx) return false;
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
};

}  // namespace dps
