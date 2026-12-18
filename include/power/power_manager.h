// power_manager.h
// Runs the operations the Power page starts on a DroidPowerSense board
// (save a battery choice, set a parameter, cut off, restore, refresh), over
// whichever link the board is on, and tracks each to a result.
//
// PowerLink is the link-agnostic interface: the DroneCAN and serial links
// implement it and report replies back through the on*Reply() calls.
// Commands go over the circuit's preferred link (PowerModel::preferredLink():
// CAN when it's up, else serial).
//
// One operation runs per circuit at a time. Each step waits kStepTimeoutMs
// for its reply.
//
// Deliberately free of any Arduino dependency so it's unit-testable natively.
#pragma once

#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "power/power_model.h"

namespace dps {

enum class BoardCommand : uint8_t { kCutoff = 1, kRestore = 2 };

class PowerLink {
public:
  virtual ~PowerLink() {}
  virtual LinkType type() const = 0;
  // linkId: the CAN node ID or serial slot (LinkRef::id). Each returns
  // false when the request couldn't be sent (link down, queue full).
  virtual bool requestCatalog(uint8_t linkId) = 0;
  virtual bool requestParams(uint8_t linkId) = 0;
  virtual bool setParam(uint8_t linkId, const char *name, double value) = 0;
  virtual bool saveParams(uint8_t linkId) = 0;
  virtual bool command(uint8_t linkId, BoardCommand cmd) = 0;
  // Back to the default parameters, kept across reboots: DEFAULTS then SAVE
  // on serial, ExecuteOpcode ERASE on CAN. Answered with onResetReply().
  virtual bool resetParams(uint8_t linkId) = 0;
  // Reboots the board (REBOOT, RestartNode). Answered with onRestartReply().
  virtual bool restart(uint8_t linkId) = 0;
  // Why this link can't let `circuit`'s parameter `name` change, or nullptr.
  // Asked of every link, not just the one the write would use: the board
  // applies a parameter whichever link sets it.
  virtual const char *paramRefusal(uint8_t circuit, const char *name) const {
    (void)circuit;
    (void)name;
    return nullptr;
  }
};

enum class OpKind : uint8_t { kNone, kSave, kSetParam, kCutoff, kRestore, kReset, kRestart };
enum class OpState : uint8_t { kIdle, kRunning, kDone, kFailed };

inline const char *opKindName(OpKind k) {
  switch (k) {
  case OpKind::kSave: return "save";
  case OpKind::kSetParam: return "setparam";
  case OpKind::kCutoff: return "cutoff";
  case OpKind::kRestore: return "restore";
  case OpKind::kReset: return "defaults";
  case OpKind::kRestart: return "restart";
  default: return "none";
  }
}

inline const char *opStateName(OpState s) {
  switch (s) {
  case OpState::kRunning: return "running";
  case OpState::kDone: return "done";
  case OpState::kFailed: return "failed";
  default: return "idle";
  }
}

struct Operation {
  OpKind kind = OpKind::kNone;
  OpState state = OpState::kIdle;
  char detail[48] = {0};  // what happened, for the page
};

class PowerManager {
public:
  static constexpr uint32_t kStepTimeoutMs = 3000;
  static constexpr uint8_t kMaxLinks = 2;

  explicit PowerManager(PowerModel &model) : fModel(model) {}

  void addLink(PowerLink *link) {
    if (link && fLinkCount < kMaxLinks) fLinks[fLinkCount++] = link;
  }

  // Sets BATT_PRESET (and BATT_CAPACITY_MAH unless capacityMah < 0), saves,
  // then waits for the board to report the new preset.
  bool startSave(uint8_t circuit, uint8_t presetId, int32_t capacityMah, uint32_t nowMs) {
    Slot *s = begin(circuit, OpKind::kSave, nowMs);
    if (!s) return false;
    s->presetId = presetId;
    s->capacityMah = capacityMah;
    s->step = Step::kSetPreset;
    return send(circuit, *s, nowMs);
  }

  // Sets one parameter, then saves.
  bool startSetParam(uint8_t circuit, const char *name, double value, uint32_t nowMs) {
    if (!name || !*name || strlen(name) >= kParamNameLen) return false;
    Slot *s = begin(circuit, OpKind::kSetParam, nowMs);
    if (!s) return false;
    strncpy(s->paramName, name, sizeof(s->paramName) - 1);
    s->paramName[sizeof(s->paramName) - 1] = '\0';
    s->paramValue = value;
    s->step = Step::kSetParam;
    return send(circuit, *s, nowMs);
  }

