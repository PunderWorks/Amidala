// dps_can_link.h
// The DroidPowerSense DroneCAN link (V2 and later; see AMIDALA_HAS_CAN in
// board.h). A DroneCAN node of Amidala's own that finds the DPS boards on
// the bus, turns their messages into power model updates (power_system.h),
// and runs the Power page's operations (power_manager.h) as service calls.
// The protocol is PunderWorks/DroidPowerSense docs/firmware-design.md.
//
// The firmware hands received frames to onFrame() and calls tick() every
// loop; CanTx is the only thing it needs to send. libcanard does the
// transport and the generated types (PunderCAN) the encoding.
// Deliberately free of any Arduino dependency so it's unit-testable natively.
//
// Discovery: every node that sends NodeStatus is asked for GetNodeInfo, and
// only nodes named kDpsNodeName are listened to. Once a board's circuit is
// known (from any message that carries it), its catalog (GetBatteryPreset by
// index) and parameters (param.GetSet by index) are read, and read again
// when it restarts (its uptime goes backwards, or it sends BOOT) or comes
// back after going quiet.
//
// Each request waits kRetryMs for its reply: discovery and the catalog and
// parameter reads try again (kTries in all), and the Power page's operations
// are left to PowerManager's own timeout. A reply is matched to its request
// by transfer ID, so a late one is ignored.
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
#include <uavcan.protocol.GetNodeInfo.h>
#include <uavcan.protocol.NodeStatus.h>
#include <uavcan.protocol.RestartNode.h>
#include <uavcan.protocol.param.ExecuteOpcode.h>
#include <uavcan.protocol.param.GetSet.h>

#include "power_manager.h"
#include "punder_can/types.h"
#include "power_system.h"

namespace dps {

// Where the link sends frames: PunderCAN's bus interface, so the firmware
// passes its punder_can::Esp32TwaiBus straight in. send() is non-blocking and
// false when the bus can't take the frame now; it's offered again later.
using CanTx = punder_can::CanBus;

// What Amidala's own node reports when another node asks (GetNodeInfo).
struct CanNodeIdentity {
  const char *name = "com.punderworks.amidala";
  uint8_t swMajor = 0;
  uint8_t swMinor = 0;
  uint8_t hwMajor = 0;
  uint8_t hwMinor = 0;
};

class DpsCanLink : public PowerLink {
public:
  static constexpr const char *kDpsNodeName = "com.punderworks.droidpowersense";
  static constexpr uint8_t kMaxNodes = 8;
  static constexpr uint32_t kStatusPeriodMs = 1000;
  static constexpr uint32_t kRetryMs = 1000;
  static constexpr uint8_t kTries = 3;
  static constexpr uint16_t kMaxParamIndex = 64;
  static constexpr uint8_t kDefaultNodeId = 10;

  explicit DpsCanLink(PowerSystem &sys) : fSys(sys) {}

  void setIdentity(const CanNodeIdentity &id) { fIdentity = id; }

  // Joins the bus as `nodeId` (1-125), forgetting every board, and sends
  // through `tx`. Again with another ID to change it.
  void start(uint8_t nodeId, CanTx *tx, uint32_t nowMs) {
    stop();
    if (!tx || nodeId < CANARD_MIN_NODE_ID || nodeId > 125) return;
    canardInit(&fCanard, fPool, sizeof(fPool), onTransfer, shouldAccept, this);
    canardSetLocalNodeID(&fCanard, nodeId);
    fTx = tx;
    fStartMs = nowMs;
    fLastMs = nowMs;
    fUsec = 1;
  }

  // Leaves the bus and forgets every board.
  void stop() {
    fTx = nullptr;
    for (Node &n : fNodes) n = Node();
    fStatusTid = 0;
    fLastStatusMs = 0;
    fLastCleanupMs = 0;
  }

  bool running() const { return fTx != nullptr; }
  uint8_t nodeId() const { return running() ? canardGetLocalNodeID(&fCanard) : 0; }

  // DPS boards heard from in the last kOfflineMs.
  uint8_t boardCount(uint32_t nowMs) const {
    uint8_t n = 0;
    for (const Node &node : fNodes) {
      if (node.id && node.kind == Kind::kDps && PowerModel::age(nowMs, node.lastSeenMs) < kOfflineMs) n++;
    }
    return n;
  }

