// test_dps_serial_link.cpp
// Tests for include/dps_serial_link.h -- the DroidPowerSense serial link:
// discovery, mapping lines into the power model, and the Power page's
// operations over serial.

#include "dps_serial_link.h"
#include <stdio.h>
#include <string>
#include <vector>
#include <unity.h>

using namespace dps;

void setUp(void) {}
void tearDown(void) {}

struct FakeTx : SerialTx {
  std::vector<std::string> sent;
  std::vector<uint32_t> bauds;  // every setBaud()
  bool fail = false;
  bool baudFails = false;
  bool setBaud(uint32_t baud) override {
    if (baudFails) return false;
    bauds.push_back(baud);
    return true;
  }
  bool write(const char *line) override {
    if (fail) return false;
    sent.push_back(line);
    return true;
  }
  bool has(const char *line) const {
    for (const auto &s : sent) if (s == line) return true;
    return false;
  }
  size_t count(const char *line) const {
    size_t n = 0;
    for (const auto &s : sent) if (s == line) n++;
    return n;
  }
};

// A whole framed line ("$DPS,<body>*HH\r\n"). The parser's own tests check
// checksums against independently computed fixtures; here it's just framing.
static std::string frame(const char *body) {
  std::string b = std::string("DPS,") + body;
  uint8_t x = 0;
  for (char c : b) x ^= (uint8_t)c;
  char tail[8];
  snprintf(tail, sizeof(tail), "*%02X\r\n", x);
  return "$" + b + tail;
}

struct Rig {
  PowerSystem sys;
  DpsSerialLinks links{sys};
  FakeTx tx1, tx2;
  Rig() {
    sys.manager().addLink(&links);
    links.attach(1, &tx1, 115200);
  }
  void rx(uint8_t slot, const char *body, uint32_t now) {
    std::string s = frame(body);
    links.feed(slot, s.data(), s.size(), now);
  }
};

// ---- Discovery -------------------------------------------------------------------

void test_attached_slot_asks_for_info_until_answered() {
  Rig r;
  r.links.tick(100);
  TEST_ASSERT_EQUAL(1, r.tx1.count("INFO\n"));
  r.links.tick(1000);  // not yet time again
  TEST_ASSERT_EQUAL(1, r.tx1.count("INFO\n"));
  r.links.tick(2100);
  TEST_ASSERT_EQUAL(2, r.tx1.count("INFO\n"));

  r.rx(1, "INFO,2,62,0.3.1,1.1,F4122E9A3C10", 2200);
  TEST_ASSERT_EQUAL(2, r.links.circuitOf(1));
  TEST_ASSERT_TRUE(r.sys.model().onlineVia(2, LinkType::kSerial, 2200));

  r.links.tick(2300);
  TEST_ASSERT_TRUE(r.tx1.has("PRESETS\n"));
  TEST_ASSERT_TRUE(r.tx1.has("PARAMS\n"));
  // Answered and talking: no more INFO.
  r.rx(1, "S,2,5000,24100,23950,-850,64,0001", 4000);
  r.links.tick(4400);
  r.links.tick(6000);
  TEST_ASSERT_EQUAL(2, r.tx1.count("INFO\n"));
  TEST_ASSERT_EQUAL(1, r.tx1.count("PRESETS\n"));
}

void test_unattached_slots_do_nothing() {
  Rig r;
  r.rx(2, "S,1,5000,24100,23950,-850,64,0001", 100);
  r.links.tick(100);
  TEST_ASSERT_FALSE(r.links.attached(2));
  TEST_ASSERT_TRUE(r.tx2.sent.empty());
  TEST_ASSERT_FALSE(r.sys.model().online(1, 100));
  TEST_ASSERT_FALSE(r.links.attached(0));
  TEST_ASSERT_FALSE(r.links.attached(3));
  TEST_ASSERT_EQUAL(0, r.links.circuitOf(9));
  TEST_ASSERT_EQUAL(0u, r.links.badLines(9));
  r.links.attach(5, &r.tx2);  // ignored
  r.links.feed(0, "x", 1, 100);
}

