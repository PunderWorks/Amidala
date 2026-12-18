// dps_can_link.h
// The DroidPowerSense link over CAN (V2 and later; see AMIDALA_HAS_CAN in
// board.h). A feature on Amidala's DroneCAN node (punder_can::Node, from
// PunderCAN): it picks the DPS boards out of the node's table, turns their
// messages into power model updates (power_system.h), and runs the Power
// page's operations (power_manager.h) as service calls. The protocol is
// PunderWorks/DroidPowerSense docs/firmware-design.md.
//
// The node does the bus work: NodeStatus, answering GetNodeInfo, finding the
// other nodes and asking their names, transfer IDs, retries and timeouts.
// attach() registers this link's subscriptions and node listener once;
// tick() every loop. setEnabled() turns the link on and off (params.dpscan)
// without touching the node, which other features share.
//
// A node named kDpsNodeName is a board. Once its circuit is known (from any
// message that carries it), its catalog (GetBatteryPreset by index) and
// parameters (param.GetSet by index) are read, and read again when it
// restarts, comes back after going quiet, or sends BOOT. Those reads try
// kTries times, kRetryMs apart; the Power page's operations are sent once
// and left to PowerManager's own timeout.
//
// Free of any Arduino dependency, so it's unit-testable natively.
#pragma once

#include <math.h>
#include <stdint.h>
#include <string.h>

#include <canard.h>
#include <punderworks.power.BoardStatus.h>
#include <punderworks.power.Command.h>
#include <punderworks.power.Event.h>
#include <punderworks.power.GetBatteryPreset.h>
#include <uavcan.equipment.power.BatteryInfo.h>
#include <uavcan.equipment.power.CircuitStatus.h>
#include <uavcan.protocol.RestartNode.h>
#include <uavcan.protocol.param.ExecuteOpcode.h>
#include <uavcan.protocol.param.GetSet.h>

#include "power/power_manager.h"
#include "power/power_system.h"
#include "punder_can/node.h"

namespace dps {

class DpsCanLink : public PowerLink {
public:
  static constexpr const char *kDpsNodeName = "com.punderworks.droidpowersense";
  static constexpr uint8_t kMaxBoards = 8;
  static constexpr uint32_t kRetryMs = 1000;
  static constexpr uint8_t kTries = 3;
  static constexpr uint16_t kMaxParamIndex = 64;

  explicit DpsCanLink(PowerSystem &sys) : fSys(sys) {}
  DpsCanLink(const DpsCanLink &) = delete;
  DpsCanLink &operator=(const DpsCanLink &) = delete;

  // Registers the link's subscriptions (4) and node listener (1). Once, at
  // boot. False if the node's tables are full.
  bool attach(punder_can::Node &node) {
    fNode = &node;
    punder_can::NodeListener l;
    l.onEvent = onNodeEvent;
    l.ctx = this;
    if (!node.listen(l)) return false;
    const struct { uint16_t id; uint64_t sig; } msgs[] = {
      {UAVCAN_EQUIPMENT_POWER_BATTERYINFO_ID, UAVCAN_EQUIPMENT_POWER_BATTERYINFO_SIGNATURE},
      {UAVCAN_EQUIPMENT_POWER_CIRCUITSTATUS_ID, UAVCAN_EQUIPMENT_POWER_CIRCUITSTATUS_SIGNATURE},
      {PUNDERWORKS_POWER_BOARDSTATUS_ID, PUNDERWORKS_POWER_BOARDSTATUS_SIGNATURE},
      {PUNDERWORKS_POWER_EVENT_ID, PUNDERWORKS_POWER_EVENT_SIGNATURE},
    };
    for (const auto &m : msgs) {
      punder_can::Subscription s;
      s.type = CanardTransferTypeBroadcast;
      s.dataTypeId = m.id;
      s.signature = m.sig;
      s.handler = onMessage;
      s.ctx = this;
      s.acceptFrom = acceptFrom;  // only from a board: no buffers for others
      if (!node.subscribe(s)) return false;
    }
    return true;
  }

