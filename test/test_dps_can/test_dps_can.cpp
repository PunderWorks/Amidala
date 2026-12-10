// Tests for the DroidPowerSense DroneCAN link (dps_can_link.h). A fake DPS
// board, a second libcanard node built from the same generated types, talks
// to the link through an in-memory bus, so the transport and the encoding
// are the real ones.
#include <unity.h>
#include <math.h>
#include <string.h>
#include <vector>

#include "dps_can_link.h"

using namespace dps;

void setUp() {}
void tearDown() {}

// ---- Bus ----------------------------------------------------------------------

struct FakeBus : CanTx {
  std::vector<CanardCANFrame> frames;
  bool full = false;
  bool send(const CanardCANFrame &f) override {
    if (full) return false;
    frames.push_back(f);
    return true;
  }
};

// ---- A fake DPS board ---------------------------------------------------------

struct FakeParam {
  const char *name;
  bool isReal;
  double value, def, min, max;
};

struct FakeBoard {
  CanardInstance ins;
  alignas(8) uint8_t pool[4096];
  uint8_t node;
  uint8_t circuit;
  const char *name = DpsCanLink::kDpsNodeName;
  uint8_t presetCount = 2;
  bool answer = true;        // false: ignores requests
  uint8_t dropPresets = 0;   // GetBatteryPreset requests to ignore
  uint8_t commandResult = PUNDERWORKS_POWER_COMMAND_RESPONSE_RESULT_OK;
  bool saveOk = true;
  uint16_t flags = 0;
  uint32_t uptime = 5;
  uint8_t tid[8] = {0};
  int presetRequests = 0, paramReads = 0, saves = 0, erases = 0, commands = 0, infoRequests = 0, restarts = 0;
  bool restartOk = true;
  uint8_t lastCommand = 0;
  static constexpr int kParams = 4;
  FakeParam params[kParams] = {
    {"BATT_PRESET", false, 0, 0, 0, 5},
    {"BATT_CAPACITY_MAH", false, 0, 0, 0, 100000},
    {"OC_LIMIT_A", true, 40, 40, 5, 60},
    {"SERIAL_BAUD", false, 115200, 115200, 9600, 1000000},
  };

  FakeBoard(uint8_t nodeId, uint8_t circuitId) : node(nodeId), circuit(circuitId) {
    canardInit(&ins, pool, sizeof(pool), onRx, accept, this);
    canardSetLocalNodeID(&ins, node);
  }

  static bool accept(const CanardInstance *, uint64_t *sig, uint16_t id, CanardTransferType type, uint8_t) {
    if (type != CanardTransferTypeRequest) return false;
    switch (id) {
    case UAVCAN_PROTOCOL_GETNODEINFO_ID: *sig = UAVCAN_PROTOCOL_GETNODEINFO_SIGNATURE; return true;
    case UAVCAN_PROTOCOL_PARAM_GETSET_ID: *sig = UAVCAN_PROTOCOL_PARAM_GETSET_SIGNATURE; return true;
    case UAVCAN_PROTOCOL_PARAM_EXECUTEOPCODE_ID: *sig = UAVCAN_PROTOCOL_PARAM_EXECUTEOPCODE_SIGNATURE; return true;
    case PUNDERWORKS_POWER_COMMAND_ID: *sig = PUNDERWORKS_POWER_COMMAND_SIGNATURE; return true;
    case PUNDERWORKS_POWER_GETBATTERYPRESET_ID: *sig = PUNDERWORKS_POWER_GETBATTERYPRESET_SIGNATURE; return true;
    case UAVCAN_PROTOCOL_RESTARTNODE_ID: *sig = UAVCAN_PROTOCOL_RESTARTNODE_SIGNATURE; return true;
    default: return false;
    }
  }

  static void onRx(CanardInstance *ins, CanardRxTransfer *t) {
    static_cast<FakeBoard *>(canardGetUserReference(ins))->request(t);
  }

  void respond(CanardRxTransfer *t, uint64_t sig, const uint8_t *buf, uint32_t len) {
    uint8_t id = t->transfer_id;
    canardRequestOrRespond(&ins, t->source_node_id, sig, (uint8_t)t->data_type_id, &id, t->priority,
                           CanardResponse, buf, (uint16_t)len);
  }

  int findParam(const char *n, size_t len) {
    for (int i = 0; i < kParams; i++) {
      if (strlen(params[i].name) == len && memcmp(params[i].name, n, len) == 0) return i;
    }
    return -1;
  }

