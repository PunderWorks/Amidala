// test_capi_servos.cpp
// Tests for CAPI SERVO discovery, list caching, serialized write/move ops,
// readonly tracking, MotorLock enforcement, and GET /api/servos JSON (#359).

#include <string>
#include <vector>
#include "arduino_mock.h"
#include "capi/capi_hub.h"
#include "servos/servos_json.h"
#include <unity.h>

void setUp(void) {}
void tearDown(void) {}

namespace cap = capabilities;

struct FakeTransport : capi_hub::Transport {
  bool main = true, mesh = true, can = false, stopped = false;
  uint8_t canNode = 0;
  bool motionStopped() override { return stopped; }
  std::vector<std::string> mainLines;
  std::vector<std::pair<uint8_t, std::string>> meshSends;
  std::vector<std::string> canLines;

  static std::string body(const char *line) {
    size_t n = 0;
    cap::checkChecksum(line, strlen(line), n);
    return std::string(line, n);
  }
  bool mainReady() override { return main; }
  void writeMain(const char *line) override { mainLines.push_back(body(line)); }
  bool meshReady() override { return mesh; }
  bool meshBroadcast(const char *) override { return true; }
  bool meshSend(uint8_t node, const char *line) override {
    meshSends.push_back(std::make_pair(node, body(line)));
    return true;
  }
  bool canReady() override { return can; }
  bool canSend(const char *line, size_t size) override {
    canLines.push_back(body(std::string(line, size).c_str()));
    return true;
  }
  uint8_t canNodeFor(const char *) override { return canNode; }
  void clear() {
    mainLines.clear();
    meshSends.clear();
    canLines.clear();
  }
};

static std::string signed_(const std::string &body) {
  char sum[3];
  cap::writeChecksum(body.c_str(), body.size(), sum);
  return body + std::string(sum, 3);
}

static std::string nonceOf(const std::string &who) { return who.substr(who.rfind(',') + 1); }

static std::string here(const char *id, const std::string &nonce, const char *fw = "1.0+gabc",
                        const char *rev = "7") {
  return signed_(std::string("CAPI,") + id + ",CAPS,HERE," + nonce + ",1," + id + " board," + fw +
                 ",2026-12-16," + rev);
}

static void feedMainLine(capi_hub::Hub &hub, const std::string &line, uint32_t now) {
  for (char c : line) hub.feedMain(c, now);
  hub.feedMain('\r', now);
}

static std::string servosJson(const capi_hub::Hub &hub, const AmidalaParameters &p,
                              const servo_channels::Channels &owned, const MotorLock &lock) {
  servo_store::ServoStore emptyStore;
  return std::string(servos_json::build(p, hub, owned, lock, emptyStore).c_str());
}

static bool contains(const std::string &hay, const char *needle) {
  return hay.find(needle) != std::string::npos;
}

static void findRegisterAndCaps(capi_hub::Hub &hub, FakeTransport &t, const char *id,
                                bool hasServoCap, uint32_t &now) {
  hub.startRollCall(now);
  feedMainLine(hub, here(id, nonceOf(t.mainLines.back())), now + 50);
  while (hub.rollCallRunning()) {
    now += 50;
    hub.tick(now);
  }
  TEST_ASSERT_TRUE(hub.registerBoard(id, now));
  t.clear();
  hub.tick(now);
  TEST_ASSERT_EQUAL_STRING((std::string("CAPI,") + id + ",CAPS?").c_str(), t.mainLines.back().c_str());
  feedMainLine(hub, signed_(std::string("CAPI,") + id + ",CAPS,HDR,1,ESP32,1.0+gabc,2026-12-16,7,0," + id), now + 10);
  if (hasServoCap) {
    feedMainLine(hub, signed_(std::string("CAPI,") + id + ",CAPS,CAP,SERVO,1,2"), now + 20);
  } else {
    feedMainLine(hub, signed_(std::string("CAPI,") + id + ",CAPS,CAP,CMD,1,4"), now + 20);
  }
  feedMainLine(hub, signed_(std::string("CAPI,") + id + ",CAPS,END"), now + 30);
  now += 40;
}

// ---- Discovery & list loading ----

