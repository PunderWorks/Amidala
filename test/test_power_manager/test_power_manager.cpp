// test_power_manager.cpp
// Tests for include/power_manager.h -- the save / set-parameter / cutoff /
// restore operations the Power page runs on a DroidPowerSense board, over a
// fake PowerLink.

#include "power/power_manager.h"
#include <string>
#include <vector>
#include <unity.h>

using namespace dps;

void setUp(void) {}
void tearDown(void) {}

class FakeLink : public PowerLink {
public:
  explicit FakeLink(LinkType t) : fType(t) {}
  LinkType type() const override { return fType; }
  bool requestCatalog(uint8_t id) override { return log("catalog", id); }
  bool requestParams(uint8_t id) override { return log("params", id); }
  bool setParam(uint8_t id, const char *name, double value) override {
    char buf[64];
    snprintf(buf, sizeof(buf), "set %s=%g", name, value);
    return log(buf, id);
  }
  bool saveParams(uint8_t id) override { return log("save", id); }
  bool command(uint8_t id, BoardCommand cmd) override {
    return log(cmd == BoardCommand::kCutoff ? "cutoff" : "restore", id);
  }
  bool resetParams(uint8_t id) override { return log("defaults", id); }
  bool restart(uint8_t id) override { return log("reboot", id); }

  std::vector<std::string> sent;
  uint8_t lastId = 0;
  bool accept = true;

private:
  bool log(const char *what, uint8_t id) {
    if (!accept) return false;
    sent.push_back(what);
    lastId = id;
    return true;
  }
  LinkType fType;
};

static void seeOn(PowerModel &m, uint8_t circuit, LinkRef link, uint32_t now, int32_t presetId = 0) {
  Reading r;
  r.circuit = circuit;
  r.presetId = presetId;
  m.apply(r, link, now);
}

static const LinkRef kCan61 = {LinkType::kCan, 61};
static const LinkRef kSerial2 = {LinkType::kSerial, 2};

void test_save_runs_preset_capacity_save_confirm() {
  PowerModel m;
  PowerManager mgr(m);
  FakeLink can(LinkType::kCan);
  mgr.addLink(&can);
  seeOn(m, 1, kCan61, 1000);

  TEST_ASSERT_TRUE(mgr.startSave(1, 3, 5000, 1000));
  TEST_ASSERT_TRUE(mgr.busy(1));
  TEST_ASSERT_EQUAL_STRING("set BATT_PRESET=3", can.sent.back().c_str());
  TEST_ASSERT_EQUAL(61, can.lastId);

  mgr.onSetParamReply(1, "BATT_PRESET", true, nullptr, 1100);
  TEST_ASSERT_EQUAL_STRING("set BATT_CAPACITY_MAH=5000", can.sent.back().c_str());
  mgr.onSetParamReply(1, "BATT_CAPACITY_MAH", true, nullptr, 1200);
  TEST_ASSERT_EQUAL_STRING("save", can.sent.back().c_str());
  mgr.onSaveReply(1, true, nullptr, 1300);
  TEST_ASSERT_TRUE(mgr.busy(1));  // waiting for the board to show preset 3

  seeOn(m, 1, kCan61, 1400, 3);
  mgr.tick(1400);
  TEST_ASSERT_EQUAL((int)OpState::kDone, (int)mgr.op(1).state);
  TEST_ASSERT_EQUAL((int)OpKind::kSave, (int)mgr.op(1).kind);
  TEST_ASSERT_EQUAL_STRING("saved and confirmed", mgr.op(1).detail);
}

void test_save_without_capacity_skips_that_step() {
  PowerModel m;
  PowerManager mgr(m);
  FakeLink serial(LinkType::kSerial);
  mgr.addLink(&serial);
  seeOn(m, 2, kSerial2, 0);
  mgr.startSave(2, 1, -1, 0);
  mgr.onSetParamReply(2, "BATT_PRESET", true, nullptr, 10);
  TEST_ASSERT_EQUAL_STRING("save", serial.sent.back().c_str());
  TEST_ASSERT_EQUAL(2, serial.lastId);
}

