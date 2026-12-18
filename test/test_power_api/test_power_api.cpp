// test_power_api.cpp
// Tests for include/power_api.h -- validating and starting the Power page's
// POST /api/power requests.

#include "power/power_api.h"
#include <string.h>
#include <string>
#include <vector>
#include <unity.h>

using namespace dps;

void setUp(void) {}
void tearDown(void) {}

class RecordingLink : public PowerLink {
public:
  LinkType type() const override { return LinkType::kSerial; }
  bool requestCatalog(uint8_t) override { sent.push_back("catalog"); return true; }
  bool requestParams(uint8_t) override { sent.push_back("params"); return true; }
  bool setParam(uint8_t, const char *name, double value) override {
    char buf[64];
    snprintf(buf, sizeof(buf), "set %s=%g", name, value);
    sent.push_back(buf);
    return true;
  }
  bool saveParams(uint8_t) override { sent.push_back("save"); return true; }
  bool command(uint8_t, BoardCommand cmd) override {
    sent.push_back(cmd == BoardCommand::kCutoff ? "cutoff" : "restore");
    return true;
  }
  bool resetParams(uint8_t) override { sent.push_back("defaults"); return true; }
  bool restart(uint8_t) override { sent.push_back("reboot"); return true; }
  const char *paramRefusal(uint8_t circuit, const char *name) const override {
    return refuseBaud && circuit == 1 && strcmp(name, "SERIAL_BAUD") == 0 ? "no baud here" : nullptr;
  }
  bool refuseBaud = false;
  std::vector<std::string> sent;
};

struct Fixture {
  PowerSystem sys;
  RecordingLink link;
  Fixture() {
    sys.manager().addLink(&link);
    Reading r;
    r.circuit = 1;
    sys.ingest(r, {LinkType::kSerial, 1}, 0);
  }
  PowerApiResult req(const char *circuit, const char *op, const char *preset = "",
                     const char *capacity = "", const char *name = "", const char *value = "") {
    return handlePowerRequest(sys, circuit, op, preset, capacity, name, value, 0);
  }
};

void test_parse_helpers() {
  uint32_t u = 0;
  TEST_ASSERT_TRUE(parseUint("42", 100, &u));
  TEST_ASSERT_EQUAL(42, u);
  TEST_ASSERT_FALSE(parseUint("101", 100, &u));
  TEST_ASSERT_FALSE(parseUint("-1", 100, &u));
  TEST_ASSERT_FALSE(parseUint("4x", 100, &u));
  TEST_ASSERT_FALSE(parseUint("", 100, &u));
  TEST_ASSERT_FALSE(parseUint(nullptr, 100, &u));
  double d = 0;
  TEST_ASSERT_TRUE(parseNumber("35.5", &d));
  TEST_ASSERT_TRUE(d == 35.5);
  TEST_ASSERT_FALSE(parseNumber("nan", &d));
  TEST_ASSERT_FALSE(parseNumber("1.5V", &d));
  TEST_ASSERT_FALSE(parseNumber("", &d));
  TEST_ASSERT_FALSE(parseNumber(nullptr, &d));
}

void test_rejects_bad_circuit_and_op() {
  Fixture f;
  TEST_ASSERT_EQUAL(400, f.req("0", "cutoff").status);
  TEST_ASSERT_EQUAL(400, f.req("3", "cutoff").status);
  TEST_ASSERT_EQUAL(400, f.req("", "cutoff").status);
  TEST_ASSERT_EQUAL_STRING("bad circuit", f.req("x", "cutoff").text);
  TEST_ASSERT_EQUAL_STRING("missing op", f.req("1", "").text);
  TEST_ASSERT_EQUAL_STRING("missing op", handlePowerRequest(f.sys, "1", nullptr, "", "", "", "", 0).text);
  TEST_ASSERT_EQUAL_STRING("unknown op", f.req("1", "explode").text);
  TEST_ASSERT_EQUAL(0u, f.link.sent.size());
}

void test_save_with_and_without_capacity() {
  Fixture f;
  PowerApiResult r = f.req("1", "save", "3", "5000");
  TEST_ASSERT_EQUAL(200, r.status);
  TEST_ASSERT_EQUAL_STRING("set BATT_PRESET=3", f.link.sent.back().c_str());
  TEST_ASSERT_EQUAL(409, f.req("1", "save", "3").status);  // still running

  Fixture g;
  g.req("1", "save", "2", "");
  g.sys.manager().onSetParamReply(1, "BATT_PRESET", true, nullptr, 1);
  TEST_ASSERT_EQUAL_STRING("save", g.link.sent.back().c_str());
}

void test_save_validation() {
  Fixture f;
  TEST_ASSERT_EQUAL_STRING("bad preset", f.req("1", "save", "").text);
  TEST_ASSERT_EQUAL_STRING("bad preset", f.req("1", "save", "300").text);
  TEST_ASSERT_EQUAL_STRING("bad capacity", f.req("1", "save", "1", "200000").text);
  TEST_ASSERT_EQUAL_STRING("bad capacity", f.req("1", "save", "1", "-5").text);
  TEST_ASSERT_EQUAL(0u, f.link.sent.size());
}