void test_caps_with_servo_capability_fetches_servo_list_automatically() {
  FakeTransport t;
  capi_hub::Hub hub(t, 1);
  uint32_t now = 0;
  findRegisterAndCaps(hub, t, "ASTRO", true, now);
  t.clear();

  hub.tick(now);
  TEST_ASSERT_EQUAL(1, (int)t.mainLines.size());
  TEST_ASSERT_EQUAL_STRING("CAPI,ASTRO,SERVO,LIST?", t.mainLines[0].c_str());
  TEST_ASSERT_TRUE(hub.servos(0).loading());

  feedMainLine(hub, signed_("CAPI,ASTRO,SERVO,REC,0,P1,Dome/Panels,0,P,1100,1900,150,,idle,Door 4 (P4)"), now + 10);
  feedMainLine(hub, signed_("CAPI,ASTRO,SERVO,REC,1,P17,Dome/Holos,0,M,1200,1800,150,20,held,Front Holo Horizontal"), now + 20);
  feedMainLine(hub, signed_("CAPI,ASTRO,SERVO,END"), now + 30);

  const capi_servos::BoardServos &sv = hub.servos(0);
  TEST_ASSERT_TRUE(sv.loaded());
  TEST_ASSERT_FALSE(sv.loading());
  TEST_ASSERT_EQUAL(2, sv.count());
  TEST_ASSERT_EQUAL_STRING("P1", sv.item(0).channel);
  TEST_ASSERT_EQUAL_STRING("Dome/Panels", sv.item(0).group);
  TEST_ASSERT_EQUAL_STRING("Door 4 (P4)", sv.item(0).label);
  TEST_ASSERT_TRUE(sv.item(0).isPanel);
  TEST_ASSERT_FALSE(sv.item(0).isManaged);
  TEST_ASSERT_FALSE(sv.item(0).hasAccel);
  TEST_ASSERT_EQUAL_UINT16(1100, sv.item(0).closedUs);
  TEST_ASSERT_EQUAL_UINT16(1900, sv.item(0).openUs);
  TEST_ASSERT_EQUAL_UINT16(150, sv.item(0).speedMs);

  TEST_ASSERT_TRUE(sv.item(1).isManaged);
  TEST_ASSERT_TRUE(sv.item(1).hasAccel);
  TEST_ASSERT_EQUAL_UINT8(20, sv.item(1).accel);
  TEST_ASSERT_EQUAL(cap::ServoState::kHeld, sv.item(1).state);
}

void test_board_without_servo_capability_does_not_fetch_servo_list() {
  FakeTransport t;
  capi_hub::Hub hub(t, 1);
  uint32_t now = 0;
  findRegisterAndCaps(hub, t, "CMDBRD", false, now);
  t.clear();
  hub.tick(now);
  TEST_ASSERT_FALSE(hub.servos(0).loading());
  TEST_ASSERT_EQUAL(1, (int)t.mainLines.size());
  TEST_ASSERT_EQUAL_STRING("CAPI,CMDBRD,CMD,LIST?", t.mainLines[0].c_str());

  AmidalaParameters p;
  memset(&p, 0, sizeof(p));
  MotorLock lock;
  std::string j = servosJson(hub, p, servo_channels::Channels(), lock);
  TEST_ASSERT_TRUE(contains(j, "\"boards\":[]"));
}

void test_config_rev_change_reloads_servo_list() {
  FakeTransport t;
  capi_hub::Hub hub(t, 1);
  uint32_t now = 0;
  findRegisterAndCaps(hub, t, "BODY", true, now);
  hub.tick(now);
  feedMainLine(hub, signed_("CAPI,BODY,SERVO,REC,0,M0,Body/Doors,0,P,1000,1950,420,,idle,Left door"), now + 10);
  feedMainLine(hub, signed_("CAPI,BODY,SERVO,END"), now + 20);
  now += 30;
  TEST_ASSERT_EQUAL(1, hub.servos(0).count());

  // Explicit roll call answers with bumped config_rev (8 instead of 7).
  t.clear();
  TEST_ASSERT_TRUE(hub.startRollCall(now));
  std::string ping = t.mainLines.back();
  t.clear();
  feedMainLine(hub, here("BODY", nonceOf(ping), "1.0+gabc", "8"), now + 10);
  while (hub.rollCallRunning()) {
    now += 50;
    hub.tick(now);
  }

  TEST_ASSERT_TRUE(t.mainLines.size() >= 1);
  TEST_ASSERT_EQUAL_STRING("CAPI,BODY,SERVO,LIST?", t.mainLines.back().c_str());

  feedMainLine(hub, signed_("CAPI,BODY,SERVO,REC,0,M0,Body/Doors,0,P,1050,1980,420,,idle,Left door"), now + 30);
  feedMainLine(hub, signed_("CAPI,BODY,SERVO,END"), now + 40);
  TEST_ASSERT_EQUAL_UINT16(1050, hub.servos(0).item(0).closedUs);
}

// ---- Queued move / set / save / reset / readonly ----

