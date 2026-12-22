// test_servo_store.cpp
// Tests for include/servo_store.h (/servos.txt serialization, parsing, validation,
// manual/Maestro CRUD, label/group overrides, Maestro math) and servos_json.h
// integration (#359 part 2).

#include <string>
#include <vector>

#include "arduino_mock.h"
#include "capi/capi_hub.h"
#include "servos/servo_group_dispatch.h"
#include "servos/servo_store.h"
#include "servos/servos_json.h"
#include <unity.h>

void setUp(void) {}
void tearDown(void) {}

using namespace servo_store;
namespace cap = capabilities;

static bool contains(const std::string &hay, const char *needle) {
  return hay.find(needle) != std::string::npos;
}

// ---- Math & formatting helpers ----------------------------------------------

void test_pct_to_us_and_maestro_target() {
  TEST_ASSERT_EQUAL_UINT16(1000, pctToUs(1000, 2000, 0));
  TEST_ASSERT_EQUAL_UINT16(1500, pctToUs(1000, 2000, 50));
  TEST_ASSERT_EQUAL_UINT16(2000, pctToUs(1000, 2000, 100));
  TEST_ASSERT_EQUAL_UINT16(2000, pctToUs(1000, 2000, 150));  // clamped

  // Reversed range (closed > open)
  TEST_ASSERT_EQUAL_UINT16(2000, pctToUs(2000, 1000, 0));
  TEST_ASSERT_EQUAL_UINT16(1750, pctToUs(2000, 1000, 25));
  TEST_ASSERT_EQUAL_UINT16(1000, pctToUs(2000, 1000, 100));

  // Quarter-microsecond Maestro units, clamped to 16383
  TEST_ASSERT_EQUAL_UINT16(4000, pctToMaestroTarget(1000, 2000, 0));
  TEST_ASSERT_EQUAL_UINT16(6000, pctToMaestroTarget(1000, 2000, 50));
  TEST_ASSERT_EQUAL_UINT16(8000, pctToMaestroTarget(1000, 2000, 100));
  TEST_ASSERT_EQUAL_UINT16(16380, pctToMaestroTarget(1000, 4095, 100));
  TEST_ASSERT_EQUAL_UINT16(16383, pctToMaestroTarget(1000, 4096, 100));
}

void test_speed_ms_to_maestro() {
  // 1000us span in 1000ms -> 4000 q-us / 100 (10ms ticks) = 40
  TEST_ASSERT_EQUAL_UINT16(40, speedMsToMaestro(1000, 2000, 1000));
  // Reversed endpoints produce same speed
  TEST_ASSERT_EQUAL_UINT16(40, speedMsToMaestro(2000, 1000, 1000));
  // 0 ms or equal endpoints -> 0 (unlimited)
  TEST_ASSERT_EQUAL_UINT16(0, speedMsToMaestro(1000, 2000, 0));
  TEST_ASSERT_EQUAL_UINT16(0, speedMsToMaestro(1500, 1500, 500));
  // Very slow clamps at minimum 1
  TEST_ASSERT_EQUAL_UINT16(1, speedMsToMaestro(1500, 1505, 60000));
  // Very fast clamps to 16383
  TEST_ASSERT_EQUAL_UINT16(16383, speedMsToMaestro(500, 2500, 1));
}

void test_wcb_maestro_formatting() {
  char buf[48];
  TEST_ASSERT_TRUE(formatWcbMaestroSpeed(2, 5, 80, buf, sizeof(buf)));
  TEST_ASSERT_EQUAL_STRING(";M2,setSpeed,5,80", buf);
  TEST_ASSERT_TRUE(formatWcbMaestroTarget(9, 23, 6000, buf, sizeof(buf)));
  TEST_ASSERT_EQUAL_STRING(";M9,setTarget,23,6000", buf);

  TEST_ASSERT_FALSE(formatWcbMaestroSpeed(0, 0, 10, buf, sizeof(buf)));
  TEST_ASSERT_FALSE(formatWcbMaestroSpeed(10, 0, 10, buf, sizeof(buf)));
  TEST_ASSERT_FALSE(formatWcbMaestroSpeed(1, 24, 10, buf, sizeof(buf)));
  TEST_ASSERT_FALSE(formatWcbMaestroTarget(1, 0, 16384, buf, sizeof(buf)));
  TEST_ASSERT_FALSE(formatWcbMaestroTarget(1, 0, 6000, buf, 4));
  TEST_ASSERT_FALSE(formatWcbMaestroSpeed(1, 0, 10, nullptr, 16));
}