  // On: take the DPS boards the node knows (and any it finds later). Off:
  // forget them and ignore their messages.
  void setEnabled(bool on) {
    if (on == fEnabled) return;
    fEnabled = on;
    if (!on) { forgetBoards(); return; }
    if (!fNode) return;
    for (uint8_t i = 0; i < fNode->nodeCapacity(); i++) {
      const punder_can::NodeInfo &n = fNode->nodeAt(i);
      if (n.id && isDps(n)) addBoard(n.id);
    }
  }
  bool enabled() const { return fEnabled; }

  // DPS boards online now.
  uint8_t boardCount() const {
    uint8_t count = 0;
    for (const Board &b : fBoards) {
      const punder_can::NodeInfo *n = b.id && fNode ? fNode->find(b.id) : nullptr;
      if (n && n->online) count++;
    }
    return count;
  }

  // Requests that couldn't be sent (the node offline or out of call slots).
  uint32_t dropped() const { return fDropped; }

  void tick(uint32_t nowMs) {
    fNowMs = nowMs;
    if (!fNode || fNode->state() == punder_can::Node::State::kOff) {
      forgetBoards();  // the node left the bus: its table is gone too
      return;
    }
    if (!fEnabled) return;
    for (Board &b : fBoards) {
      if (!b.id) continue;
      if (b.needRefresh && b.circuit) {
        b.needRefresh = false;
        fSys.model().clearCatalog(b.circuit);
        fSys.model().beginParams(b.circuit);
        cancel(b, kPreset);
        cancel(b, kParamRead);
        b.presetIndex = 0;
        b.paramIndex = 0;
      }
      // A read whose call couldn't be sent yet goes out now.
      if (b.presetIndex >= 0 && !b.handle[kPreset]) sendPreset(b);
      if (b.paramIndex >= 0 && !b.handle[kParamRead]) sendParamRead(b);
    }
  }

  // ---- PowerLink -------------------------------------------------------------

  LinkType type() const override { return LinkType::kCan; }

  bool requestCatalog(uint8_t node) override {
    Board *b = board(node);
    if (!b) return false;
    cancel(*b, kPreset);
    b->presetIndex = 0;
    return sendPreset(*b);
  }

  bool requestParams(uint8_t node) override {
    Board *b = board(node);
    if (!b) return false;
    if (b->circuit) fSys.model().beginParams(b->circuit);
    cancel(*b, kParamRead);
    b->paramIndex = 0;
    return sendParamRead(*b);
  }

  bool setParam(uint8_t node, const char *name, double value) override {
    Board *b = board(node);
    size_t len = name ? strlen(name) : 0;
    if (!b || len == 0 || len >= kParamNameLen) return false;
    uavcan_protocol_param_GetSetRequest req;
    memset(&req, 0, sizeof(req));
    // The board ignores a value of the wrong type, so send the type it
    // reported for this parameter; one it hasn't reported is an integer
    // unless the value has a fraction.
    const Param *known = fSys.model().param(b->circuit, name);
    bool isReal = known ? known->isReal : value != floor(value);
    if (isReal) {
      req.value.union_tag = UAVCAN_PROTOCOL_PARAM_VALUE_REAL_VALUE;
      req.value.real_value = (float)value;
    } else {
      req.value.union_tag = UAVCAN_PROTOCOL_PARAM_VALUE_INTEGER_VALUE;
      req.value.integer_value = (int64_t)llround(value);
    }
    req.name.len = (uint8_t)len;
    memcpy(req.name.data, name, len);
    uint8_t buf[UAVCAN_PROTOCOL_PARAM_GETSET_REQUEST_MAX_SIZE];
    uint32_t size = uavcan_protocol_param_GetSetRequest_encode(&req, buf);
    if (!call(*b, kSet, UAVCAN_PROTOCOL_PARAM_GETSET_ID, UAVCAN_PROTOCOL_PARAM_GETSET_SIGNATURE, buf, size))
      return false;
    memcpy(b->setName, name, len + 1);
    b->setIsReal = isReal;
    b->setValue = isReal ? (double)(float)value : (double)req.value.integer_value;
    return true;
  }