// Regression: a move queued behind a busy link went out after an e-stop,
// and a board on serial or the mesh never hears the CAN motion permit.
void test_estop_drops_queued_moves_and_refuses_new_ones() {
  FakeTransport t;
  capi_hub::Hub hub(t, 1);
  uint32_t now = 0;
  findRegisterAndCaps(hub, t, "BODY", true, now);
  hub.tick(now);
  feedMainLine(hub, signed_("CAPI,BODY,SERVO,REC,0,M0,Body/Doors,0,P,1000,1950,420,,idle,Left door"), now + 10);
  feedMainLine(hub, signed_("CAPI,BODY,SERVO,REC,1,M1,Body/Doors,0,P,1000,1950,420,,idle,Right door"), now + 20);
  feedMainLine(hub, signed_("CAPI,BODY,SERVO,END"), now + 30);
  now += 40;
  t.clear();

  // Move 0 goes out at once; move 1 and a SET wait behind it.
  TEST_ASSERT_TRUE(hub.queueServoMove("BODY", 0, true, 25, false, 0, now) > 0);
  uint32_t queuedMove = hub.queueServoMove("BODY", 1, true, 80, false, 0, now + 1);
  TEST_ASSERT_TRUE(queuedMove > 0);
  TEST_ASSERT_TRUE(hub.queueServoSet("BODY", 1, cap::ServoField::kOpen, true, 2010, "", now + 2) > 0);
  TEST_ASSERT_EQUAL(1, (int)t.mainLines.size());

  t.stopped = true;
  TEST_ASSERT_EQUAL(0, (int)hub.queueServoMove("BODY", 0, true, 100, false, 0, now + 3));
  hub.tick(now + 4);
  TEST_ASSERT_EQUAL_UINT32(queuedMove, hub.servos(0).lastOp().seq);
  TEST_ASSERT_FALSE(hub.servos(0).lastOp().ok);
  TEST_ASSERT_TRUE(hub.servos(0).lastOp().reason == cap::ErrorReason::kStopped);
  bool logged = false;
  while (const char *l = hub.takeLog()) logged = logged || contains(l, "dropped");
  TEST_ASSERT_TRUE(logged);

  // The in-flight move ends; only the SET follows, never move 1.
  feedMainLine(hub, signed_("CAPI,BODY,SERVO,OK,MOVE,0"), now + 10);
  hub.tick(now + 20);
  for (const std::string &l : t.mainLines) TEST_ASSERT_FALSE(contains(l, "MOVE,1"));
  TEST_ASSERT_EQUAL_STRING("CAPI,BODY,SERVO,SET,1,OPEN,2010", t.mainLines.back().c_str());

  // Once motion is allowed again, moves are accepted.
  feedMainLine(hub, signed_("CAPI,BODY,SERVO,OK,SET,1"), now + 30);
  t.stopped = false;
  TEST_ASSERT_TRUE(hub.queueServoMove("BODY", 1, true, 80, false, 0, now + 40) > 0);
  TEST_ASSERT_EQUAL_STRING("CAPI,BODY,SERVO,MOVE,1,80%", t.mainLines.back().c_str());
}