  void request(CanardRxTransfer *t) {
    if (!answer) return;
    switch (t->data_type_id) {
    case UAVCAN_PROTOCOL_GETNODEINFO_ID: {
      infoRequests++;
      uavcan_protocol_GetNodeInfoResponse r;
      memset(&r, 0, sizeof(r));
      r.status.uptime_sec = uptime;
      r.hardware_version.major = 1;
      r.hardware_version.minor = 1;
      r.name.len = (uint8_t)strlen(name);
      memcpy(r.name.data, name, r.name.len);
      uint8_t buf[UAVCAN_PROTOCOL_GETNODEINFO_RESPONSE_MAX_SIZE];
      respond(t, UAVCAN_PROTOCOL_GETNODEINFO_SIGNATURE, buf, uavcan_protocol_GetNodeInfoResponse_encode(&r, buf));
      return;
    }
    case PUNDERWORKS_POWER_GETBATTERYPRESET_ID: {
      presetRequests++;
      if (dropPresets) { dropPresets--; return; }
      punderworks_power_GetBatteryPresetRequest q;
      punderworks_power_GetBatteryPresetRequest_decode(t, &q);
      punderworks_power_GetBatteryPresetResponse r;
      memset(&r, 0, sizeof(r));
      r.index = q.index;
      r.count = presetCount;
      if (q.index < presetCount) {
        r.preset_id = (uint8_t)(q.index + 1);
        r.chemistry = PUNDERWORKS_POWER_GETBATTERYPRESET_RESPONSE_CHEM_LIION;
        r.cells = 6;
        r.full_v = 25.2f;
        r.empty_v = 19.8f;
        const char *n = q.index == 0 ? "6S Li-ion" : "6S LiPo";
        r.name.len = (uint8_t)strlen(n);
        memcpy(r.name.data, n, r.name.len);
      }
      uint8_t buf[PUNDERWORKS_POWER_GETBATTERYPRESET_RESPONSE_MAX_SIZE];
      respond(t, PUNDERWORKS_POWER_GETBATTERYPRESET_SIGNATURE, buf,
              punderworks_power_GetBatteryPresetResponse_encode(&r, buf));
      return;
    }
    case UAVCAN_PROTOCOL_PARAM_GETSET_ID: {
      uavcan_protocol_param_GetSetRequest q;
      uavcan_protocol_param_GetSetRequest_decode(t, &q);
      int i = q.name.len ? findParam((const char *)q.name.data, q.name.len) : (q.index < kParams ? q.index : -1);
      if (!q.name.len) paramReads++;
      uavcan_protocol_param_GetSetResponse r;
      memset(&r, 0, sizeof(r));
      if (i >= 0) {
        FakeParam &p = params[i];
        // Like the board: a value of the wrong type or out of range is ignored.
        if (q.value.union_tag == UAVCAN_PROTOCOL_PARAM_VALUE_INTEGER_VALUE && !p.isReal &&
            q.value.integer_value >= p.min && q.value.integer_value <= p.max)
          p.value = (double)q.value.integer_value;
        if (q.value.union_tag == UAVCAN_PROTOCOL_PARAM_VALUE_REAL_VALUE && p.isReal &&
            q.value.real_value >= p.min && q.value.real_value <= p.max)
          p.value = q.value.real_value;
        if (p.isReal) {
          r.value.union_tag = UAVCAN_PROTOCOL_PARAM_VALUE_REAL_VALUE;
          r.value.real_value = (float)p.value;
          r.default_value.union_tag = UAVCAN_PROTOCOL_PARAM_VALUE_REAL_VALUE;
          r.default_value.real_value = (float)p.def;
          r.min_value.union_tag = UAVCAN_PROTOCOL_PARAM_NUMERICVALUE_REAL_VALUE;
          r.min_value.real_value = (float)p.min;
          r.max_value.union_tag = UAVCAN_PROTOCOL_PARAM_NUMERICVALUE_REAL_VALUE;
          r.max_value.real_value = (float)p.max;
        } else {
          r.value.union_tag = UAVCAN_PROTOCOL_PARAM_VALUE_INTEGER_VALUE;
          r.value.integer_value = (int64_t)p.value;
          r.default_value.union_tag = UAVCAN_PROTOCOL_PARAM_VALUE_INTEGER_VALUE;
          r.default_value.integer_value = (int64_t)p.def;
          r.min_value.union_tag = UAVCAN_PROTOCOL_PARAM_NUMERICVALUE_INTEGER_VALUE;
          r.min_value.integer_value = (int64_t)p.min;
          r.max_value.union_tag = UAVCAN_PROTOCOL_PARAM_NUMERICVALUE_INTEGER_VALUE;
          r.max_value.integer_value = (int64_t)p.max;
        }
        r.name.len = (uint8_t)strlen(p.name);
        memcpy(r.name.data, p.name, r.name.len);
      }
      uint8_t buf[UAVCAN_PROTOCOL_PARAM_GETSET_RESPONSE_MAX_SIZE];
      respond(t, UAVCAN_PROTOCOL_PARAM_GETSET_SIGNATURE, buf, uavcan_protocol_param_GetSetResponse_encode(&r, buf));
      return;
    }
    case UAVCAN_PROTOCOL_RESTARTNODE_ID: {
      restarts++;
      uavcan_protocol_RestartNodeRequest q;
      uavcan_protocol_RestartNodeRequest_decode(t, &q);
      uavcan_protocol_RestartNodeResponse r;
      r.ok = restartOk && q.magic_number == UAVCAN_PROTOCOL_RESTARTNODE_REQUEST_MAGIC_NUMBER;
      uint8_t buf[UAVCAN_PROTOCOL_RESTARTNODE_RESPONSE_MAX_SIZE];
      respond(t, UAVCAN_PROTOCOL_RESTARTNODE_SIGNATURE, buf, uavcan_protocol_RestartNodeResponse_encode(&r, buf));
      return;
    }
    case UAVCAN_PROTOCOL_PARAM_EXECUTEOPCODE_ID: {
      uavcan_protocol_param_ExecuteOpcodeRequest q;
      uavcan_protocol_param_ExecuteOpcodeRequest_decode(t, &q);
      if (q.opcode == UAVCAN_PROTOCOL_PARAM_EXECUTEOPCODE_REQUEST_OPCODE_ERASE) {
        erases++;
        for (FakeParam &p : params) p.value = p.def;
      } else {
        saves++;
      }
      uavcan_protocol_param_ExecuteOpcodeResponse r;
      memset(&r, 0, sizeof(r));
      r.ok = saveOk;
      uint8_t buf[UAVCAN_PROTOCOL_PARAM_EXECUTEOPCODE_RESPONSE_MAX_SIZE];
      respond(t, UAVCAN_PROTOCOL_PARAM_EXECUTEOPCODE_SIGNATURE, buf,
              uavcan_protocol_param_ExecuteOpcodeResponse_encode(&r, buf));
      return;
    }
    case PUNDERWORKS_POWER_COMMAND_ID: {
      commands++;
      punderworks_power_CommandRequest q;
      punderworks_power_CommandRequest_decode(t, &q);
      lastCommand = q.command;
      punderworks_power_CommandResponse r;
      r.result = commandResult;
      r.status_flags = (uint16_t)(q.command == PUNDERWORKS_POWER_COMMAND_REQUEST_CUTOFF ? kFlagCutoff : kFlagLoadOn);
      uint8_t buf[PUNDERWORKS_POWER_COMMAND_RESPONSE_MAX_SIZE];
      respond(t, PUNDERWORKS_POWER_COMMAND_SIGNATURE, buf, punderworks_power_CommandResponse_encode(&r, buf));
      return;
    }
    default:
      return;
    }
  }

  void broadcast(uint64_t sig, uint16_t id, const uint8_t *buf, uint32_t len) {
    canardBroadcast(&ins, sig, id, &tid[id % 8], CANARD_TRANSFER_PRIORITY_MEDIUM, buf, (uint16_t)len);
  }

  void nodeStatus() {
    uavcan_protocol_NodeStatus m;
    memset(&m, 0, sizeof(m));
    m.uptime_sec = uptime;
    m.vendor_specific_status_code = flags;
    uint8_t buf[UAVCAN_PROTOCOL_NODESTATUS_MAX_SIZE];
    broadcast(UAVCAN_PROTOCOL_NODESTATUS_SIGNATURE, UAVCAN_PROTOCOL_NODESTATUS_ID, buf,
              uavcan_protocol_NodeStatus_encode(&m, buf));
  }