// By default a link refuses nothing.
void test_links_refuse_no_parameter_by_default() {
  PowerModel m;
  PowerManager mgr(m);
  FakeLink serial(LinkType::kSerial);
  mgr.addLink(&serial);
  TEST_ASSERT_NULL(mgr.paramRefusal(1, "SERIAL_BAUD"));
}

void test_save_confirms_at_once_if_preset_already_reported() {
  PowerModel m;
  PowerManager mgr(m);
  FakeLink can(LinkType::kCan);
  mgr.addLink(&can);
  seeOn(m, 1, kCan61, 0);
  mgr.startSave(1, 2, -1, 0);
  seeOn(m, 1, kCan61, 5, 2);  // PRESET_CHANGED telemetry beat the SAVE reply
  mgr.onSetParamReply(1, "BATT_PRESET", true, nullptr, 10);
  mgr.onSaveReply(1, true, nullptr, 20);
  TEST_ASSERT_EQUAL((int)OpState::kDone, (int)mgr.op(1).state);
}

void test_save_fails_if_preset_never_confirmed() {
  PowerModel m;
  PowerManager mgr(m);
  FakeLink can(LinkType::kCan);
  mgr.addLink(&can);
  seeOn(m, 1, kCan61, 0);
  mgr.startSave(1, 4, -1, 0);
  mgr.onSetParamReply(1, "BATT_PRESET", true, nullptr, 10);
  mgr.onSaveReply(1, true, nullptr, 20);
  seeOn(m, 1, kCan61, 2000, 0);
  mgr.tick(3019);
  TEST_ASSERT_TRUE(mgr.busy(1));
  mgr.tick(3020);
  TEST_ASSERT_EQUAL((int)OpState::kFailed, (int)mgr.op(1).state);
  TEST_ASSERT_EQUAL_STRING("confirm: no reply", mgr.op(1).detail);
}

void test_refused_parameter_fails_with_board_reason() {
  PowerModel m;
  PowerManager mgr(m);
  FakeLink serial(LinkType::kSerial);
  mgr.addLink(&serial);
  seeOn(m, 1, {LinkType::kSerial, 1}, 0);
  mgr.startSave(1, 9, -1, 0);
  mgr.onSetParamReply(1, "BATT_PRESET", false, "RANGE", 10);
  TEST_ASSERT_EQUAL((int)OpState::kFailed, (int)mgr.op(1).state);
  TEST_ASSERT_EQUAL_STRING("BATT_PRESET: RANGE", mgr.op(1).detail);
  TEST_ASSERT_FALSE(mgr.busy(1));
}

void test_save_reply_failure_and_empty_reason() {
  PowerModel m;
  PowerManager mgr(m);
  FakeLink can(LinkType::kCan);
  mgr.addLink(&can);
  seeOn(m, 1, kCan61, 0);
  mgr.startSave(1, 1, -1, 0);
  mgr.onSetParamReply(1, "BATT_PRESET", true, nullptr, 1);
  mgr.onSaveReply(1, false, "", 2);
  TEST_ASSERT_EQUAL_STRING("save: failed", mgr.op(1).detail);
}

void test_unexpected_replies_are_ignored() {
  PowerModel m;
  PowerManager mgr(m);
  FakeLink can(LinkType::kCan);
  mgr.addLink(&can);
  seeOn(m, 1, kCan61, 0);
  // Nothing running.
  mgr.onSetParamReply(1, "BATT_PRESET", true, nullptr, 0);
  mgr.onSaveReply(1, true, nullptr, 0);
  mgr.onCommandReply(1, true, false, nullptr);
  TEST_ASSERT_EQUAL((int)OpState::kIdle, (int)mgr.op(1).state);

  mgr.startSave(1, 1, 100, 0);
  mgr.onSetParamReply(1, "OC_LIMIT_A", true, nullptr, 1);         // wrong name
  mgr.onSetParamReply(1, nullptr, true, nullptr, 1);
  mgr.onSaveReply(1, true, nullptr, 1);                           // wrong step
  mgr.onCommandReply(1, true, false, nullptr);                    // wrong step
  mgr.onSetParamReply(2, "BATT_PRESET", true, nullptr, 1);        // other circuit
  mgr.onSetParamReply(9, "BATT_PRESET", true, nullptr, 1);
  TEST_ASSERT_EQUAL(1u, can.sent.size());
  TEST_ASSERT_TRUE(mgr.busy(1));
}