void test_move_coalescing_and_set_save_reset_lifecycle() {
  FakeTransport t;
  capi_hub::Hub hub(t, 1);
  uint32_t now = 0;
  findRegisterAndCaps(hub, t, "BODY", true, now);
  hub.tick(now);
  feedMainLine(hub, signed_("CAPI,BODY,SERVO,REC,0,M0,Body/Doors,0,P,1000,1950,420,,idle,Left door"), now + 10);
  feedMainLine(hub, signed_("CAPI,BODY,SERVO,REC,1,M1,Body/Doors,0,P,1000,1950,420,,idle,Right door"), now + 20);
  feedMainLine(hub, signed_("CAPI,BODY,SERVO,END"), now + 30);
  now += 40;
  t.clear();

  // First move sends immediately; two subsequent moves for index 0 while busy coalesce.
  uint32_t seq1 = hub.queueServoMove("BODY", 0, true, 25, false, 0, now);
  TEST_ASSERT_TRUE(seq1 > 0);
  TEST_ASSERT_EQUAL_STRING("CAPI,BODY,SERVO,MOVE,0,25%", t.mainLines.back().c_str());

  uint32_t seq2 = hub.queueServoMove("BODY", 0, true, 50, false, 0, now + 5);
  uint32_t seq3 = hub.queueServoMove("BODY", 0, true, 100, true, 300, now + 10);
  TEST_ASSERT_TRUE(seq2 > seq1);
  TEST_ASSERT_TRUE(seq3 > seq2);
  // Queue coalesced seq2 into seq3, so finishing seq1 sends 100% (300ms) next.
  feedMainLine(hub, signed_("CAPI,BODY,SERVO,OK,MOVE,0"), now + 15);
  hub.tick(now + 20);
  TEST_ASSERT_EQUAL_STRING("CAPI,BODY,SERVO,MOVE,0,100%,300", t.mainLines.back().c_str());
  feedMainLine(hub, signed_("CAPI,BODY,SERVO,OK,MOVE,0"), now + 25);
  now += 30;

  // SET updates cached item and marks board unsaved; SAVE clears unsaved.
  uint32_t seqSet = hub.queueServoSet("BODY", 1, cap::ServoField::kOpen, true, 2010, "", now);
  TEST_ASSERT_TRUE(seqSet > 0);
  TEST_ASSERT_EQUAL_STRING("CAPI,BODY,SERVO,SET,1,OPEN,2010", t.mainLines.back().c_str());
  feedMainLine(hub, signed_("CAPI,BODY,SERVO,OK,SET,1"), now + 10);
  TEST_ASSERT_TRUE(hub.extra(0).dirty);
  TEST_ASSERT_EQUAL_UINT16(2010, hub.servos(0).item(1).openUs);

  uint32_t seqSave = hub.queueServoSave("BODY", now + 20);
  TEST_ASSERT_TRUE(seqSave > 0);
  TEST_ASSERT_EQUAL_STRING("CAPI,BODY,SERVO,SAVE", t.mainLines.back().c_str());
  feedMainLine(hub, signed_("CAPI,BODY,SERVO,OK,SAVE,-"), now + 30);
  TEST_ASSERT_FALSE(hub.extra(0).dirty);

  // RESET OK triggers a fresh SERVO,LIST?.
  t.clear();
  uint32_t seqReset = hub.queueServoReset("BODY", cap::kAllItems, now + 40);
  TEST_ASSERT_TRUE(seqReset > 0);
  TEST_ASSERT_EQUAL_STRING("CAPI,BODY,SERVO,RESET,*", t.mainLines.back().c_str());
  feedMainLine(hub, signed_("CAPI,BODY,SERVO,OK,RESET,-"), now + 50);
  hub.tick(now + 60);
  TEST_ASSERT_EQUAL_STRING("CAPI,BODY,SERVO,LIST?", t.mainLines.back().c_str());
}

void test_readonly_and_error_reasons_are_recorded_and_preserved_across_reload() {
  FakeTransport t;
  capi_hub::Hub hub(t, 1);
  uint32_t now = 0;
  findRegisterAndCaps(hub, t, "ASTRO", true, now);
  hub.tick(now);
  feedMainLine(hub, signed_("CAPI,ASTRO,SERVO,REC,0,P1,Dome/Panels,0,P,1100,1900,150,,idle,Door 4"), now + 10);
  feedMainLine(hub, signed_("CAPI,ASTRO,SERVO,END"), now + 20);
  now += 30;

  // SET ACCEL returns ERR readonly -> recorded in readonlyMask and JSON.
  uint32_t seq1 = hub.queueServoSet("ASTRO", 0, cap::ServoField::kAccel, true, 15, "", now);
  TEST_ASSERT_TRUE(seq1 > 0);
  feedMainLine(hub, signed_("CAPI,ASTRO,SERVO,ERR,SET,0,readonly"), now + 10);
  TEST_ASSERT_FALSE(hub.servos(0).lastOp().ok);
  TEST_ASSERT_EQUAL(cap::ErrorReason::kReadonly, hub.servos(0).lastOp().reason);
  TEST_ASSERT_TRUE((hub.servos(0).item(0).readonlyMask &
                    capi_servos::BoardServos::fieldBit(cap::ServoField::kAccel)) != 0);

  // Reload the list: readonlyMask for index 0 survives.
  TEST_ASSERT_TRUE(hub.requestServoList("ASTRO", now + 20));
  feedMainLine(hub, signed_("CAPI,ASTRO,SERVO,REC,0,P1,Dome/Panels,0,P,1100,1900,150,,idle,Door 4"), now + 30);
  feedMainLine(hub, signed_("CAPI,ASTRO,SERVO,END"), now + 40);
  TEST_ASSERT_TRUE((hub.servos(0).item(0).readonlyMask &
                    capi_servos::BoardServos::fieldBit(cap::ServoField::kAccel)) != 0);

  AmidalaParameters p;
  memset(&p, 0, sizeof(p));
  MotorLock lock;
  std::string j = servosJson(hub, p, servo_channels::Channels(), lock);
  TEST_ASSERT_TRUE(contains(j, "\"readonly\":[\"ACCEL\"]"));
  TEST_ASSERT_TRUE(contains(j, "\"reason\":\"readonly\""));
  TEST_ASSERT_TRUE(contains(j, "\"error\":\"read-only on this board\""));

  // Timeout records "board didn't answer".
  now += 50;
  hub.queueServoHome("ASTRO", now);
  for (uint32_t end = now + 1000; now < end; now += 50) hub.tick(now);
  TEST_ASSERT_FALSE(hub.servos(0).lastOp().ok);
  TEST_ASSERT_TRUE(hub.servos(0).lastOp().timedOut);
  j = servosJson(hub, p, servo_channels::Channels(), lock);
  TEST_ASSERT_TRUE(contains(j, "\"reason\":\"timeout\""));
  TEST_ASSERT_TRUE(contains(j, "\"error\":\"board didn't answer\""));
}

