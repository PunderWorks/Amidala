// test_dps_serial_link.cpp
// Tests for include/dps_serial_link.h -- the DroidPowerSense serial link:
// discovery, mapping lines into the power model, and the Power page's
// operations over serial.

#include "power/dps_serial_link.h"
#include <stdio.h>
#include <string.h>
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

// ---- Behind a WCB -------------------------------------------------------------------

void test_wcb_routes_parse_format_and_wrap() {
  WcbRoute r;
  TEST_ASSERT_TRUE(parseWcbRoute("S3", &r));
  TEST_ASSERT_EQUAL(0, r.wcb);
  TEST_ASSERT_EQUAL(3, r.port);
  TEST_ASSERT_TRUE(parseWcbRoute("w20s5", &r));
  TEST_ASSERT_EQUAL(20, r.wcb);
  TEST_ASSERT_EQUAL(5, r.port);
  const char *bad[] = {"", "S0", "S6", "S33", "W0S3", "W21S3", "W2", "WS3", "3", "S3x", "W123S1", "Serial3"};
  for (const char *b : bad) {
    WcbRoute keep;
    keep.port = 4;
    TEST_ASSERT_FALSE_MESSAGE(parseWcbRoute(b, &keep), b);
    TEST_ASSERT_EQUAL(4, keep.port);  // untouched
  }
  TEST_ASSERT_FALSE(parseWcbRoute(nullptr, &r));
  TEST_ASSERT_FALSE(parseWcbRoute("S3", nullptr));

  char buf[48];
  formatWcbRoute(buf, sizeof(buf), r);
  TEST_ASSERT_EQUAL_STRING("W20S5", buf);
  WcbRoute local;
  local.port = 3;
  formatWcbRoute(buf, sizeof(buf), local);
  TEST_ASSERT_EQUAL_STRING("S3", buf);
  formatWcbRoute(buf, sizeof(buf), WcbRoute());
  TEST_ASSERT_EQUAL_STRING("", buf);
  formatWcbRoute(nullptr, 0, local);

  TEST_ASSERT_TRUE(wrapForWcb(buf, sizeof(buf), local, "SAVE\n"));
  TEST_ASSERT_EQUAL_STRING(";S3,SAVE\n", buf);
  WcbRoute remote;
  remote.wcb = 2;
  remote.port = 4;
  TEST_ASSERT_TRUE(wrapForWcb(buf, sizeof(buf), remote, "SET OC_LIMIT_A 35"));
  TEST_ASSERT_EQUAL_STRING(";W2,;S4,SET OC_LIMIT_A 35\n", buf);
  TEST_ASSERT_FALSE(wrapForWcb(buf, 8, remote, "SAVE\n"));         // doesn't fit
  TEST_ASSERT_FALSE(wrapForWcb(buf, sizeof(buf), WcbRoute(), "SAVE\n"));
  TEST_ASSERT_FALSE(wrapForWcb(buf, sizeof(buf), local, nullptr));
}

// Both boards behind WCBs on one Serial 0: board 1 on the wired WCB's S3,
// board 2 on WCB 2's S4.
struct WcbRig {
  PowerSystem sys;
  DpsSerialLinks links{sys};
  FakeTx s0;
  WcbRig() {
    sys.manager().addLink(&links);
    WcbRoute a, b;
    parseWcbRoute("S3", &a);
    parseWcbRoute("W2S4", &b);
    links.attachWcb(1, &s0, a);
    links.attachWcb(2, &s0, b);
  }
  // As the WCB forwards it: the board's line, ended with '\r' alone.
  void rx(const char *body, uint32_t now) {
    std::string s = frame(body);
    s.resize(s.size() - 2);
    s += '\r';
    links.feedWcb(s.data(), s.size(), now);
  }
  // Both boards answer INFO as their own circuits.
  void verifyBoth(uint32_t now) {
    links.tick(now);
    rx("INFO,1,61,0.3.1,1.1,F4122E9A3C10", now);
    rx("INFO,2,62,0.3.1,1.1,0A0B0C0D0E0F", now);
    links.tick(now);
  }
};