  // Requests that couldn't be queued (libcanard's pool was full).
  uint32_t dropped() const { return fDropped; }

  void onFrame(const CanardCANFrame &frame, uint32_t nowMs) {
    if (!running()) return;
    fNowMs = nowMs;
    canardHandleRxFrame(&fCanard, &frame, usec(nowMs));
    flush();
  }

  void tick(uint32_t nowMs) {
    if (!running()) return;
    fNowMs = nowMs;
    usec(nowMs);
    if (fLastStatusMs == 0 || PowerModel::age(nowMs, fLastStatusMs) >= kStatusPeriodMs) {
      fLastStatusMs = nowMs ? nowMs : 1;
      publishStatus(nowMs);
    }
    if (fLastCleanupMs == 0 || PowerModel::age(nowMs, fLastCleanupMs) >= 1000) {
      fLastCleanupMs = nowMs ? nowMs : 1;
      canardCleanupStaleTransfers(&fCanard, fUsec);
    }
    for (Node &n : fNodes) {
      if (n.id) tickNode(n, nowMs);
    }
    flush();
  }

  // ---- PowerLink -------------------------------------------------------------

  LinkType type() const override { return LinkType::kCan; }

  bool requestCatalog(uint8_t node) override {
    Node *n = board(node);
    if (!n) return false;
    n->presetIndex = 0;
    return sendPreset(*n, true);
  }

  bool requestParams(uint8_t node) override {
    Node *n = board(node);
    if (!n) return false;
    if (n->circuit) fSys.model().beginParams(n->circuit);
    n->paramIndex = 0;
    return sendParamRead(*n, true);
  }

  bool setParam(uint8_t node, const char *name, double value) override {
    Node *n = board(node);
    size_t len = name ? strlen(name) : 0;
    if (!n || len == 0 || len >= kParamNameLen) return false;
    uavcan_protocol_param_GetSetRequest req;
    memset(&req, 0, sizeof(req));
    // The board ignores a value of the wrong type, so send the type it
    // reported for this parameter; one it hasn't reported is an integer
    // unless the value has a fraction.
    const Param *known = fSys.model().param(n->circuit, name);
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
    if (!request(*n, n->set, Svc::kGetSet, UAVCAN_PROTOCOL_PARAM_GETSET_REQUEST_SIGNATURE,
                 UAVCAN_PROTOCOL_PARAM_GETSET_REQUEST_ID, buf, size)) return false;
    memcpy(n->setName, name, len + 1);
    n->setIsReal = isReal;
    n->setValue = isReal ? (double)(float)value : (double)req.value.integer_value;
    return true;
  }

  bool saveParams(uint8_t node) override {
    Node *n = board(node);
    return n && opcode(*n, n->save, UAVCAN_PROTOCOL_PARAM_EXECUTEOPCODE_REQUEST_OPCODE_SAVE);
  }

  // ERASE: the board goes back to its defaults and drops its saved ones.
  bool resetParams(uint8_t node) override {
    Node *n = board(node);
    return n && opcode(*n, n->erase, UAVCAN_PROTOCOL_PARAM_EXECUTEOPCODE_REQUEST_OPCODE_ERASE);
  }

  bool restart(uint8_t node) override {
    Node *n = board(node);
    if (!n) return false;
    uavcan_protocol_RestartNodeRequest req;
    req.magic_number = UAVCAN_PROTOCOL_RESTARTNODE_REQUEST_MAGIC_NUMBER;
    uint8_t buf[UAVCAN_PROTOCOL_RESTARTNODE_REQUEST_MAX_SIZE];
    uint32_t size = uavcan_protocol_RestartNodeRequest_encode(&req, buf);
    return request(*n, n->restart, Svc::kRestartNode, UAVCAN_PROTOCOL_RESTARTNODE_REQUEST_SIGNATURE,
                   UAVCAN_PROTOCOL_RESTARTNODE_REQUEST_ID, buf, size);
  }