void test_kind_and_safe_text_helpers() {
  ManualKind k;
  TEST_ASSERT_TRUE(kindFromName("maestro", k) && k == ManualKind::kMaestro);
  TEST_ASSERT_TRUE(kindFromName("wcb_maestro", k) && k == ManualKind::kWcbMaestro);
  TEST_ASSERT_TRUE(kindFromName("other", k) && k == ManualKind::kOther);
  TEST_ASSERT_FALSE(kindFromName("nope", k));
  TEST_ASSERT_FALSE(kindFromName(nullptr, k));

  TEST_ASSERT_EQUAL_STRING("maestro", kindName(ManualKind::kMaestro));
  TEST_ASSERT_EQUAL_STRING("wcb_maestro", kindName(ManualKind::kWcbMaestro));
  TEST_ASSERT_EQUAL_STRING("other", kindName(ManualKind::kOther));

  TEST_ASSERT_TRUE(isSafeText("Dome/Panels", 28));
  TEST_ASSERT_FALSE(isSafeText("Bad|Pipe", 28));
  TEST_ASSERT_FALSE(isSafeText("Line\nBreak", 28));
  TEST_ASSERT_FALSE(isSafeText("12345", 4));
  TEST_ASSERT_FALSE(isSafeText(nullptr, 10));
}

// ---- Overrides CRUD ---------------------------------------------------------

void test_override_crud_single_field_and_capacity() {
  ServoStore s;
  TEST_ASSERT_TRUE(s.empty());
  TEST_ASSERT_TRUE(s.setOverride("ASTRO", 0, "Dome/Panels", "Door Four"));
  TEST_ASSERT_FALSE(s.empty());
  TEST_ASSERT_EQUAL(1, s.overrideCount());
  const LabelOverride *ov = s.findOverride("ASTRO", 0);
  TEST_ASSERT_NOT_NULL(ov);
  TEST_ASSERT_EQUAL_STRING("Dome/Panels", ov->group);
  TEST_ASSERT_EQUAL_STRING("Door Four", ov->label);

  // Update label only, preserving group
  TEST_ASSERT_TRUE(s.setOverrideField("ASTRO", 0, false, "Panel 4"));
  ov = s.findOverride("ASTRO", 0);
  TEST_ASSERT_EQUAL_STRING("Dome/Panels", ov->group);
  TEST_ASSERT_EQUAL_STRING("Panel 4", ov->label);

  // Clearing label keeps group; clearing group then auto-removes entry
  TEST_ASSERT_TRUE(s.setOverrideField("ASTRO", 0, false, ""));
  TEST_ASSERT_EQUAL(1, s.overrideCount());
  TEST_ASSERT_TRUE(s.setOverrideField("ASTRO", 0, true, ""));
  TEST_ASSERT_EQUAL(0, s.overrideCount());
  TEST_ASSERT_NULL(s.findOverride("ASTRO", 0));

  // Validation failures
  TEST_ASSERT_FALSE(s.setOverride("", 0, "G", "L"));
  TEST_ASSERT_FALSE(s.setOverride("BAD|B", 0, "G", "L"));
  TEST_ASSERT_FALSE(s.setOverride("ASTRO", 255, "G", "L"));
  TEST_ASSERT_FALSE(s.removeOverride("ASTRO", 0));

  // Capacity cap
  for (uint8_t i = 0; i < kMaxOverrides; i++) {
    TEST_ASSERT_TRUE(s.setOverride("AMIDALA", i, "", "Lbl"));
  }
  TEST_ASSERT_FALSE(s.setOverride("ASTRO", 0, "", "Overflow"));
  TEST_ASSERT_TRUE(s.removeOverride("AMIDALA", 0));
  TEST_ASSERT_TRUE(s.setOverride("ASTRO", 0, "", "Fits now"));
}

// ---- Manual servos CRUD -----------------------------------------------------

static ManualServo makeMaestro(const char *label, uint8_t ch, bool hasDev = false, uint8_t dev = 0) {
  ManualServo m = {};
  m.kind = ManualKind::kMaestro;
  m.hasDevice = hasDev;
  m.device = dev;
  m.channelNum = ch;
  snprintf(m.group, sizeof(m.group), "Body/Arms");
  snprintf(m.label, sizeof(m.label), "%s", label);
  m.closedUs = 1000;
  m.openUs = 2000;
  m.speedMs = 500;
  return m;
}