// ---- Arbitrary boards & servos_json ----

void test_arbitrary_boards_and_amidala_silkscreen_labels_in_json() {
  FakeTransport t;
  capi_hub::Hub hub(t, 1);
  uint32_t now = 0;
  findRegisterAndCaps(hub, t, "CHOP", true, now);
  hub.tick(now);
  feedMainLine(hub, signed_("CAPI,CHOP,SERVO,REC,0,S1,Head/Periscope,0,P,1000,2000,250,,idle,Radar dish"), now + 10);
  feedMainLine(hub, signed_("CAPI,CHOP,SERVO,REC,1,S2,Arms/Left,0,P,1100,1850,300,,idle,Left grabber"), now + 20);
  feedMainLine(hub, signed_("CAPI,CHOP,SERVO,END"), now + 30);

  AmidalaParameters p;
  memset(&p, 0, sizeof(p));
  p.minpulse = 1000;
  p.maxpulse = 2000;
  // Give the first 4 assignable pool pins the kServo role (Servo 1..4 on V1/V2).
  for (uint8_t i = 0; i < 4; i++) p.pinRole[i] = PinRoleType::kServo;
  p.S[3].min = 20;
  p.S[3].max = 155;
  p.S[3].n = 90;
  p.S[3].d = 2;
  p.S[3].t = 0;
  p.S[3].s = 50;
  p.S[3].r = false;

  servo_channels::Channels owned = servo_channels::forBuild(DRIVE_SYSTEM_PWM, DOME_DRIVE_ROBOCLAW);
  MotorLock lock;
  lock.setEstop(true);

  std::string j = servosJson(hub, p, owned, lock);
  TEST_ASSERT_TRUE(contains(j, "\"stopped\":true"));
  TEST_ASSERT_TRUE(contains(j, "\"stop_reason\":\"Emergency stop is active\""));
  TEST_ASSERT_TRUE(contains(j, "\"id\":\"CHOP\""));
  TEST_ASSERT_TRUE(contains(j, "\"label\":\"Radar dish\""));
  TEST_ASSERT_TRUE(contains(j, "\"group\":\"Head/Periscope\""));
  TEST_ASSERT_TRUE(contains(j, "\"label\":\"Left grabber\""));
  TEST_ASSERT_TRUE(contains(j, "\"owner\":\"Drive right\""));
  TEST_ASSERT_TRUE(contains(j, "\"owner\":\"Drive left\""));
  TEST_ASSERT_TRUE(contains(j, "\"owner\":\"Drive throttle\""));
  // Silkscreen names come from pinLabelFor() (Servo 1 / Analog A1 depending on board pool) — never GPIO numbers.
  const char *ch0 = pinLabelFor(nthPinWithRole(p.pinRole, PinRoleType::kServo, 0));
  TEST_ASSERT_NOT_NULL(ch0);
  TEST_ASSERT_TRUE(contains(j, ch0));
}

void test_forget_clears_servo_cache() {
  FakeTransport t;
  capi_hub::Hub hub(t, 1);
  uint32_t now = 0;
  findRegisterAndCaps(hub, t, "ASTRO", true, now);
  hub.tick(now);
  feedMainLine(hub, signed_("CAPI,ASTRO,SERVO,REC,0,P1,Dome/Panels,0,P,1100,1900,150,,idle,Door 4"), now + 10);
  feedMainLine(hub, signed_("CAPI,ASTRO,SERVO,END"), now + 20);
  TEST_ASSERT_EQUAL(1, hub.servos(0).count());

  TEST_ASSERT_TRUE(hub.forgetBoard("ASTRO"));
  TEST_ASSERT_EQUAL(0, hub.servos(0).count());
  TEST_ASSERT_FALSE(hub.servos(0).loaded());
  TEST_ASSERT_EQUAL(0, (int)hub.queueServoMove("ASTRO", 0, true, 50, false, 0, now + 30));
}