  bool command(uint8_t node, BoardCommand cmd) override {
    Node *n = board(node);
    if (!n) return false;
    punderworks_power_CommandRequest req;
    req.command = cmd == BoardCommand::kCutoff ? PUNDERWORKS_POWER_COMMAND_REQUEST_CUTOFF
                                               : PUNDERWORKS_POWER_COMMAND_REQUEST_RESTORE;
    uint8_t buf[PUNDERWORKS_POWER_COMMAND_REQUEST_MAX_SIZE];
    uint32_t size = punderworks_power_CommandRequest_encode(&req, buf);
    return request(*n, n->command, Svc::kCommand, PUNDERWORKS_POWER_COMMAND_REQUEST_SIGNATURE,
                   PUNDERWORKS_POWER_COMMAND_REQUEST_ID, buf, size);
  }

private:
  enum class Kind : uint8_t { kUnknown, kDps, kOther };
  // Services Amidala calls; each has its own transfer ID per board.
  enum Svc : uint8_t { kGetNodeInfo, kGetSet, kExecuteOpcode, kCommand, kGetBatteryPreset, kRestartNode, kSvcCount };

  // A request waiting for its reply.
  struct Pending {
    bool active = false;
    uint8_t tid = 0;
    uint8_t tries = 0;
    uint32_t sentMs = 0;
  };

  struct Node {
    uint8_t id = 0;  // 0: a free slot
    Kind kind = Kind::kUnknown;
    uint8_t circuit = 0;
    uint32_t lastSeenMs = 0;
    uint32_t uptimeS = 0;
    bool needRefresh = false;
    uint8_t tid[kSvcCount] = {0};
    Pending info, preset, param, set, save, erase, command, restart;
    int16_t presetIndex = -1;  // the catalog entry being read, or -1
    int16_t paramIndex = -1;   // the parameter being read, or -1
    char setName[kParamNameLen] = {0};
    bool setIsReal = false;
    double setValue = 0;
  };

  // ---- Nodes ------------------------------------------------------------------

  Node *find(uint8_t id) {
    for (Node &n : fNodes) {
      if (n.id == id) return &n;
    }
    return nullptr;
  }

  // A DPS board by node ID, for the PowerLink calls.
  Node *board(uint8_t id) {
    Node *n = running() ? find(id) : nullptr;
    return n && n->kind == Kind::kDps ? n : nullptr;
  }

  // Finds the node, or takes a free slot (or the one quiet longest) for it.
  Node *findOrAdd(uint8_t id, uint32_t nowMs) {
    if (Node *n = find(id)) return n;
    Node *slot = nullptr;
    for (Node &n : fNodes) {
      if (!n.id) { slot = &n; break; }
      if (PowerModel::age(nowMs, n.lastSeenMs) >= kOfflineMs &&
          (!slot || PowerModel::age(nowMs, n.lastSeenMs) > PowerModel::age(nowMs, slot->lastSeenMs)))
        slot = &n;
    }
    if (!slot) return nullptr;
    *slot = Node();
    slot->id = id;
    return slot;
  }

  // Anything from a node: note it, and read the board again if it was quiet.
  void seen(Node &n, uint32_t nowMs) {
    if (n.lastSeenMs == 0 || PowerModel::age(nowMs, n.lastSeenMs) >= kOfflineMs) n.needRefresh = true;
    n.lastSeenMs = nowMs ? nowMs : 1;
  }

  // A message carrying the board's circuit.
  void circuitIs(Node &n, uint8_t circuit) {
    if (circuit < 1 || circuit > kCircuitCount) return;
    if (circuit != n.circuit) n.needRefresh = true;
    n.circuit = circuit;
  }

  void restarted(Node &n) {
    n.needRefresh = true;
    // It may have been reflashed as something else.
    if (n.kind == Kind::kOther) { n.kind = Kind::kUnknown; n.info = Pending(); }
  }