void test_status_line_updates_the_model_and_learns_the_circuit() {
  Rig r;
  r.rx(1, "S,1,123456,24100,23950,-850,64,0001", 500);
  TEST_ASSERT_EQUAL(1, r.links.circuitOf(1));
  const CircuitState *c = r.sys.model().circuit(1);
  TEST_ASSERT_EQUAL(24100, c->vbatMv);
  TEST_ASSERT_EQUAL(-850, c->currentMa);
  TEST_ASSERT_EQUAL(64, c->socPct);
  LinkRef via = r.sys.model().preferredLink(1, 500);
  TEST_ASSERT_EQUAL((int)LinkType::kSerial, (int)via.type);
  TEST_ASSERT_EQUAL(1, via.id);
}

void test_battery_line_updates_the_model() {
  Rig r;
  r.rx(1, "B,1,2,FLEX 24V tool pack,64,23800,5000,1820,42,37", 500);
  const CircuitState *c = r.sys.model().circuit(1);
  TEST_ASSERT_EQUAL(2, c->presetId);
  TEST_ASSERT_EQUAL_STRING("FLEX 24V tool pack", c->presetName);
  TEST_ASSERT_EQUAL(5000, c->capacityMah);
  TEST_ASSERT_EQUAL(37, c->boardTempC);
}

void test_lines_split_across_reads_and_noise_are_handled() {
  Rig r;
  std::string s = "garbage\r\n" + frame("S,1,10,24100,23950,-850,64,0001");
  for (size_t i = 0; i < s.size(); i++) r.links.feed(1, &s[i], 1, 100);
  TEST_ASSERT_EQUAL(24100, r.sys.model().circuit(1)->vbatMv);
  TEST_ASSERT_EQUAL(1u, r.links.badLines(1));
}

// ---- Catalog and parameters ------------------------------------------------------

void test_presets_and_params_need_a_known_circuit() {
  Rig r;
  r.rx(1, "P,0,2,1,LIION,5,20500,16000,18V pack", 100);
  r.rx(1, "PARAM,OC_LIMIT_A,40.0,40.0,5.0,60.0", 100);
  TEST_ASSERT_EQUAL(0, r.sys.model().circuit(1)->presetCount);
  TEST_ASSERT_NULL(r.sys.model().param(1, "OC_LIMIT_A"));

  r.rx(1, "S,1,10,24100,23950,-850,64,0001", 200);
  r.rx(1, "P,0,2,1,LIION,5,20500,16000,18V pack", 300);
  r.rx(1, "P,1,2,5,LIFEPO4,8,27200,23200,8S LiFePO4", 300);
  r.rx(1, "PARAM,OC_LIMIT_A,40.0,40.0,5.0,60.0", 300);
  r.rx(1, "PARAM,LOWBATT_COUNTDOWN_S,10,5,0,60", 300);
  TEST_ASSERT_TRUE(r.sys.model().catalogComplete(1));
  const Param *oc = r.sys.model().param(1, "OC_LIMIT_A");
  TEST_ASSERT_NOT_NULL(oc);
  TEST_ASSERT_TRUE(oc->isReal);
  TEST_ASSERT_TRUE(oc->max == 60.0);
  TEST_ASSERT_NOT_NULL(r.sys.model().param(1, "LOWBATT_COUNTDOWN_S"));
}

void test_quiet_board_coming_back_is_read_again() {
  Rig r;
  r.rx(1, "S,1,10,24100,23950,-850,64,0001", 100);
  r.links.tick(150);
  TEST_ASSERT_EQUAL(1, r.tx1.count("PRESETS\n"));
  r.rx(1, "S,1,1010,24100,23950,-850,64,0001", 1100);
  r.links.tick(1150);
  TEST_ASSERT_EQUAL(1, r.tx1.count("PRESETS\n"));

  // Silent past the offline window: asks for INFO, then rereads on return.
  r.links.tick(1100 + kOfflineMs);
  TEST_ASSERT_TRUE(r.tx1.has("INFO\n"));
  r.rx(1, "S,1,5000,24100,23950,-850,64,0001", 1100 + kOfflineMs + 100);
  r.links.tick(1100 + kOfflineMs + 150);
  TEST_ASSERT_EQUAL(2, r.tx1.count("PRESETS\n"));
  TEST_ASSERT_EQUAL(2, r.tx1.count("PARAMS\n"));
}