  bool saveParams(uint8_t node) override {
    Board *b = board(node);
    return b && opcode(*b, kSave, UAVCAN_PROTOCOL_PARAM_EXECUTEOPCODE_REQUEST_OPCODE_SAVE);
  }

  // ERASE: the board goes back to its defaults and drops its saved ones.
  bool resetParams(uint8_t node) override {
    Board *b = board(node);
    return b && opcode(*b, kErase, UAVCAN_PROTOCOL_PARAM_EXECUTEOPCODE_REQUEST_OPCODE_ERASE);
  }

  bool restart(uint8_t node) override {
    Board *b = board(node);
    if (!b) return false;
    uavcan_protocol_RestartNodeRequest req;
    req.magic_number = UAVCAN_PROTOCOL_RESTARTNODE_REQUEST_MAGIC_NUMBER;
    uint8_t buf[UAVCAN_PROTOCOL_RESTARTNODE_REQUEST_MAX_SIZE];
    uint32_t size = uavcan_protocol_RestartNodeRequest_encode(&req, buf);
    return call(*b, kRestart, UAVCAN_PROTOCOL_RESTARTNODE_ID, UAVCAN_PROTOCOL_RESTARTNODE_SIGNATURE, buf, size);
  }

  bool command(uint8_t node, BoardCommand cmd) override {
    Board *b = board(node);
    if (!b) return false;
    punderworks_power_CommandRequest req;
    req.command = cmd == BoardCommand::kCutoff ? PUNDERWORKS_POWER_COMMAND_REQUEST_CUTOFF
                                               : PUNDERWORKS_POWER_COMMAND_REQUEST_RESTORE;
    uint8_t buf[PUNDERWORKS_POWER_COMMAND_REQUEST_MAX_SIZE];
    uint32_t size = punderworks_power_CommandRequest_encode(&req, buf);
    return call(*b, kCommand, PUNDERWORKS_POWER_COMMAND_ID, PUNDERWORKS_POWER_COMMAND_SIGNATURE, buf, size);
  }

private:
  // The calls Amidala makes to a board; one of each can be in flight.
  enum Op : uint8_t { kPreset, kParamRead, kSet, kSave, kErase, kCommand, kRestart, kOpCount };

  // What a call's callback needs to find its board and operation.
  struct CallCtx {
    DpsCanLink *link = nullptr;
    uint8_t slot = 0;
    Op op = kPreset;
  };

  struct Board {
    uint8_t id = 0;  // node ID; 0: a free slot
    uint8_t circuit = 0;
    bool needRefresh = false;
    punder_can::CallHandle handle[kOpCount] = {0};
    int16_t presetIndex = -1;  // the catalog entry being read, or -1
    int16_t paramIndex = -1;   // the parameter being read, or -1
    char setName[kParamNameLen] = {0};
    bool setIsReal = false;
    double setValue = 0;
  };

  // ---- Boards -----------------------------------------------------------------

  static bool isDps(const punder_can::NodeInfo &n) {
    return n.info == punder_can::NodeInfo::Info::kKnown && strcmp(n.name, kDpsNodeName) == 0;
  }

  Board *find(uint8_t id) {
    for (Board &b : fBoards) {
      if (id && b.id == id) return &b;
    }
    return nullptr;
  }

  // A board by node ID, for the PowerLink calls.
  Board *board(uint8_t id) { return fEnabled ? find(id) : nullptr; }

  Board *addBoard(uint8_t id) {
    if (Board *b = find(id)) return b;
    for (uint8_t i = 0; i < kMaxBoards; i++) {
      Board &b = fBoards[i];
      if (b.id) continue;
      b = Board();
      b.id = id;
      b.needRefresh = true;
      return &b;
    }
    return nullptr;
  }