void test_manual_servo_crud_and_validation() {
  ServoStore s;

  // Maestro defaults blank board to "Maestro" and normalizes channel to CH<n>
  uint16_t id1 = s.addManual(makeMaestro("Upper Arm", 3));
  TEST_ASSERT_EQUAL_UINT16(1, id1);
  const ManualServo *m1 = s.findManual(id1);
  TEST_ASSERT_NOT_NULL(m1);
  TEST_ASSERT_EQUAL_STRING("Maestro", m1->board);
  TEST_ASSERT_EQUAL_STRING("CH3", m1->channel);

  // WCB Maestro defaults board to "WCB Maestro" and requires device 1..9
  ManualServo wcb = {};
  wcb.kind = ManualKind::kWcbMaestro;
  wcb.hasDevice = true;
  wcb.device = 2;
  wcb.channelNum = 7;
  snprintf(wcb.group, sizeof(wcb.group), "Dome/Periscope");
  snprintf(wcb.label, sizeof(wcb.label), "Lift");
  wcb.closedUs = 1100;
  wcb.openUs = 1900;
  wcb.speedMs = 400;
  uint16_t id2 = s.addManual(wcb);
  TEST_ASSERT_EQUAL_UINT16(2, id2);
  TEST_ASSERT_EQUAL_STRING("WCB Maestro", s.findManual(id2)->board);
  TEST_ASSERT_EQUAL_STRING("CH7", s.findManual(id2)->channel);

  // Other board requires explicit board and channel text
  ManualServo oth = {};
  oth.kind = ManualKind::kOther;
  snprintf(oth.board, sizeof(oth.board), "Periscope");
  snprintf(oth.channel, sizeof(oth.channel), "S1");
  snprintf(oth.group, sizeof(oth.group), "Dome/Periscope");
  snprintf(oth.label, sizeof(oth.label), "Dish Rotate");
  oth.closedUs = 1200;
  oth.openUs = 1800;
  oth.speedMs = 300;
  uint16_t id3 = s.addManual(oth);
  TEST_ASSERT_EQUAL_UINT16(3, id3);

  // Update id2
  wcb.openUs = 2100;
  TEST_ASSERT_TRUE(s.updateManual(id2, wcb));
  TEST_ASSERT_EQUAL_UINT16(2100, s.findManual(id2)->openUs);
  TEST_ASSERT_FALSE(s.updateManual(99, wcb));

  // Delete id2 and confirm new id does not collide
  TEST_ASSERT_TRUE(s.removeManual(id2));
  TEST_ASSERT_NULL(s.findManual(id2));
  TEST_ASSERT_FALSE(s.removeManual(id2));
  uint16_t id4 = s.addManual(makeMaestro("Lower Arm", 4, true, 12));
  TEST_ASSERT_EQUAL_UINT16(4, id4);

  // Validation rejections
  ManualServo badWcb = wcb;
  badWcb.device = 0;  // must be 1..9
  TEST_ASSERT_EQUAL_UINT16(0, s.addManual(badWcb));
  ManualServo badCh = makeMaestro("BadCh", 24);
  TEST_ASSERT_EQUAL_UINT16(0, s.addManual(badCh));
  ManualServo badPulse = makeMaestro("BadPulse", 0);
  badPulse.openUs = 5000;
  TEST_ASSERT_EQUAL_UINT16(0, s.addManual(badPulse));
  ManualServo badPipe = makeMaestro("Bad|Name", 0);
  TEST_ASSERT_EQUAL_UINT16(0, s.addManual(badPipe));
  ManualServo badOth = oth;
  badOth.board[0] = '\0';
  TEST_ASSERT_EQUAL_UINT16(0, s.addManual(badOth));
}

void test_manual_servo_capacity_cap() {
  ServoStore s;
  for (uint8_t i = 0; i < kMaxManualServos; i++) {
    TEST_ASSERT_TRUE(s.addManual(makeMaestro("Servo", i % 24)) > 0);
  }
  TEST_ASSERT_EQUAL_UINT16(0, s.addManual(makeMaestro("Overflow", 0)));
  TEST_ASSERT_TRUE(s.removeManual(1));
  TEST_ASSERT_TRUE(s.addManual(makeMaestro("Replaced", 0)) > 0);
}

