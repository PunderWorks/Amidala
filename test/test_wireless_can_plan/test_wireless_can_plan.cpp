// Tests for which bus runs and what the air does (wireless_can_plan.h).
#include <initializer_list>

#include "can/wireless_can_plan.h"
#include <unity.h>

using wcan::AirSettings;
using wcan::AirSupervisor;
using wcan::Hold;
using wcan::Mode;
using wcan::Plan;
using wcan::PlanInput;

void setUp() {}
void tearDown() {}

static PlanInput ready(Mode m) {
  PlanInput in;
  in.can = true;
  in.enabled = true;
  in.mode = m;
  in.netSet = true;
  in.keySet = true;
  return in;
}

void test_can_off_runs_nothing() {
  PlanInput in = ready(Mode::kGateway);
  in.can = false;
  Plan p = wcan::plan(in);
  TEST_ASSERT_FALSE(p.wire);
  TEST_ASSERT_FALSE(p.air);
  TEST_ASSERT_FALSE(p.nodeOnAir);
  TEST_ASSERT_EQUAL(Hold::kNoCan, p.hold);
  in.enabled = false;
  TEST_ASSERT_EQUAL(Hold::kOff, wcan::plan(in).hold);
}

void test_wirelesscan_off_leaves_the_wire_as_it_was() {
  PlanInput in = ready(Mode::kGateway);
  in.enabled = false;
  Plan p = wcan::plan(in);
  TEST_ASSERT_TRUE(p.wire);
  TEST_ASSERT_FALSE(p.air);
  TEST_ASSERT_FALSE(p.nodeOnAir);
  TEST_ASSERT_EQUAL(Hold::kOff, p.hold);
}

void test_each_missing_piece_holds_the_air_and_keeps_the_wire() {
  PlanInput in = ready(Mode::kNode);
  in.netSet = false;
  TEST_ASSERT_EQUAL(Hold::kNoNetwork, wcan::plan(in).hold);
  in = ready(Mode::kNode);
  in.keySet = false;
  TEST_ASSERT_EQUAL(Hold::kNoKey, wcan::plan(in).hold);
  in = ready(Mode::kNode);
  in.wcbRunning = true;
  Plan p = wcan::plan(in);
  TEST_ASSERT_EQUAL(Hold::kWcbRunning, p.hold);
  TEST_ASSERT_TRUE(p.wire);  // the body bus keeps working meanwhile
  TEST_ASSERT_FALSE(p.air);
  TEST_ASSERT_FALSE(p.nodeOnAir);
  TEST_ASSERT_TRUE(strlen(wcan::holdText(p.hold)) > 0);
}

void test_monitor_listens_beside_the_wire() {
  Plan p = wcan::plan(ready(Mode::kMonitor));
  TEST_ASSERT_TRUE(p.wire);
  TEST_ASSERT_TRUE(p.air);
  TEST_ASSERT_EQUAL(Mode::kMonitor, p.mode);
  TEST_ASSERT_FALSE(p.nodeOnAir);
  TEST_ASSERT_EQUAL(Hold::kNone, p.hold);
}

void test_node_mode_drops_the_wire_and_puts_the_node_on_the_air() {
  Plan p = wcan::plan(ready(Mode::kNode));
  TEST_ASSERT_FALSE(p.wire);
  TEST_ASSERT_TRUE(p.air);
  TEST_ASSERT_TRUE(p.nodeOnAir);
}

void test_gateway_hands_the_driver_to_the_air() {
  // WirelessCan takes TWAI itself in gateway mode, so Esp32TwaiBus must not
  // run alongside it.
  Plan p = wcan::plan(ready(Mode::kGateway));
  TEST_ASSERT_FALSE(p.wire);
  TEST_ASSERT_TRUE(p.air);
  TEST_ASSERT_TRUE(p.nodeOnAir);
}

// A gateway (or node) whose start failed mustn't leave Amidala on no bus:
// the wire runs as if WirelessCAN were off, and the node stays on it.
void test_a_failed_air_falls_back_to_the_wire() {
  for (Mode m : {Mode::kGateway, Mode::kNode, Mode::kMonitor}) {
    PlanInput in = ready(m);
    in.airFailed = true;
    Plan p = wcan::plan(in);
    TEST_ASSERT_TRUE(p.wire);
    TEST_ASSERT_FALSE(p.nodeOnAir);
    TEST_ASSERT_TRUE(p.air);  // still wanted: the supervisor keeps the failure latched
    TEST_ASSERT_EQUAL(Hold::kNone, p.hold);
  }
  // Without the failure, a gateway still takes the driver.
  TEST_ASSERT_FALSE(wcan::plan(ready(Mode::kGateway)).wire);
}