  bool startCommand(uint8_t circuit, BoardCommand cmd, uint32_t nowMs) {
    Slot *s = begin(circuit, cmd == BoardCommand::kCutoff ? OpKind::kCutoff : OpKind::kRestore, nowMs);
    if (!s) return false;
    s->command = cmd;
    s->step = Step::kCommand;
    return send(circuit, *s, nowMs);
  }

  // Restores the board's default parameters (and keeps them), then reads
  // them back.
  bool startReset(uint8_t circuit, uint32_t nowMs) {
    Slot *s = begin(circuit, OpKind::kReset, nowMs);
    if (!s) return false;
    s->step = Step::kReset;
    return send(circuit, *s, nowMs);
  }

  // Reboots the board. The links read it again when it's back.
  bool startRestart(uint8_t circuit, uint32_t nowMs) {
    Slot *s = begin(circuit, OpKind::kRestart, nowMs);
    if (!s) return false;
    s->step = Step::kRestart;
    return send(circuit, *s, nowMs);
  }

  // Why `circuit`'s parameter `name` can't be set, or nullptr.
  const char *paramRefusal(uint8_t circuit, const char *name) const {
    for (uint8_t i = 0; i < fLinkCount; i++) {
      const char *why = fLinks[i]->paramRefusal(circuit, name);
      if (why) return why;
    }
    return nullptr;
  }

  // Asks the board for its catalog and parameters. Not tracked as an
  // operation: the replies just fill in the model.
  bool refresh(uint8_t circuit, uint32_t nowMs) {
    PowerLink *link = nullptr;
    uint8_t id = 0;
    if (!route(circuit, nowMs, &link, &id)) return false;
    fModel.clearCatalog(circuit);
    bool ok = link->requestCatalog(id);
    return link->requestParams(id) && ok;
  }

  // ---- Replies, from the links ----------------------------------------------

  // A parameter write was answered: ok with the board's value, or refused.
  void onSetParamReply(uint8_t circuit, const char *name, bool ok, const char *detail, uint32_t nowMs) {
    Slot *s = running(circuit);
    if (!s || !name) return;
    bool expected = (s->step == Step::kSetPreset && strcmp(name, "BATT_PRESET") == 0) ||
                    (s->step == Step::kSetCapacity && strcmp(name, "BATT_CAPACITY_MAH") == 0) ||
                    (s->step == Step::kSetParam && strcmp(name, s->paramName) == 0);
    if (!expected) return;
    if (!ok) { fail(*s, name, detail); return; }
    if (s->step == Step::kSetPreset && s->capacityMah >= 0) s->step = Step::kSetCapacity;
    else s->step = Step::kSave;
    send(circuit, *s, nowMs);
  }

  void onSaveReply(uint8_t circuit, bool ok, const char *detail, uint32_t nowMs) {
    Slot *s = running(circuit);
    if (!s || s->step != Step::kSave) return;
    if (!ok) { fail(*s, "save", detail); return; }
    if (s->op.kind == OpKind::kSave) {
      s->step = Step::kConfirm;
      s->stepStartMs = nowMs;
      checkConfirm(circuit, *s);
    } else {
      done(*s, "saved");
    }
  }

  // pendingRegen: a cutoff was accepted and fires when regen ends.
  void onCommandReply(uint8_t circuit, bool ok, bool pendingRegen, const char *detail) {
    Slot *s = running(circuit);
    if (!s || s->step != Step::kCommand) return;
    if (!ok) { fail(*s, s->command == BoardCommand::kCutoff ? "cutoff" : "restore", detail); return; }
    done(*s, pendingRegen ? "waiting for regen to end" : "ok");
  }

  void onResetReply(uint8_t circuit, bool ok, const char *detail, uint32_t nowMs) {
    Slot *s = running(circuit);
    if (!s || s->step != Step::kReset) return;
    if (!ok) { fail(*s, "defaults", detail); return; }
    done(*s, "defaults restored");
    refresh(circuit, nowMs);
  }

  void onRestartReply(uint8_t circuit, bool ok, const char *detail) {
    Slot *s = running(circuit);
    if (!s || s->step != Step::kRestart) return;
    if (!ok) { fail(*s, "restart", detail); return; }
    done(*s, "restarting");
  }

  // Timeouts and the save confirmation. Call every loop.
  void tick(uint32_t nowMs) {
    for (uint8_t i = 0; i < kCircuitCount; i++) {
      Slot &s = fSlots[i];
      if (s.op.state != OpState::kRunning) continue;
      if (s.step == Step::kConfirm && checkConfirm((uint8_t)(i + 1), s)) continue;
      if (nowMs - s.stepStartMs >= kStepTimeoutMs) {
        fail(s, stepName(s.step), "no reply");
      }
    }
  }

  const Operation &op(uint8_t circuit) const {
    static const Operation kNone;
    return (circuit >= 1 && circuit <= kCircuitCount) ? fSlots[circuit - 1].op : kNone;
  }