  void removeBoard(Board &b) {
    for (uint8_t op = 0; op < kOpCount; op++) cancel(b, (Op)op);
    b = Board();
  }

  void forgetBoards() {
    for (Board &b : fBoards) {
      if (b.id) removeBoard(b);
    }
  }

  // A message carrying the board's circuit.
  void circuitIs(Board &b, uint8_t circuit) {
    if (circuit < 1 || circuit > kCircuitCount) return;
    if (circuit != b.circuit) b.needRefresh = true;
    b.circuit = circuit;
  }

  // ---- Node events ------------------------------------------------------------

  static void onNodeEvent(void *ctx, punder_can::Node &, const punder_can::NodeInfo &info,
                          punder_can::NodeEvent ev) {
    static_cast<DpsCanLink *>(ctx)->nodeEvent(info, ev);
  }

  void nodeEvent(const punder_can::NodeInfo &info, punder_can::NodeEvent ev) {
    if (!fEnabled) return;
    using punder_can::NodeEvent;
    Board *b = find(info.id);
    switch (ev) {
    case NodeEvent::kIdentified:
      // The node asks again after every restart or return, so this is when
      // the board is read in again (not on kRestarted or kBackOnline too,
      // which would read it twice). A board reflashed as something else
      // stops being one.
      if (isDps(info)) {
        if (Board *nb = b ? b : addBoard(info.id)) nb->needRefresh = true;
      } else if (b) {
        removeBoard(*b);
      }
      return;
    case NodeEvent::kNoInfo:
      if (b) removeBoard(*b);
      return;
    case NodeEvent::kStatus:
      // NodeStatus carries the board's status flags.
      if (b && b->circuit) {
        Reading r;
        r.circuit = b->circuit;
        r.flags = info.vendorStatus;
        fSys.ingest(r, link(*b), fNowMs);
      }
      return;
    default:
      return;
    }
  }

  // ---- Calls ------------------------------------------------------------------

  bool call(Board &b, Op op, uint16_t serviceId, uint64_t signature, const uint8_t *payload, uint32_t size) {
    if (!fNode) return false;
    cancel(b, op);  // a new one replaces any still waiting
    punder_can::CallSpec spec;
    spec.dest = b.id;
    spec.serviceId = (uint8_t)serviceId;
    spec.signature = signature;
    bool read = op == kPreset || op == kParamRead;
    // Reads are safe to repeat; anything that changes the board goes once,
    // and PowerManager times the operation out.
    spec.tries = read ? kTries : 1;
    spec.timeoutMs = read ? kRetryMs : PowerManager::kStepTimeoutMs;
    CallCtx &c = fCtx[&b - fBoards][op];
    c.link = this;
    c.slot = (uint8_t)(&b - fBoards);
    c.op = op;
    b.handle[op] = fNode->client().call(spec, payload, (uint16_t)size, onReply, &c);
    if (!b.handle[op]) {
      if (fNode->state() == punder_can::Node::State::kOnline) fDropped++;
      return false;
    }
    return true;
  }

  void cancel(Board &b, Op op) {
    punder_can::CallHandle h = b.handle[op];
    b.handle[op] = 0;
    if (h && fNode) fNode->client().cancel(h);
  }

  bool sendPreset(Board &b) {
    punderworks_power_GetBatteryPresetRequest req;
    req.index = (uint8_t)b.presetIndex;
    uint8_t buf[PUNDERWORKS_POWER_GETBATTERYPRESET_REQUEST_MAX_SIZE];
    uint32_t size = punderworks_power_GetBatteryPresetRequest_encode(&req, buf);
    return call(b, kPreset, PUNDERWORKS_POWER_GETBATTERYPRESET_ID, PUNDERWORKS_POWER_GETBATTERYPRESET_SIGNATURE,
                buf, size);
  }