// ---- End-to-end against CapabilitiesAPI::Board ----

struct FakeBoardServoHandler : cap::ServoHandler {
  struct Entry {
    const char *ch;
    char group[29];
    char label[25];
    uint16_t closed, open, speed;
    bool accelReadonly;
    bool stopped;
  };
  Entry entries[2] = {
      {"M0", "Body/Doors", "Left door", 1000, 1950, 420, false, false},
      {"M1", "Body/Doors", "Right door", 1000, 1950, 420, true, false},
  };
  int moves = 0;
  int lastMovePct = -1;
  int saved = 0;

  uint8_t servoCount() override { return 2; }
  void servoRecord(uint8_t index, cap::ServoRecord &r) override {
    r.index = index;
    r.channel = cap::Span::of(entries[index].ch);
    r.group = cap::Span::of(entries[index].group);
    r.legacyMask = 0;
    r.flags = cap::Span::of("P");
    r.closedUs = entries[index].closed;
    r.openUs = entries[index].open;
    r.speedMs = entries[index].speed;
    r.hasAccel = false;
    r.accel = 0;
    r.state = cap::ServoState::kIdle;
    r.label = cap::Span::of(entries[index].label);
  }
  cap::Result setServo(uint8_t index, const cap::Request &req) override {
    if (req.field == cap::ServoField::kAccel && entries[index].accelReadonly) {
      return cap::Result::failure(cap::ErrorReason::kReadonly);
    }
    if (req.field == cap::ServoField::kOpen) entries[index].open = req.value;
    if (req.field == cap::ServoField::kLabel) {
      memcpy(entries[index].label, req.text.data, req.text.size);
      entries[index].label[req.text.size] = '\0';
    }
    return cap::Result::success();
  }
  cap::Result moveServo(uint8_t, const cap::ServoMove &m) override {
    if (entries[0].stopped) return cap::Result::failure(cap::ErrorReason::kStopped);
    moves++;
    lastMovePct = m.percent ? m.percentValue : -1;
    return cap::Result::success();
  }
  cap::Result homeServos() override { return cap::Result::success(); }
  cap::Result relaxServos(uint8_t) override { return cap::Result::success(); }
  cap::Result resetServos(uint8_t) override { return cap::Result::success(); }
  cap::Result saveServos() override {
    saved++;
    return cap::Result::success();
  }
};

struct WireTransport : capi_hub::Transport {
  cap::Board &board;
  capi_hub::Hub *hub = nullptr;
  uint32_t now = 0;
  std::string pendingReply;
  explicit WireTransport(cap::Board &b) : board(b) {}
  bool mainReady() override { return true; }
  void writeMain(const char *line) override {
    char out[cap::kReplyBufferSize];
    for (uint8_t idx = 0;; idx++) {
      cap::Answer a = board.answer(line, strlen(line), idx, out, sizeof(out));
      if (a.length > 0) {
        for (size_t k = 0; k < a.length; k++) hub->feedMain(out[k], now);
        hub->feedMain('\r', now);
      }
      if (!a.more) break;
    }
  }
  bool meshReady() override { return false; }
  bool meshBroadcast(const char *) override { return false; }
  bool meshSend(uint8_t, const char *) override { return false; }
};

