// test_capi_axes.cpp
// Unit tests for capi_axes.h and Hub AXIS v1 integration.

#include <string>
#include <vector>
#include "arduino_mock.h"
#include "capi/capi_hub.h"
#include <unity.h>

void setUp(void) {}
void tearDown(void) {}

namespace cap = capabilities;

struct FakeTransport : capi_hub::Transport {
  bool main = true, mesh = true, stopped = false;
  std::vector<std::string> mainLines;
  std::vector<std::string> meshBroadcasts;
  std::vector<std::pair<uint8_t, std::string>> meshSends;

  static std::string body(const char *line) {
    size_t n = 0;
    cap::checkChecksum(line, strlen(line), n);
    return std::string(line, n);
  }
  bool motionStopped() override { return stopped; }
  bool mainReady() override { return main; }
  void writeMain(const char *line) override { mainLines.push_back(body(line)); }
  bool meshReady() override { return mesh; }
  bool meshBroadcast(const char *line) override {
    meshBroadcasts.push_back(body(line));
    return true;
  }
  bool meshSend(uint8_t node, const char *line) override {
    meshSends.push_back(std::make_pair(node, body(line)));
    return true;
  }
  void clear() {
    mainLines.clear();
    meshBroadcasts.clear();
    meshSends.clear();
  }
};

static std::string signed_(const std::string &body) {
  char sum[3];
  cap::writeChecksum(body.c_str(), body.size(), sum);
  return body + std::string(sum, 3);
}

static std::string nonceOf(const std::string &who) { return who.substr(who.rfind(',') + 1); }

static void feedMainLine(capi_hub::Hub &hub, const std::string &line, uint32_t now) {
  for (char c : line) hub.feedMain(c, now);
  hub.feedMain('\r', now);
}

static void setupPeriBoard(capi_hub::Hub &hub, FakeTransport &t, uint32_t &now) {
  hub.startRollCall(now);
  std::string nonce = nonceOf(t.mainLines.back());
  feedMainLine(hub, signed_(std::string("CAPI,PERI,CAPS,HERE,") + nonce + ",1,Periscope,1.0+gabc,2026-12-19,1"), now + 50);
  for (uint32_t end = now + 2000; now <= end; now += 50) hub.tick(now);
  TEST_ASSERT_TRUE(hub.registerBoard("PERI", now));
  hub.tick(now);
  feedMainLine(hub, signed_("CAPI,PERI,CAPS,HDR,1,ESP32-C3,1.0+gabc,2026-12-19,1,0,Periscope"), now + 10);
  feedMainLine(hub, signed_("CAPI,PERI,CAPS,CAP,AXIS,1,2"), now + 20);
  feedMainLine(hub, signed_("CAPI,PERI,CAPS,END"), now + 30);
  now += 40;
  hub.tick(now);
  TEST_ASSERT_EQUAL_STRING("CAPI,PERI,AXIS,LIST?", t.mainLines.back().c_str());
  feedMainLine(hub, signed_("CAPI,PERI,AXIS,REC,0,Head/Periscope,HR,pct,0,100,0,idle,Lift"), now + 10);
  feedMainLine(hub, signed_("CAPI,PERI,AXIS,REC,1,Head/Periscope,HRVW,deg,0,360,10,unhomed,Rotation"), now + 20);
  feedMainLine(hub, signed_("CAPI,PERI,AXIS,END"), now + 30);
  now += 40;
  t.clear();
}

void test_board_axes_list_and_json() {
  FakeTransport t;
  capi_hub::Hub hub(t, 1);
  uint32_t now = 0;
  setupPeriBoard(hub, t, now);

  TEST_ASSERT_TRUE(hub.axes(0).loaded());
  TEST_ASSERT_EQUAL_UINT8(2, hub.axes(0).count());
  String j;
  hub.appendAxesBoardsJson(j);
  std::string s = j.c_str();
  TEST_ASSERT_NOT_NULL(strstr(s.c_str(), "\"id\":\"PERI\""));
  TEST_ASSERT_NOT_NULL(strstr(s.c_str(), "\"label\":\"Lift\""));
  TEST_ASSERT_NOT_NULL(strstr(s.c_str(), "\"unit\":\"pct\""));
  TEST_ASSERT_NOT_NULL(strstr(s.c_str(), "\"canHome\":true"));
  TEST_ASSERT_NOT_NULL(strstr(s.c_str(), "\"canVel\":true"));
  TEST_ASSERT_NOT_NULL(strstr(s.c_str(), "\"wraps\":true"));
}