void test_board_restart_is_read_again() {
  Rig r;
  r.rx(1, "S,1,90000,24100,23950,-850,64,0001", 100);
  r.links.tick(150);
  r.rx(1, "P,0,1,1,LIION,5,20500,16000,18V pack", 200);
  TEST_ASSERT_TRUE(r.sys.model().catalogComplete(1));

  // Uptime went backwards: it restarted (maybe with a new catalog).
  r.rx(1, "S,1,50,24100,23950,-850,64,0001", 600);
  r.links.tick(650);
  TEST_ASSERT_EQUAL(2, r.tx1.count("PRESETS\n"));
  TEST_ASSERT_FALSE(r.sys.model().catalogComplete(1));  // cleared, refilling
}

void test_boot_event_rereads_and_is_logged() {
  Rig r;
  r.rx(1, "S,1,90000,24100,23950,-850,64,0001", 100);
  r.links.tick(150);
  r.rx(1, "E,1,90500,BOOT,3", 700);
  r.links.tick(750);
  TEST_ASSERT_EQUAL(2, r.tx1.count("PRESETS\n"));
  TEST_ASSERT_EQUAL(kEventBoot, r.sys.model().recentEvent(1, 0)->code);
}

void test_board_moving_to_another_circuit_rereads() {
  Rig r;
  r.rx(1, "S,1,10,24100,23950,-850,64,0001", 100);
  r.links.tick(150);
  r.rx(1, "S,2,20,24100,23950,-850,64,0001", 300);  // reconfigured to circuit 2
  r.links.tick(350);
  TEST_ASSERT_EQUAL(2, r.links.circuitOf(1));
  TEST_ASSERT_EQUAL(2, r.tx1.count("PARAMS\n"));
}

// ---- Events ------------------------------------------------------------------------

void test_events_reach_the_safety_policy() {
  Rig r;
  r.sys.tick(50, kPowersAll, kPowersAll, DomeParkStatus());
  r.rx(1, "E,1,600000,LOW_BATT_CRITICAL,30", 100);
  r.sys.tick(110, kPowersAll, kPowersAll, DomeParkStatus());
  TEST_ASSERT_EQUAL(kEventLowBattCritical, r.sys.model().recentEvent(1, 0)->code);
  TEST_ASSERT_TRUE(r.sys.policy().active());
}

void test_unknown_event_is_not_logged() {
  Rig r;
  r.rx(1, "E,2,10,SOMETHING_NEW,7", 100);
  TEST_ASSERT_EQUAL(2, r.links.circuitOf(1));  // still proves the board is there
  TEST_ASSERT_EQUAL(0, r.sys.model().circuit(2)->eventCount);
}

// ---- Operations ------------------------------------------------------------------

static void online(Rig &r, uint32_t now) {
  r.rx(1, "S,1,10,24100,23950,-850,64,0000", now);
  r.links.tick(now);
  r.tx1.sent.clear();
}

void test_save_runs_set_set_save_and_confirms() {
  Rig r;
  online(r, 100);
  TEST_ASSERT_TRUE(r.sys.manager().startSave(1, 5, 6000, 200));
  TEST_ASSERT_TRUE(r.tx1.has("SET BATT_PRESET 5\n"));

  r.rx(1, "PARAM,BATT_PRESET,5,0,0,15", 250);
  TEST_ASSERT_TRUE(r.tx1.has("SET BATT_CAPACITY_MAH 6000\n"));
  r.rx(1, "OK,SET", 300);  // the other form of reply also works
  TEST_ASSERT_TRUE(r.tx1.has("SAVE\n"));
  r.rx(1, "OK,SAVE", 350);
  TEST_ASSERT_EQUAL((int)OpState::kRunning, (int)r.sys.manager().op(1).state);

  r.rx(1, "B,1,5,8S LiFePO4,80,26000,6000,0,40,30", 400);
  r.sys.manager().tick(450);
  TEST_ASSERT_EQUAL((int)OpState::kDone, (int)r.sys.manager().op(1).state);
}