void test_one_operation_per_circuit_at_a_time() {
  PowerModel m;
  PowerManager mgr(m);
  FakeLink can(LinkType::kCan);
  mgr.addLink(&can);
  seeOn(m, 1, kCan61, 0);
  seeOn(m, 2, {LinkType::kCan, 62}, 0);
  TEST_ASSERT_TRUE(mgr.startSave(1, 1, -1, 0));
  TEST_ASSERT_FALSE(mgr.startCommand(1, BoardCommand::kCutoff, 0));
  TEST_ASSERT_TRUE(mgr.startCommand(2, BoardCommand::kCutoff, 0));
  TEST_ASSERT_EQUAL(62, can.lastId);
}

void test_cutoff_and_restore_commands() {
  PowerModel m;
  PowerManager mgr(m);
  FakeLink can(LinkType::kCan);
  mgr.addLink(&can);
  seeOn(m, 1, kCan61, 0);

  TEST_ASSERT_TRUE(mgr.startCommand(1, BoardCommand::kCutoff, 0));
  TEST_ASSERT_EQUAL((int)OpKind::kCutoff, (int)mgr.op(1).kind);
  TEST_ASSERT_EQUAL_STRING("cutoff", can.sent.back().c_str());
  mgr.onCommandReply(1, true, true, nullptr);
  TEST_ASSERT_EQUAL((int)OpState::kDone, (int)mgr.op(1).state);
  TEST_ASSERT_EQUAL_STRING("waiting for regen to end", mgr.op(1).detail);

  TEST_ASSERT_TRUE(mgr.startCommand(1, BoardCommand::kRestore, 10));
  TEST_ASSERT_EQUAL_STRING("restore", can.sent.back().c_str());
  mgr.onCommandReply(1, false, false, "REJECTED");
  TEST_ASSERT_EQUAL_STRING("restore: REJECTED", mgr.op(1).detail);

  TEST_ASSERT_TRUE(mgr.startCommand(1, BoardCommand::kRestore, 20));
  mgr.onCommandReply(1, true, false, nullptr);
  TEST_ASSERT_EQUAL_STRING("ok", mgr.op(1).detail);
}

void test_set_param_then_save() {
  PowerModel m;
  PowerManager mgr(m);
  FakeLink can(LinkType::kCan);
  mgr.addLink(&can);
  seeOn(m, 1, kCan61, 0);
  TEST_ASSERT_TRUE(mgr.startSetParam(1, "OC_LIMIT_A", 35.5, 0));
  TEST_ASSERT_EQUAL_STRING("set OC_LIMIT_A=35.5", can.sent.back().c_str());
  mgr.onSetParamReply(1, "OC_LIMIT_A", true, nullptr, 10);
  TEST_ASSERT_EQUAL_STRING("save", can.sent.back().c_str());
  mgr.onSaveReply(1, true, nullptr, 20);
  TEST_ASSERT_EQUAL((int)OpState::kDone, (int)mgr.op(1).state);
  TEST_ASSERT_EQUAL_STRING("saved", mgr.op(1).detail);
}

void test_set_param_rejects_bad_names() {
  PowerModel m;
  PowerManager mgr(m);
  FakeLink can(LinkType::kCan);
  mgr.addLink(&can);
  seeOn(m, 1, kCan61, 0);
  TEST_ASSERT_FALSE(mgr.startSetParam(1, nullptr, 1, 0));
  TEST_ASSERT_FALSE(mgr.startSetParam(1, "", 1, 0));
  TEST_ASSERT_FALSE(mgr.startSetParam(1, "A_NAME_THAT_IS_MUCH_TOO_LONG_FOR_DPS", 1, 0));
  TEST_ASSERT_EQUAL(0u, can.sent.size());
}