  void tickNode(Node &n, uint32_t nowMs) {
    if (n.kind == Kind::kUnknown && retryDue(n.info, nowMs)) {
      if (n.info.tries >= kTries) {
        n.kind = Kind::kOther;  // it doesn't answer GetNodeInfo: not a DPS board
        n.info = Pending();
      } else {
        uint8_t buf[1];
        request(n, n.info, Svc::kGetNodeInfo, UAVCAN_PROTOCOL_GETNODEINFO_REQUEST_SIGNATURE,
                UAVCAN_PROTOCOL_GETNODEINFO_REQUEST_ID, buf, 0);
      }
    }
    if (n.kind != Kind::kDps) return;
    if (n.needRefresh && n.circuit) {
      n.needRefresh = false;
      fSys.model().clearCatalog(n.circuit);
      n.presetIndex = 0;
      n.paramIndex = 0;
      fSys.model().beginParams(n.circuit);
      sendPreset(n, true);
      sendParamRead(n, true);
    }
    if (n.presetIndex >= 0 && retryDue(n.preset, nowMs)) {
      if (n.preset.tries >= kTries) { n.presetIndex = -1; n.preset = Pending(); }
      else sendPreset(n, false);
    }
    if (n.paramIndex >= 0 && retryDue(n.param, nowMs)) {
      if (n.param.tries >= kTries) { n.paramIndex = -1; n.param = Pending(); }
      else sendParamRead(n, false);
    }
    // Operations time out in PowerManager; just stop waiting here.
    Pending *ops[] = {&n.set, &n.save, &n.erase, &n.command, &n.restart};
    for (Pending *p : ops) {
      if (p->active && PowerModel::age(nowMs, p->sentMs) >= PowerManager::kStepTimeoutMs) *p = Pending();
    }
  }

  // Due to (re)send: never sent, or sent kRetryMs ago without a reply.
  static bool retryDue(const Pending &p, uint32_t nowMs) {
    return !p.active || PowerModel::age(nowMs, p.sentMs) >= kRetryMs;
  }

  // ---- Sending ----------------------------------------------------------------

  bool request(Node &n, Pending &p, Svc svc, uint64_t signature, uint8_t id, const uint8_t *payload,
               uint32_t size) {
    if (!running()) return false;
    uint8_t tid = n.tid[svc];
    int16_t r = canardRequestOrRespond(&fCanard, n.id, signature, id, &n.tid[svc],
                                       CANARD_TRANSFER_PRIORITY_MEDIUM, CanardRequest, payload,
                                       (uint16_t)size);
    if (r < 0) { fDropped++; return false; }
    p.tries = p.active ? p.tries + 1 : 1;  // a resend, or a new request
    p.active = true;
    p.tid = tid;
    p.sentMs = fNowMs ? fNowMs : 1;
    flush();
    return true;
  }

  // first: a new read (its tries start over) rather than a retry.
  bool sendPreset(Node &n, bool first) {
    if (first) n.preset = Pending();
    punderworks_power_GetBatteryPresetRequest req;
    req.index = (uint8_t)n.presetIndex;
    uint8_t buf[PUNDERWORKS_POWER_GETBATTERYPRESET_REQUEST_MAX_SIZE];
    uint32_t size = punderworks_power_GetBatteryPresetRequest_encode(&req, buf);
    return request(n, n.preset, Svc::kGetBatteryPreset, PUNDERWORKS_POWER_GETBATTERYPRESET_REQUEST_SIGNATURE,
                   PUNDERWORKS_POWER_GETBATTERYPRESET_REQUEST_ID, buf, size);
  }

  bool opcode(Node &n, Pending &p, uint8_t code) {
    uavcan_protocol_param_ExecuteOpcodeRequest req;
    memset(&req, 0, sizeof(req));
    req.opcode = code;
    uint8_t buf[UAVCAN_PROTOCOL_PARAM_EXECUTEOPCODE_REQUEST_MAX_SIZE];
    uint32_t size = uavcan_protocol_param_ExecuteOpcodeRequest_encode(&req, buf);
    return request(n, p, Svc::kExecuteOpcode, UAVCAN_PROTOCOL_PARAM_EXECUTEOPCODE_REQUEST_SIGNATURE,
                   UAVCAN_PROTOCOL_PARAM_EXECUTEOPCODE_REQUEST_ID, buf, size);
  }

  bool sendParamRead(Node &n, bool first) {
    if (first) n.param = Pending();
    uavcan_protocol_param_GetSetRequest req;
    memset(&req, 0, sizeof(req));
    req.index = (uint16_t)n.paramIndex;
    req.value.union_tag = UAVCAN_PROTOCOL_PARAM_VALUE_EMPTY;
    uint8_t buf[UAVCAN_PROTOCOL_PARAM_GETSET_REQUEST_MAX_SIZE];
    uint32_t size = uavcan_protocol_param_GetSetRequest_encode(&req, buf);
    return request(n, n.param, Svc::kGetSet, UAVCAN_PROTOCOL_PARAM_GETSET_REQUEST_SIGNATURE,
                   UAVCAN_PROTOCOL_PARAM_GETSET_REQUEST_ID, buf, size);
  }