void test_axis_move_rel_vel_home_stop() {
  FakeTransport t;
  capi_hub::Hub hub(t, 1);
  uint32_t now = 0;
  setupPeriBoard(hub, t, now);

  TEST_ASSERT_NOT_EQUAL(0, hub.queueAxisMove("PERI", 0, 75, true, 50, now));
  TEST_ASSERT_EQUAL_STRING("CAPI,PERI,AXIS,MOVE,0,75,50", t.mainLines.back().c_str());
  feedMainLine(hub, signed_("CAPI,PERI,AXIS,OK,MOVE,0"), now + 10);
  TEST_ASSERT_EQUAL_INT32(75, hub.axes(0).findByIndex(0)->pos);

  // REL wraps on axis 1 (0..360, W flag).
  now += 20;
  TEST_ASSERT_NOT_EQUAL(0, hub.queueAxisRel("PERI", 1, -25, false, 0, now));
  TEST_ASSERT_EQUAL_STRING("CAPI,PERI,AXIS,REL,1,-25", t.mainLines.back().c_str());
  feedMainLine(hub, signed_("CAPI,PERI,AXIS,OK,REL,1"), now + 10);
  TEST_ASSERT_EQUAL_INT32(345, hub.axes(0).findByIndex(1)->pos);

  // VEL
  now += 20;
  TEST_ASSERT_NOT_EQUAL(0, hub.queueAxisVel("PERI", 1, 50, now));
  TEST_ASSERT_EQUAL_STRING("CAPI,PERI,AXIS,VEL,1,50", t.mainLines.back().c_str());
  feedMainLine(hub, signed_("CAPI,PERI,AXIS,OK,VEL,1"), now + 10);
  TEST_ASSERT_EQUAL(cap::AxisState::kSpinning, hub.axes(0).findByIndex(1)->state);

  // HOME *
  now += 20;
  TEST_ASSERT_NOT_EQUAL(0, hub.queueAxisHome("PERI", cap::kAllItems, now));
  TEST_ASSERT_EQUAL_STRING("CAPI,PERI,AXIS,HOME,*", t.mainLines.back().c_str());
  feedMainLine(hub, signed_("CAPI,PERI,AXIS,OK,HOME,-"), now + 10);
  TEST_ASSERT_EQUAL_INT32(0, hub.axes(0).findByIndex(0)->pos);

  // STOP *
  now += 20;
  TEST_ASSERT_NOT_EQUAL(0, hub.queueAxisStop("PERI", cap::kAllItems, now));
  TEST_ASSERT_EQUAL_STRING("CAPI,PERI,AXIS,STOP,*", t.mainLines.back().c_str());
  feedMainLine(hub, signed_("CAPI,PERI,AXIS,OK,STOP,-"), now + 10);
  TEST_ASSERT_EQUAL(cap::AxisState::kIdle, hub.axes(0).findByIndex(1)->state);
}

void test_axis_coalescing_and_motion_stop_safety() {
  capi_axes::BoardAxes axes;
  capi_axes::PendingOp m1 = {1, cap::Verb::kMove, 0, 10, false, 0};
  capi_axes::PendingOp m2 = {2, cap::Verb::kMove, 0, 80, true, 40};
  capi_axes::PendingOp r1 = {3, cap::Verb::kRel, 0, 5, false, 0};
  capi_axes::PendingOp s1 = {4, cap::Verb::kStop, 0, 0, false, 0};
  TEST_ASSERT_TRUE(axes.enqueue(m1));
  TEST_ASSERT_TRUE(axes.enqueue(m2));  // coalesces with m1
  TEST_ASSERT_TRUE(axes.enqueue(r1));  // kept
  TEST_ASSERT_TRUE(axes.enqueue(s1));  // kept

  // dropMotion removes m2 and r1, keeps s1.
  TEST_ASSERT_EQUAL_UINT8(2, axes.dropMotion());
  TEST_ASSERT_FALSE(axes.lastOp().ok);
  TEST_ASSERT_EQUAL(cap::ErrorReason::kStopped, axes.lastOp().reason);

  cap::Request req;
  TEST_ASSERT_TRUE(axes.startNext(req));
  TEST_ASSERT_EQUAL(cap::Verb::kStop, req.verb);
  TEST_ASSERT_FALSE(axes.hasPendingOp());

  // Hub refuses motion ops while stopped, but allows STOP and VEL 0.
  FakeTransport t;
  capi_hub::Hub hub(t, 1);
  uint32_t now = 0;
  setupPeriBoard(hub, t, now);
  t.stopped = true;
  TEST_ASSERT_EQUAL_UINT32(0, hub.queueAxisMove("PERI", 0, 50, false, 0, now));
  TEST_ASSERT_EQUAL_UINT32(0, hub.queueAxisRel("PERI", 0, 10, false, 0, now));
  TEST_ASSERT_EQUAL_UINT32(0, hub.queueAxisVel("PERI", 1, 25, now));
  TEST_ASSERT_EQUAL_UINT32(0, hub.queueAxisHome("PERI", 0, now));
  TEST_ASSERT_NOT_EQUAL(0, hub.queueAxisStop("PERI", 0, now));
  feedMainLine(hub, signed_("CAPI,PERI,AXIS,OK,STOP,0"), now + 10);
  TEST_ASSERT_NOT_EQUAL(0, hub.queueAxisVel("PERI", 1, 0, now + 20));
}

void test_axis_error_interlock_reported() {
  FakeTransport t;
  capi_hub::Hub hub(t, 1);
  uint32_t now = 0;
  setupPeriBoard(hub, t, now);

  TEST_ASSERT_NOT_EQUAL(0, hub.queueAxisMove("PERI", 0, 0, false, 0, now));
  feedMainLine(hub, signed_("CAPI,PERI,AXIS,ERR,MOVE,0,interlock"), now + 10);
  TEST_ASSERT_FALSE(hub.axes(0).lastOp().ok);
  TEST_ASSERT_EQUAL(cap::ErrorReason::kInterlock, hub.axes(0).lastOp().reason);
  String j;
  hub.axes(0).appendJsonFields(j);
  TEST_ASSERT_NOT_NULL(strstr(j.c_str(), "\"reason\":\"interlock\""));
}

int main(int, char **) {
  UNITY_BEGIN();
  RUN_TEST(test_board_axes_list_and_json);
  RUN_TEST(test_axis_move_rel_vel_home_stop);
  RUN_TEST(test_axis_coalescing_and_motion_stop_safety);
  RUN_TEST(test_axis_error_interlock_reported);
  return UNITY_END();
}