void test_offline_board_fails_at_once() {
  PowerModel m;
  PowerManager mgr(m);
  FakeLink can(LinkType::kCan);
  mgr.addLink(&can);
  TEST_ASSERT_FALSE(mgr.startCommand(1, BoardCommand::kRestore, 0));
  TEST_ASSERT_EQUAL((int)OpState::kFailed, (int)mgr.op(1).state);
  TEST_ASSERT_EQUAL_STRING("board offline", mgr.op(1).detail);

  // Seen once, then silent past the offline time.
  seeOn(m, 2, kCan61, 0);
  TEST_ASSERT_FALSE(mgr.startSave(2, 1, -1, 5000));
  TEST_ASSERT_FALSE(mgr.startSave(7, 1, -1, 0));
}

void test_board_seen_on_a_link_type_with_no_driver_fails() {
  PowerModel m;
  PowerManager mgr(m);  // no links registered
  seeOn(m, 1, kCan61, 0);
  TEST_ASSERT_FALSE(mgr.startCommand(1, BoardCommand::kCutoff, 0));
  TEST_ASSERT_EQUAL_STRING("board offline", mgr.op(1).detail);
}

void test_link_that_cant_send_fails() {
  PowerModel m;
  PowerManager mgr(m);
  FakeLink can(LinkType::kCan);
  can.accept = false;
  mgr.addLink(&can);
  seeOn(m, 1, kCan61, 0);
  TEST_ASSERT_FALSE(mgr.startCommand(1, BoardCommand::kCutoff, 0));
  TEST_ASSERT_EQUAL((int)OpState::kFailed, (int)mgr.op(1).state);
  TEST_ASSERT_EQUAL_STRING("command: couldn't send", mgr.op(1).detail);
}

void test_board_going_offline_mid_save_fails_the_next_step() {
  PowerModel m;
  PowerManager mgr(m);
  FakeLink can(LinkType::kCan);
  mgr.addLink(&can);
  seeOn(m, 1, kCan61, 0);
  mgr.startSave(1, 1, -1, 0);
  mgr.onSetParamReply(1, "BATT_PRESET", true, nullptr, 4000);
  TEST_ASSERT_EQUAL_STRING("save: board offline", mgr.op(1).detail);
}

void test_step_timeout() {
  PowerModel m;
  PowerManager mgr(m);
  FakeLink can(LinkType::kCan);
  mgr.addLink(&can);
  seeOn(m, 1, kCan61, 0);
  mgr.startCommand(1, BoardCommand::kCutoff, 100);
  mgr.tick(3099);
  TEST_ASSERT_TRUE(mgr.busy(1));
  mgr.tick(3100);
  TEST_ASSERT_EQUAL_STRING("command: no reply", mgr.op(1).detail);
}

void test_timeouts_name_the_step_that_stalled() {
  struct Case { int stage; const char *detail; };
  // stage 0: no reply to BATT_PRESET; 1: to BATT_CAPACITY_MAH; 2: to SAVE.
  const Case cases[] = {{0, "BATT_PRESET: no reply"}, {1, "BATT_CAPACITY_MAH: no reply"},
                        {2, "save: no reply"}};
  for (const Case &k : cases) {
    PowerModel m;
    PowerManager mgr(m);
    FakeLink can(LinkType::kCan);
    mgr.addLink(&can);
    seeOn(m, 1, kCan61, 0);
    mgr.startSave(1, 2, 1000, 0);
    if (k.stage >= 1) mgr.onSetParamReply(1, "BATT_PRESET", true, nullptr, 0);
    if (k.stage >= 2) mgr.onSetParamReply(1, "BATT_CAPACITY_MAH", true, nullptr, 0);
    mgr.tick(PowerManager::kStepTimeoutMs);
    TEST_ASSERT_EQUAL_STRING(k.detail, mgr.op(1).detail);
  }
  PowerModel m;
  PowerManager mgr(m);
  FakeLink can(LinkType::kCan);
  mgr.addLink(&can);
  seeOn(m, 1, kCan61, 0);
  mgr.startSetParam(1, "OC_LIMIT_A", 30, 0);
  mgr.tick(PowerManager::kStepTimeoutMs);
  TEST_ASSERT_EQUAL_STRING("parameter: no reply", mgr.op(1).detail);
}