void test_end_to_end_with_capi_board_servo_handler() {
  static const cap::BoardDescription kDesc = {
      "BODY", "Body Controller", "ESP32-C3", "2.0+g1", "2026-12-16", "", 0, "BD:"};
  FakeBoardServoHandler handler;
  cap::Board board(kDesc, &handler, nullptr, 12);
  WireTransport t(board);
  capi_hub::Hub hub(t, 5);
  t.hub = &hub;

  t.now = 100;
  hub.startRollCall(t.now);
  for (int k = 0; k < 45; k++) {
    t.now += 50;
    hub.tick(t.now);
  }
  TEST_ASSERT_TRUE(hub.registerBoard("BODY", t.now));
  hub.tick(t.now);  // CAPS? (answered synchronously via WireTransport)
  hub.tick(t.now);  // SERVO,LIST? (answered synchronously via WireTransport)

  TEST_ASSERT_TRUE(hub.servos(0).loaded());
  TEST_ASSERT_EQUAL(2, hub.servos(0).count());
  TEST_ASSERT_EQUAL_STRING("Left door", hub.servos(0).item(0).label);

  TEST_ASSERT_TRUE(hub.queueServoMove("BODY", 0, true, 100, false, 0, t.now) > 0);
  TEST_ASSERT_EQUAL(1, handler.moves);
  TEST_ASSERT_EQUAL(100, handler.lastMovePct);

  TEST_ASSERT_TRUE(hub.queueServoSet("BODY", 1, cap::ServoField::kAccel, true, 8, "", t.now) > 0);
  TEST_ASSERT_FALSE(hub.servos(0).lastOp().ok);
  TEST_ASSERT_EQUAL(cap::ErrorReason::kReadonly, hub.servos(0).lastOp().reason);

  TEST_ASSERT_TRUE(hub.queueServoSet("BODY", 0, cap::ServoField::kLabel, false, 0, "Port door", t.now) > 0);
  TEST_ASSERT_TRUE(hub.servos(0).lastOp().ok);
  TEST_ASSERT_EQUAL_STRING("Port door", handler.entries[0].label);

  TEST_ASSERT_TRUE(hub.queueServoSave("BODY", t.now) > 0);
  TEST_ASSERT_EQUAL(1, handler.saved);

  handler.entries[0].stopped = true;
  TEST_ASSERT_TRUE(hub.queueServoMove("BODY", 0, true, 0, false, 0, t.now) > 0);
  TEST_ASSERT_FALSE(hub.servos(0).lastOp().ok);
  TEST_ASSERT_EQUAL(cap::ErrorReason::kStopped, hub.servos(0).lastOp().reason);
}