static AirSettings settings(Mode m, uint32_t net, uint8_t keyByte, uint8_t node = 10) {
  AirSettings s;
  s.mode = m;
  s.net = net;
  memset(s.key, keyByte, sizeof s.key);
  s.nodeId = node;
  return s;
}

void test_supervisor_starts_once_and_stops_once() {
  AirSupervisor sup;
  AirSettings s = settings(Mode::kGateway, 0x1234, 7);
  TEST_ASSERT_EQUAL(AirSupervisor::Step::kNone, sup.next(false, s));
  TEST_ASSERT_EQUAL(AirSupervisor::Step::kStart, sup.next(true, s));
  sup.started(s, true);
  TEST_ASSERT_TRUE(sup.active());
  TEST_ASSERT_FALSE(sup.failed());
  TEST_ASSERT_EQUAL(AirSupervisor::Step::kNone, sup.next(true, s));
  TEST_ASSERT_EQUAL(AirSupervisor::Step::kStop, sup.next(false, s));
  sup.stopped();
  TEST_ASSERT_EQUAL(AirSupervisor::Step::kNone, sup.next(false, s));
}

void test_supervisor_restarts_on_any_settings_change() {
  AirSupervisor sup;
  AirSettings s = settings(Mode::kGateway, 0x1234, 7);
  sup.started(s, true);
  TEST_ASSERT_EQUAL(AirSupervisor::Step::kRestart, sup.next(true, settings(Mode::kNode, 0x1234, 7)));
  TEST_ASSERT_EQUAL(AirSupervisor::Step::kRestart, sup.next(true, settings(Mode::kGateway, 0x1235, 7)));
  TEST_ASSERT_EQUAL(AirSupervisor::Step::kRestart, sup.next(true, settings(Mode::kGateway, 0x1234, 8)));
  TEST_ASSERT_EQUAL(AirSupervisor::Step::kRestart, sup.next(true, settings(Mode::kGateway, 0x1234, 7, 11)));
  AirSettings oneByte = s;
  oneByte.key[15] ^= 1;
  TEST_ASSERT_EQUAL(AirSupervisor::Step::kRestart, sup.next(true, oneByte));
}

void test_a_failed_start_waits_for_a_change_instead_of_retrying_every_loop() {
  AirSupervisor sup;
  AirSettings s = settings(Mode::kGateway, 0x1234, 7);
  sup.started(s, false);
  TEST_ASSERT_TRUE(sup.failed());
  TEST_ASSERT_EQUAL(AirSupervisor::Step::kNone, sup.next(true, s));
  // A new key, say, is worth another try.
  TEST_ASSERT_EQUAL(AirSupervisor::Step::kRestart, sup.next(true, settings(Mode::kGateway, 0x1234, 9)));
  // And turning it off clears the failure, so on again tries again.
  TEST_ASSERT_EQUAL(AirSupervisor::Step::kStop, sup.next(false, s));
  sup.stopped();
  TEST_ASSERT_FALSE(sup.failed());
  TEST_ASSERT_EQUAL(AirSupervisor::Step::kStart, sup.next(true, s));
}

int main() {
  UNITY_BEGIN();
  RUN_TEST(test_can_off_runs_nothing);
  RUN_TEST(test_wirelesscan_off_leaves_the_wire_as_it_was);
  RUN_TEST(test_each_missing_piece_holds_the_air_and_keeps_the_wire);
  RUN_TEST(test_monitor_listens_beside_the_wire);
  RUN_TEST(test_node_mode_drops_the_wire_and_puts_the_node_on_the_air);
  RUN_TEST(test_gateway_hands_the_driver_to_the_air);
  RUN_TEST(test_a_failed_air_falls_back_to_the_wire);
  RUN_TEST(test_supervisor_starts_once_and_stops_once);
  RUN_TEST(test_supervisor_restarts_on_any_settings_change);
  RUN_TEST(test_a_failed_start_waits_for_a_change_instead_of_retrying_every_loop);
  return UNITY_END();
}
