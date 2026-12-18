// Tests for Amidala's CAN motion permit (can_safety.h): which groups the
// MotorLock stops and why, a board's SafetyMonitor following the permit
// over a real node pair, and the permit's part of the Network page's JSON.
// The publisher's and monitor's own behaviour (rates, timeouts, who counts)
// is PunderCAN's and tested there.
#include <unity.h>
#include <string.h>
#include <string>
#include <vector>

#include "arduino_mock.h"
#include "can/can_safety.h"
#include "web/network_json.h"
#include "punder_can/safety.h"
#include "punder_can/static_node.h"

using namespace punder_can::safety;

void setUp() {}
void tearDown() {}

// ---- safetyPermitFrom -------------------------------------------------------

static void test_nothing_set_lets_everything_move() {
  MotorLock lock;
  SafetyPermit p = safetyPermitFrom(lock);
  TEST_ASSERT_EQUAL_UINT8(0, p.stopped);
  TEST_ASSERT_EQUAL_UINT8(can_safety::kReasonNone, p.reason);
}

static void test_an_estop_stops_every_group() {
  MotorLock lock;
  lock.setEstop(true);
  lock.setDomeMotorOff(true);
  lock.setPowerStopDrive(true);
  SafetyPermit p = safetyPermitFrom(lock);
  TEST_ASSERT_EQUAL_UINT8(kAll, p.stopped);
  TEST_ASSERT_EQUAL_UINT8(can_safety::kReasonEstop, p.reason);
}

static void test_a_power_stop_stops_its_groups_only() {
  MotorLock lock;
  lock.setPowerStopDrive(true);
  SafetyPermit p = safetyPermitFrom(lock);
  TEST_ASSERT_EQUAL_UINT8(kDrive, p.stopped);
  TEST_ASSERT_EQUAL_UINT8(can_safety::kReasonPower, p.reason);
  lock.setPowerStopDrive(false);
  lock.setPowerStopDome(true);
  p = safetyPermitFrom(lock);
  TEST_ASSERT_EQUAL_UINT8(kDome, p.stopped);
}

static void test_motors_switched_off_stop_drive_and_dome_separately() {
  MotorLock lock;
  lock.setDriveMotorsOff(true);
  SafetyPermit p = safetyPermitFrom(lock);
  TEST_ASSERT_EQUAL_UINT8(kDrive, p.stopped);
  TEST_ASSERT_EQUAL_UINT8(can_safety::kReasonMotorsOff, p.reason);
  lock.setDomeMotorOff(true);
  p = safetyPermitFrom(lock);
  TEST_ASSERT_EQUAL_UINT8(kDrive | kDome, p.stopped);
}

static void test_body_and_other_stop_only_on_an_estop() {
  MotorLock lock;
  lock.setDriveMotorsOff(true);
  lock.setDomeMotorOff(true);
  lock.setPowerStopDrive(true);
  lock.setPowerStopDome(true);
  SafetyPermit p = safetyPermitFrom(lock);
  TEST_ASSERT_EQUAL_UINT8(0, p.stopped & (kBody | kOther));
}

static void test_power_outranks_motors_off_as_the_reason() {
  MotorLock lock;
  lock.setDomeMotorOff(true);
  lock.setPowerStopDrive(true);
  SafetyPermit p = safetyPermitFrom(lock);
  TEST_ASSERT_EQUAL_UINT8(kDrive | kDome, p.stopped);
  TEST_ASSERT_EQUAL_UINT8(can_safety::kReasonPower, p.reason);
}

static void test_reason_names() {
  TEST_ASSERT_EQUAL_STRING("none", can_safety::reasonName(0));
  TEST_ASSERT_EQUAL_STRING("e-stop", can_safety::reasonName(1));
  TEST_ASSERT_EQUAL_STRING("remote lost", can_safety::reasonName(2));
  TEST_ASSERT_EQUAL_STRING("power", can_safety::reasonName(3));
  TEST_ASSERT_EQUAL_STRING("motors off", can_safety::reasonName(4));
  TEST_ASSERT_EQUAL_STRING("firmware update", can_safety::reasonName(5));
  TEST_ASSERT_EQUAL_STRING("unknown", can_safety::reasonName(99));
}

// ---- On a bus -----------------------------------------------------------------

struct Port : punder_can::CanBus {
  std::vector<CanardCANFrame> out;
  bool send(const CanardCANFrame &f) override {
    out.push_back(f);
    return true;
  }
};

// Amidala publishing from a MotorLock as the controller does, and a body
// board (node 30) that owns the body group.
struct Rig {
  punder_can::AmidalaNode amidala;
  punder_can::SmallNode board;
  punder_can::SafetyPublisher publisher;
  punder_can::SafetyMonitor monitor;
  MotorLock lock;
  Port pa, pb;
  bool amidalaUp = true;
  uint32_t now = 1000;

  Rig() {
    publisher.attach(amidala);
    TEST_ASSERT_TRUE(monitor.attach(board, 10, kBody | kOther));
    amidala.start(10, &pa, now);
    board.start(30, &pb, now);
    run(now + 3000);
  }