void test_wcb_board_must_answer_info_before_anything_else() {
  WcbRig r;
  TEST_ASSERT_TRUE(r.links.viaWcb(1));
  TEST_ASSERT_FALSE(r.links.viaWcb(3));
  TEST_ASSERT_EQUAL(1, r.links.circuitOf(1));
  r.links.tick(100);
  // One request at a time: board 2's INFO waits for board 1's.
  TEST_ASSERT_EQUAL(1, (int)r.s0.sent.size());
  TEST_ASSERT_EQUAL_STRING(";S3,INFO\n", r.s0.sent[0].c_str());

  // Its status already shows, but nothing else goes to it yet.
  r.rx("S,1,5000,24100,23950,-850,64,0001", 120);
  TEST_ASSERT_TRUE(r.sys.model().onlineVia(1, LinkType::kSerial, 120));
  TEST_ASSERT_FALSE(r.links.requestParams(1));
  TEST_ASSERT_FALSE(r.sys.manager().refresh(1, 120));

  r.rx("INFO,1,61,0.3.1,1.1,F4122E9A3C10", 150);
  TEST_ASSERT_EQUAL_STRING(";W2,;S4,INFO\n", r.s0.sent.back().c_str());
  r.links.tick(200);  // verified: read it, after board 2's INFO
  TEST_ASSERT_EQUAL(2, (int)r.s0.sent.size());
  r.links.tick(1000);  // board 2 never answered
  TEST_ASSERT_EQUAL_STRING(";S3,PRESETS\n", r.s0.sent.back().c_str());
  r.rx("OK,PRESETS", 1100);
  TEST_ASSERT_EQUAL_STRING(";S3,PARAMS\n", r.s0.sent.back().c_str());
  TEST_ASSERT_EQUAL(0u, r.links.badLines(1));
}

void test_wcb_replies_go_to_the_board_asked() {
  WcbRig r;
  r.verifyBoth(100);
  r.rx("OK,PRESETS", 110);
  r.rx("OK,PARAMS", 120);   // board 1's reads done; board 2's go out
  TEST_ASSERT_EQUAL_STRING(";W2,;S4,PRESETS\n", r.s0.sent.back().c_str());
  r.rx("P,0,1,3,LIION,5,20500,16000,Tool pack", 130);
  TEST_ASSERT_EQUAL(1, r.sys.model().circuit(2)->presetCount);
  TEST_ASSERT_EQUAL(0, r.sys.model().circuit(1)->presetCount);
  r.rx("OK,PRESETS", 140);
  TEST_ASSERT_EQUAL_STRING(";W2,;S4,PARAMS\n", r.s0.sent.back().c_str());

  // A set on board 1 waits for board 2's list.
  r.rx("PARAM,OC_LIMIT_A,40.0,40.0,5.0,60.0", 150);
  TEST_ASSERT_TRUE(r.sys.manager().startSetParam(1, "OC_LIMIT_A", 35, 160));
  TEST_ASSERT_EQUAL_STRING(";W2,;S4,PARAMS\n", r.s0.sent.back().c_str());
  r.rx("OK,PARAMS", 170);
  TEST_ASSERT_EQUAL(1, r.sys.model().circuit(2)->paramCount);
  TEST_ASSERT_TRUE(r.sys.model().circuit(2)->paramsComplete);
  TEST_ASSERT_EQUAL(0, r.sys.model().circuit(1)->paramCount);
  TEST_ASSERT_EQUAL_STRING(";S3,SET OC_LIMIT_A 35\n", r.s0.sent.back().c_str());

  // Status from either board meanwhile goes by its circuit.
  r.rx("S,2,6000,19400,19300,6200,64,0001", 175);
  TEST_ASSERT_TRUE(r.sys.model().onlineVia(2, LinkType::kSerial, 175));
  r.rx("PARAM,OC_LIMIT_A,35.0,40.0,5.0,60.0", 180);
  TEST_ASSERT_EQUAL_STRING(";S3,SAVE\n", r.s0.sent.back().c_str());
  r.rx("OK,SAVE", 190);
  TEST_ASSERT_EQUAL((int)OpState::kDone, (int)r.sys.manager().op(1).state);
  TEST_ASSERT_EQUAL(1, r.sys.model().circuit(1)->paramCount);
}