// ---- Serialization, loadText, checkText -------------------------------------

void test_serialize_and_load_round_trip() {
  ServoStore a;
  a.setOverride("AMIDALA", 3, "Dome/Periscope", "Periscope Lift");
  a.setOverride("ASTRO", 0, "", "Front Door 4");
  a.addManual(makeMaestro("Upper Arm", 0, true, 14));
  ManualServo oth = {};
  oth.kind = ManualKind::kOther;
  snprintf(oth.board, sizeof(oth.board), "Custom");
  snprintf(oth.channel, sizeof(oth.channel), "P9");
  snprintf(oth.group, sizeof(oth.group), "Body/Other");
  snprintf(oth.label, sizeof(oth.label), "Vent");
  oth.closedUs = 1100;
  oth.openUs = 1900;
  oth.speedMs = 0;
  a.addManual(oth);

  String txt = a.serialize();
  config_restore::Report rep = ServoStore::checkText(txt.c_str(), txt.length());
  TEST_ASSERT_TRUE(rep.ok());
  TEST_ASSERT_EQUAL_UINT32(4, rep.settings);
  TEST_ASSERT_EQUAL_UINT32(4, rep.accepted);

  ServoStore b;
  b.loadText(txt.c_str(), txt.length());
  TEST_ASSERT_EQUAL(2, b.overrideCount());
  TEST_ASSERT_EQUAL(2, b.manualCount());
  TEST_ASSERT_EQUAL_STRING("Periscope Lift", b.findOverride("AMIDALA", 3)->label);
  TEST_ASSERT_EQUAL_STRING("Front Door 4", b.findOverride("ASTRO", 0)->label);
  TEST_ASSERT_TRUE(b.findManual(1)->hasDevice);
  TEST_ASSERT_EQUAL_UINT8(14, b.findManual(1)->device);
  TEST_ASSERT_EQUAL_STRING("Vent", b.findManual(2)->label);

  // Next ID resumes past loaded max ID
  uint16_t id3 = b.addManual(makeMaestro("Added Later", 5));
  TEST_ASSERT_EQUAL_UINT16(3, id3);
}

// A Maestro behind a DroidCANBridge (bridge_maestro): its board is the
// bridge's label, up to 32 characters (other kinds keep 16), with no default;
// the device is optional, like a Maestro on Amidala's port.
void test_bridge_maestro_servos() {
  ManualKind k;
  TEST_ASSERT_TRUE(kindFromName("bridge_maestro", k) && k == ManualKind::kBridgeMaestro);
  TEST_ASSERT_EQUAL_STRING("bridge_maestro", kindName(ManualKind::kBridgeMaestro));
  TEST_ASSERT_TRUE(isMaestroKind(ManualKind::kBridgeMaestro));
  TEST_ASSERT_TRUE(isMaestroKind(ManualKind::kWcbMaestro));
  TEST_ASSERT_FALSE(isMaestroKind(ManualKind::kOther));
  TEST_ASSERT_EQUAL(32, (int)maxBoardLen(ManualKind::kBridgeMaestro));
  TEST_ASSERT_EQUAL(16, (int)maxBoardLen(ManualKind::kMaestro));

  const char *label32 = "a-very-long-bridge-label-32-char";  // 32 characters
  TEST_ASSERT_EQUAL(32, (int)strlen(label32));
  ServoStore a;
  ManualServo m = makeMaestro("Left Arm", 7);
  m.kind = ManualKind::kBridgeMaestro;
  snprintf(m.board, sizeof(m.board), "%s", label32);
  uint16_t id = a.addManual(m);
  TEST_ASSERT_NOT_EQUAL(0, id);
  TEST_ASSERT_EQUAL_STRING("CH7", a.findManual(id)->channel);
  m.hasDevice = true;
  m.device = 3;
  snprintf(m.board, sizeof(m.board), "body-maestro");
  TEST_ASSERT_NOT_EQUAL(0, a.addManual(m));

  // Round trip through the file.
  String txt = a.serialize();
  TEST_ASSERT_TRUE(strstr(txt.c_str(), "servo=1|bridge_maestro|a-very-long-bridge-label-32-char||7|") != nullptr);
  TEST_ASSERT_TRUE(strstr(txt.c_str(), "servo=2|bridge_maestro|body-maestro|3|7|") != nullptr);
  ServoStore b;
  b.loadText(txt.c_str(), txt.length());
  TEST_ASSERT_EQUAL(2, b.manualCount());
  TEST_ASSERT_EQUAL_STRING(label32, b.findManual(1)->board);
  TEST_ASSERT_FALSE(b.findManual(1)->hasDevice);
  TEST_ASSERT_EQUAL_UINT8(3, b.findManual(2)->device);
  TEST_ASSERT_EQUAL((int)ManualKind::kBridgeMaestro, (int)b.findManual(2)->kind);

  // Refused: no label, a label over 32, a bad channel or device, and a
  // 17-character board on any other kind.
  ManualServo bad = makeMaestro("X", 1);
  bad.kind = ManualKind::kBridgeMaestro;
  TEST_ASSERT_FALSE(ServoStore::validateManual(bad));  // no label: there's no default bridge
  ManualServo out;
  TEST_ASSERT_FALSE(ServoStore::parseManualLine("servo=3|bridge_maestro|a-very-long-bridge-label-32-chars||1||X|1000|2000|500", out));
  TEST_ASSERT_FALSE(ServoStore::parseManualLine("servo=3|bridge_maestro|psi||24||X|1000|2000|500", out));
  TEST_ASSERT_FALSE(ServoStore::parseManualLine("servo=3|bridge_maestro|psi|128|1||X|1000|2000|500", out));
  TEST_ASSERT_FALSE(ServoStore::parseManualLine("servo=3|maestro|seventeen-chars-x||1||X|1000|2000|500", out));
  TEST_ASSERT_TRUE(ServoStore::parseManualLine("servo=3|bridge_maestro|seventeen-chars-x||1||X|1000|2000|500", out));
}