  void deliver(uint32_t t) {
    for (int guard = 0; guard < 100 && (!pa.out.empty() || !pb.out.empty()); guard++) {
      std::vector<CanardCANFrame> a, b;
      a.swap(pa.out);
      b.swap(pb.out);
      for (const CanardCANFrame &f : a) board.onFrame(f, t);
      for (const CanardCANFrame &f : b) amidala.onFrame(f, t);
    }
  }

  void run(uint32_t to) {
    for (uint32_t t = now + 10; t <= to; t += 10) {
      if (amidalaUp) {
        amidala.tick(t);
        SafetyPermit p = safetyPermitFrom(lock);  // AmidalaController::updateCanSafety()
        publisher.set(p.stopped, p.reason);
        publisher.tick(t);
      }
      board.tick(t);
      monitor.tick(t);
      deliver(t);
    }
    now = to;
  }
};

static void test_a_board_moves_once_it_hears_the_permit() {
  Rig r;
  TEST_ASSERT_TRUE(r.monitor.allowed(kBody, r.now));
  TEST_ASSERT_GREATER_THAN_UINT32(0, r.publisher.stats().sent);
}

static void test_an_estop_reaches_the_body_board_and_resume_clears_it() {
  Rig r;
  r.lock.setEstop(true);
  r.run(r.now + 20);
  TEST_ASSERT_FALSE(r.monitor.allowed(kBody, r.now));
  TEST_ASSERT_EQUAL_UINT8(can_safety::kReasonEstop, r.monitor.reason());
  r.lock.setEstop(false);
  r.run(r.now + 20);
  TEST_ASSERT_TRUE(r.monitor.allowed(kBody, r.now));
}

static void test_motors_off_doesnt_stop_the_body_board() {
  Rig r;
  r.lock.setDriveMotorsOff(true);
  r.lock.setDomeMotorOff(true);
  r.run(r.now + 200);
  TEST_ASSERT_TRUE(r.monitor.allowed(kBody, r.now));
}

static void test_the_board_stops_when_amidala_goes_quiet() {
  Rig r;
  r.amidalaUp = false;  // crashed, restarting, or CAN turned off
  r.run(r.now + punder_can::SafetyPublisher::kDefaultTimeoutMs + 100);
  TEST_ASSERT_FALSE(r.monitor.allowed(kBody, r.now));
  TEST_ASSERT_EQUAL_UINT8(kReasonNoPermit, r.monitor.reason());
}

// ---- JSON ---------------------------------------------------------------------

static bool has(const String &s, const char *needle) { return strstr(s.c_str(), needle) != nullptr; }

static void test_network_json_shows_the_permit() {
  Rig r;
  NetworkInfo info;
  info.enabled = true;
  info.safety = &r.publisher;
  String json = buildNetworkJson(r.amidala, info);
  TEST_ASSERT_TRUE(has(json, "\"safety\":{\"stopped\":[],\"reason\":\"none\",\"timeout_ms\":500,"));
  r.lock.setPowerStopDome(true);
  r.lock.setDriveMotorsOff(true);
  r.run(r.now + 20);
  json = buildNetworkJson(r.amidala, info);
  TEST_ASSERT_TRUE(has(json, "\"safety\":{\"stopped\":[\"drive\",\"dome\"],\"reason\":\"power\""));
  r.lock.setEstop(true);
  r.run(r.now + 20);
  json = buildNetworkJson(r.amidala, info);
  TEST_ASSERT_TRUE(has(json, "\"stopped\":[\"drive\",\"dome\",\"body\",\"other\"],\"reason\":\"e-stop\""));
}

static void test_network_json_without_a_publisher_has_no_safety() {
  Rig r;
  NetworkInfo info;
  info.enabled = true;
  TEST_ASSERT_FALSE(has(buildNetworkJson(r.amidala, info), "\"safety\""));
}

int main(int, char **) {
  UNITY_BEGIN();
  RUN_TEST(test_nothing_set_lets_everything_move);
  RUN_TEST(test_an_estop_stops_every_group);
  RUN_TEST(test_a_power_stop_stops_its_groups_only);
  RUN_TEST(test_motors_switched_off_stop_drive_and_dome_separately);
  RUN_TEST(test_body_and_other_stop_only_on_an_estop);
  RUN_TEST(test_power_outranks_motors_off_as_the_reason);
  RUN_TEST(test_reason_names);
  RUN_TEST(test_a_board_moves_once_it_hears_the_permit);
  RUN_TEST(test_an_estop_reaches_the_body_board_and_resume_clears_it);
  RUN_TEST(test_motors_off_doesnt_stop_the_body_board);
  RUN_TEST(test_the_board_stops_when_amidala_goes_quiet);
  RUN_TEST(test_network_json_shows_the_permit);
  RUN_TEST(test_network_json_without_a_publisher_has_no_safety);
  return UNITY_END();
}