void test_wcb_late_reply_isnt_credited_to_the_next_board() {
  WcbRig r;
  r.verifyBoth(100);           // board 1's PRESETS in flight
  r.rx("OK,PRESETS", 110);     // ...PARAMS in flight
  r.links.tick(110 + DpsSerialLinks::kWcbReplyTimeoutMs);  // never answered
  TEST_ASSERT_EQUAL_STRING(";W2,;S4,PRESETS\n", r.s0.sent.back().c_str());
  // Board 1's list turns up late, while board 2 is being asked for presets.
  r.rx("PARAM,OC_LIMIT_A,40.0,40.0,5.0,60.0", 2700);
  r.rx("OK,PARAMS", 2710);
  TEST_ASSERT_EQUAL(0, r.sys.model().circuit(2)->paramCount);
  TEST_ASSERT_FALSE(r.sys.model().circuit(2)->paramsComplete);
  TEST_ASSERT_EQUAL_STRING(";W2,;S4,PRESETS\n", r.s0.sent.back().c_str());  // still waiting
  // And with nothing in flight, a stray reply goes nowhere.
  r.rx("OK,PRESETS", 2720);
  r.rx("OK,PARAMS", 2730);
  r.links.tick(10000);
  r.rx("OK,SAVE", 10010);
}

void test_wcb_board_at_the_wrong_route_is_reported() {
  WcbRig r;
  r.links.tick(100);
  // The board at S3 has its jumper set for circuit 2.
  r.rx("INFO,2,62,0.3.1,1.1,0A0B0C0D0E0F", 150);
  TEST_ASSERT_EQUAL(2, r.links.wcbWrongCircuit(1));
  TEST_ASSERT_EQUAL(0, r.links.wcbWrongCircuit(2));
  TEST_ASSERT_EQUAL(0, r.links.wcbWrongCircuit(7));
  r.links.tick(200);
  TEST_ASSERT_FALSE(r.links.requestParams(1));
  // It's asked again later; set right, it's taken.
  r.links.tick(2200);
  TEST_ASSERT_EQUAL_STRING(";S3,INFO\n", r.s0.sent.back().c_str());
  r.rx("INFO,1,61,0.3.1,1.1,F4122E9A3C10", 2250);
  TEST_ASSERT_EQUAL(0, r.links.wcbWrongCircuit(1));
  TEST_ASSERT_TRUE(r.links.requestParams(1));
}

void test_wcb_other_traffic_is_ignored() {
  WcbRig r;
  const char *noise = ":PP100\rhello\r\r$DPS,S,1,oops*00\r";
  r.links.feedWcb(noise, strlen(noise), 100);
  TEST_ASSERT_EQUAL(1u, r.links.badLines(1));  // only the broken $DPS line
  TEST_ASSERT_EQUAL(1u, r.links.badLines(2));  // one stream, one count
  // A board behind a WCB has no port of its own to feed.
  std::string s = frame("S,1,5000,24100,23950,-850,64,0001");
  r.links.feed(1, s.data(), s.size(), 100);
  TEST_ASSERT_FALSE(r.sys.model().online(1, 100));
  // A status line for a circuit with no WCB slot is dropped.
  r.links.attach(2, nullptr);
  r.rx("S,2,5000,24100,23950,-850,64,0001", 110);
  TEST_ASSERT_FALSE(r.sys.model().online(2, 110));
}