  void publishStatus(uint32_t nowMs) {
    uavcan_protocol_NodeStatus msg;
    fillStatus(msg, nowMs);
    uint8_t buf[UAVCAN_PROTOCOL_NODESTATUS_MAX_SIZE];
    uint32_t size = uavcan_protocol_NodeStatus_encode(&msg, buf);
    if (canardBroadcast(&fCanard, UAVCAN_PROTOCOL_NODESTATUS_SIGNATURE, UAVCAN_PROTOCOL_NODESTATUS_ID,
                        &fStatusTid, CANARD_TRANSFER_PRIORITY_LOW, buf, (uint16_t)size) < 0)
      fDropped++;
  }

  void fillStatus(uavcan_protocol_NodeStatus &msg, uint32_t nowMs) const {
    memset(&msg, 0, sizeof(msg));
    msg.uptime_sec = (nowMs - fStartMs) / 1000;
    msg.health = UAVCAN_PROTOCOL_NODESTATUS_HEALTH_OK;
    msg.mode = UAVCAN_PROTOCOL_NODESTATUS_MODE_OPERATIONAL;
  }

  void respondNodeInfo(CanardRxTransfer *t) {
    uavcan_protocol_GetNodeInfoResponse res;
    memset(&res, 0, sizeof(res));
    fillStatus(res.status, fNowMs);
    res.software_version.major = fIdentity.swMajor;
    res.software_version.minor = fIdentity.swMinor;
    res.hardware_version.major = fIdentity.hwMajor;
    res.hardware_version.minor = fIdentity.hwMinor;
    size_t len = strlen(fIdentity.name);
    if (len > sizeof(res.name.data)) len = sizeof(res.name.data);
    res.name.len = (uint8_t)len;
    memcpy(res.name.data, fIdentity.name, len);
    uint8_t buf[UAVCAN_PROTOCOL_GETNODEINFO_RESPONSE_MAX_SIZE];
    uint32_t size = uavcan_protocol_GetNodeInfoResponse_encode(&res, buf);
    uint8_t tid = t->transfer_id;
    if (canardRequestOrRespond(&fCanard, t->source_node_id, UAVCAN_PROTOCOL_GETNODEINFO_RESPONSE_SIGNATURE,
                               UAVCAN_PROTOCOL_GETNODEINFO_RESPONSE_ID, &tid, t->priority, CanardResponse,
                               buf, (uint16_t)size) < 0)
      fDropped++;
  }

  // Moves queued frames to the bus until it won't take more.
  void flush() {
    while (fTx) {
      const CanardCANFrame *f = canardPeekTxQueue(&fCanard);
      if (!f || !fTx->send(*f)) break;
      canardPopTxQueue(&fCanard);
    }
  }

  // A 64-bit microsecond clock for libcanard that doesn't wrap with millis().
  uint64_t usec(uint32_t nowMs) {
    fUsec += (uint64_t)(uint32_t)(nowMs - fLastMs) * 1000u;
    fLastMs = nowMs;
    return fUsec;
  }

  // ---- Receiving --------------------------------------------------------------