  bool sendParamRead(Board &b) {
    uavcan_protocol_param_GetSetRequest req;
    memset(&req, 0, sizeof(req));
    req.index = (uint16_t)b.paramIndex;
    req.value.union_tag = UAVCAN_PROTOCOL_PARAM_VALUE_EMPTY;
    uint8_t buf[UAVCAN_PROTOCOL_PARAM_GETSET_REQUEST_MAX_SIZE];
    uint32_t size = uavcan_protocol_param_GetSetRequest_encode(&req, buf);
    return call(b, kParamRead, UAVCAN_PROTOCOL_PARAM_GETSET_ID, UAVCAN_PROTOCOL_PARAM_GETSET_SIGNATURE, buf, size);
  }

  bool opcode(Board &b, Op op, uint8_t code) {
    uavcan_protocol_param_ExecuteOpcodeRequest req;
    memset(&req, 0, sizeof(req));
    req.opcode = code;
    uint8_t buf[UAVCAN_PROTOCOL_PARAM_EXECUTEOPCODE_REQUEST_MAX_SIZE];
    uint32_t size = uavcan_protocol_param_ExecuteOpcodeRequest_encode(&req, buf);
    return call(b, op, UAVCAN_PROTOCOL_PARAM_EXECUTEOPCODE_ID, UAVCAN_PROTOCOL_PARAM_EXECUTEOPCODE_SIGNATURE, buf,
                size);
  }

  static void onReply(void *ctx, punder_can::Node &, punder_can::CallStatus status, const CanardRxTransfer *t) {
    CallCtx *c = static_cast<CallCtx *>(ctx);
    c->link->reply(c->link->fBoards[c->slot], c->op, status, t);
  }

  void reply(Board &b, Op op, punder_can::CallStatus status, const CanardRxTransfer *t) {
    b.handle[op] = 0;
    if (status == punder_can::CallStatus::kCancelled || !b.id) return;
    if (status != punder_can::CallStatus::kOk || !t) {
      // A read that went unanswered kTries times stops; an operation is
      // left to PowerManager's timeout.
      if (op == kPreset) b.presetIndex = -1;
      if (op == kParamRead) b.paramIndex = -1;
      return;
    }
    CanardRxTransfer *rx = const_cast<CanardRxTransfer *>(t);  // the decoders take non-const
    PowerManager &mgr = fSys.manager();
    uint32_t now = fNowMs;
    switch (op) {
    case kPreset: {
      punderworks_power_GetBatteryPresetResponse m;
      if (punderworks_power_GetBatteryPresetResponse_decode(rx, &m) || !b.circuit) { b.presetIndex = -1; return; }
      if (m.index < m.count && m.index == b.presetIndex) {
        Preset p;
        memset(&p, 0, sizeof(p));
        p.id = m.preset_id;
        p.chemistry = (Chemistry)m.chemistry;
        p.cells = m.cells;
        p.fullMv = (uint16_t)milli(m.full_v);
        p.emptyMv = (uint16_t)milli(m.empty_v);
        size_t len = m.name.len < kNameLen ? m.name.len : kNameLen - 1;
        memcpy(p.name, m.name.data, len);
        fSys.ingestPreset(b.circuit, m.count, p);
      }
      if (m.index == b.presetIndex && m.index + 1 < m.count && m.index + 1 < kMaxPresets) {
        b.presetIndex++;
        sendPreset(b);
      } else {
        b.presetIndex = -1;
      }
      return;
    }
    case kParamRead:
    case kSet: {
      uavcan_protocol_param_GetSetResponse m;
      bool bad = uavcan_protocol_param_GetSetResponse_decode(rx, &m);
      Param p;
      bool named = !bad && toParam(m, &p);
      if (named && b.circuit) fSys.ingestParam(b.circuit, p, now);
      if (op == kSet) {
        if (!b.circuit) return;
        if (!named) mgr.onSetParamReply(b.circuit, b.setName, false, "unknown parameter", now);
        else if (!sameValue(p, b.setIsReal, b.setValue)) mgr.onSetParamReply(b.circuit, b.setName, false, "value not accepted", now);
        else mgr.onSetParamReply(b.circuit, b.setName, true, nullptr, now);
      } else if (named && b.paramIndex >= 0 && b.paramIndex + 1 < kMaxParamIndex) {
        b.paramIndex++;
        sendParamRead(b);
      } else {
        // An empty reply: past the last one.
        if (!named && b.paramIndex >= 0 && b.circuit) fSys.model().endParams(b.circuit);
        b.paramIndex = -1;
      }
      return;
    }
    case kSave:
    case kErase: {
      if (!b.circuit) return;
      uavcan_protocol_param_ExecuteOpcodeResponse m;
      bool ok = !uavcan_protocol_param_ExecuteOpcodeResponse_decode(rx, &m) && m.ok;
      if (op == kSave) {
        mgr.onSaveReply(b.circuit, ok, ok ? nullptr : "not saved", now);
      } else {
        if (ok) fSys.paramsReset(b.circuit, now);  // its serial port too
        mgr.onResetReply(b.circuit, ok, ok ? nullptr : "not erased", now);
      }
      return;
    }
    case kRestart: {
      if (!b.circuit) return;
      uavcan_protocol_RestartNodeResponse m;
      bool ok = !uavcan_protocol_RestartNodeResponse_decode(rx, &m) && m.ok;
      mgr.onRestartReply(b.circuit, ok, ok ? nullptr : "refused");
      return;
    }
    case kCommand: {
      if (!b.circuit) return;
      punderworks_power_CommandResponse m;
      if (punderworks_power_CommandResponse_decode(rx, &m)) {
        mgr.onCommandReply(b.circuit, false, false, "bad reply");
        return;
      }
      Reading r;
      r.circuit = b.circuit;
      r.flags = m.status_flags;
      fSys.ingest(r, link(b), now);
      bool ok = m.result == PUNDERWORKS_POWER_COMMAND_RESPONSE_RESULT_OK ||
                m.result == PUNDERWORKS_POWER_COMMAND_RESPONSE_RESULT_PENDING_REGEN;
      mgr.onCommandReply(b.circuit, ok, m.result == PUNDERWORKS_POWER_COMMAND_RESPONSE_RESULT_PENDING_REGEN,
                         ok ? nullptr : "REJECTED");
      return;
    }
    default:
      return;
    }
  }