void test_refused_set_fails_the_operation_with_the_reason() {
  Rig r;
  online(r, 100);
  TEST_ASSERT_TRUE(r.sys.manager().startSetParam(1, "OC_LIMIT_A", 99.0, 200));
  TEST_ASSERT_TRUE(r.tx1.has("SET OC_LIMIT_A 99\n"));
  r.rx(1, "ERR,SET,RANGE", 250);
  const Operation &op = r.sys.manager().op(1);
  TEST_ASSERT_EQUAL((int)OpState::kFailed, (int)op.state);
  TEST_ASSERT_NOT_NULL(strstr(op.detail, "RANGE"));
  // A stray reply afterwards is ignored.
  r.rx(1, "OK,SET", 300);
  TEST_ASSERT_EQUAL((int)OpState::kFailed, (int)r.sys.manager().op(1).state);
}

void test_param_listing_for_another_name_doesnt_answer_a_set() {
  Rig r;
  online(r, 100);
  r.sys.manager().startSetParam(1, "OC_LIMIT_A", 30.5, 200);
  TEST_ASSERT_TRUE(r.tx1.has("SET OC_LIMIT_A 30.5\n"));
  r.rx(1, "PARAM,SERIAL_BAUD,115200,115200,9600,1000000", 250);
  TEST_ASSERT_FALSE(r.tx1.has("SAVE\n"));
  r.rx(1, "PARAM,OC_LIMIT_A,30.5,40.0,5.0,60.0", 260);
  TEST_ASSERT_TRUE(r.tx1.has("SAVE\n"));
  r.rx(1, "ERR,SAVE,FLASH", 300);
  TEST_ASSERT_EQUAL((int)OpState::kFailed, (int)r.sys.manager().op(1).state);
}

void test_set_param_save_finishes_without_confirm() {
  Rig r;
  online(r, 100);
  r.sys.manager().startSetParam(1, "OC_LIMIT_A", 30.0, 200);
  r.rx(1, "OK,SET", 250);
  r.rx(1, "OK,SAVE", 300);
  TEST_ASSERT_EQUAL((int)OpState::kDone, (int)r.sys.manager().op(1).state);
}

void test_cutoff_and_restore() {
  Rig r;
  online(r, 100);
  TEST_ASSERT_TRUE(r.sys.manager().startCommand(1, BoardCommand::kCutoff, 200));
  TEST_ASSERT_TRUE(r.tx1.has("CUTOFF\n"));
  r.rx(1, "OK,CUTOFF,PENDING_REGEN", 250);
  const Operation &op = r.sys.manager().op(1);
  TEST_ASSERT_EQUAL((int)OpState::kDone, (int)op.state);
  TEST_ASSERT_NOT_NULL(strstr(op.detail, "regen"));

  TEST_ASSERT_TRUE(r.sys.manager().startCommand(1, BoardCommand::kRestore, 300));
  TEST_ASSERT_TRUE(r.tx1.has("RESTORE\n"));
  r.rx(1, "ERR,RESTORE,FAULT", 350);
  TEST_ASSERT_EQUAL((int)OpState::kFailed, (int)r.sys.manager().op(1).state);
}

void test_refresh_goes_out_over_serial() {
  Rig r;
  online(r, 100);
  TEST_ASSERT_TRUE(r.sys.manager().refresh(1, 200));
  TEST_ASSERT_TRUE(r.tx1.has("PRESETS\n"));
  TEST_ASSERT_TRUE(r.tx1.has("PARAMS\n"));
}

void test_send_failures_are_reported() {
  Rig r;
  online(r, 100);
  r.tx1.fail = true;
  TEST_ASSERT_FALSE(r.sys.manager().startCommand(1, BoardCommand::kCutoff, 200));
  TEST_ASSERT_EQUAL((int)OpState::kFailed, (int)r.sys.manager().op(1).state);
  TEST_ASSERT_FALSE(r.links.setParam(1, "BAD NAME", 1));
  TEST_ASSERT_FALSE(r.links.setParam(2, "OC_LIMIT_A", 1));  // slot 2 not attached
  TEST_ASSERT_FALSE(r.links.saveParams(2));
}