void test_commands_prefer_can_over_serial() {
  PowerModel m;
  PowerManager mgr(m);
  FakeLink can(LinkType::kCan);
  FakeLink serial(LinkType::kSerial);
  mgr.addLink(&serial);
  mgr.addLink(&can);
  seeOn(m, 1, kSerial2, 0);
  seeOn(m, 1, kCan61, 0);
  mgr.startCommand(1, BoardCommand::kRestore, 0);
  TEST_ASSERT_EQUAL(1u, can.sent.size());
  TEST_ASSERT_EQUAL(0u, serial.sent.size());
}

void test_refresh_clears_and_requests_catalog_and_params() {
  PowerModel m;
  PowerManager mgr(m);
  FakeLink serial(LinkType::kSerial);
  mgr.addLink(&serial);
  TEST_ASSERT_FALSE(mgr.refresh(1, 0));
  seeOn(m, 1, kSerial2, 0);
  Preset p = {};
  p.id = 1;
  m.setPreset(1, 1, p);
  TEST_ASSERT_TRUE(mgr.refresh(1, 0));
  TEST_ASSERT_EQUAL(0, m.circuit(1)->presetCount);
  TEST_ASSERT_EQUAL(2u, serial.sent.size());
  TEST_ASSERT_EQUAL_STRING("catalog", serial.sent[0].c_str());
  TEST_ASSERT_EQUAL_STRING("params", serial.sent[1].c_str());
}

void test_names_and_invalid_circuit_op() {
  PowerModel m;
  PowerManager mgr(m);
  TEST_ASSERT_EQUAL((int)OpState::kIdle, (int)mgr.op(0).state);
  TEST_ASSERT_EQUAL_STRING("save", opKindName(OpKind::kSave));
  TEST_ASSERT_EQUAL_STRING("setparam", opKindName(OpKind::kSetParam));
  TEST_ASSERT_EQUAL_STRING("cutoff", opKindName(OpKind::kCutoff));
  TEST_ASSERT_EQUAL_STRING("restore", opKindName(OpKind::kRestore));
  TEST_ASSERT_EQUAL_STRING("none", opKindName(OpKind::kNone));
  TEST_ASSERT_EQUAL_STRING("running", opStateName(OpState::kRunning));
  TEST_ASSERT_EQUAL_STRING("done", opStateName(OpState::kDone));
  TEST_ASSERT_EQUAL_STRING("failed", opStateName(OpState::kFailed));
  TEST_ASSERT_EQUAL_STRING("idle", opStateName(OpState::kIdle));
  // Extra links past the limit are ignored, not overflowed.
  FakeLink a(LinkType::kCan), b(LinkType::kSerial), c(LinkType::kCan);
  mgr.addLink(&a);
  mgr.addLink(&b);
  mgr.addLink(&c);
  mgr.addLink(nullptr);
}


void test_reset_runs_and_rereads() {
  PowerModel m;
  PowerManager mgr(m);
  FakeLink can(LinkType::kCan);
  mgr.addLink(&can);
  seeOn(m, 1, kCan61, 1000);
  TEST_ASSERT_TRUE(mgr.startReset(1, 1000));
  TEST_ASSERT_EQUAL_STRING("defaults", can.sent.back().c_str());
  TEST_ASSERT_EQUAL((int)OpKind::kReset, (int)mgr.op(1).kind);
  mgr.onSaveReply(1, true, nullptr, 1050);  // not what it's waiting for
  TEST_ASSERT_TRUE(mgr.busy(1));
  mgr.onResetReply(1, true, nullptr, 1100);
  TEST_ASSERT_EQUAL((int)OpState::kDone, (int)mgr.op(1).state);
  TEST_ASSERT_EQUAL_STRING("defaults restored", mgr.op(1).detail);
  TEST_ASSERT_EQUAL_STRING("params", can.sent.back().c_str());  // read back
  mgr.onResetReply(1, true, nullptr, 1200);  // late: ignored
  TEST_ASSERT_EQUAL_STRING("defaults", opKindName(OpKind::kReset));
}