  static bool shouldAccept(const CanardInstance *ins, uint64_t *signature, uint16_t id,
                           CanardTransferType type, uint8_t source) {
    DpsCanLink *self = static_cast<DpsCanLink *>(canardGetUserReference(const_cast<CanardInstance *>(ins)));
    if (type == CanardTransferTypeBroadcast) {
      if (id == UAVCAN_PROTOCOL_NODESTATUS_ID) { *signature = UAVCAN_PROTOCOL_NODESTATUS_SIGNATURE; return true; }
      // Everything else only from a board that said it's a DPS.
      if (!self->isBoard(source)) return false;
      switch (id) {
      case UAVCAN_EQUIPMENT_POWER_BATTERYINFO_ID: *signature = UAVCAN_EQUIPMENT_POWER_BATTERYINFO_SIGNATURE; return true;
      case UAVCAN_EQUIPMENT_POWER_CIRCUITSTATUS_ID: *signature = UAVCAN_EQUIPMENT_POWER_CIRCUITSTATUS_SIGNATURE; return true;
      case PUNDERWORKS_POWER_EVENT_ID: *signature = PUNDERWORKS_POWER_EVENT_SIGNATURE; return true;
      case PUNDERWORKS_POWER_BOARDSTATUS_ID: *signature = PUNDERWORKS_POWER_BOARDSTATUS_SIGNATURE; return true;
      default: return false;
      }
    }
    if (type == CanardTransferTypeRequest) {
      if (id == UAVCAN_PROTOCOL_GETNODEINFO_ID) { *signature = UAVCAN_PROTOCOL_GETNODEINFO_SIGNATURE; return true; }
      return false;
    }
    // Responses.
    if (id == UAVCAN_PROTOCOL_GETNODEINFO_ID) { *signature = UAVCAN_PROTOCOL_GETNODEINFO_SIGNATURE; return true; }
    if (!self->isBoard(source)) return false;
    switch (id) {
    case UAVCAN_PROTOCOL_PARAM_GETSET_ID: *signature = UAVCAN_PROTOCOL_PARAM_GETSET_SIGNATURE; return true;
    case UAVCAN_PROTOCOL_PARAM_EXECUTEOPCODE_ID: *signature = UAVCAN_PROTOCOL_PARAM_EXECUTEOPCODE_SIGNATURE; return true;
    case PUNDERWORKS_POWER_COMMAND_ID: *signature = PUNDERWORKS_POWER_COMMAND_SIGNATURE; return true;
    case PUNDERWORKS_POWER_GETBATTERYPRESET_ID: *signature = PUNDERWORKS_POWER_GETBATTERYPRESET_SIGNATURE; return true;
    case UAVCAN_PROTOCOL_RESTARTNODE_ID: *signature = UAVCAN_PROTOCOL_RESTARTNODE_SIGNATURE; return true;
    default: return false;
    }
  }

  bool isBoard(uint8_t id) {
    Node *n = find(id);
    return n && n->kind == Kind::kDps;
  }

  static void onTransfer(CanardInstance *ins, CanardRxTransfer *t) {
    static_cast<DpsCanLink *>(canardGetUserReference(ins))->handle(t);
  }

  void handle(CanardRxTransfer *t) {
    uint32_t now = fNowMs;
    if (t->transfer_type == CanardTransferTypeRequest) {
      respondNodeInfo(t);  // the only request accepted
      return;
    }
    if (t->transfer_type == CanardTransferTypeBroadcast && t->data_type_id == UAVCAN_PROTOCOL_NODESTATUS_ID) {
      onNodeStatus(t, now);
      return;
    }
    Node *n = find(t->source_node_id);
    if (!n) return;
    seen(*n, now);
    if (t->transfer_type == CanardTransferTypeBroadcast) onMessage(*n, t, now);
    else onResponse(*n, t, now);
  }

  void onNodeStatus(CanardRxTransfer *t, uint32_t now) {
    uavcan_protocol_NodeStatus msg;
    if (uavcan_protocol_NodeStatus_decode(t, &msg)) return;
    Node *n = findOrAdd(t->source_node_id, now);
    if (!n) return;
    bool wasQuiet = n->lastSeenMs != 0 && PowerModel::age(now, n->lastSeenMs) >= kOfflineMs;
    if (msg.uptime_sec < n->uptimeS || wasQuiet) restarted(*n);
    n->uptimeS = msg.uptime_sec;
    seen(*n, now);
    if (n->kind != Kind::kDps || !n->circuit) return;
    Reading r;
    r.circuit = n->circuit;
    r.flags = msg.vendor_specific_status_code;
    fSys.ingest(r, link(*n), now);
  }