  bool busy(uint8_t circuit) const { return op(circuit).state == OpState::kRunning; }

private:
  enum class Step : uint8_t { kNone, kSetPreset, kSetCapacity, kSetParam, kSave, kConfirm, kCommand, kReset, kRestart };

  struct Slot {
    Operation op;
    Step step = Step::kNone;
    uint32_t stepStartMs = 0;
    uint8_t presetId = 0;
    int32_t capacityMah = -1;
    char paramName[kParamNameLen] = {0};
    double paramValue = 0;
    BoardCommand command = BoardCommand::kCutoff;
  };

  static const char *stepName(Step s) {
    switch (s) {
    case Step::kSetPreset: return "BATT_PRESET";
    case Step::kSetCapacity: return "BATT_CAPACITY_MAH";
    case Step::kSetParam: return "parameter";
    case Step::kSave: return "save";
    case Step::kConfirm: return "confirm";
    case Step::kCommand: return "command";
    case Step::kReset: return "defaults";
    case Step::kRestart: return "restart";
    default: return "operation";
    }
  }

  Slot *running(uint8_t circuit) {
    if (circuit < 1 || circuit > kCircuitCount) return nullptr;
    Slot *s = &fSlots[circuit - 1];
    return s->op.state == OpState::kRunning ? s : nullptr;
  }

  bool route(uint8_t circuit, uint32_t nowMs, PowerLink **link, uint8_t *id) {
    LinkRef ref = fModel.preferredLink(circuit, nowMs);
    if (ref.type == LinkType::kNone) return false;
    for (uint8_t i = 0; i < fLinkCount; i++) {
      if (fLinks[i]->type() == ref.type) { *link = fLinks[i]; *id = ref.id; return true; }
    }
    return false;
  }

  // Starts an operation, or returns nullptr if one is already running.
  // With no link to the board it's recorded as failed straight away, so
  // the page shows why.
  Slot *begin(uint8_t circuit, OpKind kind, uint32_t nowMs) {
    if (circuit < 1 || circuit > kCircuitCount) return nullptr;
    Slot &s = fSlots[circuit - 1];
    if (s.op.state == OpState::kRunning) return nullptr;
    s = Slot();
    s.op.kind = kind;
    s.stepStartMs = nowMs;
    PowerLink *link = nullptr;
    uint8_t id = 0;
    if (!route(circuit, nowMs, &link, &id)) {
      s.op.state = OpState::kFailed;
      setDetail(s.op, "board offline");
      return nullptr;
    }
    s.op.state = OpState::kRunning;
    return &s;
  }

  bool send(uint8_t circuit, Slot &s, uint32_t nowMs) {
    PowerLink *link = nullptr;
    uint8_t id = 0;
    s.stepStartMs = nowMs;
    if (!route(circuit, nowMs, &link, &id)) { fail(s, stepName(s.step), "board offline"); return false; }
    bool sent = false;
    switch (s.step) {
    case Step::kSetPreset: sent = link->setParam(id, "BATT_PRESET", s.presetId); break;
    case Step::kSetCapacity: sent = link->setParam(id, "BATT_CAPACITY_MAH", s.capacityMah); break;
    case Step::kSetParam: sent = link->setParam(id, s.paramName, s.paramValue); break;
    case Step::kSave: sent = link->saveParams(id); break;
    case Step::kCommand: sent = link->command(id, s.command); break;
    case Step::kReset: sent = link->resetParams(id); break;
    case Step::kRestart: sent = link->restart(id); break;
    default: break;
    }
    if (!sent) fail(s, stepName(s.step), "couldn't send");
    return sent;
  }

  bool checkConfirm(uint8_t circuit, Slot &s) {
    const CircuitState *c = fModel.circuit(circuit);
    if (c && c->presetId == (int32_t)s.presetId) {
      done(s, "saved and confirmed");
      return true;
    }
    return false;
  }

  static void setDetail(Operation &op, const char *text) {
    snprintf(op.detail, sizeof(op.detail), "%s", text ? text : "");
  }

  static void done(Slot &s, const char *detail) {
    s.op.state = OpState::kDone;
    s.step = Step::kNone;
    setDetail(s.op, detail);
  }

  static void fail(Slot &s, const char *what, const char *why) {
    s.op.state = OpState::kFailed;
    s.step = Step::kNone;
    snprintf(s.op.detail, sizeof(s.op.detail), "%s: %s", what ? what : "", why && *why ? why : "failed");
  }

  PowerModel &fModel;
  PowerLink *fLinks[kMaxLinks] = {nullptr, nullptr};
  uint8_t fLinkCount = 0;
  Slot fSlots[kCircuitCount];
};

}  // namespace dps