void test_setparam() {
  Fixture f;
  TEST_ASSERT_EQUAL(200, f.req("1", "setparam", "", "", "OC_LIMIT_A", "35").status);
  TEST_ASSERT_EQUAL_STRING("set OC_LIMIT_A=35", f.link.sent.back().c_str());
  Fixture g;
  TEST_ASSERT_EQUAL_STRING("bad name", g.req("1", "setparam", "", "", "", "35").text);
  TEST_ASSERT_EQUAL_STRING("bad name",
                           g.req("1", "setparam", "", "", "THIS_NAME_IS_WAY_TOO_LONG_X", "1").text);
  TEST_ASSERT_EQUAL_STRING("bad value", g.req("1", "setparam", "", "", "OC_LIMIT_A", "lots").text);
}

void test_cutoff_restore_refresh() {
  Fixture f;
  TEST_ASSERT_EQUAL(200, f.req("1", "cutoff").status);
  TEST_ASSERT_EQUAL_STRING("cutoff", f.link.sent.back().c_str());
  f.sys.manager().onCommandReply(1, true, false, nullptr);
  TEST_ASSERT_EQUAL(200, f.req("1", "restore").status);
  TEST_ASSERT_EQUAL_STRING("restore", f.link.sent.back().c_str());
  // Refresh isn't an operation, so it runs even while one is pending.
  TEST_ASSERT_EQUAL(200, f.req("1", "refresh").status);
  TEST_ASSERT_EQUAL_STRING("params", f.link.sent.back().c_str());
}

void test_offline_board_reports_why() {
  Fixture f;
  PowerApiResult r = f.req("2", "cutoff");
  TEST_ASSERT_EQUAL(503, r.status);
  TEST_ASSERT_EQUAL_STRING("board offline", r.text);
  TEST_ASSERT_EQUAL(503, f.req("2", "refresh").status);
}


void test_defaults_and_reboot_ops() {
  Fixture f;
  TEST_ASSERT_EQUAL(200, f.req("1", "defaults").status);
  TEST_ASSERT_EQUAL_STRING("defaults", f.link.sent.back().c_str());
  f.sys.manager().onResetReply(1, true, nullptr, 0);
  TEST_ASSERT_EQUAL(200, f.req("1", "reboot").status);
  TEST_ASSERT_EQUAL_STRING("reboot", f.link.sent.back().c_str());
  TEST_ASSERT_EQUAL(409, f.req("1", "defaults").status);  // still busy
}

void test_can_node_id_clash_is_refused() {
  Fixture f;
  Reading r;
  r.circuit = 2;
  f.sys.ingest(r, {LinkType::kSerial, 2}, 0);
  PowerApiResult res = handlePowerRequest(f.sys, "1", "setparam", "", "", "CAN_NODE_ID", "62", 0, 10);
  TEST_ASSERT_EQUAL(409, res.status);
  TEST_ASSERT_EQUAL_STRING("the other power board uses that node ID", res.text);
  res = handlePowerRequest(f.sys, "1", "setparam", "", "", "CAN_NODE_ID", "10", 0, 10);
  TEST_ASSERT_EQUAL_STRING("Amidala uses that node ID", res.text);
  res = handlePowerRequest(f.sys, "1", "setparam", "", "", "CAN_NODE_ID", "20", 0, 10);
  TEST_ASSERT_EQUAL(200, res.status);
  TEST_ASSERT_EQUAL_STRING("set CAN_NODE_ID=20", f.link.sent.back().c_str());
}

// A link that can't let a parameter change (a board behind a WCB can't
// follow a new SERIAL_BAUD) refuses it before anything is sent.
void test_a_link_can_refuse_a_parameter() {
  Fixture f;
  f.link.refuseBaud = true;
  PowerApiResult res = f.req("1", "setparam", "", "", "SERIAL_BAUD", "57600");
  TEST_ASSERT_EQUAL(409, res.status);
  TEST_ASSERT_EQUAL_STRING("no baud here", res.text);
  TEST_ASSERT_TRUE(f.link.sent.empty());
  TEST_ASSERT_EQUAL(200, f.req("1", "setparam", "", "", "OC_LIMIT_A", "35").status);
}

int main(int, char **) {
  UNITY_BEGIN();
  RUN_TEST(test_parse_helpers);
  RUN_TEST(test_rejects_bad_circuit_and_op);
  RUN_TEST(test_save_with_and_without_capacity);
  RUN_TEST(test_save_validation);
  RUN_TEST(test_setparam);
  RUN_TEST(test_cutoff_restore_refresh);
  RUN_TEST(test_offline_board_reports_why);
  RUN_TEST(test_defaults_and_reboot_ops);
  RUN_TEST(test_can_node_id_clash_is_refused);
  RUN_TEST(test_a_link_can_refuse_a_parameter);
  return UNITY_END();
}