  void onMessage(Node &n, CanardRxTransfer *t, uint32_t now) {
    Reading r;
    switch (t->data_type_id) {
    case UAVCAN_EQUIPMENT_POWER_BATTERYINFO_ID: {
      uavcan_equipment_power_BatteryInfo m;
      if (uavcan_equipment_power_BatteryInfo_decode(t, &m)) return;
      char name[kNameLen];
      size_t len = m.model_name.len < kNameLen ? m.model_name.len : kNameLen - 1;
      memcpy(name, m.model_name.data, len);
      name[len] = '\0';
      circuitIs(n, m.battery_id);
      r.circuit = m.battery_id;
      r.vbatMv = milli(m.voltage);
      r.socPct = m.state_of_charge_pct > 100 ? kSocUnknown : m.state_of_charge_pct;
      r.presetName = name;
      fSys.ingest(r, link(n), now);
      return;
    }
    case UAVCAN_EQUIPMENT_POWER_CIRCUITSTATUS_ID: {
      uavcan_equipment_power_CircuitStatus m;
      if (uavcan_equipment_power_CircuitStatus_decode(t, &m) || m.circuit_id > 255) return;
      circuitIs(n, (uint8_t)m.circuit_id);
      r.circuit = (uint8_t)m.circuit_id;
      r.voutMv = milli(m.voltage);
      r.currentMa = milli(m.current);
      fSys.ingest(r, link(n), now);
      return;
    }
    case PUNDERWORKS_POWER_BOARDSTATUS_ID: {
      punderworks_power_BoardStatus m;
      if (punderworks_power_BoardStatus_decode(t, &m)) return;
      circuitIs(n, m.circuit_id);
      r.circuit = m.circuit_id;
      r.flags = m.status_flags;
      r.presetId = m.preset_id;
      r.boardTempC = m.board_temp_c;
      fSys.ingest(r, link(n), now);
      return;
    }
    case PUNDERWORKS_POWER_EVENT_ID: {
      punderworks_power_Event m;
      if (punderworks_power_Event_decode(t, &m)) return;
      circuitIs(n, m.circuit_id);
      if (m.event == kEventBoot) n.needRefresh = true;
      fSys.ingestEvent(m.circuit_id, m.event, m.argument, link(n), now);
      return;
    }
    default:
      return;
    }
  }

  // Takes the pending request this reply answers, or returns false.
  static bool answers(Pending &p, const CanardRxTransfer *t) {
    if (!p.active || p.tid != t->transfer_id) return false;
    p = Pending();
    return true;
  }