  // ---- Messages ---------------------------------------------------------------

  static bool acceptFrom(void *ctx, const punder_can::Node &, uint8_t source) {
    DpsCanLink *self = static_cast<DpsCanLink *>(ctx);
    return self->fEnabled && self->find(source) != nullptr;
  }

  static void onMessage(void *ctx, punder_can::Node &node, const CanardRxTransfer &t) {
    static_cast<DpsCanLink *>(ctx)->message(node, t);
  }

  void message(punder_can::Node &node, const CanardRxTransfer &t) {
    Board *b = fEnabled ? find(t.source_node_id) : nullptr;
    if (!b) return;
    uint32_t now = node.nowMs();
    fNowMs = now;
    CanardRxTransfer *rx = const_cast<CanardRxTransfer *>(&t);
    Reading r;
    switch (t.data_type_id) {
    case UAVCAN_EQUIPMENT_POWER_BATTERYINFO_ID: {
      uavcan_equipment_power_BatteryInfo m;
      if (uavcan_equipment_power_BatteryInfo_decode(rx, &m)) return;
      char name[kNameLen];
      size_t len = m.model_name.len < kNameLen ? m.model_name.len : kNameLen - 1;
      memcpy(name, m.model_name.data, len);
      name[len] = '\0';
      circuitIs(*b, m.battery_id);
      r.circuit = m.battery_id;
      r.vbatMv = milli(m.voltage);
      r.socPct = m.state_of_charge_pct > 100 ? kSocUnknown : m.state_of_charge_pct;
      r.presetName = name;
      fSys.ingest(r, link(*b), now);
      return;
    }
    case UAVCAN_EQUIPMENT_POWER_CIRCUITSTATUS_ID: {
      uavcan_equipment_power_CircuitStatus m;
      if (uavcan_equipment_power_CircuitStatus_decode(rx, &m) || m.circuit_id > 255) return;
      circuitIs(*b, (uint8_t)m.circuit_id);
      r.circuit = (uint8_t)m.circuit_id;
      r.voutMv = milli(m.voltage);
      r.currentMa = milli(m.current);
      fSys.ingest(r, link(*b), now);
      return;
    }
    case PUNDERWORKS_POWER_BOARDSTATUS_ID: {
      punderworks_power_BoardStatus m;
      if (punderworks_power_BoardStatus_decode(rx, &m)) return;
      circuitIs(*b, m.circuit_id);
      r.circuit = m.circuit_id;
      r.flags = m.status_flags;
      r.presetId = m.preset_id;
      r.boardTempC = m.board_temp_c;
      fSys.ingest(r, link(*b), now);
      return;
    }
    case PUNDERWORKS_POWER_EVENT_ID: {
      punderworks_power_Event m;
      if (punderworks_power_Event_decode(rx, &m)) return;
      circuitIs(*b, m.circuit_id);
      if (m.event == kEventBoot) b->needRefresh = true;
      fSys.ingestEvent(m.circuit_id, m.event, m.argument, link(*b), now);
      return;
    }
    default:
      return;
    }
  }