  void batteryInfo(float volts, uint8_t soc, const char *model) {
    uavcan_equipment_power_BatteryInfo m;
    memset(&m, 0, sizeof(m));
    m.temperature = NAN;
    m.voltage = volts;
    m.current = 1.5f;
    m.state_of_charge_pct = soc;
    m.state_of_health_pct = 127;
    m.battery_id = circuit;
    m.model_name.len = (uint8_t)strlen(model);
    memcpy(m.model_name.data, model, m.model_name.len);
    uint8_t buf[UAVCAN_EQUIPMENT_POWER_BATTERYINFO_MAX_SIZE];
    broadcast(UAVCAN_EQUIPMENT_POWER_BATTERYINFO_SIGNATURE, UAVCAN_EQUIPMENT_POWER_BATTERYINFO_ID, buf,
              uavcan_equipment_power_BatteryInfo_encode(&m, buf));
  }

  void circuitStatus(float vout, float amps) {
    uavcan_equipment_power_CircuitStatus m;
    memset(&m, 0, sizeof(m));
    m.circuit_id = circuit;
    m.voltage = vout;
    m.current = amps;
    uint8_t buf[UAVCAN_EQUIPMENT_POWER_CIRCUITSTATUS_MAX_SIZE];
    broadcast(UAVCAN_EQUIPMENT_POWER_CIRCUITSTATUS_SIGNATURE, UAVCAN_EQUIPMENT_POWER_CIRCUITSTATUS_ID, buf,
              uavcan_equipment_power_CircuitStatus_encode(&m, buf));
  }

  void boardStatus(uint8_t preset, int8_t temp) {
    punderworks_power_BoardStatus m;
    memset(&m, 0, sizeof(m));
    m.circuit_id = circuit;
    m.status_flags = flags;
    m.preset_id = preset;
    m.board_temp_c = temp;
    m.vbat_adc = 24.0f;
    uint8_t buf[PUNDERWORKS_POWER_BOARDSTATUS_MAX_SIZE];
    broadcast(PUNDERWORKS_POWER_BOARDSTATUS_SIGNATURE, PUNDERWORKS_POWER_BOARDSTATUS_ID, buf,
              punderworks_power_BoardStatus_encode(&m, buf));
  }

  void event(uint8_t code, uint16_t arg) {
    punderworks_power_Event m;
    m.circuit_id = circuit;
    m.event = code;
    m.argument = arg;
    uint8_t buf[PUNDERWORKS_POWER_EVENT_MAX_SIZE];
    broadcast(PUNDERWORKS_POWER_EVENT_SIGNATURE, PUNDERWORKS_POWER_EVENT_ID, buf, punderworks_power_Event_encode(&m, buf));
  }
};

// ---- Harness ------------------------------------------------------------------

struct Rig {
  PowerSystem sys;
  DpsCanLink link{sys};
  FakeBus bus;
  std::vector<FakeBoard *> boards;
  uint32_t now = 1000;
  std::vector<CanardCANFrame> seenFromLink;  // everything the link sent

  Rig() {
    sys.manager().addLink(&link);
    link.start(10, &bus, now);
  }

  // Moves frames both ways until the bus is quiet.
  void pump() {
    for (int round = 0; round < 200; round++) {
      bool moved = false;
      std::vector<CanardCANFrame> out;
      out.swap(bus.frames);
      for (const CanardCANFrame &f : out) {
        seenFromLink.push_back(f);
        for (FakeBoard *b : boards) canardHandleRxFrame(&b->ins, &f, (uint64_t)now * 1000);
        moved = true;
      }
      for (FakeBoard *b : boards) {
        for (const CanardCANFrame *f; (f = canardPeekTxQueue(&b->ins)) != nullptr;) {
          CanardCANFrame copy = *f;
          canardPopTxQueue(&b->ins);
          link.onFrame(copy, now);
          moved = true;
        }
      }
      if (!moved) return;
    }
  }

  void step(uint32_t ms) {
    now += ms;
    link.tick(now);
    pump();
  }

  // The board announces itself and the link reads it in.
  void discover(FakeBoard &b) {
    boards.push_back(&b);
    b.nodeStatus();
    pump();
    step(1);  // GetNodeInfo
    b.boardStatus(0, 30);
    pump();
    step(1);  // catalog and parameters
  }

  int sentOf(uint16_t serviceId, bool request) const {
    int n = 0;
    for (const CanardCANFrame &f : seenFromLink) {
      bool svc = (f.id >> 7) & 1;
      if (!svc) continue;
      bool req = (f.id >> 15) & 1;
      uint8_t type = (uint8_t)((f.id >> 16) & 0xFF);
      uint8_t tail = f.data[f.data_len - 1];
      bool start = tail & 0x80;
      if (type == serviceId && req == request && start) n++;
    }
    return n;
  }
};

// ---- Tests --------------------------------------------------------------------

void test_vendor_signatures_match_the_spec() {
  // docs/firmware-design.md, "Vendor types": a different definition would
  // drop every multi-frame transfer.
  TEST_ASSERT_TRUE(PUNDERWORKS_POWER_EVENT_SIGNATURE == 0x50A52C45A5503BD1ULL);
  TEST_ASSERT_TRUE(PUNDERWORKS_POWER_BOARDSTATUS_SIGNATURE == 0x1B0A60DB071677B7ULL);
  TEST_ASSERT_TRUE(PUNDERWORKS_POWER_COMMAND_SIGNATURE == 0x53372AA63BFFA665ULL);
  TEST_ASSERT_TRUE(PUNDERWORKS_POWER_GETBATTERYPRESET_SIGNATURE == 0xEED447E0DF4DCAB3ULL);
  TEST_ASSERT_EQUAL(20600, PUNDERWORKS_POWER_EVENT_ID);
  TEST_ASSERT_EQUAL(20601, PUNDERWORKS_POWER_BOARDSTATUS_ID);
  TEST_ASSERT_EQUAL(220, PUNDERWORKS_POWER_COMMAND_ID);
  TEST_ASSERT_EQUAL(221, PUNDERWORKS_POWER_GETBATTERYPRESET_ID);
}