void test_moves_bitmask_easing_coalescing_drop_and_v03_fallback() {
  FakeTransport t;
  capi_hub::Hub hub(t, 1);
  uint32_t now = 0;
  findRegisterAndCaps(hub, t, "ASTRO", true, now);
  hub.tick(now);
  feedMainLine(hub, signed_("CAPI,ASTRO,SERVO,REC,0,P1,Dome/Pie,0,P,1000,2000,150,,idle,Pie 1"), now + 10);
  feedMainLine(hub, signed_("CAPI,ASTRO,SERVO,REC,1,P2,Dome/Pie,0,P,1000,2000,150,,idle,Pie 2"), now + 20);
  feedMainLine(hub, signed_("CAPI,ASTRO,SERVO,REC,2,P3,Dome/Pie,0,P,1000,2000,150,,idle,Pie 3"), now + 30);
  feedMainLine(hub, signed_("CAPI,ASTRO,SERVO,END"), now + 40);
  now += 50;
  t.clear();

  // Sends MOVES with easing token and coalesces duplicate masks while busy.
  TEST_ASSERT_TRUE(hub.queueServoMaskMove("ASTRO", 0x07u, true, 50, true, 400, now, cap::MoveEasing::kEaseInOut) > 0);
  TEST_ASSERT_EQUAL_STRING("CAPI,ASTRO,SERVO,MOVES,7,50%,400,IO", t.mainLines.back().c_str());
  TEST_ASSERT_TRUE(hub.queueServoMaskMove("ASTRO", 0x07u, true, 75, true, 300, now + 5, cap::MoveEasing::kEaseOut) > 0);
  TEST_ASSERT_TRUE(hub.queueServoMaskMove("ASTRO", 0x07u, true, 100, true, 250, now + 10, cap::MoveEasing::kBounceOut) > 0);
  feedMainLine(hub, signed_("CAPI,ASTRO,SERVO,OK,MOVES,-"), now + 15);
  hub.tick(now + 20);
  TEST_ASSERT_EQUAL_STRING("CAPI,ASTRO,SERVO,MOVES,7,100%,250,B", t.mainLines.back().c_str());
  feedMainLine(hub, signed_("CAPI,ASTRO,SERVO,OK,MOVES,-"), now + 25);
  now += 30;
  t.clear();

  // E-stop drops queued MOVES.
  TEST_ASSERT_TRUE(hub.queueServoMove("ASTRO", 0, true, 10, false, 0, now) > 0);
  TEST_ASSERT_TRUE(hub.queueServoMaskMove("ASTRO", 0x03u, true, 80, false, 0, now + 1) > 0);
  t.stopped = true;
  TEST_ASSERT_EQUAL(0, (int)hub.queueServoMaskMove("ASTRO", 0x03u, true, 90, false, 0, now + 2));
  hub.tick(now + 3);
  TEST_ASSERT_FALSE(hub.servos(0).lastOp().ok);
  TEST_ASSERT_EQUAL(cap::ErrorReason::kStopped, hub.servos(0).lastOp().reason);
  feedMainLine(hub, signed_("CAPI,ASTRO,SERVO,OK,MOVE,0"), now + 10);
  hub.tick(now + 20);
  TEST_ASSERT_EQUAL(1, (int)t.mainLines.size());
  t.stopped = false;
  now += 30;
  t.clear();

  // v0.3.0 fallback: ERR syntax with easing retries MOVES without easing first,
  // then if MOVES still returns ERR syntax/unknown, expands to single MOVE ops.
  TEST_ASSERT_TRUE(hub.boardSupportsEasing("ASTRO"));
  TEST_ASSERT_TRUE(hub.queueServoMaskMove("ASTRO", 0x05u, true, 60, true, 200, now, cap::MoveEasing::kEaseIn) > 0);
  TEST_ASSERT_EQUAL_STRING("CAPI,ASTRO,SERVO,MOVES,5,60%,200,I", t.mainLines.back().c_str());
  feedMainLine(hub, signed_("CAPI,ASTRO,SERVO,ERR,MOVES,-,syntax"), now + 10);
  TEST_ASSERT_FALSE(hub.boardSupportsEasing("ASTRO"));
  hub.tick(now + 20);
  TEST_ASSERT_EQUAL_STRING("CAPI,ASTRO,SERVO,MOVES,5,60%,200", t.mainLines.back().c_str());

  // Second ERR syntax on MOVES marks movesUnsupported and expands bits 0 and 2.
  feedMainLine(hub, signed_("CAPI,ASTRO,SERVO,ERR,MOVES,-,syntax"), now + 30);
  TEST_ASSERT_TRUE(hub.servos(0).movesUnsupported());
  hub.tick(now + 40);
  TEST_ASSERT_EQUAL_STRING("CAPI,ASTRO,SERVO,MOVE,0,60%,200", t.mainLines.back().c_str());
  feedMainLine(hub, signed_("CAPI,ASTRO,SERVO,OK,MOVE,0"), now + 50);
  hub.tick(now + 60);
  TEST_ASSERT_EQUAL_STRING("CAPI,ASTRO,SERVO,MOVE,2,60%,200", t.mainLines.back().c_str());
  feedMainLine(hub, signed_("CAPI,ASTRO,SERVO,OK,MOVE,2"), now + 70);

  // Subsequent mask moves expand directly to single MOVE without retrying MOVES.
  t.clear();
  TEST_ASSERT_TRUE(hub.queueServoMaskMove("ASTRO", 0x03u, true, 0, false, 0, now + 80, cap::MoveEasing::kEaseOut) > 0);
  TEST_ASSERT_EQUAL_STRING("CAPI,ASTRO,SERVO,MOVE,0,0%", t.mainLines.back().c_str());
  feedMainLine(hub, signed_("CAPI,ASTRO,SERVO,OK,MOVE,0"), now + 90);
  hub.tick(now + 100);
  TEST_ASSERT_EQUAL_STRING("CAPI,ASTRO,SERVO,MOVE,1,0%", t.mainLines.back().c_str());
  feedMainLine(hub, signed_("CAPI,ASTRO,SERVO,OK,MOVE,1"), now + 110);

  // Reflash via explicit roll call resets compat flags cleanly.
  t.clear();
  TEST_ASSERT_TRUE(hub.startRollCall(now + 120));
  std::string who = t.mainLines.back();
  std::string nonce = who.substr(who.rfind(',') + 1);
  feedMainLine(hub, signed_("CAPI,ASTRO,CAPS,HERE," + nonce + ",1,ASTRO,2.0,2026-12-18,9"), now + 130);
  TEST_ASSERT_TRUE(hub.boardSupportsEasing("ASTRO"));
  TEST_ASSERT_FALSE(hub.servos(0).movesUnsupported());
}

int main(int, char **) {
  UNITY_BEGIN();
  RUN_TEST(test_caps_with_servo_capability_fetches_servo_list_automatically);
  RUN_TEST(test_board_without_servo_capability_does_not_fetch_servo_list);
  RUN_TEST(test_config_rev_change_reloads_servo_list);
  RUN_TEST(test_move_coalescing_and_set_save_reset_lifecycle);
  RUN_TEST(test_readonly_and_error_reasons_are_recorded_and_preserved_across_reload);
  RUN_TEST(test_arbitrary_boards_and_amidala_silkscreen_labels_in_json);
  RUN_TEST(test_forget_clears_servo_cache);
  RUN_TEST(test_end_to_end_with_capi_board_servo_handler);
  RUN_TEST(test_estop_drops_queued_moves_and_refuses_new_ones);
  RUN_TEST(test_moves_bitmask_easing_coalescing_drop_and_v03_fallback);
  return UNITY_END();
}