void test_wcb_board_never_follows_or_sets_a_baud() {
  WcbRig r;
  r.verifyBoth(100);
  TEST_ASSERT_NOT_NULL(r.links.paramRefusal(1, "serial_baud"));
  TEST_ASSERT_NOT_NULL(r.sys.manager().paramRefusal(2, "SERIAL_BAUD"));
  TEST_ASSERT_NULL(r.links.paramRefusal(1, "OC_LIMIT_A"));
  TEST_ASSERT_NULL(r.links.paramRefusal(1, nullptr));
  TEST_ASSERT_NULL(r.links.paramRefusal(3, "SERIAL_BAUD"));
  r.rx("OK,PRESETS", 110);
  r.rx("PARAM,SERIAL_BAUD,57600,115200,9600,1000000", 120);
  TEST_ASSERT_TRUE(r.s0.bauds.empty());
  // A board on its own port is free to.
  Rig own;
  TEST_ASSERT_NULL(own.links.paramRefusal(1, "SERIAL_BAUD"));
}

void test_wcb_quiet_board_is_asked_who_it_is_again() {
  WcbRig r;
  r.verifyBoth(100);
  r.rx("OK,PRESETS", 110);
  r.rx("OK,PARAMS", 120);
  r.links.tick(5000);  // both quiet past kOfflineMs; board 2's PARAMS goes out
  TEST_ASSERT_FALSE(r.links.requestParams(1));
  r.links.tick(5000 + DpsSerialLinks::kWcbReplyTimeoutMs);  // ...unanswered
  TEST_ASSERT_EQUAL_STRING(";S3,INFO\n", r.s0.sent.back().c_str());
}

void test_wcb_detached_slot_lets_the_other_go() {
  WcbRig r;
  r.links.tick(100);  // board 1's INFO in flight, board 2's waiting
  r.links.attach(1, nullptr);
  TEST_ASSERT_EQUAL_STRING(";W2,;S4,INFO\n", r.s0.sent.back().c_str());
  TEST_ASSERT_FALSE(r.links.viaWcb(1));
  // An invalid route detaches too.
  r.links.attachWcb(2, &r.s0, WcbRoute());
  TEST_ASSERT_FALSE(r.links.attached(2));
}

void test_wcb_defaults_then_save() {
  WcbRig r;
  r.verifyBoth(100);
  r.rx("OK,PRESETS", 110);
  r.rx("OK,PARAMS", 120);
  r.rx("OK,PRESETS", 130);
  r.rx("OK,PARAMS", 140);
  TEST_ASSERT_TRUE(r.sys.manager().startReset(2, 200));
  TEST_ASSERT_EQUAL_STRING(";W2,;S4,DEFAULTS\n", r.s0.sent.back().c_str());
  r.rx("OK,DEFAULTS", 210);
  TEST_ASSERT_EQUAL_STRING(";W2,;S4,SAVE\n", r.s0.sent.back().c_str());
  TEST_ASSERT_TRUE(r.s0.bauds.empty());
  r.rx("OK,SAVE", 220);
  TEST_ASSERT_EQUAL((int)OpState::kDone, (int)r.sys.manager().op(2).state);
}

void test_wcb_queue_full_and_send_failure() {
  WcbRig r;
  r.verifyBoth(100);  // board 1's PRESETS in flight; both boards' other reads waiting
  int queued = 0;
  while (r.links.requestCatalog(1)) queued++;
  TEST_ASSERT_EQUAL(DpsSerialLinks::kWcbQueue - 3, queued);
  // A write that fails moves on to the next request.
  WcbRig f;
  f.verifyBoth(100);
  f.s0.fail = true;
  f.rx("OK,PRESETS", 110);
  f.s0.fail = false;
  TEST_ASSERT_TRUE(f.links.requestCatalog(2));
  TEST_ASSERT_EQUAL_STRING(";W2,;S4,PRESETS\n", f.s0.sent.back().c_str());
}

// ---- Over the WCB mesh -----------------------------------------------------------