  static LinkRef link(const Board &b) { return {LinkType::kCan, b.id}; }

  // ---- Conversions ------------------------------------------------------------

  // Volts or amps to milli-units; NaN (not measured) is absent.
  static int32_t milli(float v) {
    if (isnan(v) || isinf(v) || fabsf(v) > 2.0e6f) return kAbsent;
    return (int32_t)lroundf(v * 1000.0f);
  }

  static bool numeric(const uavcan_protocol_param_Value &v, double *out, bool *isReal) {
    switch (v.union_tag) {
    case UAVCAN_PROTOCOL_PARAM_VALUE_INTEGER_VALUE: *out = (double)v.integer_value; *isReal = false; return true;
    case UAVCAN_PROTOCOL_PARAM_VALUE_REAL_VALUE: *out = v.real_value; *isReal = true; return true;
    case UAVCAN_PROTOCOL_PARAM_VALUE_BOOLEAN_VALUE: *out = v.boolean_value ? 1 : 0; *isReal = false; return true;
    default: return false;
    }
  }

  static double numeric(const uavcan_protocol_param_NumericValue &v) {
    switch (v.union_tag) {
    case UAVCAN_PROTOCOL_PARAM_NUMERICVALUE_INTEGER_VALUE: return (double)v.integer_value;
    case UAVCAN_PROTOCOL_PARAM_NUMERICVALUE_REAL_VALUE: return v.real_value;
    default: return 0;
    }
  }

  // False for the empty reply to an unknown name or an index past the end.
  static bool toParam(const uavcan_protocol_param_GetSetResponse &m, Param *p) {
    memset(p, 0, sizeof(*p));
    if (m.name.len == 0 || m.name.len >= kParamNameLen) return false;
    if (!numeric(m.value, &p->value, &p->isReal)) return false;
    memcpy(p->name, m.name.data, m.name.len);
    bool defReal;
    if (!numeric(m.default_value, &p->def, &defReal)) p->def = p->value;
    p->min = numeric(m.min_value);
    p->max = numeric(m.max_value);
    return true;
  }

  // The board answers a set with the value it now has: unchanged if it
  // refused the new one.
  static bool sameValue(const Param &p, bool isReal, double want) {
    if (isReal) return p.isReal && fabs(p.value - want) <= 1e-6 * (fabs(want) + 1);
    return !p.isReal && p.value == want;
  }

  PowerSystem &fSys;
  punder_can::Node *fNode = nullptr;
  bool fEnabled = false;
  Board fBoards[kMaxBoards];
  CallCtx fCtx[kMaxBoards][kOpCount];
  uint32_t fNowMs = 0;
  uint32_t fDropped = 0;
};

}  // namespace dps