void test_load_text_crlf_dedup_and_check_text_errors() {
  std::string raw =
      "# comment\r\n"
      "\r\n"
      "override=AMIDALA|3|Old/Grp|Old Lbl\r\n"
      "override=AMIDALA|3|Dome/New|New Lbl\r\n"
      "bad=line\r\n"
      "servo=5|maestro|Maestro||2|Body/Arms|Arm|1000|2000|400\r\n"
      "servo=5|maestro|Maestro||2|Body/Arms|Arm v2|1050|2050|450\r";

  config_restore::Report rep = ServoStore::checkText(raw.data(), raw.size());
  TEST_ASSERT_FALSE(rep.ok());
  TEST_ASSERT_TRUE(rep.canForce());
  TEST_ASSERT_EQUAL_UINT32(5, rep.settings);
  TEST_ASSERT_EQUAL_UINT32(4, rep.accepted);
  TEST_ASSERT_EQUAL_UINT32(1, rep.problemCount);
  TEST_ASSERT_EQUAL_UINT32(5, rep.problems[0].line);
  TEST_ASSERT_EQUAL_STRING("bad=line", rep.problems[0].text);

  ServoStore s;
  s.loadText(raw.data(), raw.size());
  TEST_ASSERT_EQUAL(1, s.overrideCount());
  TEST_ASSERT_EQUAL_STRING("New Lbl", s.findOverride("AMIDALA", 3)->label);
  TEST_ASSERT_EQUAL(1, s.manualCount());
  TEST_ASSERT_EQUAL_STRING("Arm v2", s.findManual(5)->label);
  TEST_ASSERT_EQUAL_UINT16(6, s.addManual(makeMaestro("Next", 0)));

  // Too long line
  std::string tooLong = "override=ASTRO|0|G|" + std::string(kMaxLineLen + 10, 'x') + "\n";
  config_restore::Report rLong = ServoStore::checkText(tooLong.data(), tooLong.size());
  TEST_ASSERT_FALSE(rLong.ok());
  TEST_ASSERT_EQUAL_UINT32(1, rLong.problemCount);
  TEST_ASSERT_TRUE(rLong.problems[0].why == config_restore::Why::kTooLong);

  // Empty / comments only fails checkText
  TEST_ASSERT_FALSE(ServoStore::checkText("# only comment\n", 15).ok());
}

// ---- servos_json integration ------------------------------------------------

static std::string signed_(const std::string &body) {
  char sum[3];
  cap::writeChecksum(body.c_str(), body.size(), sum);
  return body + std::string(sum, 3);
}