void test_reset_and_restart_failures() {
  PowerModel m;
  PowerManager mgr(m);
  FakeLink ser(LinkType::kSerial);
  mgr.addLink(&ser);
  seeOn(m, 1, kSerial2, 1000);
  TEST_ASSERT_TRUE(mgr.startReset(1, 1000));
  mgr.onResetReply(1, false, "FLASH", 1100);
  TEST_ASSERT_EQUAL_STRING("defaults: FLASH", mgr.op(1).detail);
  TEST_ASSERT_TRUE(mgr.startRestart(1, 1200));
  TEST_ASSERT_EQUAL_STRING("reboot", ser.sent.back().c_str());
  mgr.tick(1200 + PowerManager::kStepTimeoutMs);
  TEST_ASSERT_EQUAL_STRING("restart: no reply", mgr.op(1).detail);
  seeOn(m, 1, kSerial2, 5000);
  TEST_ASSERT_TRUE(mgr.startRestart(1, 5000));
  mgr.onRestartReply(1, false, nullptr);
  TEST_ASSERT_EQUAL_STRING("restart: failed", mgr.op(1).detail);
  ser.accept = false;
  TEST_ASSERT_FALSE(mgr.startReset(1, 5100));
  TEST_ASSERT_EQUAL_STRING("defaults: couldn't send", mgr.op(1).detail);
}

void test_restart() {
  PowerModel m;
  PowerManager mgr(m);
  FakeLink can(LinkType::kCan);
  mgr.addLink(&can);
  seeOn(m, 2, {LinkType::kCan, 62}, 1000);
  TEST_ASSERT_TRUE(mgr.startRestart(2, 1000));
  TEST_ASSERT_EQUAL(62, can.lastId);
  mgr.onResetReply(2, true, nullptr, 1050);  // not what it's waiting for
  TEST_ASSERT_TRUE(mgr.busy(2));
  mgr.onRestartReply(2, true, nullptr);
  TEST_ASSERT_EQUAL_STRING("restarting", mgr.op(2).detail);
  TEST_ASSERT_EQUAL_STRING("restart", opKindName(OpKind::kRestart));
}

int main(int, char **) {
  UNITY_BEGIN();
  RUN_TEST(test_save_runs_preset_capacity_save_confirm);
  RUN_TEST(test_save_without_capacity_skips_that_step);
  RUN_TEST(test_save_confirms_at_once_if_preset_already_reported);
  RUN_TEST(test_save_fails_if_preset_never_confirmed);
  RUN_TEST(test_refused_parameter_fails_with_board_reason);
  RUN_TEST(test_save_reply_failure_and_empty_reason);
  RUN_TEST(test_unexpected_replies_are_ignored);
  RUN_TEST(test_one_operation_per_circuit_at_a_time);
  RUN_TEST(test_cutoff_and_restore_commands);
  RUN_TEST(test_set_param_then_save);
  RUN_TEST(test_set_param_rejects_bad_names);
  RUN_TEST(test_offline_board_fails_at_once);
  RUN_TEST(test_board_seen_on_a_link_type_with_no_driver_fails);
  RUN_TEST(test_link_that_cant_send_fails);
  RUN_TEST(test_board_going_offline_mid_save_fails_the_next_step);
  RUN_TEST(test_step_timeout);
  RUN_TEST(test_timeouts_name_the_step_that_stalled);
  RUN_TEST(test_commands_prefer_can_over_serial);
  RUN_TEST(test_refresh_clears_and_requests_catalog_and_params);
  RUN_TEST(test_names_and_invalid_circuit_op);
  RUN_TEST(test_reset_runs_and_rereads);
  RUN_TEST(test_reset_and_restart_failures);
  RUN_TEST(test_restart);
  RUN_TEST(test_links_refuse_no_parameter_by_default);
  return UNITY_END();
}