void test_wcb_mesh_wrap_and_payload() {
  WcbRoute r;
  parseWcbRoute("W2S3", &r);
  char buf[48];
  TEST_ASSERT_TRUE(wrapForWcbMesh(buf, sizeof(buf), r, "SET OC_LIMIT_A 35\n"));
  TEST_ASSERT_EQUAL_STRING(";S3,SET OC_LIMIT_A 35", buf);
  TEST_ASSERT_FALSE(wrapForWcbMesh(buf, 6, r, "SAVE\n"));
  TEST_ASSERT_FALSE(wrapForWcbMesh(buf, sizeof(buf), WcbRoute(), "SAVE\n"));

  TEST_ASSERT_EQUAL_STRING("$DPS,OK,SAVE*42", wcbMeshPayload(";S1$DPS,OK,SAVE*42"));
  TEST_ASSERT_EQUAL_STRING("$DPS,OK,SAVE*42", wcbMeshPayload(";s2,$DPS,OK,SAVE*42"));
  const char *notOurs[] = {"", ";S", ";S1", ";S1:PP100", ";W2,;S1$DPS,x", "S1$DPS,x", ";Sx$DPS,x", "$DPS,OK,SAVE*42"};
  for (const char *c : notOurs) TEST_ASSERT_NULL_MESSAGE(wcbMeshPayload(c), c);
  TEST_ASSERT_NULL(wcbMeshPayload(nullptr));
}

struct FakeMesh : WcbMeshTx {
  bool up = true;
  bool fail = false;
  std::vector<std::pair<int, std::string>> sent;
  bool live() const override { return up; }
  bool send(uint8_t wcb, const char *command) override {
    if (fail) return false;
    sent.push_back({wcb, command});
    return true;
  }
};

// Board 1 on the wired WCB's S3, board 2 on WCB 2's S4, and Amidala on the
// mesh.
struct MeshRig : WcbRig {
  FakeMesh mesh;
  MeshRig() { links.setMesh(&mesh); }
  // As WCB `from` sends it over the mesh to Amidala's port 1.
  bool rxMesh(uint8_t from, const char *body, uint32_t now) {
    std::string s = frame(body);
    s.resize(s.size() - 2);
    return links.feedWcbMesh(from, (";S1" + s).c_str(), now);
  }
};

void test_wcb_mesh_sends_to_another_wcb_directly() {
  MeshRig r;
  TEST_ASSERT_FALSE(r.links.viaMesh(1));  // the wired WCB's own port
  TEST_ASSERT_TRUE(r.links.viaMesh(2));
  TEST_ASSERT_FALSE(r.links.viaMesh(3));
  r.links.tick(100);
  TEST_ASSERT_EQUAL_STRING(";S3,INFO\n", r.s0.sent.back().c_str());  // board 1: Serial 0
  r.rx("INFO,1,61,0.3.1,1.1,F4122E9A3C10", 110);
  TEST_ASSERT_EQUAL(1, (int)r.mesh.sent.size());  // board 2: straight to WCB 2
  TEST_ASSERT_EQUAL(2, r.mesh.sent[0].first);
  TEST_ASSERT_EQUAL_STRING(";S4,INFO", r.mesh.sent[0].second.c_str());
  TEST_ASSERT_EQUAL(1, (int)r.s0.sent.size());

  // Its reply comes back over the mesh, from WCB 2.
  TEST_ASSERT_TRUE(r.rxMesh(2, "INFO,2,62,0.3.1,1.1,0A0B0C0D0E0F", 120));
  r.links.tick(130);
  r.rx("OK,PRESETS", 140);
  r.rx("OK,PARAMS", 150);
  TEST_ASSERT_EQUAL_STRING(";S4,PRESETS", r.mesh.sent.back().second.c_str());
  TEST_ASSERT_TRUE(r.rxMesh(2, "P,0,1,3,LIION,5,20500,16000,Tool pack", 160));
  TEST_ASSERT_EQUAL(1, r.sys.model().circuit(2)->presetCount);
  // Status over the mesh counts as the board being there.
  TEST_ASSERT_TRUE(r.rxMesh(2, "S,2,6000,19400,19300,6200,64,0001", 170));
  TEST_ASSERT_TRUE(r.sys.model().onlineVia(2, LinkType::kSerial, 170));
  // Other mesh traffic isn't the board's.
  TEST_ASSERT_FALSE(r.links.feedWcbMesh(2, ":PP100", 180));
}