static void feedMainLine(capi_hub::Hub &hub, const std::string &line, uint32_t now) {
  for (char c : line) hub.feedMain(c, now);
  hub.feedMain('\r', now);
}

struct StubTransport : capi_hub::Transport {
  std::vector<std::string> mainLines;
  bool mainReady() override { return true; }
  void writeMain(const char *line) override {
    size_t n = 0;
    cap::checkChecksum(line, strlen(line), n);
    mainLines.push_back(std::string(line, n));
  }
  bool meshReady() override { return false; }
  bool meshBroadcast(const char *) override { return false; }
  bool meshSend(uint8_t, const char *) override { return false; }
};

static std::string nonceOf(const std::string &who) { return who.substr(who.rfind(',') + 1); }

void test_servos_json_includes_overrides_manual_and_readiness() {
  StubTransport t;
  capi_hub::Hub hub(t, 1);

  uint32_t now = 0;
  hub.startRollCall(now);
  std::string nonce = nonceOf(t.mainLines.back());
  feedMainLine(hub, signed_("CAPI,ASTRO,CAPS,HERE," + nonce + ",1,Astro board,1.0,2026-12-16,7"), now + 10);
  for (now = 50; now <= 2100; now += 50) hub.tick(now);
  TEST_ASSERT_TRUE(hub.registerBoard("ASTRO", now));
  hub.tick(now);
  feedMainLine(hub, signed_("CAPI,ASTRO,CAPS,HDR,1,ESP32,1.0,2026-12-16,7,0,ASTRO"), now + 10);
  feedMainLine(hub, signed_("CAPI,ASTRO,CAPS,CAP,SERVO,1,1"), now + 20);
  feedMainLine(hub, signed_("CAPI,ASTRO,CAPS,END"), now + 30);
  now += 40;
  hub.tick(now);
  feedMainLine(hub, signed_("CAPI,ASTRO,SERVO,REC,0,P1,Dome/Panels,0,P,1100,1900,150,,idle,Door 4"), now + 10);
  feedMainLine(hub, signed_("CAPI,ASTRO,SERVO,END"), now + 20);

  AmidalaParameters p;
  memset(&p, 0, sizeof(p));
  p.minpulse = 1000;
  p.maxpulse = 2000;
  p.maestroPort = OptionalSerialPort::kSerial1;
  p.maestroDev = 12;
  p.wcbenable = true;
  for (uint8_t i = 0; i < 4; i++) p.pinRole[i] = PinRoleType::kServo;

  ServoStore store;
  store.setOverride("AMIDALA", 3, "Dome/Periscope", "Periscope Lift");
  store.setOverride("ASTRO", 0, "Dome/Front", "Top Door 4");
  store.addManual(makeMaestro("Upper Arm", 0));

  servo_channels::Channels owned = servo_channels::forBuild(DRIVE_SYSTEM_PWM, DOME_DRIVE_ROBOCLAW);
  MotorLock lock;
  String json = servos_json::build(p, hub, owned, lock, store);
  std::string j(json.c_str());

  TEST_ASSERT_TRUE(contains(j, "\"maestro_ready\":true"));
  TEST_ASSERT_TRUE(contains(j, "\"maestro_dev\":12"));
  TEST_ASSERT_TRUE(contains(j, "\"wcb_ready\":true"));
  TEST_ASSERT_TRUE(contains(j, "\"label\":\"Periscope Lift\""));
  TEST_ASSERT_TRUE(contains(j, "\"group\":\"Dome/Periscope\""));
  TEST_ASSERT_TRUE(contains(j, "\"label\":\"Top Door 4\""));
  TEST_ASSERT_TRUE(contains(j, "\"group\":\"Dome/Front\""));
  TEST_ASSERT_TRUE(contains(j, "\"orig_label\":\"Door 4\""));
  TEST_ASSERT_TRUE(contains(j, "\"orig_group\":\"Dome/Panels\""));
  TEST_ASSERT_TRUE(contains(j, "\"label_override\":true"));
  TEST_ASSERT_TRUE(contains(j, "\"group_override\":true"));
  TEST_ASSERT_TRUE(contains(j, "\"manual\":[{\"id\":1,\"kind\":\"maestro\""));
  TEST_ASSERT_TRUE(contains(j, "\"channel\":\"CH0\""));
  TEST_ASSERT_FALSE(contains(j, "gpio"));
  TEST_ASSERT_FALSE(contains(j, "GPIO"));
  // No CAN (the defaults): no bridges.
  TEST_ASSERT_TRUE(contains(j, "\"has_can\":false,\"can_ready\":false,\"bridges\":[]"));

  String withCan = servos_json::build(p, hub, owned, lock, store, true, true,
                                      "[{\"label\":\"body-maestro\",\"maestro\":true}]");
  TEST_ASSERT_TRUE(contains(std::string(withCan.c_str()),
                            "\"has_can\":true,\"can_ready\":true,\"bridges\":[{\"label\":\"body-maestro\",\"maestro\":true}]"));
  String nullList = servos_json::build(p, hub, owned, lock, store, true, false, nullptr);
  TEST_ASSERT_TRUE(contains(std::string(nullList.c_str()), "\"bridges\":[]"));
}