void test_board_status_layout_matches_the_dsdl() {
  // circuit 2, flags 0x1081, preset 3, -5 C, vbat 24.0 (float16 0x4E00),
  // packed little-endian in field order.
  punderworks_power_BoardStatus m;
  m.circuit_id = 2;
  m.status_flags = 0x1081;
  m.preset_id = 3;
  m.board_temp_c = -5;
  m.vbat_adc = 24.0f;
  uint8_t buf[PUNDERWORKS_POWER_BOARDSTATUS_MAX_SIZE];
  TEST_ASSERT_EQUAL(7, punderworks_power_BoardStatus_encode(&m, buf));
  const uint8_t want[] = {0x02, 0x81, 0x10, 0x03, 0xFB, 0x00, 0x4E};
  TEST_ASSERT_EQUAL_HEX8_ARRAY(want, buf, 7);
}

void test_publishes_node_status_every_second() {
  Rig rig;
  rig.step(0);
  TEST_ASSERT_EQUAL(1, (int)rig.seenFromLink.size());
  const CanardCANFrame &f = rig.seenFromLink[0];
  TEST_ASSERT_EQUAL(10, f.id & 0x7F);                                       // source node
  TEST_ASSERT_EQUAL(UAVCAN_PROTOCOL_NODESTATUS_ID, (f.id >> 8) & 0xFFFF);  // message type
  rig.step(500);
  TEST_ASSERT_EQUAL(1, (int)rig.seenFromLink.size());
  rig.step(500);
  TEST_ASSERT_EQUAL(2, (int)rig.seenFromLink.size());
  TEST_ASSERT_EQUAL(10, rig.link.nodeId());
}

void test_discovers_a_board_and_reads_its_catalog_and_parameters() {
  Rig rig;
  FakeBoard b(61, 1);
  rig.discover(b);
  TEST_ASSERT_EQUAL(1, b.infoRequests);
  TEST_ASSERT_EQUAL(1, rig.link.boardCount(rig.now));
  TEST_ASSERT_TRUE(rig.sys.model().catalogComplete(1));
  const CircuitState *c = rig.sys.model().circuit(1);
  TEST_ASSERT_EQUAL(2, c->presetCount);
  TEST_ASSERT_EQUAL_STRING("6S Li-ion", c->presets[0].name);
  TEST_ASSERT_INT_WITHIN(16, 25200, c->presets[0].fullMv);  // float16 on the wire
  TEST_ASSERT_INT_WITHIN(16, 19800, c->presets[0].emptyMv);
  TEST_ASSERT_EQUAL((int)Chemistry::kLiIon, (int)c->presets[0].chemistry);
  TEST_ASSERT_EQUAL(4, c->paramCount);
  TEST_ASSERT_TRUE(c->paramsComplete);
  const Param *oc = rig.sys.model().param(1, "OC_LIMIT_A");
  TEST_ASSERT_NOT_NULL(oc);
  TEST_ASSERT_TRUE(oc->isReal);
  TEST_ASSERT_TRUE(fabs((oc->value) - (40)) < 1e-3);
  TEST_ASSERT_TRUE(fabs((oc->min) - (5)) < 1e-3);
  TEST_ASSERT_TRUE(fabs((oc->max) - (60)) < 1e-3);
  // An index past the end ends the read: 4 parameters, then one empty reply.
  TEST_ASSERT_EQUAL(5, b.paramReads);
  TEST_ASSERT_EQUAL(61, c->canNode);
  TEST_ASSERT_TRUE(rig.sys.model().onlineVia(1, LinkType::kCan, rig.now));
}

void test_maps_each_message_into_the_model() {
  Rig rig;
  FakeBoard b(61, 2);
  rig.discover(b);
  b.flags = kFlagLoadOn | kFlagLowBattWarning;
  b.boardStatus(2, -7);
  rig.pump();  // a new preset clears the old name until BatteryInfo brings it
  b.batteryInfo(24.1f, 80, "6S LiPo");
  b.circuitStatus(23.9f, -2.5f);
  rig.pump();
  const CircuitState *c = rig.sys.model().circuit(2);
  // BatteryInfo and CircuitStatus carry float16: ~16 mV steps at 24 V.
  TEST_ASSERT_INT_WITHIN(16, 24100, c->vbatMv);
  TEST_ASSERT_EQUAL(80, c->socPct);
  TEST_ASSERT_EQUAL_STRING("6S LiPo", c->presetName);
  TEST_ASSERT_INT_WITHIN(16, 23900, c->voutMv);
  TEST_ASSERT_INT_WITHIN(2, -2500, c->currentMa);
  TEST_ASSERT_EQUAL(kFlagLoadOn | kFlagLowBattWarning, c->flags);
  TEST_ASSERT_EQUAL(2, c->presetId);
  TEST_ASSERT_EQUAL(-7, c->boardTempC);

  b.flags = kFlagCutoff;
  b.nodeStatus();
  rig.pump();
  TEST_ASSERT_EQUAL(kFlagCutoff, c->flags);

  b.event(kEventLowBattWarning, 18);
  rig.pump();
  const EventEntry *e = rig.sys.model().recentEvent(2, 0);
  TEST_ASSERT_NOT_NULL(e);
  TEST_ASSERT_EQUAL(kEventLowBattWarning, e->code);
  TEST_ASSERT_EQUAL(18, e->arg);
}

void test_unconfigured_battery_info_reads_as_unknown() {
  Rig rig;
  FakeBoard b(61, 1);
  rig.discover(b);
  b.batteryInfo(NAN, 127, "");
  rig.pump();
  const CircuitState *c = rig.sys.model().circuit(1);
  TEST_ASSERT_EQUAL(kAbsent, c->vbatMv);
  TEST_ASSERT_EQUAL(kSocUnknown, c->socPct);
  TEST_ASSERT_EQUAL_STRING("", c->presetName);
}

void test_a_critical_event_reaches_the_safety_policy() {
  Rig rig;
  FakeBoard b(61, 2);
  rig.discover(b);
  b.event(kEventLowBattCritical, 30);
  rig.pump();
  PolicyActions a = rig.sys.tick(rig.now, 0, kPowersDrive, DomeParkStatus{false, false});
  TEST_ASSERT_TRUE(a.stopDrive);
}

void test_ignores_nodes_that_are_not_dps_boards() {
  Rig rig;
  FakeBoard other(30, 1);
  other.name = "org.example.esc";
  rig.discover(other);
  other.batteryInfo(24.1f, 80, "x");
  rig.pump();
  TEST_ASSERT_EQUAL(0, rig.link.boardCount(rig.now));
  TEST_ASSERT_FALSE(rig.sys.model().circuit(1)->everSeen);
  TEST_ASSERT_EQUAL(0, other.presetRequests);
}