void test_wcb_mesh_reply_from_another_wcb_isnt_the_boards() {
  MeshRig r;
  r.links.tick(100);
  r.rx("INFO,1,61,0.3.1,1.1,F4122E9A3C10", 110);  // board 2's INFO goes to WCB 2
  // An INFO for circuit 2 from WCB 3 doesn't answer it.
  r.rxMesh(3, "INFO,2,62,0.3.1,1.1,0A0B0C0D0E0F", 120);
  TEST_ASSERT_FALSE(r.links.requestParams(2));
  TEST_ASSERT_EQUAL(0, r.links.wcbWrongCircuit(2));
  r.rxMesh(2, "INFO,2,62,0.3.1,1.1,0A0B0C0D0E0F", 130);
  TEST_ASSERT_TRUE(r.links.requestParams(2));  // goes at once, to WCB 2
  TEST_ASSERT_EQUAL_STRING(";S4,PARAMS", r.mesh.sent.back().second.c_str());
  r.rxMesh(3, "OK,PARAMS", 140);  // from the wrong WCB: still waiting
  TEST_ASSERT_FALSE(r.sys.model().circuit(2)->paramsComplete);
  // Through Serial 0 the sender is unknown, so a reply there still counts.
  r.rx("OK,PARAMS", 150);
  TEST_ASSERT_TRUE(r.sys.model().circuit(2)->paramsComplete);
}

void test_wcb_mesh_down_goes_through_serial_0() {
  MeshRig r;
  r.mesh.up = false;
  TEST_ASSERT_FALSE(r.links.viaMesh(2));
  r.links.tick(100);
  r.rx("INFO,1,61,0.3.1,1.1,F4122E9A3C10", 110);
  TEST_ASSERT_EQUAL_STRING(";W2,;S4,INFO\n", r.s0.sent.back().c_str());
  TEST_ASSERT_TRUE(r.mesh.sent.empty());
  // A send the mesh refuses moves on to the next request.
  r.mesh.up = true;
  r.mesh.fail = true;
  r.rx("INFO,2,62,0.3.1,1.1,0A0B0C0D0E0F", 120);
  r.links.tick(130);  // board 1's PRESETS (Serial 0), PARAMS, then board 2's
  r.rx("OK,PRESETS", 140);
  r.rx("OK,PARAMS", 150);  // board 2's PRESETS and PARAMS both refused
  TEST_ASSERT_TRUE(r.mesh.sent.empty());
  r.mesh.fail = false;
  TEST_ASSERT_TRUE(r.links.requestCatalog(2));
  TEST_ASSERT_EQUAL_STRING(";S4,PRESETS", r.mesh.sent.back().second.c_str());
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
  RUN_TEST(test_wcb_routes_parse_format_and_wrap);
  RUN_TEST(test_wcb_board_must_answer_info_before_anything_else);
  RUN_TEST(test_wcb_replies_go_to_the_board_asked);
  RUN_TEST(test_wcb_late_reply_isnt_credited_to_the_next_board);
  RUN_TEST(test_wcb_board_at_the_wrong_route_is_reported);
  RUN_TEST(test_wcb_other_traffic_is_ignored);
  RUN_TEST(test_wcb_board_never_follows_or_sets_a_baud);
  RUN_TEST(test_wcb_quiet_board_is_asked_who_it_is_again);
  RUN_TEST(test_wcb_detached_slot_lets_the_other_go);
  RUN_TEST(test_wcb_defaults_then_save);
  RUN_TEST(test_wcb_queue_full_and_send_failure);
  RUN_TEST(test_wcb_mesh_wrap_and_payload);
  RUN_TEST(test_wcb_mesh_sends_to_another_wcb_directly);
  RUN_TEST(test_wcb_mesh_reply_from_another_wcb_isnt_the_boards);
  RUN_TEST(test_wcb_mesh_down_goes_through_serial_0);
  return UNITY_END();
}