void test_named_groups_round_trip_validation_and_dispatch() {
  ServoStore a;
  NamedGroup g;
  strcpy(g.name, "Pie Panels");
  TEST_ASSERT_TRUE(ServoStore::parseMemberList("c:ASTRO:8,c:ASTRO:9,~c:ASTRO:10,c:ASTRO:35,c:BODY:1,a:3,~m:2",
                                               g.members, kMaxGroupMembers, g.memberCount));
  TEST_ASSERT_EQUAL_UINT8(7, g.memberCount);
  TEST_ASSERT_TRUE(a.upsertGroup(g));
  TEST_ASSERT_NOT_NULL(a.findGroup("pie panels"));

  // Duplicate member / bad name / bad tokens rejected
  NamedGroup dup;
  TEST_ASSERT_FALSE(ServoStore::parseMemberList("c:ASTRO:8,c:ASTRO:8", dup.members, kMaxGroupMembers, dup.memberCount));
  TEST_ASSERT_FALSE(ServoStore::parseMemberList("", dup.members, kMaxGroupMembers, dup.memberCount));
  TEST_ASSERT_FALSE(ServoStore::parseMemberList("x:1", dup.members, kMaxGroupMembers, dup.memberCount));
  TEST_ASSERT_FALSE(isValidGroupName("Bad|Name"));
  TEST_ASSERT_FALSE(isValidGroupName("Bad,Name"));

  // Rename and reject collision
  NamedGroup g2 = g;
  strcpy(g2.name, "Lower Panels");
  TEST_ASSERT_TRUE(a.upsertGroup(g2));
  NamedGroup renameBad = g;
  strcpy(renameBad.name, "Lower Panels");
  TEST_ASSERT_FALSE(a.renameAndUpsertGroup("Pie Panels", renameBad));
  NamedGroup renameOk = g;
  strcpy(renameOk.name, "Top Pies");
  TEST_ASSERT_TRUE(a.renameAndUpsertGroup("Pie Panels", renameOk));
  TEST_ASSERT_NULL(a.findGroup("Pie Panels"));
  TEST_ASSERT_NOT_NULL(a.findGroup("Top Pies"));

  // Serialize -> checkText -> loadText round-trip
  String txt = a.serialize();
  TEST_ASSERT_NOT_NULL(strstr(txt.c_str(), "group=Top Pies|c:ASTRO:8,c:ASTRO:9,~c:ASTRO:10,c:ASTRO:35,c:BODY:1,a:3,~m:2\n"));
  config_restore::Report rep = ServoStore::checkText(txt.c_str(), txt.length());
  TEST_ASSERT_TRUE(rep.ok());
  ServoStore b;
  b.loadText(txt.c_str(), txt.length());
  TEST_ASSERT_EQUAL_UINT8(2, b.groupCount());
  const NamedGroup *loaded = b.findGroup("Top Pies");
  TEST_ASSERT_NOT_NULL(loaded);
  TEST_ASSERT_EQUAL_UINT8(7, loaded->memberCount);
  TEST_ASSERT_TRUE(loaded->members[2].invert);
  TEST_ASSERT_TRUE(loaded->members[6].invert);

  // Dispatch buckets CAPI < 32 into normal vs invert masks, skips managed,
  // sends single CAPI for 1-bit mask and idx >= 32, and inverts amidala/manual.
  struct RecordingSink : public servo_group_dispatch::Sink {
    std::vector<std::string> ops;
    bool isCapiManaged(const char *board, uint8_t idx) override {
      return strcmp(board, "ASTRO") == 0 && idx == 9;
    }
    void moveCapiSingle(const char *board, uint8_t idx, int8_t sp, uint8_t ep,
                        uint16_t dur, sequence_store::EasingKind e) override {
      ops.push_back(std::string("cs:") + board + ":" + std::to_string(idx) + ":" +
                    std::to_string(sp) + "->" + std::to_string(ep) + "@" + std::to_string(dur) +
                    ":" + sequence_store::easingName(e));
    }
    void moveCapiMask(const char *board, uint32_t mask, int8_t sp, uint8_t ep,
                      uint16_t dur, sequence_store::EasingKind e) override {
      ops.push_back(std::string("cm:") + board + ":" + std::to_string(mask) + ":" +
                    std::to_string(sp) + "->" + std::to_string(ep) + "@" + std::to_string(dur) +
                    ":" + sequence_store::easingName(e));
    }
    void moveAmidala(uint8_t idx, int8_t sp, uint8_t ep,
                     uint16_t dur, sequence_store::EasingKind) override {
      ops.push_back(std::string("a:") + std::to_string(idx) + ":" +
                    std::to_string(sp) + "->" + std::to_string(ep) + "@" + std::to_string(dur));
    }
    void moveManual(uint16_t id, int8_t sp, uint8_t ep,
                    uint16_t dur, sequence_store::EasingKind) override {
      ops.push_back(std::string("m:") + std::to_string(id) + ":" +
                    std::to_string(sp) + "->" + std::to_string(ep) + "@" + std::to_string(dur));
    }
  } sink;

  // Test >1 bit mask + 1-bit inverted mask + managed skip + idx>=32 + manual invert
  NamedGroup dg;
  strcpy(dg.name, "Mixed");
  TEST_ASSERT_TRUE(ServoStore::parseMemberList("c:ASTRO:8,c:ASTRO:9,c:ASTRO:11,~c:ASTRO:10,c:ASTRO:35,c:BODY:1,a:3,~m:2",
                                               dg.members, kMaxGroupMembers, dg.memberCount));
  servo_group_dispatch::dispatchGroup(dg, 20, 80, 500, sequence_store::EasingKind::kEaseInOut, sink);
  auto hasOp = [&](const std::string &s) {
    for (const auto &o : sink.ops) if (o == s) return true;
    return false;
  };
  TEST_ASSERT_TRUE(hasOp("cm:ASTRO:2304:20->80@500:ease-in-out"));   // bits 8 + 11 (9 skipped as managed)
  TEST_ASSERT_TRUE(hasOp("cs:ASTRO:10:80->20@500:ease-in-out"));     // inverted single bit
  TEST_ASSERT_TRUE(hasOp("cs:ASTRO:35:20->80@500:ease-in-out"));     // idx >= 32
  TEST_ASSERT_TRUE(hasOp("cs:BODY:1:20->80@500:ease-in-out"));       // single bit on BODY
  TEST_ASSERT_TRUE(hasOp("a:3:20->80@500"));
  TEST_ASSERT_TRUE(hasOp("m:2:80->20@500"));                         // inverted manual

  // Remove
  TEST_ASSERT_TRUE(b.removeGroup("Top Pies"));
  TEST_ASSERT_FALSE(b.removeGroup("Top Pies"));
  TEST_ASSERT_EQUAL_UINT8(1, b.groupCount());
}

int main(int, char **) {
  UNITY_BEGIN();
  RUN_TEST(test_pct_to_us_and_maestro_target);
  RUN_TEST(test_speed_ms_to_maestro);
  RUN_TEST(test_wcb_maestro_formatting);
  RUN_TEST(test_kind_and_safe_text_helpers);
  RUN_TEST(test_override_crud_single_field_and_capacity);
  RUN_TEST(test_manual_servo_crud_and_validation);
  RUN_TEST(test_manual_servo_capacity_cap);
  RUN_TEST(test_serialize_and_load_round_trip);
  RUN_TEST(test_bridge_maestro_servos);
  RUN_TEST(test_load_text_crlf_dedup_and_check_text_errors);
  RUN_TEST(test_servos_json_includes_overrides_manual_and_readiness);
  RUN_TEST(test_named_groups_round_trip_validation_and_dispatch);
  return UNITY_END();
}