void test_gives_up_on_a_node_that_never_answers_node_info() {
  Rig rig;
  FakeBoard mute(40, 1);
  mute.answer = false;
  rig.boards.push_back(&mute);
  mute.nodeStatus();
  rig.pump();
  rig.step(1);
  for (int i = 0; i < 5; i++) rig.step(DpsCanLink::kRetryMs);
  TEST_ASSERT_EQUAL(DpsCanLink::kTries, rig.sentOf(UAVCAN_PROTOCOL_GETNODEINFO_ID, true));
}

void test_retries_a_lost_catalog_request() {
  Rig rig;
  FakeBoard b(61, 1);
  b.dropPresets = 1;
  rig.discover(b);
  TEST_ASSERT_FALSE(rig.sys.model().catalogComplete(1));
  rig.step(DpsCanLink::kRetryMs);
  TEST_ASSERT_TRUE(rig.sys.model().catalogComplete(1));
  TEST_ASSERT_EQUAL(3, b.presetRequests);  // the lost one, its retry, the second entry
}

void test_stops_retrying_the_catalog_after_its_tries() {
  Rig rig;
  FakeBoard b(61, 1);
  b.dropPresets = 100;
  rig.discover(b);
  for (int i = 0; i < 6; i++) {
    rig.step(DpsCanLink::kRetryMs);
    b.nodeStatus();  // keep it online
    rig.pump();
  }
  TEST_ASSERT_EQUAL(DpsCanLink::kTries, b.presetRequests);
}

void test_rereads_a_board_that_restarts() {
  Rig rig;
  FakeBoard b(61, 1);
  rig.discover(b);
  TEST_ASSERT_EQUAL(2, b.presetRequests);
  b.uptime = 1;  // went backwards
  b.nodeStatus();
  rig.pump();
  rig.step(1);
  TEST_ASSERT_EQUAL(4, b.presetRequests);
  b.event(kEventBoot, 0);
  rig.pump();
  rig.step(1);
  TEST_ASSERT_EQUAL(6, b.presetRequests);
}

void test_rereads_a_board_that_comes_back() {
  Rig rig;
  FakeBoard b(61, 1);
  rig.discover(b);
  rig.now += kOfflineMs + 1;
  TEST_ASSERT_EQUAL(0, rig.link.boardCount(rig.now));
  b.uptime += 10;
  b.nodeStatus();
  rig.pump();
  rig.step(1);
  TEST_ASSERT_EQUAL(4, b.presetRequests);
}

void test_sets_and_saves_a_parameter() {
  Rig rig;
  FakeBoard b(61, 1);
  rig.discover(b);
  // A real parameter goes as a real (the board ignores the wrong type).
  TEST_ASSERT_TRUE(rig.sys.manager().startSetParam(1, "OC_LIMIT_A", 25.5, rig.now));
  rig.pump();
  TEST_ASSERT_TRUE(fabs((b.params[2].value) - (25.5)) < 1e-3);
  TEST_ASSERT_EQUAL(1, b.saves);
  TEST_ASSERT_EQUAL((int)OpState::kDone, (int)rig.sys.manager().op(1).state);
  TEST_ASSERT_TRUE(fabs((rig.sys.model().param(1, "OC_LIMIT_A")->value) - (25.5)) < 1e-3);
}

void test_unknown_parameter_fails() {
  Rig rig;
  FakeBoard b(61, 1);
  rig.discover(b);
  TEST_ASSERT_TRUE(rig.sys.manager().startSetParam(1, "NOPE", 3, rig.now));
  rig.pump();
  TEST_ASSERT_EQUAL((int)OpState::kFailed, (int)rig.sys.manager().op(1).state);
  TEST_ASSERT_EQUAL_STRING("NOPE: unknown parameter", rig.sys.manager().op(1).detail);
}

void test_refused_value_fails() {
  Rig rig;
  FakeBoard b(61, 1);
  rig.discover(b);
  TEST_ASSERT_TRUE(rig.sys.manager().startSetParam(1, "OC_LIMIT_A", 99, rig.now));
  rig.pump();
  TEST_ASSERT_EQUAL((int)OpState::kFailed, (int)rig.sys.manager().op(1).state);
  TEST_ASSERT_EQUAL_STRING("OC_LIMIT_A: value not accepted", rig.sys.manager().op(1).detail);
  TEST_ASSERT_EQUAL(0, b.saves);
}

void test_integer_parameter_goes_as_an_integer() {
  Rig rig;
  FakeBoard b(61, 1);
  rig.discover(b);
  // Not yet known to the model: a whole number goes as an integer.
  rig.sys.model().circuit(1)->paramCount = 0;
  TEST_ASSERT_TRUE(rig.link.setParam(61, "BATT_CAPACITY_MAH", 5000));
  rig.pump();
  TEST_ASSERT_TRUE(fabs((b.params[1].value) - (5000)) < 1e-3);
}

void test_save_battery_choice_is_confirmed_by_board_status() {
  Rig rig;
  FakeBoard b(61, 1);
  rig.discover(b);
  TEST_ASSERT_TRUE(rig.sys.manager().startSave(1, 2, 4000, rig.now));
  rig.pump();
  TEST_ASSERT_TRUE(fabs((b.params[0].value) - (2)) < 1e-3);
  TEST_ASSERT_TRUE(fabs((b.params[1].value) - (4000)) < 1e-3);
  TEST_ASSERT_EQUAL(1, b.saves);
  TEST_ASSERT_EQUAL((int)OpState::kRunning, (int)rig.sys.manager().op(1).state);  // waiting to confirm
  b.boardStatus(2, 30);
  rig.pump();
  rig.step(1);
  rig.sys.manager().tick(rig.now);
  TEST_ASSERT_EQUAL((int)OpState::kDone, (int)rig.sys.manager().op(1).state);
}

void test_failed_save_fails_the_operation() {
  Rig rig;
  FakeBoard b(61, 1);
  b.saveOk = false;
  rig.discover(b);
  TEST_ASSERT_TRUE(rig.sys.manager().startSetParam(1, "OC_LIMIT_A", 30, rig.now));
  rig.pump();
  TEST_ASSERT_EQUAL((int)OpState::kFailed, (int)rig.sys.manager().op(1).state);
  TEST_ASSERT_EQUAL_STRING("save: not saved", rig.sys.manager().op(1).detail);
}