void test_two_boards_on_two_slots() {
  Rig r;
  r.links.attach(2, &r.tx2);
  r.rx(1, "S,1,10,24100,23950,-850,64,0000", 100);
  r.rx(2, "S,2,10,12100,12000,-300,80,0000", 100);
  r.links.tick(150);
  r.tx1.sent.clear();
  r.tx2.sent.clear();
  r.sys.manager().startCommand(2, BoardCommand::kCutoff, 200);
  TEST_ASSERT_TRUE(r.tx2.has("CUTOFF\n"));
  TEST_ASSERT_TRUE(r.tx1.sent.empty());
  r.rx(2, "OK,CUTOFF", 250);
  TEST_ASSERT_EQUAL((int)OpState::kDone, (int)r.sys.manager().op(2).state);
  TEST_ASSERT_EQUAL((int)OpState::kIdle, (int)r.sys.manager().op(1).state);
}

void test_detach_forgets_the_board() {
  Rig r;
  online(r, 100);
  r.links.attach(1, nullptr);
  TEST_ASSERT_FALSE(r.links.attached(1));
  TEST_ASSERT_EQUAL(0, r.links.circuitOf(1));
  TEST_ASSERT_FALSE(r.links.requestCatalog(1));
  r.links.tick(200);  // nothing to write to
}

// ---- Baud rate, defaults, restart, end of the parameter list ----------------------

// The board on slot 1 as circuit 1, with its SERIAL_BAUD known.
static void seeBoard(Rig &r, uint32_t now) {
  r.rx(1, "S,1,5000,24100,23950,-850,64,0001", now);
  r.rx(1, "PARAM,SERIAL_BAUD,115200,115200,9600,1000000", now);
}

void test_serial_baud_change_is_followed_before_the_save() {
  Rig r;
  seeBoard(r, 100);
  TEST_ASSERT_TRUE(r.tx1.bauds.empty());  // already at 115200
  TEST_ASSERT_TRUE(r.sys.manager().startSetParam(1, "SERIAL_BAUD", 230400, 200));
  TEST_ASSERT_TRUE(r.tx1.has("SET SERIAL_BAUD 230400\n"));
  // The reply comes at the old rate; the board switches right after it.
  r.rx(1, "PARAM,SERIAL_BAUD,230400,115200,9600,1000000", 250);
  TEST_ASSERT_EQUAL(1, (int)r.tx1.bauds.size());
  TEST_ASSERT_EQUAL_UINT32(230400, r.tx1.bauds[0]);
  TEST_ASSERT_EQUAL_UINT32(230400, r.links.baud(1));
  // SAVE waits while the board reconfigures.
  TEST_ASSERT_FALSE(r.tx1.has("SAVE\n"));
  r.links.tick(250 + DpsSerialLinks::kBaudSettleMs - 1);
  TEST_ASSERT_FALSE(r.tx1.has("SAVE\n"));
  r.links.tick(250 + DpsSerialLinks::kBaudSettleMs);
  TEST_ASSERT_TRUE(r.tx1.has("SAVE\n"));
  r.rx(1, "OK,SAVE", 400);
  TEST_ASSERT_EQUAL((int)OpState::kDone, (int)r.sys.manager().op(1).state);
}

void test_refused_serial_baud_keeps_the_port() {
  Rig r;
  seeBoard(r, 100);
  TEST_ASSERT_TRUE(r.sys.manager().startSetParam(1, "SERIAL_BAUD", 5, 200));
  r.rx(1, "ERR,SET,RANGE", 250);
  TEST_ASSERT_TRUE(r.tx1.bauds.empty());
  TEST_ASSERT_EQUAL_UINT32(115200, r.links.baud(1));
  TEST_ASSERT_EQUAL((int)OpState::kFailed, (int)r.sys.manager().op(1).state);
}

void test_serial_baud_set_over_can_is_followed_too() {
  Rig r;
  seeBoard(r, 100);
  Param p = {};
  strcpy(p.name, "SERIAL_BAUD");
  p.value = 460800;
  p.def = 115200;
  r.sys.ingestParam(1, p, 300);  // as the CAN link would, from GetSet
  TEST_ASSERT_EQUAL(1, (int)r.tx1.bauds.size());
  TEST_ASSERT_EQUAL_UINT32(460800, r.links.baud(1));
  // Another circuit's board doesn't move this port.
  r.sys.ingestParam(2, p, 300);
  p.value = 9600;
  r.sys.ingestParam(2, p, 300);
  TEST_ASSERT_EQUAL(1, (int)r.tx1.bauds.size());
}