  void onResponse(Node &n, CanardRxTransfer *t, uint32_t now) {
    PowerManager &mgr = fSys.manager();
    switch (t->data_type_id) {
    case UAVCAN_PROTOCOL_GETNODEINFO_ID: {
      if (!answers(n.info, t)) return;
      uavcan_protocol_GetNodeInfoResponse m;
      if (uavcan_protocol_GetNodeInfoResponse_decode(t, &m)) return;
      size_t len = strlen(kDpsNodeName);
      bool dps = m.name.len == len && memcmp(m.name.data, kDpsNodeName, len) == 0;
      n.kind = dps ? Kind::kDps : Kind::kOther;
      if (dps) n.needRefresh = true;
      return;
    }
    case PUNDERWORKS_POWER_GETBATTERYPRESET_ID: {
      if (!answers(n.preset, t)) return;
      punderworks_power_GetBatteryPresetResponse m;
      if (punderworks_power_GetBatteryPresetResponse_decode(t, &m) || !n.circuit) { n.presetIndex = -1; return; }
      if (m.index < m.count && m.index == n.presetIndex) {
        Preset p;
        memset(&p, 0, sizeof(p));
        p.id = m.preset_id;
        p.chemistry = (Chemistry)m.chemistry;
        p.cells = m.cells;
        p.fullMv = (uint16_t)milli(m.full_v);
        p.emptyMv = (uint16_t)milli(m.empty_v);
        size_t len = m.name.len < kNameLen ? m.name.len : kNameLen - 1;
        memcpy(p.name, m.name.data, len);
        fSys.ingestPreset(n.circuit, m.count, p);
      }
      if (m.index == n.presetIndex && m.index + 1 < m.count && m.index + 1 < kMaxPresets) {
        n.presetIndex++;
        sendPreset(n, true);
      } else {
        n.presetIndex = -1;
      }
      return;
    }
    case UAVCAN_PROTOCOL_PARAM_GETSET_ID: {
      bool isSet = n.set.active && n.set.tid == t->transfer_id;
      bool isRead = n.param.active && n.param.tid == t->transfer_id;
      if (!isSet && !isRead) return;
      uavcan_protocol_param_GetSetResponse m;
      bool bad = uavcan_protocol_param_GetSetResponse_decode(t, &m);
      Param p;
      bool named = !bad && toParam(m, &p);
      if (named && n.circuit) fSys.ingestParam(n.circuit, p, now);
      if (isSet) {
        n.set = Pending();
        if (!n.circuit) return;
        if (!named) mgr.onSetParamReply(n.circuit, n.setName, false, "unknown parameter", now);
        else if (!sameValue(p, n.setIsReal, n.setValue)) mgr.onSetParamReply(n.circuit, n.setName, false, "value not accepted", now);
        else mgr.onSetParamReply(n.circuit, n.setName, true, nullptr, now);
      } else {
        n.param = Pending();
        if (named && n.paramIndex >= 0 && n.paramIndex + 1 < kMaxParamIndex) {
          n.paramIndex++;
          sendParamRead(n, true);
        } else {
          // An empty reply: past the last one.
          if (!named && n.paramIndex >= 0 && n.circuit) fSys.model().endParams(n.circuit);
          n.paramIndex = -1;
        }
      }
      return;
    }
    case UAVCAN_PROTOCOL_PARAM_EXECUTEOPCODE_ID: {
      bool save = answers(n.save, t);
      bool erase = !save && answers(n.erase, t);
      if ((!save && !erase) || !n.circuit) return;
      uavcan_protocol_param_ExecuteOpcodeResponse m;
      bool ok = !uavcan_protocol_param_ExecuteOpcodeResponse_decode(t, &m) && m.ok;
      if (save) {
        mgr.onSaveReply(n.circuit, ok, ok ? nullptr : "not saved", now);
      } else {
        if (ok) fSys.paramsReset(n.circuit, now);  // its serial port too
        mgr.onResetReply(n.circuit, ok, ok ? nullptr : "not erased", now);
      }
      return;
    }
    case UAVCAN_PROTOCOL_RESTARTNODE_ID: {
      if (!answers(n.restart, t) || !n.circuit) return;
      uavcan_protocol_RestartNodeResponse m;
      bool ok = !uavcan_protocol_RestartNodeResponse_decode(t, &m) && m.ok;
      mgr.onRestartReply(n.circuit, ok, ok ? nullptr : "refused");
      return;
    }
    case PUNDERWORKS_POWER_COMMAND_ID: {
      if (!answers(n.command, t) || !n.circuit) return;
      punderworks_power_CommandResponse m;
      if (punderworks_power_CommandResponse_decode(t, &m)) {
        mgr.onCommandReply(n.circuit, false, false, "bad reply");
        return;
      }
      Reading r;
      r.circuit = n.circuit;
      r.flags = m.status_flags;
      fSys.ingest(r, link(n), now);
      bool ok = m.result == PUNDERWORKS_POWER_COMMAND_RESPONSE_RESULT_OK ||
                m.result == PUNDERWORKS_POWER_COMMAND_RESPONSE_RESULT_PENDING_REGEN;
      mgr.onCommandReply(n.circuit, ok, m.result == PUNDERWORKS_POWER_COMMAND_RESPONSE_RESULT_PENDING_REGEN,
                         ok ? nullptr : "REJECTED");
      return;
    }
    default:
      return;
    }
  }

  // ---- Conversions ------------------------------------------------------------

  static LinkRef link(const Node &n) { return {LinkType::kCan, n.id}; }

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
  CanNodeIdentity fIdentity;
  CanardInstance fCanard;
  // libcanard's pool: received multi-frame transfers and queued frames.
  // A GetSet reply is ~60 frames' worth of 32-byte blocks at most.
  alignas(8) uint8_t fPool[4096];
  CanTx *fTx = nullptr;
  Node fNodes[kMaxNodes];
  uint8_t fStatusTid = 0;
  uint32_t fStartMs = 0;
  uint32_t fLastStatusMs = 0;
  uint32_t fLastCleanupMs = 0;
  uint32_t fNowMs = 0;
  uint32_t fLastMs = 0;
  uint64_t fUsec = 0;
  uint32_t fDropped = 0;
};

}  // namespace dps