void test_commands_and_their_results() {
  Rig rig;
  FakeBoard b(61, 1);
  rig.discover(b);
  TEST_ASSERT_TRUE(rig.sys.manager().startCommand(1, BoardCommand::kCutoff, rig.now));
  rig.pump();
  TEST_ASSERT_EQUAL(PUNDERWORKS_POWER_COMMAND_REQUEST_CUTOFF, b.lastCommand);
  TEST_ASSERT_EQUAL((int)OpState::kDone, (int)rig.sys.manager().op(1).state);
  TEST_ASSERT_EQUAL_STRING("ok", rig.sys.manager().op(1).detail);
  TEST_ASSERT_EQUAL(kFlagCutoff, rig.sys.model().circuit(1)->flags);  // from the reply

  b.commandResult = PUNDERWORKS_POWER_COMMAND_RESPONSE_RESULT_PENDING_REGEN;
  TEST_ASSERT_TRUE(rig.sys.manager().startCommand(1, BoardCommand::kCutoff, rig.now));
  rig.pump();
  TEST_ASSERT_EQUAL_STRING("waiting for regen to end", rig.sys.manager().op(1).detail);

  b.commandResult = PUNDERWORKS_POWER_COMMAND_RESPONSE_RESULT_REJECTED;
  TEST_ASSERT_TRUE(rig.sys.manager().startCommand(1, BoardCommand::kRestore, rig.now));
  rig.pump();
  TEST_ASSERT_EQUAL(PUNDERWORKS_POWER_COMMAND_REQUEST_RESTORE, b.lastCommand);
  TEST_ASSERT_EQUAL((int)OpState::kFailed, (int)rig.sys.manager().op(1).state);
  TEST_ASSERT_EQUAL_STRING("restore: REJECTED", rig.sys.manager().op(1).detail);
}

void test_commands_prefer_can_over_serial() {
  Rig rig;
  FakeBoard b(61, 1);
  rig.discover(b);
  Reading r;
  r.circuit = 1;
  rig.sys.ingest(r, {LinkType::kSerial, 1}, rig.now);
  LinkRef l = rig.sys.model().preferredLink(1, rig.now);
  TEST_ASSERT_EQUAL((int)LinkType::kCan, (int)l.type);
  TEST_ASSERT_EQUAL(61, l.id);
}

// The board's reply to a command, sent by hand with a chosen transfer ID.
static void replyToCommand(Rig &rig, FakeBoard &b, uint8_t tid, uint8_t result) {
  punderworks_power_CommandResponse res;
  res.result = result;
  res.status_flags = 0;
  uint8_t buf[PUNDERWORKS_POWER_COMMAND_RESPONSE_MAX_SIZE];
  uint32_t len = punderworks_power_CommandResponse_encode(&res, buf);
  canardRequestOrRespond(&b.ins, 10, PUNDERWORKS_POWER_COMMAND_SIGNATURE, PUNDERWORKS_POWER_COMMAND_ID, &tid,
                         CANARD_TRANSFER_PRIORITY_MEDIUM, CanardResponse, buf, (uint16_t)len);
  rig.pump();
}

void test_a_reply_to_another_request_is_ignored() {
  Rig rig;
  FakeBoard b(61, 1);
  rig.discover(b);
  b.answer = false;
  TEST_ASSERT_TRUE(rig.sys.manager().startCommand(1, BoardCommand::kCutoff, rig.now));  // transfer ID 0
  rig.pump();
  replyToCommand(rig, b, 5, PUNDERWORKS_POWER_COMMAND_RESPONSE_RESULT_REJECTED);
  TEST_ASSERT_EQUAL((int)OpState::kRunning, (int)rig.sys.manager().op(1).state);
  replyToCommand(rig, b, 0, PUNDERWORKS_POWER_COMMAND_RESPONSE_RESULT_OK);
  TEST_ASSERT_EQUAL((int)OpState::kDone, (int)rig.sys.manager().op(1).state);
  // Answered: the same reply again changes nothing.
  replyToCommand(rig, b, 0, PUNDERWORKS_POWER_COMMAND_RESPONSE_RESULT_REJECTED);
  TEST_ASSERT_EQUAL((int)OpState::kDone, (int)rig.sys.manager().op(1).state);
}

void test_an_unanswered_operation_times_out() {
  Rig rig;
  FakeBoard b(61, 1);
  rig.discover(b);
  b.answer = false;
  TEST_ASSERT_TRUE(rig.sys.manager().startCommand(1, BoardCommand::kCutoff, rig.now));
  rig.pump();
  for (int i = 0; i < 4; i++) {
    rig.step(1000);
    b.nodeStatus();
    rig.pump();
    rig.sys.manager().tick(rig.now);
  }
  TEST_ASSERT_EQUAL((int)OpState::kFailed, (int)rig.sys.manager().op(1).state);
  TEST_ASSERT_EQUAL_STRING("command: no reply", rig.sys.manager().op(1).detail);
  // A reply that comes after the link stopped waiting is ignored.
  replyToCommand(rig, b, 0, PUNDERWORKS_POWER_COMMAND_RESPONSE_RESULT_OK);
  TEST_ASSERT_EQUAL((int)OpState::kFailed, (int)rig.sys.manager().op(1).state);
}

void test_frames_wait_while_the_bus_is_full() {
  Rig rig;
  rig.bus.full = true;
  rig.step(0);
  TEST_ASSERT_EQUAL(0, (int)rig.seenFromLink.size());
  rig.bus.full = false;
  rig.step(1);
  TEST_ASSERT_EQUAL(1, (int)rig.seenFromLink.size());  // the held NodeStatus
}