void test_a_port_that_cannot_change_baud_stays_put() {
  Rig r;
  seeBoard(r, 100);
  r.tx1.baudFails = true;
  r.rx(1, "PARAM,SERIAL_BAUD,230400,115200,9600,1000000", 200);
  TEST_ASSERT_EQUAL_UINT32(115200, r.links.baud(1));
  r.links.tick(201);
  TEST_ASSERT_TRUE(r.links.requestParams(1));
  TEST_ASSERT_TRUE(r.tx1.has("PARAMS\n"));  // not held
}

void test_lines_queue_while_settling_and_overflow_fails() {
  Rig r;
  seeBoard(r, 100);
  r.rx(1, "PARAM,SERIAL_BAUD,230400,115200,9600,1000000", 200);
  for (uint8_t i = 0; i < DpsSerialLinks::kQueueLines; i++) TEST_ASSERT_TRUE(r.links.command(1, BoardCommand::kRestore));
  TEST_ASSERT_FALSE(r.links.command(1, BoardCommand::kRestore));
  TEST_ASSERT_FALSE(r.tx1.has("RESTORE\n"));
  r.links.tick(300);
  TEST_ASSERT_EQUAL(DpsSerialLinks::kQueueLines, (int)r.tx1.count("RESTORE\n"));
}

void test_defaults_follow_the_default_baud_then_save_and_reread() {
  Rig r;
  r.links.attach(1, &r.tx1, 230400);
  r.rx(1, "S,1,5000,24100,23950,-850,64,0001", 100);
  r.rx(1, "PARAM,SERIAL_BAUD,230400,115200,9600,1000000", 100);
  r.links.tick(101);
  r.tx1.sent.clear();
  TEST_ASSERT_TRUE(r.sys.manager().startReset(1, 200));
  TEST_ASSERT_TRUE(r.tx1.has("DEFAULTS\n"));
  r.rx(1, "OK,DEFAULTS", 250);
  TEST_ASSERT_EQUAL(1, (int)r.tx1.bauds.size());
  TEST_ASSERT_EQUAL_UINT32(115200, r.tx1.bauds[0]);  // the parameter's default
  TEST_ASSERT_FALSE(r.tx1.has("SAVE\n"));
  r.links.tick(300);
  TEST_ASSERT_TRUE(r.tx1.has("SAVE\n"));
  TEST_ASSERT_EQUAL((int)OpState::kRunning, (int)r.sys.manager().op(1).state);
  r.rx(1, "OK,SAVE", 350);
  TEST_ASSERT_EQUAL((int)OpState::kDone, (int)r.sys.manager().op(1).state);
  TEST_ASSERT_EQUAL_STRING("defaults restored", r.sys.manager().op(1).detail);
  TEST_ASSERT_TRUE(r.tx1.has("PRESETS\n"));
  TEST_ASSERT_TRUE(r.tx1.has("PARAMS\n"));
}

void test_defaults_without_a_known_baud_use_115200() {
  Rig r;
  r.links.attach(1, &r.tx1, 57600);
  r.rx(1, "S,1,5000,24100,23950,-850,64,0001", 100);
  TEST_ASSERT_TRUE(r.sys.manager().startReset(1, 200));
  r.rx(1, "OK,DEFAULTS", 250);
  TEST_ASSERT_EQUAL_UINT32(115200, r.links.baud(1));
}

void test_defaults_failures() {
  Rig r;
  seeBoard(r, 100);
  TEST_ASSERT_TRUE(r.sys.manager().startReset(1, 200));
  r.rx(1, "ERR,DEFAULTS,FLASH", 250);
  TEST_ASSERT_EQUAL((int)OpState::kFailed, (int)r.sys.manager().op(1).state);
  TEST_ASSERT_EQUAL_STRING("defaults: FLASH", r.sys.manager().op(1).detail);
  TEST_ASSERT_FALSE(r.tx1.has("SAVE\n"));
  // A stray OK,DEFAULTS with nothing waiting changes nothing.
  r.rx(1, "OK,DEFAULTS", 260);
  TEST_ASSERT_FALSE(r.tx1.has("SAVE\n"));

  TEST_ASSERT_TRUE(r.sys.manager().startReset(1, 300));
  r.rx(1, "OK,DEFAULTS", 350);
  r.rx(1, "ERR,SAVE,FLASH", 400);
  TEST_ASSERT_EQUAL((int)OpState::kFailed, (int)r.sys.manager().op(1).state);
  TEST_ASSERT_EQUAL_STRING("defaults: FLASH", r.sys.manager().op(1).detail);
}

