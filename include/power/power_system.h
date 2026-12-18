// power_system.h
// Ties the DroidPowerSense pieces together: the links hand everything they
// receive to ingest*(), which keeps the model (power_model.h) and the safety
// policy (power_safety_policy.h) in step, and AmidalaController calls tick()
// every loop and applies the actions it returns.
//
// Deliberately free of any Arduino dependency so it's unit-testable natively.
#pragma once

#include <string.h>
#include "power/power_manager.h"
#include "power/power_model.h"
#include "power/power_safety_policy.h"

namespace dps {

// Told about every status reading the model accepts (power_recorder.h).
class ReadingObserver {
public:
  virtual ~ReadingObserver() {}
  virtual void onReading(const Reading &r, uint32_t nowMs) = 0;
};

// Told when a board's serial baud rate changes (or is learned), from a
// SERIAL_BAUD parameter over either link or a return to the defaults. The
// serial link follows it: the board switches at once, so a port left at the
// old rate would lose it (dps_serial_link.h).
class BoardBaudObserver {
public:
  virtual ~BoardBaudObserver() {}
  virtual void onBoardBaud(uint8_t circuit, uint32_t baud, uint32_t nowMs) = 0;
};

class PowerSystem {
public:
  PowerSystem() : fManager(fModel) {}

  // A status message. Its flags (if it carries them) also go to the policy,
  // so a missed event still triggers the reaction.
  void ingest(const Reading &r, LinkRef link, uint32_t nowMs) {
    if (!fModel.apply(r, link, nowMs)) return;
    if (r.flags != kAbsent) fPolicy.onFlags(r.circuit, (uint16_t)(r.flags & 0xFFFF), nowMs);
    if (fObserver) fObserver->onReading(r, nowMs);
  }

  void setObserver(ReadingObserver *o) { fObserver = o; }
  void setBaudObserver(BoardBaudObserver *o) { fBaudObserver = o; }

  // An event. Returns false for a duplicate (the same event over the other
  // link) or an invalid circuit, which the policy doesn't see twice.
  bool ingestEvent(uint8_t circuit, uint8_t code, uint16_t arg, LinkRef link, uint32_t nowMs) {
    if (!fModel.addEvent(circuit, code, arg, link, nowMs)) return false;
    fPolicy.onEvent(circuit, code, arg, nowMs);
    return true;
  }

  // A parameter, from GetSet or a serial PARAM line. LOWBATT_COUNTDOWN_S also
  // tells the policy how long a countdown seen without its event runs.
  void ingestParam(uint8_t circuit, const Param &p, uint32_t nowMs = 0) {
    if (!fModel.setParam(circuit, p)) return;
    if (strcmp(p.name, "LOWBATT_COUNTDOWN_S") == 0 && p.value > 0 && p.value < 65536)
      fPolicy.setCountdownHint(circuit, (uint16_t)p.value);
    if (strcmp(p.name, "SERIAL_BAUD") == 0 && p.value >= 1 && p.value <= 4000000)
      boardBaudChanged(circuit, (uint32_t)p.value, nowMs);
  }

  // The board's parameters went back to their defaults (DEFAULTS or
  // ERASE): its serial port is at the default rate now.
  void paramsReset(uint8_t circuit, uint32_t nowMs) {
    const Param *p = fModel.param(circuit, "SERIAL_BAUD");
    uint32_t baud = p && p->def >= 1 && p->def <= 4000000 ? (uint32_t)p->def : kDefaultSerialBaud;
    boardBaudChanged(circuit, baud, nowMs);
  }

  void boardBaudChanged(uint8_t circuit, uint32_t baud, uint32_t nowMs) {
    if (fBaudObserver) fBaudObserver->onBoardBaud(circuit, baud, nowMs);
  }

  void ingestPreset(uint8_t circuit, uint8_t count, const Preset &p) { fModel.setPreset(circuit, count, p); }

  // powers1/powers2: params.dps1powers/dps2powers, read every tick so a
  // change applies live.
  PolicyActions tick(uint32_t nowMs, uint8_t powers1, uint8_t powers2, DomeParkStatus dome) {
    fPolicy.setPowers(1, powers1);
    fPolicy.setPowers(2, powers2);
    fManager.tick(nowMs);
    return fPolicy.tick(nowMs, dome);
  }

  void resume() { fPolicy.resume(); }

  PowerModel &model() { return fModel; }
  const PowerModel &model() const { return fModel; }
  const PowerSafetyPolicy &policy() const { return fPolicy; }
  PowerManager &manager() { return fManager; }
  const PowerManager &manager() const { return fManager; }

private:
  PowerModel fModel;
  PowerSafetyPolicy fPolicy;
  PowerManager fManager;
  ReadingObserver *fObserver = nullptr;
  BoardBaudObserver *fBaudObserver = nullptr;
};

}  // namespace dps