void test_answers_get_node_info() {
  Rig rig;
  CanNodeIdentity id;
  id.swMajor = 1;
  id.swMinor = 4;
  id.hwMajor = 2;
  rig.link.setIdentity(id);
  // A client node asking Amidala who it is.
  struct Client {
    CanardInstance ins;
    alignas(8) uint8_t pool[2048];
    uavcan_protocol_GetNodeInfoResponse got;
    bool have = false;
  } client;
  memset(&client.got, 0, sizeof(client.got));
  canardInit(&client.ins, client.pool, sizeof(client.pool),
             [](CanardInstance *ins, CanardRxTransfer *t) {
               Client *c = static_cast<Client *>(canardGetUserReference(ins));
               c->have = !uavcan_protocol_GetNodeInfoResponse_decode(t, &c->got);
             },
             [](const CanardInstance *, uint64_t *sig, uint16_t id, CanardTransferType type, uint8_t) {
               if (type != CanardTransferTypeResponse || id != UAVCAN_PROTOCOL_GETNODEINFO_ID) return false;
               *sig = UAVCAN_PROTOCOL_GETNODEINFO_SIGNATURE;
               return true;
             },
             &client);
  canardSetLocalNodeID(&client.ins, 100);
  uint8_t tid = 0;
  // An empty request, but not a null payload: libcanard memcpy()s it, and
  // GCC's UBSan rejects a null source even for 0 bytes.
  uint8_t empty[1] = {0};
  canardRequestOrRespond(&client.ins, 10, UAVCAN_PROTOCOL_GETNODEINFO_SIGNATURE, UAVCAN_PROTOCOL_GETNODEINFO_ID,
                         &tid, CANARD_TRANSFER_PRIORITY_LOW, CanardRequest, empty, 0);
  for (const CanardCANFrame *f; (f = canardPeekTxQueue(&client.ins)) != nullptr;) {
    CanardCANFrame copy = *f;
    canardPopTxQueue(&client.ins);
    rig.link.onFrame(copy, rig.now);
  }
  for (const CanardCANFrame &f : rig.bus.frames) canardHandleRxFrame(&client.ins, &f, 1000);
  TEST_ASSERT_TRUE(client.have);
  TEST_ASSERT_EQUAL(23, client.got.name.len);
  TEST_ASSERT_EQUAL_MEMORY("com.punderworks.amidala", client.got.name.data, 23);
  TEST_ASSERT_EQUAL(1, client.got.software_version.major);
  TEST_ASSERT_EQUAL(4, client.got.software_version.minor);
  TEST_ASSERT_EQUAL(2, client.got.hardware_version.major);
}

void test_two_boards_on_one_bus() {
  Rig rig;
  FakeBoard b1(61, 1), b2(62, 2);
  rig.discover(b1);
  rig.discover(b2);
  TEST_ASSERT_EQUAL(2, rig.link.boardCount(rig.now));
  TEST_ASSERT_TRUE(rig.sys.model().catalogComplete(1));
  TEST_ASSERT_TRUE(rig.sys.model().catalogComplete(2));
  TEST_ASSERT_EQUAL(62, rig.sys.model().circuit(2)->canNode);
}

void test_stop_forgets_boards_and_refuses_requests() {
  Rig rig;
  FakeBoard b(61, 1);
  rig.discover(b);
  rig.link.stop();
  TEST_ASSERT_FALSE(rig.link.running());
  TEST_ASSERT_EQUAL(0, rig.link.nodeId());
  TEST_ASSERT_EQUAL(0, rig.link.boardCount(rig.now));
  TEST_ASSERT_FALSE(rig.link.requestCatalog(61));
  TEST_ASSERT_FALSE(rig.link.requestParams(61));
  TEST_ASSERT_FALSE(rig.link.setParam(61, "OC_LIMIT_A", 30));
  TEST_ASSERT_FALSE(rig.link.saveParams(61));
  TEST_ASSERT_FALSE(rig.link.command(61, BoardCommand::kCutoff));
  size_t before = rig.seenFromLink.size();
  rig.step(2000);
  TEST_ASSERT_EQUAL(before, rig.seenFromLink.size());
}

void test_rejects_an_invalid_node_id() {
  PowerSystem sys;
  DpsCanLink link(sys);
  FakeBus bus;
  link.start(0, &bus, 0);
  TEST_ASSERT_FALSE(link.running());
  link.start(126, &bus, 0);
  TEST_ASSERT_FALSE(link.running());
  link.start(1, nullptr, 0);
  TEST_ASSERT_FALSE(link.running());
  link.start(125, &bus, 0);
  TEST_ASSERT_TRUE(link.running());
  TEST_ASSERT_EQUAL(125, link.nodeId());
}

void test_refresh_rereads_over_can() {
  Rig rig;
  FakeBoard b(61, 1);
  rig.discover(b);
  TEST_ASSERT_TRUE(rig.sys.manager().refresh(1, rig.now));
  rig.pump();
  TEST_ASSERT_EQUAL(4, b.presetRequests);
  TEST_ASSERT_EQUAL(10, b.paramReads);
  TEST_ASSERT_TRUE(rig.sys.model().catalogComplete(1));
}

void test_a_full_node_table_reuses_the_quietest_slot() {
  Rig rig;
  std::vector<FakeBoard *> others;
  for (uint8_t i = 0; i < DpsCanLink::kMaxNodes; i++) {
    FakeBoard *o = new FakeBoard((uint8_t)(20 + i), 1);
    o->name = "org.example.other";
    others.push_back(o);
    rig.boards.push_back(o);
    o->nodeStatus();
  }
  rig.pump();
  rig.step(1);
  // All slots taken and recent: a new board has to wait.
  FakeBoard b(61, 1);
  rig.discover(b);
  TEST_ASSERT_EQUAL(0, rig.link.boardCount(rig.now));
  // Once the others go quiet, it gets a slot.
  rig.now += kOfflineMs + 1;
  b.nodeStatus();
  rig.pump();
  rig.step(1);
  b.boardStatus(0, 30);
  rig.pump();
  TEST_ASSERT_EQUAL(1, rig.link.boardCount(rig.now));
  for (FakeBoard *o : others) delete o;
}

void test_millis_wrap_keeps_transfers_working() {
  Rig rig;
  rig.now = 0xFFFFFF00u;
  rig.link.start(10, &rig.bus, rig.now);
  FakeBoard b(61, 1);
  rig.discover(b);
  rig.step(0x200);  // past the wrap
  b.batteryInfo(24.0f, 50, "6S LiPo");
  rig.pump();
  TEST_ASSERT_INT_WITHIN(16, 24000, rig.sys.model().circuit(1)->vbatMv);
}

// Records what the serial link would be told about a board's baud rate.
struct BaudLog : BoardBaudObserver {
  std::vector<std::pair<uint8_t, uint32_t>> seen;
  void onBoardBaud(uint8_t circuit, uint32_t baud, uint32_t) override { seen.push_back({circuit, baud}); }
};