void test_reboot() {
  Rig r;
  seeBoard(r, 100);
  TEST_ASSERT_TRUE(r.sys.manager().startRestart(1, 200));
  TEST_ASSERT_TRUE(r.tx1.has("REBOOT\n"));
  r.rx(1, "OK,REBOOT", 250);
  TEST_ASSERT_EQUAL((int)OpState::kDone, (int)r.sys.manager().op(1).state);
  TEST_ASSERT_EQUAL_STRING("restarting", r.sys.manager().op(1).detail);
}

void test_ok_params_marks_the_list_complete() {
  Rig r;
  seeBoard(r, 100);
  TEST_ASSERT_TRUE(r.links.requestParams(1));
  const CircuitState *c = r.sys.model().circuit(1);
  TEST_ASSERT_EQUAL(0, c->paramCount);  // the old list is gone
  TEST_ASSERT_FALSE(c->paramsComplete);
  r.rx(1, "PARAM,OC_LIMIT_A,40.0,40.0,5.0,60.0", 200);
  TEST_ASSERT_FALSE(c->paramsComplete);
  r.rx(1, "OK,PARAMS", 210);
  TEST_ASSERT_TRUE(c->paramsComplete);
  TEST_ASSERT_EQUAL(1, c->paramCount);
  // A new read starts over.
  TEST_ASSERT_TRUE(r.sys.manager().refresh(1, 300));
  TEST_ASSERT_FALSE(c->paramsComplete);
  TEST_ASSERT_EQUAL(0, c->paramCount);
}

int main(int, char **) {
  UNITY_BEGIN();
  RUN_TEST(test_attached_slot_asks_for_info_until_answered);
  RUN_TEST(test_unattached_slots_do_nothing);
  RUN_TEST(test_status_line_updates_the_model_and_learns_the_circuit);
  RUN_TEST(test_battery_line_updates_the_model);
  RUN_TEST(test_lines_split_across_reads_and_noise_are_handled);
  RUN_TEST(test_presets_and_params_need_a_known_circuit);
  RUN_TEST(test_quiet_board_coming_back_is_read_again);
  RUN_TEST(test_board_restart_is_read_again);
  RUN_TEST(test_boot_event_rereads_and_is_logged);
  RUN_TEST(test_board_moving_to_another_circuit_rereads);
  RUN_TEST(test_events_reach_the_safety_policy);
  RUN_TEST(test_unknown_event_is_not_logged);
  RUN_TEST(test_save_runs_set_set_save_and_confirms);
  RUN_TEST(test_refused_set_fails_the_operation_with_the_reason);
  RUN_TEST(test_param_listing_for_another_name_doesnt_answer_a_set);
  RUN_TEST(test_set_param_save_finishes_without_confirm);
  RUN_TEST(test_cutoff_and_restore);
  RUN_TEST(test_refresh_goes_out_over_serial);
  RUN_TEST(test_send_failures_are_reported);
  RUN_TEST(test_two_boards_on_two_slots);
  RUN_TEST(test_serial_baud_change_is_followed_before_the_save);
  RUN_TEST(test_refused_serial_baud_keeps_the_port);
  RUN_TEST(test_serial_baud_set_over_can_is_followed_too);
  RUN_TEST(test_a_port_that_cannot_change_baud_stays_put);
  RUN_TEST(test_lines_queue_while_settling_and_overflow_fails);
  RUN_TEST(test_defaults_follow_the_default_baud_then_save_and_reread);
  RUN_TEST(test_defaults_without_a_known_baud_use_115200);
  RUN_TEST(test_defaults_failures);
  RUN_TEST(test_reboot);
  RUN_TEST(test_ok_params_marks_the_list_complete);
  RUN_TEST(test_detach_forgets_the_board);
  return UNITY_END();
}