void test_erase_restores_defaults_and_rereads() {
  Rig rig;
  BaudLog bauds;
  rig.sys.setBaudObserver(&bauds);
  FakeBoard b(61, 1);
  b.params[3].value = 230400;
  rig.discover(b);
  TEST_ASSERT_EQUAL(1, (int)bauds.seen.size());  // read in: 230400
  TEST_ASSERT_EQUAL_UINT32(230400, bauds.seen[0].second);
  int presetsBefore = b.presetRequests;
  TEST_ASSERT_TRUE(rig.sys.manager().startReset(1, rig.now));
  rig.pump();
  TEST_ASSERT_EQUAL(1, b.erases);
  TEST_ASSERT_EQUAL(0, b.saves);  // ERASE keeps the defaults by itself
  TEST_ASSERT_EQUAL((int)OpState::kDone, (int)rig.sys.manager().op(1).state);
  TEST_ASSERT_EQUAL_STRING("defaults restored", rig.sys.manager().op(1).detail);
  // Its serial port went back to the default rate...
  TEST_ASSERT_TRUE(bauds.seen.size() >= 2);
  TEST_ASSERT_EQUAL(1, bauds.seen[1].first);
  TEST_ASSERT_EQUAL_UINT32(115200, bauds.seen[1].second);
  // ...and it was read again.
  TEST_ASSERT_TRUE(b.presetRequests > presetsBefore);
  TEST_ASSERT_TRUE(rig.sys.model().circuit(1)->paramsComplete);
  TEST_ASSERT_TRUE(fabs(rig.sys.model().param(1, "SERIAL_BAUD")->value - 115200) < 1e-3);
}

void test_failed_erase_fails() {
  Rig rig;
  FakeBoard b(61, 1);
  b.saveOk = false;
  rig.discover(b);
  TEST_ASSERT_TRUE(rig.sys.manager().startReset(1, rig.now));
  rig.pump();
  TEST_ASSERT_EQUAL((int)OpState::kFailed, (int)rig.sys.manager().op(1).state);
  TEST_ASSERT_EQUAL_STRING("defaults: not erased", rig.sys.manager().op(1).detail);
}

void test_restart_node() {
  Rig rig;
  FakeBoard b(61, 1);
  rig.discover(b);
  TEST_ASSERT_TRUE(rig.sys.manager().startRestart(1, rig.now));
  rig.pump();
  TEST_ASSERT_EQUAL(1, b.restarts);  // and with the magic number, or it says no
  TEST_ASSERT_EQUAL((int)OpState::kDone, (int)rig.sys.manager().op(1).state);
  TEST_ASSERT_EQUAL_STRING("restarting", rig.sys.manager().op(1).detail);
  b.restartOk = false;
  TEST_ASSERT_TRUE(rig.sys.manager().startRestart(1, rig.now));
  rig.pump();
  TEST_ASSERT_EQUAL_STRING("restart: refused", rig.sys.manager().op(1).detail);
}

void test_serial_baud_set_over_can_is_announced() {
  Rig rig;
  BaudLog bauds;
  rig.sys.setBaudObserver(&bauds);
  FakeBoard b(61, 1);
  rig.discover(b);
  bauds.seen.clear();
  TEST_ASSERT_TRUE(rig.sys.manager().startSetParam(1, "SERIAL_BAUD", 460800, rig.now));
  rig.pump();
  TEST_ASSERT_EQUAL(1, (int)bauds.seen.size());
  TEST_ASSERT_EQUAL_UINT32(460800, bauds.seen[0].second);
}

void test_a_refresh_starts_the_parameter_list_over() {
  Rig rig;
  FakeBoard b(61, 1);
  rig.discover(b);
  b.answer = false;
  TEST_ASSERT_TRUE(rig.sys.manager().refresh(1, rig.now));
  rig.pump();
  const CircuitState *c = rig.sys.model().circuit(1);
  TEST_ASSERT_FALSE(c->paramsComplete);
  TEST_ASSERT_EQUAL(0, c->paramCount);
}

int main() {
  UNITY_BEGIN();
  RUN_TEST(test_vendor_signatures_match_the_spec);
  RUN_TEST(test_board_status_layout_matches_the_dsdl);
  RUN_TEST(test_publishes_node_status_every_second);
  RUN_TEST(test_discovers_a_board_and_reads_its_catalog_and_parameters);
  RUN_TEST(test_maps_each_message_into_the_model);
  RUN_TEST(test_unconfigured_battery_info_reads_as_unknown);
  RUN_TEST(test_a_critical_event_reaches_the_safety_policy);
  RUN_TEST(test_ignores_nodes_that_are_not_dps_boards);
  RUN_TEST(test_gives_up_on_a_node_that_never_answers_node_info);
  RUN_TEST(test_retries_a_lost_catalog_request);
  RUN_TEST(test_stops_retrying_the_catalog_after_its_tries);
  RUN_TEST(test_rereads_a_board_that_restarts);
  RUN_TEST(test_rereads_a_board_that_comes_back);
  RUN_TEST(test_sets_and_saves_a_parameter);
  RUN_TEST(test_unknown_parameter_fails);
  RUN_TEST(test_refused_value_fails);
  RUN_TEST(test_integer_parameter_goes_as_an_integer);
  RUN_TEST(test_save_battery_choice_is_confirmed_by_board_status);
  RUN_TEST(test_failed_save_fails_the_operation);
  RUN_TEST(test_commands_and_their_results);
  RUN_TEST(test_commands_prefer_can_over_serial);
  RUN_TEST(test_a_reply_to_another_request_is_ignored);
  RUN_TEST(test_an_unanswered_operation_times_out);
  RUN_TEST(test_frames_wait_while_the_bus_is_full);
  RUN_TEST(test_answers_get_node_info);
  RUN_TEST(test_two_boards_on_one_bus);
  RUN_TEST(test_stop_forgets_boards_and_refuses_requests);
  RUN_TEST(test_rejects_an_invalid_node_id);
  RUN_TEST(test_refresh_rereads_over_can);
  RUN_TEST(test_a_full_node_table_reuses_the_quietest_slot);
  RUN_TEST(test_millis_wrap_keeps_transfers_working);
  RUN_TEST(test_erase_restores_defaults_and_rereads);
  RUN_TEST(test_failed_erase_fails);
  RUN_TEST(test_restart_node);
  RUN_TEST(test_serial_baud_set_over_can_is_announced);
  RUN_TEST(test_a_refresh_starts_the_parameter_list_over);
  return UNITY_END();
}
