// test_capi_hub.cpp
// Amidala's Capabilities API hub (capi_hub.h): the roll call over the main
// port and the mesh, registering and forgetting boards, pings, reading
// capabilities, the registry file and the Network page's JSON.

#include <memory>
#include <string>
#include <vector>
#include "arduino_mock.h"
#include "capi/capi_hub.h"
#include "capi/capi_routes.h"
#include "can/can_routes.h"
#include <capabilities/pundercan/exchange.h>
#include "punder_can/static_node.h"
#include <unity.h>

void setUp(void) {}
void tearDown(void) {}

namespace cap = capabilities;

// Records what the hub sends, as lines without their checksum.
struct FakeTransport : capi_hub::Transport {
  bool main = true, mesh = true, can = false;
  std::vector<std::string> canLines;
  uint8_t canNode = 0;  // what canNodeFor() answers
  std::vector<std::string> mainLines;
  std::vector<std::string> meshBroadcasts;
  std::vector<std::pair<uint8_t, std::string>> meshSends;

  static std::string body(const char *line) {
    size_t n = 0;
    cap::checkChecksum(line, strlen(line), n);
    return std::string(line, n);
  }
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
  bool canReady() override { return can; }
  bool canSend(const char *line, size_t size) override {
    canLines.push_back(body(std::string(line, size).c_str()));
    return true;
  }
  uint8_t canNodeFor(const char *) override { return canNode; }
  void clear() {
    canLines.clear();
    mainLines.clear();
    meshBroadcasts.clear();
    meshSends.clear();
  }
};

// A board's line with its checksum.
static std::string signed_(const std::string &body) {
  char sum[3];  // writeChecksum writes "*HH"
  cap::writeChecksum(body.c_str(), body.size(), sum);
  return body + std::string(sum, 3);
}

// The nonce of a WHO? line: its last field.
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

static std::string json(const capi_hub::Hub &hub) {
  String s;
  hub.appendJson(s);
  return std::string(s.c_str());
}

static bool contains(const std::string &hay, const char *needle) {
  return hay.find(needle) != std::string::npos;
}

// ---- Roll call ----


void test_roll_call_goes_out_on_both_ports_and_finds_boards() {
  FakeTransport t;
  capi_hub::Hub hub(t, 1);
  TEST_ASSERT_TRUE(hub.startRollCall(0));
  TEST_ASSERT_EQUAL(1, (int)t.mainLines.size());
  TEST_ASSERT_EQUAL(1, (int)t.meshBroadcasts.size());
  TEST_ASSERT_EQUAL_STRING(t.mainLines[0].c_str(), t.meshBroadcasts[0].c_str());
  TEST_ASSERT_EQUAL(0, t.mainLines[0].find("CAPI,*,WHO?,"));
  std::string nonce = nonceOf(t.mainLines[0]);

  feedMainLine(hub, here("ASTRO", nonce), 100);
  hub.feedMesh(5, here("BODY", nonce).c_str(), 120);
  TEST_ASSERT_EQUAL(2, hub.client().boardCount());

  std::string j = json(hub);
  TEST_ASSERT_TRUE(contains(j, "\"id\":\"ASTRO\""));
  TEST_ASSERT_TRUE(contains(j, "\"link\":\"main\""));
  TEST_ASSERT_TRUE(contains(j, "\"link\":\"mesh\",\"node\":5"));
  TEST_ASSERT_TRUE(contains(j, "\"registered\":false"));
  TEST_ASSERT_TRUE(contains(j, "\"rollcall\":true"));

  // A second roll call can't start while one runs.
  TEST_ASSERT_FALSE(hub.startRollCall(200));
  for (uint32_t now = 0; now <= 2000; now += 50) hub.tick(now);
  TEST_ASSERT_FALSE(hub.rollCallRunning());
  TEST_ASSERT_TRUE(contains(json(hub), "\"rollcall\":false"));
}

void test_found_boards_are_not_pinged_until_registered() {
  FakeTransport t;
  capi_hub::Hub hub(t, 1);
  hub.startRollCall(0);
  feedMainLine(hub, here("ASTRO", nonceOf(t.mainLines[0])), 100);
  for (uint32_t now = 0; now <= 2000; now += 50) hub.tick(now);
  t.clear();
  for (uint32_t now = 2000; now <= 200000; now += 1000) hub.tick(now);
  TEST_ASSERT_EQUAL(0, (int)t.mainLines.size());
  TEST_ASSERT_EQUAL(0, (int)t.meshBroadcasts.size());
}

void test_non_capi_lines_and_bad_checksums_are_ignored() {
  FakeTransport t;
  capi_hub::Hub hub(t, 1);
  hub.startRollCall(0);
  std::string nonce = nonceOf(t.mainLines[0]);
  feedMainLine(hub, "DM:OPEN", 10);
  std::string bad = here("ASTRO", nonce);
  bad[bad.size() - 1] = bad[bad.size() - 1] == '0' ? '1' : '0';
  feedMainLine(hub, bad, 20);
  hub.feedMesh(3, "BD:LDOOR", 30);
  TEST_ASSERT_EQUAL(0, hub.client().boardCount());
}

// ---- Registering, CAPS? and pings ----

// Runs a roll call that finds `id` on the main port, and registers it.
static void findAndRegister(capi_hub::Hub &hub, FakeTransport &t, const char *id, uint32_t &now) {
  hub.startRollCall(now);
  feedMainLine(hub, here(id, nonceOf(t.mainLines.back())), now + 50);
  for (uint32_t end = now + 2000; now <= end; now += 50) hub.tick(now);
  TEST_ASSERT_TRUE(hub.registerBoard(id, now));
}

void test_registering_reads_capabilities() {
  FakeTransport t;
  capi_hub::Hub hub(t, 1);
  uint32_t now = 0;
  findAndRegister(hub, t, "ASTRO", now);
  TEST_ASSERT_TRUE(hub.takeRegistryChanged());
  t.clear();
  hub.tick(now);
  TEST_ASSERT_EQUAL(1, (int)t.mainLines.size());
  TEST_ASSERT_EQUAL_STRING("CAPI,ASTRO,CAPS?", t.mainLines[0].c_str());
  TEST_ASSERT_EQUAL(0, (int)t.meshBroadcasts.size());

  feedMainLine(hub, signed_("CAPI,ASTRO,CAPS,HDR,1,ESP32,1.0+gabc,2026-12-16,7,1,ASTRO board"), now + 10);
  feedMainLine(hub, signed_("CAPI,ASTRO,CAPS,CAP,SERVO,1,19"), now + 20);
  feedMainLine(hub, signed_("CAPI,ASTRO,CAPS,CAP,OTA,1"), now + 30);
  feedMainLine(hub, signed_("CAPI,ASTRO,CAPS,END"), now + 40);

  const capi_hub::BoardExtra &x = hub.extra(0);
  TEST_ASSERT_TRUE(x.capsRead);
  TEST_ASSERT_EQUAL(2, x.capCount);
  TEST_ASSERT_EQUAL_STRING("SERVO", x.caps[0].name);
  TEST_ASSERT_EQUAL(19, x.caps[0].count);
  TEST_ASSERT_FALSE(x.caps[1].hasCount);
  TEST_ASSERT_TRUE(x.dirty);
  std::string j = json(hub);
  TEST_ASSERT_TRUE(contains(j, "\"type\":\"ESP32\""));
  TEST_ASSERT_TRUE(contains(j, "{\"name\":\"SERVO\",\"version\":1,\"count\":19}"));
  TEST_ASSERT_TRUE(contains(j, "{\"name\":\"OTA\",\"version\":1,\"count\":null}"));
  TEST_ASSERT_TRUE(contains(j, "\"unsaved\":true"));
}

void test_registered_board_is_not_periodically_pinged() {
  FakeTransport t;
  capi_hub::Hub hub(t, 1);
  uint32_t now = 0;
  findAndRegister(hub, t, "ASTRO", now);
  hub.tick(now);  // CAPS?
  feedMainLine(hub, signed_("CAPI,ASTRO,CAPS,END"), now + 10);
  t.clear();
  uint32_t start = now;
  for (; now < start + 3 * capi_hub::kPingMs; now += 500) hub.tick(now);
  TEST_ASSERT_EQUAL(0, (int)t.mainLines.size());
  TEST_ASSERT_EQUAL(0, (int)t.meshBroadcasts.size());
  TEST_ASSERT_EQUAL(0, (int)t.meshSends.size());
}

void test_board_that_stops_answering_is_marked_not_reporting() {
  FakeTransport t;
  capi_hub::Hub hub(t, 1);
  uint32_t now = 0;
  findAndRegister(hub, t, "ASTRO", now);
  hub.tick(now);  // CAPS?, never answered
  for (uint32_t end = now + 1000; now < end; now += 50) hub.tick(now);
  TEST_ASSERT_FALSE(hub.extra(0).capsRead);
  TEST_ASSERT_TRUE(contains(json(hub), "\"status\":\"not reporting\""));
  bool logged = false;
  while (const char *l = hub.takeLog()) logged = logged || strstr(l, "ASTRO isn't answering");
  TEST_ASSERT_TRUE(logged);
}

void test_mesh_board_gets_requests_by_unicast_to_its_node() {
  FakeTransport t;
  capi_hub::Hub hub(t, 1);
  hub.startRollCall(0);
  hub.feedMesh(9, here("BODY", nonceOf(t.meshBroadcasts[0])).c_str(), 50);
  uint32_t now = 0;
  for (; now <= 2000; now += 50) hub.tick(now);
  hub.registerBoard("BODY", now);
  t.clear();
  hub.tick(now);
  TEST_ASSERT_EQUAL(0, (int)t.mainLines.size());
  TEST_ASSERT_EQUAL(0, (int)t.meshBroadcasts.size());
  TEST_ASSERT_EQUAL(1, (int)t.meshSends.size());
  TEST_ASSERT_EQUAL(9, t.meshSends[0].first);
  TEST_ASSERT_EQUAL_STRING("CAPI,BODY,CAPS?", t.meshSends[0].second.c_str());
}

void test_main_port_held_by_maestro_sends_nothing_there() {
  FakeTransport t;
  t.main = false;
  capi_hub::Hub hub(t, 1);
  hub.startRollCall(0);
  TEST_ASSERT_EQUAL(0, (int)t.mainLines.size());
  TEST_ASSERT_EQUAL(1, (int)t.meshBroadcasts.size());
}

void test_duplicate_id_is_logged() {
  FakeTransport t;
  capi_hub::Hub hub(t, 1);
  hub.startRollCall(0);
  std::string nonce = nonceOf(t.mainLines[0]);
  feedMainLine(hub, here("ASTRO", nonce), 50);
  feedMainLine(hub, here("ASTRO", nonce), 60);
  TEST_ASSERT_TRUE(contains(json(hub), "\"status\":\"duplicate\""));
  bool logged = false;
  while (const char *l = hub.takeLog()) logged = logged || strstr(l, "two boards answer as ASTRO");
  TEST_ASSERT_TRUE(logged);
}

void test_bridged_here_mesh_then_main_is_not_duplicate() {
  FakeTransport t;
  capi_hub::Hub hub(t, 1);
  hub.startRollCall(0);
  std::string r1 = nonceOf(t.mainLines[0]);

  hub.feedMesh(4, here("ASTRO", r1).c_str(), 50);
  feedMainLine(hub, here("ASTRO", r1), 60);

  uint32_t now = 0;
  for (; now <= 750; now += 50) hub.tick(now);
  std::string r2 = nonceOf(t.mainLines.back());
  TEST_ASSERT_FALSE(r1 == r2);

  hub.feedMesh(4, here("ASTRO", r2).c_str(), now + 50);
  feedMainLine(hub, here("ASTRO", r2), now + 60);

  for (; now <= 2000; now += 50) hub.tick(now);
  TEST_ASSERT_EQUAL(1, hub.client().boardCount());
  std::string j = json(hub);
  TEST_ASSERT_TRUE(contains(j, "\"id\":\"ASTRO\""));
  TEST_ASSERT_TRUE(contains(j, "\"status\":\"reporting\""));
  TEST_ASSERT_TRUE(contains(j, "\"link\":\"mesh\",\"node\":4"));
  TEST_ASSERT_FALSE(contains(j, "\"status\":\"duplicate\""));
  while (const char *l = hub.takeLog()) TEST_ASSERT_NULL(strstr(l, "two boards answer as ASTRO"));

  TEST_ASSERT_TRUE(hub.registerBoard("ASTRO", now));
  t.clear();
  hub.tick(now);
  TEST_ASSERT_EQUAL(0, (int)t.mainLines.size());
  TEST_ASSERT_EQUAL(0, (int)t.meshBroadcasts.size());
  TEST_ASSERT_EQUAL(1, (int)t.meshSends.size());
  TEST_ASSERT_EQUAL(4, t.meshSends[0].first);
  TEST_ASSERT_EQUAL_STRING("CAPI,ASTRO,CAPS?", t.meshSends[0].second.c_str());

  // Bridged echo of the CAPS reply on main is ignored; the mesh reply completes it.
  std::string hdr = signed_("CAPI,ASTRO,CAPS,HDR,1,ESP32,1.0+gabc,2026-12-16,7,0,ASTRO board");
  std::string capLine = signed_("CAPI,ASTRO,CAPS,CAP,SERVO,1,4");
  std::string end = signed_("CAPI,ASTRO,CAPS,END");
  hub.feedMesh(4, hdr.c_str(), now + 10);
  feedMainLine(hub, hdr, now + 12);
  hub.feedMesh(4, capLine.c_str(), now + 20);
  feedMainLine(hub, end, now + 22);  // premature bridged END on main must be ignored
  TEST_ASSERT_FALSE(hub.extra(0).capsRead);
  hub.feedMesh(4, end.c_str(), now + 30);
  TEST_ASSERT_TRUE(hub.extra(0).capsRead);
  TEST_ASSERT_EQUAL(1, hub.extra(0).capCount);
}

void test_bridged_here_main_then_mesh_promotes_to_mesh() {
  FakeTransport t;
  capi_hub::Hub hub(t, 1);
  hub.startRollCall(0);
  std::string r1 = nonceOf(t.mainLines[0]);

  feedMainLine(hub, here("ASTRO", r1), 50);
  hub.feedMesh(4, here("ASTRO", r1).c_str(), 60);

  uint32_t now = 0;
  for (; now <= 750; now += 50) hub.tick(now);
  std::string r2 = nonceOf(t.mainLines.back());
  TEST_ASSERT_FALSE(r1 == r2);

  feedMainLine(hub, here("ASTRO", r2), now + 50);
  hub.feedMesh(4, here("ASTRO", r2).c_str(), now + 60);

  for (; now <= 2000; now += 50) hub.tick(now);
  TEST_ASSERT_EQUAL(1, hub.client().boardCount());
  std::string j = json(hub);
  TEST_ASSERT_TRUE(contains(j, "\"status\":\"reporting\""));
  TEST_ASSERT_TRUE(contains(j, "\"link\":\"mesh\",\"node\":4"));
  TEST_ASSERT_FALSE(contains(j, "\"status\":\"duplicate\""));
  while (const char *l = hub.takeLog()) TEST_ASSERT_NULL(strstr(l, "two boards answer as ASTRO"));

  TEST_ASSERT_TRUE(hub.registerBoard("ASTRO", now));
  t.clear();
  hub.tick(now);
  TEST_ASSERT_EQUAL(0, (int)t.mainLines.size());
  TEST_ASSERT_EQUAL(1, (int)t.meshSends.size());
  TEST_ASSERT_EQUAL(4, t.meshSends[0].first);
  TEST_ASSERT_EQUAL_STRING("CAPI,ASTRO,CAPS?", t.meshSends[0].second.c_str());
}

void test_bridged_here_main_then_mesh_round2_mesh_lost_stays_reporting() {
  FakeTransport t;
  capi_hub::Hub hub(t, 1);
  hub.startRollCall(0);
  std::string r1 = nonceOf(t.mainLines[0]);

  feedMainLine(hub, here("ASTRO", r1), 50);
  hub.feedMesh(4, here("ASTRO", r1).c_str(), 60);

  uint32_t now = 0;
  for (; now <= 750; now += 50) hub.tick(now);
  std::string r2 = nonceOf(t.mainLines.back());

  // Mesh packet dropped in round 2: only the main copy arrives.
  feedMainLine(hub, here("ASTRO", r2), now + 50);

  for (; now <= 2000; now += 50) hub.tick(now);
  TEST_ASSERT_EQUAL(1, hub.client().boardCount());
  std::string j = json(hub);
  TEST_ASSERT_TRUE(contains(j, "\"status\":\"reporting\""));
  TEST_ASSERT_FALSE(contains(j, "\"status\":\"duplicate\""));
  while (const char *l = hub.takeLog()) TEST_ASSERT_NULL(strstr(l, "two boards answer as ASTRO"));
}

void test_duplicate_id_same_port_mesh_still_flagged() {
  FakeTransport t;
  capi_hub::Hub hub(t, 1);
  hub.startRollCall(0);
  std::string nonce = nonceOf(t.mainLines[0]);

  hub.feedMesh(2, here("ASTRO", nonce).c_str(), 50);
  feedMainLine(hub, here("ASTRO", nonce), 55);
  hub.feedMesh(3, here("ASTRO", nonce).c_str(), 60);
  feedMainLine(hub, here("ASTRO", nonce), 65);

  TEST_ASSERT_TRUE(contains(json(hub), "\"status\":\"duplicate\""));
  bool logged = false;
  while (const char *l = hub.takeLog()) logged = logged || strstr(l, "two boards answer as ASTRO");
  TEST_ASSERT_TRUE(logged);
}

void test_duplicate_id_different_info_across_main_and_mesh_still_flagged() {
  FakeTransport t;
  capi_hub::Hub hub(t, 1);
  hub.startRollCall(0);
  std::string nonce = nonceOf(t.mainLines[0]);

  feedMainLine(hub, here("ASTRO", nonce, "1.0+gaaa", "7"), 50);
  hub.feedMesh(4, here("ASTRO", nonce, "2.0+gbbb", "7").c_str(), 60);

  TEST_ASSERT_TRUE(contains(json(hub), "\"status\":\"duplicate\""));
  bool logged = false;
  while (const char *l = hub.takeLog()) logged = logged || strstr(l, "two boards answer as ASTRO");
  TEST_ASSERT_TRUE(logged);
}

void test_duplicate_id_across_can_and_mesh_still_flagged() {
  FakeTransport t;
  t.can = true;
  t.canNode = 30;
  capi_hub::Hub hub(t, 1);
  hub.startRollCall(0);
  std::string nonce = nonceOf(t.canLines[0]);
  std::string line = here("ASTRO", nonce);

  hub.clientForCan().receive(capi_hub::kCanPort, line.c_str(), line.size(), 50);
  hub.feedMesh(4, line.c_str(), 60);

  TEST_ASSERT_TRUE(contains(json(hub), "\"status\":\"duplicate\""));
  bool logged = false;
  while (const char *l = hub.takeLog()) logged = logged || strstr(l, "two boards answer as ASTRO");
  TEST_ASSERT_TRUE(logged);
}

void test_forget_stops_pings_and_unregisters() {
  FakeTransport t;
  capi_hub::Hub hub(t, 1);
  uint32_t now = 0;
  findAndRegister(hub, t, "ASTRO", now);
  hub.takeRegistryChanged();
  hub.takeCacheChanged();
  TEST_ASSERT_TRUE(hub.forgetBoard("ASTRO"));
  TEST_ASSERT_TRUE(hub.takeRegistryChanged());
  TEST_ASSERT_TRUE(hub.takeCacheChanged());
  TEST_ASSERT_FALSE(contains(json(hub), "\"id\":\"ASTRO\""));
  TEST_ASSERT_FALSE(hub.forgetBoard("ASTRO"));
  TEST_ASSERT_FALSE(hub.forgetBoard("NOPE"));
  TEST_ASSERT_FALSE(hub.registerBoard("NOPE", now));
  t.clear();
  for (uint32_t end = now + 2 * capi_hub::kPingMs; now < end; now += 500) hub.tick(now);
  TEST_ASSERT_EQUAL(0, (int)t.mainLines.size());
  TEST_ASSERT_EQUAL(0, hub.registeredCount());

  // A forgotten board reappears when an explicit roll call finds it again.
  hub.startRollCall(now);
  feedMainLine(hub, here("ASTRO", nonceOf(t.mainLines.back())), now + 50);
  for (uint32_t end = now + 2000; now <= end; now += 50) hub.tick(now);
  TEST_ASSERT_TRUE(contains(json(hub), "\"id\":\"ASTRO\""));
  TEST_ASSERT_TRUE(contains(json(hub), "\"registered\":false"));
}

void test_forget_offline_and_unknown_board_removes_immediately() {
  FakeTransport t;
  capi_hub::Hub hub(t, 1);
  TEST_ASSERT_TRUE(hub.loadRegistryLine("OFF,Offline board,1.0+gabc,2026-12-16,1"));
  hub.tick(0);  // uncached legacy entry sends startup ping
  for (uint32_t now = 50; now <= 1000; now += 50) hub.tick(now);
  TEST_ASSERT_TRUE(contains(json(hub), "\"status\":\"not reporting\""));
  TEST_ASSERT_TRUE(hub.forgetBoard("OFF"));
  TEST_ASSERT_FALSE(contains(json(hub), "\"id\":\"OFF\""));
  TEST_ASSERT_EQUAL(0, hub.registeredCount());
  TEST_ASSERT_FALSE(hub.hasCachedData());
}

void test_reread_sends_caps_again() {
  FakeTransport t;
  capi_hub::Hub hub(t, 1);
  uint32_t now = 0;
  findAndRegister(hub, t, "ASTRO", now);
  hub.tick(now);
  feedMainLine(hub, signed_("CAPI,ASTRO,CAPS,END"), now + 10);
  TEST_ASSERT_FALSE(hub.reread("NOPE", now));
  TEST_ASSERT_TRUE(hub.reread("ASTRO", now + 20));
  t.clear();
  hub.tick(now + 30);
  TEST_ASSERT_EQUAL(1, (int)t.mainLines.size());
  TEST_ASSERT_EQUAL_STRING("CAPI,ASTRO,CAPS?", t.mainLines[0].c_str());
}

void test_manual_ping_board_checks_single_board_and_recovers_status() {
  FakeTransport t;
  capi_hub::Hub hub(t, 1);
  uint32_t now = 0;
  hub.startRollCall(now);
  std::string rc = nonceOf(t.mainLines[0]);
  feedMainLine(hub, here("ASTRO", rc, "1.0+gabc", "7"), now + 10);
  hub.feedMesh(4, here("BODY", rc, "1.0+gdef", "3").c_str(), now + 20);
  while (hub.rollCallRunning()) {
    now += 50;
    hub.tick(now);
  }

  TEST_ASSERT_FALSE(hub.pingBoard("NOPE", now));
  TEST_ASSERT_FALSE(hub.pingBoard("ASTRO", now));  // unregistered

  TEST_ASSERT_TRUE(hub.registerBoard("ASTRO", now));
  TEST_ASSERT_TRUE(hub.registerBoard("BODY", now));
  hub.tick(now);
  feedMainLine(hub, signed_("CAPI,ASTRO,CAPS,HDR,1,ESP32,1.0+gabc,2026-12-16,7,0,ASTRO"), now + 5);
  feedMainLine(hub, signed_("CAPI,ASTRO,CAPS,CAP,SERVO,1,1"), now + 10);
  feedMainLine(hub, signed_("CAPI,ASTRO,CAPS,END"), now + 15);
  hub.feedMesh(4, signed_("CAPI,BODY,CAPS,END").c_str(), now + 15);
  now += 20;
  hub.tick(now);  // SERVO,LIST?
  feedMainLine(hub, signed_("CAPI,ASTRO,SERVO,END"), now + 5);
  now += 10;
  hub.takeCacheChanged();
  while (hub.takeLog()) {}

  // Manual ping hits ASTRO only (nothing sent to BODY on mesh).
  t.clear();
  TEST_ASSERT_TRUE(hub.pingBoard("ASTRO", now));
  TEST_ASSERT_EQUAL(1, (int)t.mainLines.size());
  TEST_ASSERT_EQUAL(0, t.mainLines[0].find("CAPI,ASTRO,WHO?,"));
  TEST_ASSERT_EQUAL(0, (int)t.meshSends.size());
  TEST_ASSERT_EQUAL(0, (int)t.meshBroadcasts.size());

  // Timeout marks ASTRO not reporting and logs it.
  now += 600;
  hub.tick(now);
  TEST_ASSERT_TRUE(contains(json(hub), "\"id\":\"ASTRO\""));
  TEST_ASSERT_TRUE(contains(json(hub), "\"status\":\"not reporting\""));
  bool logged = false;
  while (const char *l = hub.takeLog()) logged = logged || strstr(l, "ASTRO isn't answering");
  TEST_ASSERT_TRUE(logged);

  // Second manual ping answers with bumped config_rev -> recovers to reporting and refreshes list.
  t.clear();
  TEST_ASSERT_TRUE(hub.pingBoard("ASTRO", now));
  std::string nonce = nonceOf(t.mainLines[0]);
  feedMainLine(hub, here("ASTRO", nonce, "1.0+gabc", "8"), now + 10);
  TEST_ASSERT_FALSE(contains(json(hub), "\"status\":\"not reporting\""));
  TEST_ASSERT_TRUE(hub.extra(0).wantServoList);
  t.clear();
  now += 20;
  hub.tick(now);
  TEST_ASSERT_EQUAL(1, (int)t.mainLines.size());
  TEST_ASSERT_EQUAL_STRING("CAPI,ASTRO,SERVO,LIST?", t.mainLines[0].c_str());
  feedMainLine(hub, signed_("CAPI,ASTRO,SERVO,END"), now + 5);
  TEST_ASSERT_TRUE(hub.takeCacheChanged());

  // Duplicate ID board cannot be pinged manually.
  hub.startRollCall(now + 20);
  std::string dupNonce = nonceOf(t.mainLines.back());
  feedMainLine(hub, here("ASTRO", dupNonce), now + 30);
  feedMainLine(hub, here("ASTRO", dupNonce), now + 40);
  TEST_ASSERT_FALSE(hub.pingBoard("ASTRO", now + 50));
}

// ---- The registry file ----

void test_registry_round_trip_and_startup_ping() {
  FakeTransport t;
  capi_hub::Hub hub(t, 1);
  TEST_ASSERT_TRUE(hub.loadRegistryLine("ASTRO,Astro board,1.0+gabc,2026-12-16,7"));
  TEST_ASSERT_TRUE(hub.loadRegistryLine("DOMEC,Dome,2.1,,\r\n"));
  TEST_ASSERT_EQUAL(2, hub.registeredCount());
  char line[capi_hub::kRegistryLineSize];
  TEST_ASSERT_TRUE(hub.registryLine(0, line, sizeof(line)));
  TEST_ASSERT_EQUAL_STRING("ASTRO,Astro board,1.0+gabc,2026-12-16,7", line);
  TEST_ASSERT_TRUE(hub.registryLine(1, line, sizeof(line)));
  TEST_ASSERT_EQUAL_STRING("DOMEC,Dome,2.1,,", line);
  TEST_ASSERT_FALSE(hub.registryLine(2, line, sizeof(line)));

  // Both are pinged at the first tick, on every port, since neither port is known.
  hub.tick(0);
  TEST_ASSERT_EQUAL(2, (int)t.mainLines.size());
  TEST_ASSERT_EQUAL(2, (int)t.meshBroadcasts.size());
  TEST_ASSERT_EQUAL(0, t.mainLines[0].find("CAPI,ASTRO,WHO?,"));
  TEST_ASSERT_EQUAL(0, t.mainLines[1].find("CAPI,DOMEC,WHO?,"));
}

void test_registry_rejects_malformed_lines() {
  FakeTransport t;
  capi_hub::Hub hub(t, 1);
  TEST_ASSERT_FALSE(hub.loadRegistryLine(""));
  TEST_ASSERT_FALSE(hub.loadRegistryLine("ASTRO,only,three"));
  TEST_ASSERT_FALSE(hub.loadRegistryLine("ASTRO,a,b,c,d,e"));
  TEST_ASSERT_FALSE(hub.loadRegistryLine("ASTRO,a,b,c,notanumber"));
  TEST_ASSERT_FALSE(hub.loadRegistryLine("ASTRO,a,b,c,70000"));
  TEST_ASSERT_FALSE(hub.loadRegistryLine("bad id,a,b,c,1"));
  TEST_ASSERT_FALSE(hub.loadRegistryLine(",a,b,c,1"));
  TEST_ASSERT_EQUAL(0, hub.registeredCount());
}

void test_reflash_after_restart_rereads_and_resaves() {
  FakeTransport t;
  capi_hub::Hub hub(t, 1);
  hub.loadRegistryLine("ASTRO,Astro board,1.0+gold,2026-12-15,7");
  hub.tick(0);
  std::string ping = t.mainLines.back();
  feedMainLine(hub, here("ASTRO", nonceOf(ping), "1.0+gnew"), 50);
  bool logged = false;
  while (const char *l = hub.takeLog()) logged = logged || strstr(l, "ASTRO was reflashed (1.0+gnew)");
  TEST_ASSERT_TRUE(logged);
  TEST_ASSERT_TRUE(hub.takeRegistryChanged());
  t.clear();
  hub.tick(100);
  TEST_ASSERT_EQUAL_STRING("CAPI,ASTRO,CAPS?", t.mainLines.back().c_str());
  char line[capi_hub::kRegistryLineSize];
  hub.registryLine(0, line, sizeof(line));
  TEST_ASSERT_EQUAL_STRING("ASTRO,ASTRO board,1.0+gnew,2026-12-16,7", line);
}

// ---- CAN ----

void test_roll_call_goes_out_on_can_only_when_can_is_up() {
  FakeTransport t;
  capi_hub::Hub hub(t, 1);
  hub.startRollCall(0);
  TEST_ASSERT_EQUAL(0, (int)t.canLines.size());  // CAN off (V1, or switched off)
  for (uint32_t now = 0; now <= 2000; now += 50) hub.tick(now);

  t.can = true;
  hub.startRollCall(3000);
  TEST_ASSERT_EQUAL(1, (int)t.canLines.size());
  TEST_ASSERT_EQUAL_STRING(t.mainLines.back().c_str(), t.canLines[0].c_str());
}

void test_can_board_shows_its_node_and_is_pinged_on_can() {
  FakeTransport t;
  t.can = true;
  t.canNode = 30;
  capi_hub::Hub hub(t, 1);
  hub.startRollCall(0);
  std::string nonce = nonceOf(t.canLines[0]);
  std::string line = here("BODY", nonce);
  hub.clientForCan().receive(capi_hub::kCanPort, line.c_str(), line.size(), 100);
  for (uint32_t now = 0; now <= 2000; now += 50) hub.tick(now);
  TEST_ASSERT_TRUE(contains(json(hub), "\"link\":\"can\",\"node\":30"));

  TEST_ASSERT_TRUE(hub.registerBoard("BODY", 2000));
  t.clear();
  hub.tick(2050);
  TEST_ASSERT_EQUAL(1, (int)t.canLines.size());
  TEST_ASSERT_EQUAL(0, t.canLines[0].find("CAPI,BODY,CAPS?"));
  TEST_ASSERT_EQUAL(0, (int)t.mainLines.size());
  TEST_ASSERT_EQUAL(0, (int)t.meshBroadcasts.size());
}

// Amidala's CAN node and a board on node 30 that answers CAPI with the
// library's Board, joined by a two-node bus.
struct CanPort : punder_can::CanBus {
  std::vector<CanardCANFrame> out;
  bool send(const CanardCANFrame &f) override {
    out.push_back(f);
    return true;
  }
};

static uint32_t sNow = 1000;
static uint32_t clockNow() { return sNow; }

struct CanTransport : FakeTransport {
  capabilities::PunderCanClientPort *port = nullptr;
  bool canReady() override { return port != nullptr; }
  bool canSend(const char *line, size_t size) override { return port->send(line, size); }
  uint8_t canNodeFor(const char *id) override { return port->port().nodeFor(cap::Span::of(id)); }
};

struct CanRig {
  static constexpr cap::BoardDescription kDescription = {
      "BODY", "Body board", "ESP32-S3", "2.1+gdef", "2026-12-16", "", 0, "BD:"};
  punder_can::AmidalaNode amidala;
  punder_can::SmallNode boardNode;
  cap::Board board{kDescription, nullptr, nullptr, 41};
  cap::PunderCanBoard boardLink{board};
  CanPort pa, pb;
  CanTransport t;
  capi_hub::Hub hub{t, 7};
  capabilities::PunderCanClientPort port{amidala, hub.clientForCan(), capi_hub::kCanPort, &clockNow};

  CanRig() {
    t.main = false;
    t.mesh = false;
    t.port = &port;
    TEST_ASSERT_TRUE(boardLink.attach(boardNode));
    amidala.start(10, &pa, sNow);
    boardNode.start(30, &pb, sNow);
    run(sNow + 3000);
  }

  void run(uint32_t to) {
    for (uint32_t now = sNow + 10; now <= to; now += 10) {
      sNow = now;
      amidala.tick(now);
      boardNode.tick(now);
      hub.tick(now);
      for (int guard = 0; guard < 200 && (!pa.out.empty() || !pb.out.empty()); guard++) {
        std::vector<CanardCANFrame> a, b;
        a.swap(pa.out);
        b.swap(pb.out);
        for (const CanardCANFrame &f : b) amidala.onFrame(f, now);
        for (const CanardCANFrame &f : a) boardNode.onFrame(f, now);
      }
    }
  }
};
constexpr cap::BoardDescription CanRig::kDescription;

void test_board_on_can_is_found_and_its_capabilities_read() {
  CanRig r;
  TEST_ASSERT_TRUE(r.hub.startRollCall(sNow));
  r.run(sNow + 2500);
  TEST_ASSERT_EQUAL(1, r.hub.client().boardCount());
  std::string j = json(r.hub);
  TEST_ASSERT_TRUE(contains(j, "\"id\":\"BODY\""));
  TEST_ASSERT_TRUE(contains(j, "\"link\":\"can\",\"node\":30"));
  TEST_ASSERT_TRUE(contains(j, "\"firmware\":\"2.1+gdef\""));

  TEST_ASSERT_TRUE(r.hub.registerBoard("BODY", sNow));
  r.run(sNow + 500);
  j = json(r.hub);
  TEST_ASSERT_TRUE(contains(j, "\"capsRead\":true"));
  TEST_ASSERT_TRUE(contains(j, "\"type\":\"ESP32-S3\""));
  TEST_ASSERT_TRUE(contains(j, "\"status\":\"reporting\""));
  TEST_ASSERT_TRUE(contains(j, "\"prefixes\":[\"BD:\"]"));
}

// ---- Prefixes and command routing (#363 steps 3-5) ----

struct BoardSpec {
  const char *id;
  capi_hub::Port port;
  uint8_t node;
  std::vector<const char *> prefixes;
};

static void sendCapsForBoard(capi_hub::Hub &hub, const BoardSpec &spec, uint32_t &now) {
  auto sendReply = [&](const std::string &line, uint32_t at) {
    if (spec.port == capi_hub::kMainPort) {
      feedMainLine(hub, line, at);
    } else if (spec.port == capi_hub::kMeshPort) {
      hub.feedMesh(spec.node, line.c_str(), at);
    } else {
      hub.clientForCan().receive(capi_hub::kCanPort, line.c_str(), line.size(), at);
    }
  };
  uint32_t t0 = now + 10;
  sendReply(signed_(std::string("CAPI,") + spec.id + ",CAPS,HDR,1,ESP32,1.0+gabc,2026-12-16,7,0," + spec.id), t0);
  for (const char *px : spec.prefixes) {
    t0 += 10;
    sendReply(signed_(std::string("CAPI,") + spec.id + ",CAPS,PREFIX," + px), t0);
  }
  t0 += 10;
  sendReply(signed_(std::string("CAPI,") + spec.id + ",CAPS,END"), t0);
  now = t0 + 10;
}

// Finds, registers, and reads CAPS? (including prefixes) for all `specs` in one roll call.
static void setupBoards(capi_hub::Hub &hub, FakeTransport &t,
                        const std::vector<BoardSpec> &specs, uint32_t &now) {
  hub.startRollCall(now);
  for (const BoardSpec &s : specs) {
    if (s.port == capi_hub::kMainPort) {
      feedMainLine(hub, here(s.id, nonceOf(t.mainLines.back())), now + 50);
    } else if (s.port == capi_hub::kMeshPort) {
      hub.feedMesh(s.node, here(s.id, nonceOf(t.meshBroadcasts.back())).c_str(), now + 50);
    } else {
      std::string h = here(s.id, nonceOf(t.canLines.back()));
      hub.clientForCan().receive(capi_hub::kCanPort, h.c_str(), h.size(), now + 50);
    }
  }
  for (uint32_t end = now + 2000; now <= end; now += 50) hub.tick(now);

  for (const BoardSpec &s : specs) {
    TEST_ASSERT_TRUE(hub.registerBoard(s.id, now));
  }
  for (const BoardSpec &s : specs) {
    hub.tick(now);  // sends CAPS? for the next pending board
    sendCapsForBoard(hub, s, now);
  }
}

// Convenience wrapper for single-board tests.
static void setupBoardWithPrefixes(capi_hub::Hub &hub, FakeTransport &t, const char *id,
                                   capi_hub::Port port, uint8_t node,
                                   const std::vector<const char *> &prefixes, uint32_t &now) {
  setupBoards(hub, t, {{id, port, node, prefixes}}, now);
}

struct FakeSender : capi_routes::Sender {
  bool acceptMain = true;
  bool acceptMesh = true;
  bool acceptCan = true;
  std::vector<std::string> mainSent;
  std::vector<std::pair<uint8_t, std::string>> meshSent;
  std::vector<std::pair<uint8_t, std::string>> canSent;

  bool sendMain(const char *piece) override {
    if (!acceptMain) return false;
    mainSent.push_back(piece);
    return true;
  }
  bool sendMesh(uint8_t node, const char *piece) override {
    if (!acceptMesh) return false;
    meshSent.push_back({node, piece});
    return true;
  }
  bool sendCan(uint8_t node, const char *piece) override {
    if (!acceptCan) return false;
    canSent.push_back({node, piece});
    return true;
  }
};

void test_prefixes_collected_and_replaced_on_reread() {
  FakeTransport t;
  capi_hub::Hub hub(t, 1);
  uint32_t now = 0;
  setupBoardWithPrefixes(hub, t, "ASTRO", capi_hub::kMainPort, 0,
                         {"DM:", ":", "*", "@", "#AP", "~RT"}, now);

  const capi_hub::BoardExtra &x = hub.extra(0);
  TEST_ASSERT_EQUAL(6, x.prefixCount);
  TEST_ASSERT_EQUAL_STRING("DM:", x.prefixes[0]);
  TEST_ASSERT_EQUAL_STRING("~RT", x.prefixes[5]);

  std::string j = json(hub);
  TEST_ASSERT_TRUE(contains(j, "\"prefixes\":[\"DM:\",\":\",\"*\",\"@\",\"#AP\",\"~RT\"]"));
  TEST_ASSERT_TRUE(contains(j, "\"clashes\":[]"));

  // Re-reading replaces old prefixes instead of appending.
  TEST_ASSERT_TRUE(hub.reread("ASTRO", now));
  hub.tick(now + 10);
  feedMainLine(hub, signed_("CAPI,ASTRO,CAPS,HDR,1,ESP32,1.0+gabc,2026-12-16,7,0,ASTRO"), now + 20);
  feedMainLine(hub, signed_("CAPI,ASTRO,CAPS,PREFIX,DM:"), now + 30);
  feedMainLine(hub, signed_("CAPI,ASTRO,CAPS,PREFIX,:OP"), now + 40);
  feedMainLine(hub, signed_("CAPI,ASTRO,CAPS,END"), now + 50);

  TEST_ASSERT_EQUAL(2, x.prefixCount);
  TEST_ASSERT_EQUAL_STRING("DM:", x.prefixes[0]);
  TEST_ASSERT_EQUAL_STRING(":OP", x.prefixes[1]);
  TEST_ASSERT_TRUE(contains(json(hub), "\"prefixes\":[\"DM:\",\":OP\"]"));
}

void test_invalid_prefixes_and_duplicates_ignored() {
  FakeTransport t;
  capi_hub::Hub hub(t, 1);
  uint32_t now = 0;
  findAndRegister(hub, t, "ASTRO", now);
  hub.tick(now);

  feedMainLine(hub, signed_("CAPI,ASTRO,CAPS,HDR,1,ESP32,1.0+gabc,2026-12-16,7,0,ASTRO"), now + 10);
  feedMainLine(hub, signed_("CAPI,ASTRO,CAPS,PREFIX,"), now + 20);            // empty
  feedMainLine(hub, signed_("CAPI,ASTRO,CAPS,PREFIX,BD :"), now + 30);        // space
  feedMainLine(hub, signed_("CAPI,ASTRO,CAPS,PREFIX,12345678901234567"), now + 40);  // > 16 chars
  feedMainLine(hub, "CAPI,ASTRO,CAPS,PREFIX,\x01*00", now + 50);              // non-printable / bad sum
  feedMainLine(hub, signed_("CAPI,ASTRO,CAPS,PREFIX,BD:"), now + 60);         // valid
  feedMainLine(hub, signed_("CAPI,ASTRO,CAPS,PREFIX,BD:"), now + 70);         // duplicate on same board
  feedMainLine(hub, signed_("CAPI,ASTRO,CAPS,END"), now + 80);

  TEST_ASSERT_EQUAL(1, hub.extra(0).prefixCount);
  TEST_ASSERT_EQUAL_STRING("BD:", hub.extra(0).prefixes[0]);
}

void test_prefix_cap_is_sixteen() {
  FakeTransport t;
  capi_hub::Hub hub(t, 1);
  uint32_t now = 0;
  setupBoardWithPrefixes(hub, t, "ASTRO", capi_hub::kMainPort, 0,
                         {"P0:", "P1:", "P2:", "P3:", "P4:", "P5:", "P6:", "P7:", "P8:",
                          "P9:", "PA:", "PB:", "PC:", "PD:", "PE:", "ABCDEFGHIJKLMNOP",
                          "PQ:", "PR:"}, now);
  const capi_hub::BoardExtra &x = hub.extra(0);
  TEST_ASSERT_EQUAL(16, x.prefixCount);
  TEST_ASSERT_EQUAL_STRING("P0:", x.prefixes[0]);
  TEST_ASSERT_EQUAL_STRING("ABCDEFGHIJKLMNOP", x.prefixes[15]);
}

void test_prefix_flags_case_insensitive_and_whole_word() {
  FakeTransport t;
  capi_hub::Hub hub(t, 1);
  uint32_t now = 0;
  findAndRegister(hub, t, "ASTRO", now);
  hub.tick(now);
  feedMainLine(hub, signed_("CAPI,ASTRO,CAPS,HDR,1,ESP32,1.0+gabc,2026-12-16,7,0,ASTRO"), now + 10);
  feedMainLine(hub, signed_("CAPI,ASTRO,CAPS,PREFIX,BD:,I"), now + 20);
  feedMainLine(hub, signed_("CAPI,ASTRO,CAPS,PREFIX,OPEN,W"), now + 30);
  feedMainLine(hub, signed_("CAPI,ASTRO,CAPS,PREFIX,wave,IW"), now + 40);
  feedMainLine(hub, signed_("CAPI,ASTRO,CAPS,END"), now + 50);

  FakeSender sender;
  char rest[256];
  uint8_t n = capi_routes::routeCommand(
      "bd:stop|OPEN|OPEN 1|OPENING|open|WAVE|wave_2|Wave!", '|', hub, sender, rest, sizeof(rest));
  TEST_ASSERT_EQUAL_UINT8(5, n);
  TEST_ASSERT_EQUAL_STRING("OPENING|open|wave_2", rest);
  TEST_ASSERT_EQUAL(5, (int)sender.mainSent.size());
  TEST_ASSERT_EQUAL_STRING("bd:stop", sender.mainSent[0].c_str());
  TEST_ASSERT_EQUAL_STRING("OPEN", sender.mainSent[1].c_str());
  TEST_ASSERT_EQUAL_STRING("OPEN 1", sender.mainSent[2].c_str());
  TEST_ASSERT_EQUAL_STRING("WAVE", sender.mainSent[3].c_str());
  TEST_ASSERT_EQUAL_STRING("Wave!", sender.mainSent[4].c_str());
}

void test_prefix_case_insensitive_clash_routes_to_neither() {
  FakeTransport t;
  capi_hub::Hub hub(t, 1);
  uint32_t now = 0;
  findAndRegister(hub, t, "ASTRO", now);
  hub.tick(now);
  feedMainLine(hub, signed_("CAPI,ASTRO,CAPS,HDR,1,ESP32,1.0+gabc,2026-12-16,7,0,ASTRO"), now + 10);
  feedMainLine(hub, signed_("CAPI,ASTRO,CAPS,PREFIX,bd:,I"), now + 20);
  feedMainLine(hub, signed_("CAPI,ASTRO,CAPS,END"), now + 30);
  now += 50;

  hub.startRollCall(now);
  hub.feedMesh(4, here("BODY", nonceOf(t.meshBroadcasts.back())).c_str(), now + 50);
  for (uint32_t end = now + 2000; now <= end; now += 50) hub.tick(now);
  TEST_ASSERT_TRUE(hub.registerBoard("BODY", now));
  hub.tick(now);
  hub.feedMesh(4, signed_("CAPI,BODY,CAPS,HDR,1,ESP32,1.0+gabc,2026-12-16,7,0,BODY").c_str(), now + 10);
  hub.feedMesh(4, signed_("CAPI,BODY,CAPS,PREFIX,BD:").c_str(), now + 20);
  hub.feedMesh(4, signed_("CAPI,BODY,CAPS,END").c_str(), now + 30);

  FakeSender sender;
  char rest[128];
  TEST_ASSERT_EQUAL_UINT8(0, capi_routes::routeCommand("BD:STOP|bd:stop", '|', hub, sender, rest, sizeof(rest)));
  TEST_ASSERT_EQUAL_STRING("BD:STOP|bd:stop", rest);
  TEST_ASSERT_TRUE(contains(json(hub), "\"clashes\":[{\"prefix\":\"bd:\",\"boards\":[\"ASTRO\",\"BODY\"]}]"));
}

void test_wifiap_v2_status_and_toggle() {
  FakeTransport t;
  capi_hub::Hub hub(t, 1);
  uint32_t now = 0;
  findAndRegister(hub, t, "ASTRO", now);
  hub.tick(now);
  t.clear();
  feedMainLine(hub, signed_("CAPI,ASTRO,CAPS,HDR,1,ESP32,1.0+gabc,2026-12-16,7,0,ASTRO"), now + 10);
  feedMainLine(hub, signed_("CAPI,ASTRO,CAPS,CAP,WIFIAP,2"), now + 20);
  feedMainLine(hub, signed_("CAPI,ASTRO,CAPS,END"), now + 30);

  // Hub automatically queries WIFIAP,STATUS? after discovery.
  now += 40;
  hub.tick(now);
  TEST_ASSERT_EQUAL(1, (int)t.mainLines.size());
  TEST_ASSERT_EQUAL_STRING("CAPI,ASTRO,WIFIAP,STATUS?", t.mainLines[0].c_str());

  feedMainLine(hub, signed_("CAPI,ASTRO,WIFIAP,STAT,off,AstroPixels-AP,"), now + 10);
  feedMainLine(hub, signed_("CAPI,ASTRO,WIFIAP,END"), now + 20);
  std::string j = json(hub);
  TEST_ASSERT_TRUE(contains(j, "\"wifiAp\":{\"controllable\":true,\"known\":true,\"busy\":false,"
                               "\"state\":\"off\",\"ssid\":\"AstroPixels-AP\",\"ip\":\"\",\"error\":\"\"}"));

  // Toggle ON -> sends WIFIAP,ON, then refreshes STATUS?.
  t.clear();
  now += 30;
  TEST_ASSERT_TRUE(hub.setWifiAp("ASTRO", true, now));
  TEST_ASSERT_EQUAL(1, (int)t.mainLines.size());
  TEST_ASSERT_EQUAL_STRING("CAPI,ASTRO,WIFIAP,ON", t.mainLines[0].c_str());
  TEST_ASSERT_TRUE(contains(json(hub), "\"busy\":true"));

  feedMainLine(hub, signed_("CAPI,ASTRO,WIFIAP,OK,ON,-"), now + 10);
  t.clear();
  now += 20;
  hub.tick(now);
  TEST_ASSERT_EQUAL(1, (int)t.mainLines.size());
  TEST_ASSERT_EQUAL_STRING("CAPI,ASTRO,WIFIAP,STATUS?", t.mainLines[0].c_str());
  feedMainLine(hub, signed_("CAPI,ASTRO,WIFIAP,STAT,on,AstroPixels-AP,192.168.4.1"), now + 10);
  feedMainLine(hub, signed_("CAPI,ASTRO,WIFIAP,END"), now + 20);
  j = json(hub);
  TEST_ASSERT_TRUE(contains(j, "\"state\":\"on\",\"ssid\":\"AstroPixels-AP\",\"ip\":\"192.168.4.1\""));

  // Toggle OFF.
  t.clear();
  now += 30;
  TEST_ASSERT_TRUE(hub.setWifiAp("ASTRO", false, now));
  TEST_ASSERT_EQUAL_STRING("CAPI,ASTRO,WIFIAP,OFF", t.mainLines[0].c_str());
  feedMainLine(hub, signed_("CAPI,ASTRO,WIFIAP,OK,OFF,-"), now + 10);
  now += 20;
  hub.tick(now);
  feedMainLine(hub, signed_("CAPI,ASTRO,WIFIAP,STAT,off,AstroPixels-AP,"), now + 10);
  feedMainLine(hub, signed_("CAPI,ASTRO,WIFIAP,END"), now + 20);
  TEST_ASSERT_TRUE(contains(json(hub), "\"state\":\"off\""));
}

void test_wifiap_v2_error_timeout_and_reconnect_refresh() {
  FakeTransport t;
  capi_hub::Hub hub(t, 1);
  uint32_t now = 0;
  findAndRegister(hub, t, "ASTRO", now);
  hub.tick(now);
  feedMainLine(hub, signed_("CAPI,ASTRO,CAPS,HDR,1,ESP32,1.0+gabc,2026-12-16,7,0,ASTRO"), now + 10);
  feedMainLine(hub, signed_("CAPI,ASTRO,CAPS,CAP,WIFIAP,2"), now + 20);
  feedMainLine(hub, signed_("CAPI,ASTRO,CAPS,END"), now + 30);
  now += 40;
  hub.tick(now);
  feedMainLine(hub, signed_("CAPI,ASTRO,WIFIAP,STAT,off,AP,"), now + 10);
  feedMainLine(hub, signed_("CAPI,ASTRO,WIFIAP,END"), now + 20);

  // readonly error is surfaced in JSON.
  now += 30;
  TEST_ASSERT_TRUE(hub.setWifiAp("ASTRO", true, now));
  feedMainLine(hub, signed_("CAPI,ASTRO,WIFIAP,ERR,ON,-,readonly"), now + 10);
  TEST_ASSERT_TRUE(contains(json(hub), "\"error\":\"readonly\""));

  // Timeout records "no answer" and marks board not reporting (advisory only).
  now += 30;
  TEST_ASSERT_TRUE(hub.setWifiAp("ASTRO", true, now));
  now += 600;
  hub.tick(now);
  TEST_ASSERT_TRUE(contains(json(hub), "\"status\":\"not reporting\""));
  TEST_ASSERT_TRUE(contains(json(hub), "\"error\":\"no answer\""));

  // A timed-out board is NOT locked out: follow-up Wi-Fi AP toggle still sends.
  t.clear();
  now += 30;
  TEST_ASSERT_TRUE(hub.setWifiAp("ASTRO", false, now));
  TEST_ASSERT_EQUAL(1, (int)t.mainLines.size());
  TEST_ASSERT_EQUAL_STRING("CAPI,ASTRO,WIFIAP,OFF", t.mainLines[0].c_str());
  feedMainLine(hub, signed_("CAPI,ASTRO,WIFIAP,OK,OFF,-"), now + 10);
  TEST_ASSERT_TRUE(contains(json(hub), "\"status\":\"reporting\""));

  // Complete the follow-up STATUS? refresh, then confirm roll call HERE also refreshes.
  now += 20;
  t.clear();
  hub.tick(now);
  TEST_ASSERT_EQUAL_STRING("CAPI,ASTRO,WIFIAP,STATUS?", t.mainLines[0].c_str());
  feedMainLine(hub, signed_("CAPI,ASTRO,WIFIAP,STAT,off,AP,"), now + 10);
  feedMainLine(hub, signed_("CAPI,ASTRO,WIFIAP,END"), now + 20);

  // Force another timeout, then send an explicit roll call HERE -> STATUS? refreshes.
  now += 30;
  TEST_ASSERT_TRUE(hub.setWifiAp("ASTRO", true, now));
  now += 600;
  hub.tick(now);
  TEST_ASSERT_TRUE(contains(json(hub), "\"status\":\"not reporting\""));

  t.clear();
  hub.startRollCall(now);
  std::string rcNonce = nonceOf(t.mainLines[0]);
  feedMainLine(hub, here("ASTRO", rcNonce), now + 10);
  for (uint32_t end = now + 2000; now <= end; now += 50) hub.tick(now);
  bool sawStatus = false;
  for (const auto &l : t.mainLines) {
    if (l == "CAPI,ASTRO,WIFIAP,STATUS?") sawStatus = true;
  }
  TEST_ASSERT_TRUE(sawStatus);
}

void test_wifiap_v1_flag_only_is_not_controllable() {
  FakeTransport t;
  capi_hub::Hub hub(t, 1);
  uint32_t now = 0;
  findAndRegister(hub, t, "ASTRO", now);
  hub.tick(now);
  t.clear();
  feedMainLine(hub, signed_("CAPI,ASTRO,CAPS,HDR,1,ESP32,1.0+gabc,2026-12-16,7,0,ASTRO"), now + 10);
  feedMainLine(hub, signed_("CAPI,ASTRO,CAPS,CAP,WIFIAP,1"), now + 20);
  feedMainLine(hub, signed_("CAPI,ASTRO,CAPS,END"), now + 30);

  now += 40;
  hub.tick(now);
  TEST_ASSERT_TRUE(t.mainLines.empty());  // no STATUS? sent for flag-only v1
  TEST_ASSERT_TRUE(contains(json(hub), "\"wifiAp\":null"));
  TEST_ASSERT_FALSE(hub.setWifiAp("ASTRO", true, now));
  TEST_ASSERT_FALSE(hub.requestWifiApStatus("ASTRO", now));
}

void test_ten_plus_capabilities_keep_wifiap() {
  FakeTransport t;
  capi_hub::Hub hub(t, 1);
  uint32_t now = 0;
  findAndRegister(hub, t, "ASTRO", now);
  hub.tick(now);
  feedMainLine(hub, signed_("CAPI,ASTRO,CAPS,HDR,1,ESP32,1.0+gabc,2026-12-16,7,0,ASTRO"), now + 10);
  const char *caps[] = {
      "SERVO,1,4", "CMD,1,4", "SYS,1", "LIGHT,1,2", "AXIS,1,1",
      "TELEM,1,3", "PARAM,1,2", "OTA,1", "CANFW,1", "WIFIAP,2",
  };
  uint32_t at = now + 20;
  for (const char *c : caps) {
    feedMainLine(hub, signed_(std::string("CAPI,ASTRO,CAPS,CAP,") + c), at);
    at += 5;
  }
  feedMainLine(hub, signed_("CAPI,ASTRO,CAPS,END"), at);
  TEST_ASSERT_EQUAL(10, hub.extra(0).capCount);
  TEST_ASSERT_EQUAL(2, hub.capabilityVersion(0, "WIFIAP"));
}

void test_sys_broadcast_stop_sends_all_ready_transports() {
  FakeTransport t;
  t.can = true;
  capi_hub::Hub hub(t, 1);
  hub.broadcastSysStop();
  TEST_ASSERT_EQUAL(1, (int)t.mainLines.size());
  TEST_ASSERT_EQUAL(1, (int)t.meshBroadcasts.size());
  TEST_ASSERT_EQUAL(1, (int)t.canLines.size());
  TEST_ASSERT_EQUAL_STRING("CAPI,*,SYS,STOP", t.mainLines[0].c_str());
  TEST_ASSERT_EQUAL_STRING("CAPI,*,SYS,STOP", t.meshBroadcasts[0].c_str());
  TEST_ASSERT_EQUAL_STRING("CAPI,*,SYS,STOP", t.canLines[0].c_str());
}

void test_sys_ops_save_reset_reboot_stop_and_refusal() {
  FakeTransport t;
  capi_hub::Hub hub(t, 1);
  uint32_t now = 0;
  findAndRegister(hub, t, "ASTRO", now);
  hub.tick(now);
  feedMainLine(hub, signed_("CAPI,ASTRO,CAPS,HDR,1,ESP32,1.0+gabc,2026-12-16,7,1,ASTRO"), now + 10);
  feedMainLine(hub, signed_("CAPI,ASTRO,CAPS,CAP,SYS,1"), now + 20);
  feedMainLine(hub, signed_("CAPI,ASTRO,CAPS,CAP,WIFIAP,2"), now + 30);
  feedMainLine(hub, signed_("CAPI,ASTRO,CAPS,END"), now + 40);
  now += 50;
  hub.tick(now);
  feedMainLine(hub, signed_("CAPI,ASTRO,WIFIAP,STAT,on,AP,192.168.4.1"), now + 10);
  feedMainLine(hub, signed_("CAPI,ASTRO,WIFIAP,END"), now + 20);
  TEST_ASSERT_TRUE(hub.extra(0).dirty);
  TEST_ASSERT_TRUE(hub.extra(0).wifiAp.known);

  // SAVE clears dirty.
  t.clear();
  now += 30;
  TEST_ASSERT_TRUE(hub.queueSysOp("ASTRO", cap::Verb::kSave, now));
  TEST_ASSERT_EQUAL_STRING("CAPI,ASTRO,SYS,SAVE", t.mainLines[0].c_str());
  feedMainLine(hub, signed_("CAPI,ASTRO,SYS,OK,SAVE,-"), now + 10);
  TEST_ASSERT_FALSE(hub.extra(0).dirty);

  // RESET sets dirty and schedules CAPS?.
  t.clear();
  now += 20;
  TEST_ASSERT_TRUE(hub.queueSysOp("ASTRO", cap::Verb::kReset, now));
  TEST_ASSERT_EQUAL_STRING("CAPI,ASTRO,SYS,RESET", t.mainLines[0].c_str());
  feedMainLine(hub, signed_("CAPI,ASTRO,SYS,OK,RESET,-"), now + 10);
  TEST_ASSERT_TRUE(hub.extra(0).dirty);
  TEST_ASSERT_TRUE(hub.extra(0).wantCaps);
  t.clear();
  now += 20;
  hub.tick(now);
  TEST_ASSERT_EQUAL_STRING("CAPI,ASTRO,CAPS?", t.mainLines[0].c_str());
  feedMainLine(hub, signed_("CAPI,ASTRO,CAPS,HDR,1,ESP32,1.0+gabc,2026-12-16,8,1,ASTRO"), now + 10);
  feedMainLine(hub, signed_("CAPI,ASTRO,CAPS,CAP,SYS,1"), now + 20);
  feedMainLine(hub, signed_("CAPI,ASTRO,CAPS,CAP,WIFIAP,2"), now + 30);
  feedMainLine(hub, signed_("CAPI,ASTRO,CAPS,END"), now + 40);
  now += 50;
  hub.tick(now);
  feedMainLine(hub, signed_("CAPI,ASTRO,WIFIAP,STAT,on,AP,192.168.4.1"), now + 10);
  feedMainLine(hub, signed_("CAPI,ASTRO,WIFIAP,END"), now + 20);

  // REBOOT clears wifiAp.known and does not schedule an immediate ping.
  t.clear();
  now += 30;
  TEST_ASSERT_TRUE(hub.queueSysOp("ASTRO", cap::Verb::kReboot, now));
  TEST_ASSERT_EQUAL_STRING("CAPI,ASTRO,SYS,REBOOT", t.mainLines[0].c_str());
  feedMainLine(hub, signed_("CAPI,ASTRO,SYS,OK,REBOOT,-"), now + 10);
  TEST_ASSERT_FALSE(hub.extra(0).wifiAp.known);
  TEST_ASSERT_FALSE(hub.extra(0).pingDue);

  // STOP works; invalid verb rejected.
  t.clear();
  now += 20;
  TEST_ASSERT_TRUE(hub.queueSysOp("ASTRO", cap::Verb::kStop, now));
  TEST_ASSERT_EQUAL_STRING("CAPI,ASTRO,SYS,STOP", t.mainLines[0].c_str());
  feedMainLine(hub, signed_("CAPI,ASTRO,SYS,OK,STOP,-"), now + 10);
  TEST_ASSERT_FALSE(hub.queueSysOp("ASTRO", cap::Verb::kHome, now));

  // Refused on board without SYS.
  hub.startRollCall(now);
  hub.feedMesh(4, here("BODY", nonceOf(t.meshBroadcasts.back())).c_str(), now + 50);
  for (uint32_t end = now + 2000; now <= end; now += 50) hub.tick(now);
  TEST_ASSERT_TRUE(hub.registerBoard("BODY", now));
  hub.tick(now);
  hub.feedMesh(4, signed_("CAPI,BODY,CAPS,HDR,1,ESP32,1.0+gabc,2026-12-16,1,0,BODY").c_str(), now + 10);
  hub.feedMesh(4, signed_("CAPI,BODY,CAPS,END").c_str(), now + 20);
  TEST_ASSERT_FALSE(hub.queueSysOp("BODY", cap::Verb::kReboot, now + 30));
}

void test_longest_prefix_match_wins() {
  FakeTransport t;
  capi_hub::Hub hub(t, 1);
  uint32_t now = 0;
  setupBoards(hub, t, {
      {"ASTRO", capi_hub::kMainPort, 0, {":"}},
      {"BODY", capi_hub::kMeshPort, 4, {":OP"}},
  }, now);

  FakeSender sender;
  char rest[128];
  uint8_t n = capi_routes::routeCommand(":OP01|:SE00", '|', hub, sender, rest, sizeof(rest));
  TEST_ASSERT_EQUAL_UINT8(2, n);
  TEST_ASSERT_EQUAL_STRING("", rest);
  TEST_ASSERT_EQUAL(1, (int)sender.meshSent.size());
  TEST_ASSERT_EQUAL(4, sender.meshSent[0].first);
  TEST_ASSERT_EQUAL_STRING(":OP01", sender.meshSent[0].second.c_str());
  TEST_ASSERT_EQUAL(1, (int)sender.mainSent.size());
  TEST_ASSERT_EQUAL_STRING(":SE00", sender.mainSent[0].c_str());
}

void test_prefix_matching_is_case_sensitive() {
  FakeTransport t;
  capi_hub::Hub hub(t, 1);
  uint32_t now = 0;
  setupBoardWithPrefixes(hub, t, "BODY", capi_hub::kMeshPort, 4, {"BD:"}, now);

  FakeSender sender;
  char rest[128];
  uint8_t n = capi_routes::routeCommand("bd:stop|Bd:STOP|BD:STOP", '|', hub, sender, rest, sizeof(rest));
  TEST_ASSERT_EQUAL_UINT8(1, n);
  TEST_ASSERT_EQUAL_STRING("bd:stop|Bd:STOP", rest);
  TEST_ASSERT_EQUAL(1, (int)sender.meshSent.size());
  TEST_ASSERT_EQUAL_STRING("BD:STOP", sender.meshSent[0].second.c_str());
}

void test_prefix_clash_routes_to_neither_and_logs_once() {
  FakeTransport t;
  capi_hub::Hub hub(t, 1);
  uint32_t now = 0;
  setupBoards(hub, t, {
      {"ASTRO", capi_hub::kMainPort, 0, {"DM:", ":"}},
      {"BODY", capi_hub::kMeshPort, 4, {"BD:", ":"}},
  }, now);

  std::string j = json(hub);
  TEST_ASSERT_TRUE(contains(j, "\"clashes\":[{\"prefix\":\":\",\"boards\":[\"ASTRO\",\"BODY\"]}]"));

  int clashLogs = 0;
  while (const char *l = hub.takeLog()) {
    if (strstr(l, "prefix \":\"") && strstr(l, "ASTRO, BODY")) clashLogs++;
  }
  TEST_ASSERT_EQUAL(1, clashLogs);

  // Re-reading ASTRO with the same clashed prefix must not log the clash again.
  TEST_ASSERT_TRUE(hub.reread("ASTRO", now));
  hub.tick(now + 10);
  feedMainLine(hub, signed_("CAPI,ASTRO,CAPS,HDR,1,ESP32,1.0+gabc,2026-12-16,7,0,ASTRO"), now + 20);
  feedMainLine(hub, signed_("CAPI,ASTRO,CAPS,PREFIX,DM:"), now + 30);
  feedMainLine(hub, signed_("CAPI,ASTRO,CAPS,PREFIX,:"), now + 40);
  feedMainLine(hub, signed_("CAPI,ASTRO,CAPS,END"), now + 50);
  now += 60;
  while (const char *l = hub.takeLog()) {
    TEST_ASSERT_NULL(strstr(l, "prefix \":\""));
  }

  FakeSender sender;
  char rest[128];
  uint8_t n = capi_routes::routeCommand(":OP01|DM:OPEN|BD:STOP", '|', hub, sender, rest, sizeof(rest));
  TEST_ASSERT_EQUAL_UINT8(2, n);
  TEST_ASSERT_EQUAL_STRING(":OP01", rest);
  TEST_ASSERT_EQUAL(1, (int)sender.mainSent.size());
  TEST_ASSERT_EQUAL_STRING("DM:OPEN", sender.mainSent[0].c_str());
  TEST_ASSERT_EQUAL(1, (int)sender.meshSent.size());
  TEST_ASSERT_EQUAL_STRING("BD:STOP", sender.meshSent[0].second.c_str());

  // Forgetting BODY resolves the clash, so ":" now routes to ASTRO.
  TEST_ASSERT_TRUE(hub.forgetBoard("BODY"));
  TEST_ASSERT_TRUE(contains(json(hub), "\"clashes\":[]"));
  FakeSender sender2;
  TEST_ASSERT_EQUAL_UINT8(1, capi_routes::routeCommand(":OP01", '|', hub, sender2, rest, sizeof(rest)));
  TEST_ASSERT_EQUAL_STRING("", rest);
  TEST_ASSERT_EQUAL(1, (int)sender2.mainSent.size());
}

void test_unregistered_and_not_reporting_boards_do_not_route() {
  FakeTransport t;
  capi_hub::Hub hub(t, 1);
  uint32_t now = 0;
  // Unregistered board found in roll call cannot route.
  hub.startRollCall(now);
  feedMainLine(hub, here("ASTRO", nonceOf(t.mainLines.back())), now + 50);
  for (uint32_t end = now + 2000; now <= end; now += 50) hub.tick(now);

  FakeSender sender;
  char rest[128];
  TEST_ASSERT_EQUAL_UINT8(0, capi_routes::routeCommand("DM:OPEN", '|', hub, sender, rest, sizeof(rest)));
  TEST_ASSERT_EQUAL_STRING("DM:OPEN", rest);

  // Register and read prefixes, then let a CAPI request time out (advisory not reporting).
  setupBoardWithPrefixes(hub, t, "ASTRO", capi_hub::kMainPort, 0, {"DM:"}, now);
  TEST_ASSERT_EQUAL_UINT8(1, capi_routes::routeCommand("DM:OPEN", '|', hub, sender, rest, sizeof(rest)));

  TEST_ASSERT_TRUE(hub.reread("ASTRO", now));
  hub.tick(now);  // sends CAPS?, never answered
  for (uint32_t end = now + 1000; now < end; now += 50) hub.tick(now);
  TEST_ASSERT_TRUE(contains(json(hub), "\"status\":\"not reporting\""));

  // Registered board STILL routes its declared prefixes even after a missed CAPI reply.
  FakeSender sender2;
  TEST_ASSERT_EQUAL_UINT8(1, capi_routes::routeCommand("DM:OPEN", '|', hub, sender2, rest, sizeof(rest)));
  TEST_ASSERT_EQUAL_STRING("", rest);
  TEST_ASSERT_EQUAL(1, (int)sender2.mainSent.size());

  // Duplicate ID board must NOT route.
  hub.startRollCall(now);
  std::string dupNonce = nonceOf(t.mainLines.back());
  feedMainLine(hub, here("ASTRO", dupNonce), now + 10);
  feedMainLine(hub, here("ASTRO", dupNonce), now + 20);
  TEST_ASSERT_EQUAL(cap::BoardStatus::kDuplicate, hub.client().board(0).status);
  FakeSender sender3;
  TEST_ASSERT_EQUAL_UINT8(0, capi_routes::routeCommand("DM:OPEN", '|', hub, sender3, rest, sizeof(rest)));
  TEST_ASSERT_EQUAL_STRING("DM:OPEN", rest);
  TEST_ASSERT_TRUE(sender3.mainSent.empty());
}

void test_each_link_type_picks_right_send() {
  FakeTransport t;
  t.can = true;
  t.canNode = 30;
  capi_hub::Hub hub(t, 1);
  uint32_t now = 0;
  setupBoards(hub, t, {
      {"ASTRO", capi_hub::kMainPort, 0, {"DM:"}},
      {"BODY", capi_hub::kMeshPort, 4, {"BD:"}},
      {"PERI", capi_hub::kCanPort, 30, {"PS:"}},
  }, now);

  FakeSender sender;
  char rest[256];
  uint8_t n = capi_routes::routeCommand("DM:OPEN|BD:STOP|PS:UP", '|', hub, sender, rest, sizeof(rest));
  TEST_ASSERT_EQUAL_UINT8(3, n);
  TEST_ASSERT_EQUAL_STRING("", rest);
  TEST_ASSERT_EQUAL(1, (int)sender.mainSent.size());
  TEST_ASSERT_EQUAL_STRING("DM:OPEN", sender.mainSent[0].c_str());
  TEST_ASSERT_EQUAL(1, (int)sender.meshSent.size());
  TEST_ASSERT_EQUAL(4, sender.meshSent[0].first);
  TEST_ASSERT_EQUAL_STRING("BD:STOP", sender.meshSent[0].second.c_str());
  TEST_ASSERT_EQUAL(1, (int)sender.canSent.size());
  TEST_ASSERT_EQUAL(30, sender.canSent[0].first);
  TEST_ASSERT_EQUAL_STRING("PS:UP", sender.canSent[0].second.c_str());

  // With CAN off, the CAN board's piece falls back.
  t.can = false;
  FakeSender sender2;
  TEST_ASSERT_EQUAL_UINT8(0, capi_routes::routeCommand("PS:UP", '|', hub, sender2, rest, sizeof(rest)));
  TEST_ASSERT_EQUAL_STRING("PS:UP", rest);
  TEST_ASSERT_TRUE(sender2.canSent.empty());

  // A piece exceeding the CAN text command limit falls back too.
  t.can = true;
  std::string longCan = "PS:" + std::string(125, 'X');
  TEST_ASSERT_EQUAL_UINT8(0, capi_routes::routeCommand(longCan.c_str(), '|', hub, sender2, rest, sizeof(rest)));
  TEST_ASSERT_EQUAL_STRING(longCan.c_str(), rest);
}

void test_maestro_held_main_port_falls_back() {
  FakeTransport t;
  capi_hub::Hub hub(t, 1);
  uint32_t now = 0;
  setupBoardWithPrefixes(hub, t, "ASTRO", capi_hub::kMainPort, 0, {"DM:"}, now);

  t.main = false;  // Maestro holds the main port
  FakeSender sender;
  char rest[128];
  TEST_ASSERT_EQUAL_UINT8(0, capi_routes::routeCommand("DM:OPEN", '|', hub, sender, rest, sizeof(rest)));
  TEST_ASSERT_EQUAL_STRING("DM:OPEN", rest);
  TEST_ASSERT_TRUE(sender.mainSent.empty());
}

void test_failed_send_falls_back() {
  FakeTransport t;
  t.can = true;
  t.canNode = 30;
  capi_hub::Hub hub(t, 1);
  uint32_t now = 0;
  setupBoards(hub, t, {
      {"ASTRO", capi_hub::kMainPort, 0, {"DM:"}},
      {"BODY", capi_hub::kMeshPort, 4, {"BD:"}},
      {"PERI", capi_hub::kCanPort, 30, {"PS:"}},
  }, now);

  FakeSender sender;
  sender.acceptMain = false;
  sender.acceptMesh = false;
  sender.acceptCan = false;
  char rest[128];
  TEST_ASSERT_EQUAL_UINT8(0, capi_routes::routeCommand("DM:OPEN|BD:STOP|PS:UP", '|', hub, sender, rest, sizeof(rest)));
  TEST_ASSERT_EQUAL_STRING("DM:OPEN|BD:STOP|PS:UP", rest);
}

void test_manual_canroute_beats_declared_prefix() {
  FakeTransport t;
  t.can = true;
  t.canNode = 30;
  capi_hub::Hub hub(t, 1);
  uint32_t now = 0;
  setupBoards(hub, t, {
      {"ASTRO", capi_hub::kMainPort, 0, {":"}},
      {"BODY", capi_hub::kMeshPort, 4, {"BD:"}},
  }, now);

  can_routes::Route manual[can_routes::kMaxRoutes];
  TEST_ASSERT_TRUE(can_routes::parseRoute("30,BD:", manual[0]));

  std::vector<std::pair<uint8_t, std::string>> manualCan;
  auto sendManual = [](void *ctx, uint8_t node, const char *text) -> bool {
    static_cast<std::vector<std::pair<uint8_t, std::string>> *>(ctx)->push_back({node, text});
    return true;
  };

  // Same two-stage order as controller.h: manual can_routes first, then capi_routes.
  const char *cmd = "BD:STOP|:OP01|OTHER";
  char rest1[128];
  uint8_t n1 = can_routes::routeCommand(cmd, '|', manual, can_routes::kMaxRoutes, sendManual, &manualCan,
                                      rest1, sizeof(rest1));
  TEST_ASSERT_EQUAL_UINT8(1, n1);
  TEST_ASSERT_EQUAL_STRING(":OP01|OTHER", rest1);

  FakeSender sender;
  char rest2[128];
  uint8_t n2 = capi_routes::routeCommand(rest1, '|', hub, sender, rest2, sizeof(rest2));
  TEST_ASSERT_EQUAL_UINT8(1, n2);
  TEST_ASSERT_EQUAL_STRING("OTHER", rest2);

  TEST_ASSERT_EQUAL(1, (int)manualCan.size());
  TEST_ASSERT_EQUAL(30, manualCan[0].first);
  TEST_ASSERT_EQUAL_STRING("BD:STOP", manualCan[0].second.c_str());
  TEST_ASSERT_TRUE(sender.meshSent.empty());  // BODY on mesh did not get BD:STOP
  TEST_ASSERT_EQUAL(1, (int)sender.mainSent.size());
  TEST_ASSERT_EQUAL_STRING(":OP01", sender.mainSent[0].c_str());
}

void test_am_commands_are_never_routed() {
  FakeTransport t;
  capi_hub::Hub hub(t, 1);
  uint32_t now = 0;
  setupBoardWithPrefixes(hub, t, "ASTRO", capi_hub::kMainPort, 0, {"AM,", "A"}, now);

  FakeSender sender;
  char rest[128];
  uint8_t n = capi_routes::routeCommand("AM,DOME,90|am,audio,stop|A123", '|', hub, sender, rest, sizeof(rest));
  TEST_ASSERT_EQUAL_UINT8(1, n);
  TEST_ASSERT_EQUAL_STRING("AM,DOME,90|am,audio,stop", rest);
  TEST_ASSERT_EQUAL(1, (int)sender.mainSent.size());
  TEST_ASSERT_EQUAL_STRING("A123", sender.mainSent[0].c_str());
}

void test_multi_piece_command_splits_across_boards_and_fallback() {
  FakeTransport t;
  t.can = true;
  t.canNode = 30;
  capi_hub::Hub hub(t, 1);
  uint32_t now = 0;
  setupBoards(hub, t, {
      {"ASTRO", capi_hub::kMainPort, 0, {"DM:", ":"}},
      {"BODY", capi_hub::kMeshPort, 4, {"BD:"}},
      {"PERI", capi_hub::kCanPort, 30, {"PS:"}},
  }, now);

  FakeSender sender;
  char rest[128];
  uint8_t n = capi_routes::routeCommand("|DM:OPEN|UNKNOWN1|BD:STOP||PS:UP|UNKNOWN2|", '|',
                                        hub, sender, rest, sizeof(rest));
  TEST_ASSERT_EQUAL_UINT8(3, n);
  TEST_ASSERT_EQUAL_STRING("UNKNOWN1|UNKNOWN2", rest);
  TEST_ASSERT_EQUAL(1, (int)sender.mainSent.size());
  TEST_ASSERT_EQUAL_STRING("DM:OPEN", sender.mainSent[0].c_str());
  TEST_ASSERT_EQUAL(1, (int)sender.meshSent.size());
  TEST_ASSERT_EQUAL_STRING("BD:STOP", sender.meshSent[0].second.c_str());
  TEST_ASSERT_EQUAL(1, (int)sender.canSent.size());
  TEST_ASSERT_EQUAL_STRING("PS:UP", sender.canSent[0].second.c_str());
}

void test_load_registry_pings_immediately_near_millis_rollover() {
  FakeTransport t;
  capi_hub::Hub hub(t, 1);
  TEST_ASSERT_TRUE(hub.loadRegistryLine("ASTRO,Astro board,1.0+gabc,2026-12-16,7"));

  // First tick starts near UINT32_MAX: must ping immediately for legacy uncached entry.
  hub.tick(0xFFFFF000u);
  TEST_ASSERT_EQUAL(1, (int)t.mainLines.size());
  TEST_ASSERT_EQUAL(0, t.mainLines[0].find("CAPI,ASTRO,WHO?,"));

  std::string nonce = nonceOf(t.mainLines[0]);
  feedMainLine(hub, here("ASTRO", nonce), 0xFFFFF100u);
  hub.tick(0xFFFFF120u);  // CAPS?
  feedMainLine(hub, signed_("CAPI,ASTRO,CAPS,END"), 0xFFFFF140u);
  t.clear();

  // Advancing across UINT32_MAX past kPingMs must NOT trigger periodic pings.
  hub.tick(0xFFFFF140u + capi_hub::kPingMs);
  hub.tick(0xFFFFF140u + 2 * capi_hub::kPingMs);
  TEST_ASSERT_EQUAL(0, (int)t.mainLines.size());
}

static void feedCacheText(capi_hub::Hub &hub, const std::string &text) {
  hub.beginCacheLoad();
  size_t pos = 0;
  while (pos < text.size()) {
    size_t nl = text.find('\n', pos);
    if (nl == std::string::npos) nl = text.size();
    hub.loadCacheLine(text.substr(pos, nl - pos).c_str());
    pos = nl + 1;
  }
  hub.finishCacheLoad();
}

void test_cache_round_trip_all_capabilities_no_boot_pings() {
  std::string cacheText;
  std::string regLines[3];

  {
    FakeTransport t;
    t.can = true;
    t.canNode = 30;
    auto hub = std::unique_ptr<capi_hub::Hub>(new capi_hub::Hub(t, 1));
    uint32_t now = 0;
    hub->startRollCall(now);
    std::string rc = nonceOf(t.mainLines[0]);
    feedMainLine(*hub, here("ASTRO", rc, "1.0+gabc", "7"), now + 10);
    hub->feedMesh(4, here("BODY", rc, "2.0+gdef", "9").c_str(), now + 20);
    std::string canHere = here("PERI", rc, "3.0+gghi", "11");
    hub->clientForCan().receive(capi_hub::kCanPort, canHere.c_str(), canHere.size(), now + 30);
    for (uint32_t end = now + 2000; now <= end; now += 50) hub->tick(now);

    TEST_ASSERT_TRUE(hub->registerBoard("ASTRO", now));
    TEST_ASSERT_TRUE(hub->registerBoard("BODY", now));
    TEST_ASSERT_TRUE(hub->registerBoard("PERI", now));
    hub->takeCacheChanged();  // false while discovery is busy
    TEST_ASSERT_TRUE(hub->discoveryBusy());

    // Drain all CAPS? and LIST? requests until discoveryBusy() becomes false.
    for (int step = 0; step < 30 && hub->discoveryBusy(); step++) {
      t.clear();
      hub->tick(now);
      now += 10;
      for (const auto &req : t.mainLines) {
        if (req == "CAPI,ASTRO,CAPS?") {
          feedMainLine(*hub, signed_("CAPI,ASTRO,CAPS,HDR,1,ESP32,1.0+gabc,2026-12-16,7,1,Astro"), now);
          feedMainLine(*hub, signed_("CAPI,ASTRO,CAPS,CAP,CMD,1,1"), now + 1);
          feedMainLine(*hub, signed_("CAPI,ASTRO,CAPS,CAP,SERVO,1,1"), now + 2);
          feedMainLine(*hub, signed_("CAPI,ASTRO,CAPS,CAP,LIGHT,1,1"), now + 3);
          feedMainLine(*hub, signed_("CAPI,ASTRO,CAPS,CAP,WIFIAP,2"), now + 4);
          feedMainLine(*hub, signed_("CAPI,ASTRO,CAPS,CAP,SYS,1"), now + 5);
          feedMainLine(*hub, signed_("CAPI,ASTRO,CAPS,PREFIX,DM:,IW"), now + 6);
          feedMainLine(*hub, signed_("CAPI,ASTRO,CAPS,END"), now + 7);
        } else if (req == "CAPI,ASTRO,WIFIAP,STATUS?") {
          feedMainLine(*hub, signed_("CAPI,ASTRO,WIFIAP,STAT,on,AstroAP,192.168.4.1"), now);
          feedMainLine(*hub, signed_("CAPI,ASTRO,WIFIAP,END"), now + 5);
        } else if (req == "CAPI,ASTRO,SERVO,LIST?") {
          feedMainLine(*hub, signed_("CAPI,ASTRO,SERVO,REC,0,M0,Head/Panels,0,P,1000,2000,500,10,idle,Top"), now);
          feedMainLine(*hub, signed_("CAPI,ASTRO,SERVO,END"), now + 5);
        } else if (req == "CAPI,ASTRO,LIGHT,LIST?") {
          feedMainLine(*hub, signed_("CAPI,ASTRO,LIGHT,REC,0,Head,PBCMR,on,80,FF00AA,1,1,Front"), now);
          feedMainLine(*hub, signed_("CAPI,ASTRO,LIGHT,END"), now + 5);
        } else if (req == "CAPI,ASTRO,LIGHT,MODES?,0") {
          feedMainLine(*hub, signed_("CAPI,ASTRO,LIGHT,MODE,0,0,Swipe"), now);
          feedMainLine(*hub, signed_("CAPI,ASTRO,LIGHT,END"), now + 5);
        } else if (req == "CAPI,ASTRO,CMD,LIST?") {
          feedMainLine(*hub, signed_("CAPI,ASTRO,CMD,REC,0,1500,DM:WAVE,Motion,DT"), now);
          feedMainLine(*hub, signed_("CAPI,ASTRO,CMD,ARG,0,0,spd,int,O,1,100,50,pct"), now + 2);
          feedMainLine(*hub, signed_("CAPI,ASTRO,CMD,DESC,0,Wave, slowly"), now + 4);
          feedMainLine(*hub, signed_("CAPI,ASTRO,CMD,END"), now + 6);
        }
      }
      for (const auto &ms : t.meshSends) {
        const std::string &req = ms.second;
        if (req == "CAPI,BODY,CAPS?") {
          hub->feedMesh(4, signed_("CAPI,BODY,CAPS,HDR,1,ESP32,2.0+gdef,2026-12-16,9,0,Body").c_str(), now);
          hub->feedMesh(4, signed_("CAPI,BODY,CAPS,CAP,AXIS,1,1").c_str(), now + 1);
          hub->feedMesh(4, signed_("CAPI,BODY,CAPS,PREFIX,BD:").c_str(), now + 2);
          hub->feedMesh(4, signed_("CAPI,BODY,CAPS,END").c_str(), now + 3);
        } else if (req == "CAPI,BODY,AXIS,LIST?") {
          hub->feedMesh(4, signed_("CAPI,BODY,AXIS,REC,0,Body,HRVWM,pct,0,100,25,idle,Lift").c_str(), now);
          hub->feedMesh(4, signed_("CAPI,BODY,AXIS,END").c_str(), now + 5);
        }
      }
      for (const auto &req : t.canLines) {
        if (req == "CAPI,PERI,CAPS?") {
          std::string pHdr = signed_("CAPI,PERI,CAPS,HDR,1,ESP32-S3,3.0+gghi,2026-12-16,11,0,Peri");
          std::string pCapT = signed_("CAPI,PERI,CAPS,CAP,TELEM,1,1");
          std::string pCapP = signed_("CAPI,PERI,CAPS,CAP,PARAM,1,1");
          std::string pPx = signed_("CAPI,PERI,CAPS,PREFIX,PS:");
          std::string pEnd = signed_("CAPI,PERI,CAPS,END");
          hub->clientForCan().receive(capi_hub::kCanPort, pHdr.c_str(), pHdr.size(), now);
          hub->clientForCan().receive(capi_hub::kCanPort, pCapT.c_str(), pCapT.size(), now + 1);
          hub->clientForCan().receive(capi_hub::kCanPort, pCapP.c_str(), pCapP.size(), now + 2);
          hub->clientForCan().receive(capi_hub::kCanPort, pPx.c_str(), pPx.size(), now + 3);
          hub->clientForCan().receive(capi_hub::kCanPort, pEnd.c_str(), pEnd.size(), now + 4);
        } else if (req == "CAPI,PERI,TELEM,LIST?") {
          std::string tr = signed_("CAPI,PERI,TELEM,REC,0,Power,rail,dec,V,W,12.1,Rail");
          std::string te = signed_("CAPI,PERI,TELEM,END");
          hub->clientForCan().receive(capi_hub::kCanPort, tr.c_str(), tr.size(), now);
          hub->clientForCan().receive(capi_hub::kCanPort, te.c_str(), te.size(), now + 5);
        } else if (req == "CAPI,PERI,PARAM,LIST?") {
          std::string pr = signed_("CAPI,PERI,PARAM,REC,0,Motion,mode,enum,RAB,,,2,fast,Mode");
          std::string pe = signed_("CAPI,PERI,PARAM,END");
          hub->clientForCan().receive(capi_hub::kCanPort, pr.c_str(), pr.size(), now);
          hub->clientForCan().receive(capi_hub::kCanPort, pe.c_str(), pe.size(), now + 5);
        } else if (req == "CAPI,PERI,PARAM,OPTS?,0") {
          std::string po = signed_("CAPI,PERI,PARAM,OPT,0,0,fast");
          std::string pe = signed_("CAPI,PERI,PARAM,END");
          hub->clientForCan().receive(capi_hub::kCanPort, po.c_str(), po.size(), now);
          hub->clientForCan().receive(capi_hub::kCanPort, pe.c_str(), pe.size(), now + 5);
        }
      }
      now += 10;
    }

    TEST_ASSERT_FALSE(hub->discoveryBusy());
    TEST_ASSERT_TRUE(hub->takeCacheChanged());
    TEST_ASSERT_FALSE(hub->takeCacheChanged());
    TEST_ASSERT_TRUE(hub->hasCachedData());

    char lineBuf[capi_hub::kRegistryLineSize];
    for (uint8_t i = 0; i < 3; i++) {
      TEST_ASSERT_TRUE(hub->registryLine(i, lineBuf, sizeof(lineBuf)));
      regLines[i] = lineBuf;
    }
    TEST_ASSERT_TRUE(hub->writeCacheTo([&](const char *d, size_t n) {
      cacheText.append(d, n);
      return true;
    }));
  }

  // Restore into a fresh Hub and verify zero boot traffic + full functionality.
  FakeTransport t2;
  t2.can = true;
  t2.canNode = 0;  // verify cached CAN node fallback works before CAN learns it
  auto hub2 = std::unique_ptr<capi_hub::Hub>(new capi_hub::Hub(t2, 99));
  for (int i = 0; i < 3; i++) TEST_ASSERT_TRUE(hub2->loadRegistryLine(regLines[i].c_str()));
  feedCacheText(*hub2, cacheText);
  TEST_ASSERT_FALSE(hub2->takeCacheChanged());

  for (uint32_t now = 0; now <= 120000; now += 1000) hub2->tick(now);
  TEST_ASSERT_TRUE(t2.mainLines.empty());
  TEST_ASSERT_TRUE(t2.meshBroadcasts.empty());
  TEST_ASSERT_TRUE(t2.meshSends.empty());
  TEST_ASSERT_TRUE(t2.canLines.empty());

  std::string j = json(*hub2);
  TEST_ASSERT_TRUE(contains(j, "\"id\":\"ASTRO\""));
  TEST_ASSERT_TRUE(contains(j, "\"link\":\"main\""));
  TEST_ASSERT_TRUE(contains(j, "\"id\":\"BODY\""));
  TEST_ASSERT_TRUE(contains(j, "\"link\":\"mesh\",\"node\":4"));
  TEST_ASSERT_TRUE(contains(j, "\"id\":\"PERI\""));
  TEST_ASSERT_TRUE(contains(j, "\"link\":\"can\",\"node\":30"));
  TEST_ASSERT_TRUE(contains(j, "\"status\":\"reporting\""));

  TEST_ASSERT_EQUAL(1, hub2->commands(0).count());
  TEST_ASSERT_EQUAL(1, hub2->commands(0).argCount());
  TEST_ASSERT_EQUAL_STRING("Wave, slowly", hub2->commands(0).item(0).description);
  TEST_ASSERT_EQUAL(1, hub2->servos(0).count());
  TEST_ASSERT_EQUAL(1, hub2->lights(0).count());
  TEST_ASSERT_EQUAL(1, hub2->lights(0).modeCountTotal());
  TEST_ASSERT_EQUAL(1, hub2->axes(1).count());
  TEST_ASSERT_EQUAL(1, hub2->telem(2).count());
  TEST_ASSERT_EQUAL(1, hub2->params(2).count());
  TEST_ASSERT_EQUAL(1, hub2->params(2).optCountTotal());

  // Restored port uses CapabilitiesAPI v0.5.1 restorePort(): portKnown=true,
  // status stays kUnknown internally (reported as "reporting" in Hub JSON)
  // with zero wire traffic until the first reply completes.
  TEST_ASSERT_TRUE(hub2->client().board(0).portKnown);
  TEST_ASSERT_EQUAL(cap::BoardStatus::kUnknown, hub2->client().board(0).status);

  // Command routing works immediately without any ping.
  FakeSender sender;
  char rest[128];
  TEST_ASSERT_EQUAL_UINT8(2, capi_routes::routeCommand("dm: wave|BD:UP", '|', *hub2, sender, rest, sizeof(rest)));
  TEST_ASSERT_EQUAL_STRING("", rest);
  TEST_ASSERT_EQUAL(1, (int)sender.mainSent.size());
  TEST_ASSERT_EQUAL(1, (int)sender.meshSent.size());
  TEST_ASSERT_EQUAL(4, sender.meshSent[0].first);

  // Ops across all capabilities work immediately on the restored hub.
  TEST_ASSERT_TRUE(hub2->queueServoMove("ASTRO", 0, true, 50, false, 0, 120010) != 0);
  feedMainLine(*hub2, signed_("CAPI,ASTRO,SERVO,OK,MOVE,0"), 120020);
  TEST_ASSERT_EQUAL(cap::BoardStatus::kReporting, hub2->client().board(0).status);
  TEST_ASSERT_TRUE(hub2->queueLightPower("ASTRO", 0, false, 120030) != 0);
  feedMainLine(*hub2, signed_("CAPI,ASTRO,LIGHT,OK,POWER,0"), 120040);
  TEST_ASSERT_TRUE(hub2->setWifiAp("ASTRO", false, 120050));
  feedMainLine(*hub2, signed_("CAPI,ASTRO,WIFIAP,OK,OFF,-"), 120060);
  TEST_ASSERT_TRUE(hub2->queueSysOp("ASTRO", cap::Verb::kSave, 120070));
  feedMainLine(*hub2, signed_("CAPI,ASTRO,SYS,OK,SAVE,-"), 120080);

  // Timeout marks CapiClient kNotReporting; a subsequent completed op recovers it to kReporting.
  TEST_ASSERT_TRUE(hub2->queueLightPower("ASTRO", 0, true, 120085) != 0);
  hub2->tick(120700);
  TEST_ASSERT_EQUAL(cap::BoardStatus::kNotReporting, hub2->client().board(0).status);
  TEST_ASSERT_TRUE(hub2->queueLightPower("ASTRO", 0, false, 120710) != 0);
  feedMainLine(*hub2, signed_("CAPI,ASTRO,LIGHT,OK,POWER,0"), 120720);
  TEST_ASSERT_EQUAL(cap::BoardStatus::kReporting, hub2->client().board(0).status);
  TEST_ASSERT_TRUE(hub2->queueAxisMove("BODY", 0, 50, false, 0, 120090) != 0);
  TEST_ASSERT_EQUAL(4, t2.meshSends.back().first);
  TEST_ASSERT_TRUE(hub2->requestTelemPoll("PERI", 120100, true));
  TEST_ASSERT_TRUE(!t2.canLines.empty());
  std::string pv = signed_("CAPI,PERI,TELEM,VAL,0,,12.0");
  std::string pe = signed_("CAPI,PERI,TELEM,END");
  hub2->clientForCan().receive(capi_hub::kCanPort, pv.c_str(), pv.size(), 120110);
  hub2->clientForCan().receive(capi_hub::kCanPort, pe.c_str(), pe.size(), 120115);
  TEST_ASSERT_TRUE(hub2->queueParamSet("PERI", 0, "slow", 120120) != 0);
}

void test_cache_ignores_corrupt_unknown_and_truncated_lines() {
  FakeTransport t;
  capi_hub::Hub hub(t, 1);
  TEST_ASSERT_TRUE(hub.loadRegistryLine("ASTRO,Astro,1.0,2026-12-16,1"));
  std::string bad =
      "# comment\n"
      "V,1\n"
      "GARBAGE\n"
      "LINK,NOPE,main,0\n"
      "LINK,ASTRO,bogus,0\n"
      "LINK,ASTRO,main,0\n"
      "CAPI,NOPE,CAPS,CAP,CMD,1,1*00\n"
      "CAPI,ASTRO,CAPS,CAP,CMD,1,1*00\n"  // bad checksum
      + signed_("CAPI,ASTRO,CMD,REC,0,,DM:OPEN") + "\n";  // no DONE line -> incomplete
  feedCacheText(hub, bad);
  TEST_ASSERT_FALSE(hub.commands(0).loaded());
  TEST_ASSERT_FALSE(hub.commands(0).loading());
  TEST_ASSERT_EQUAL(0, hub.extra(0).capCount);
  TEST_ASSERT_TRUE(hub.extra(0).wantCaps);  // not marked complete without DONE
}

int main(int, char **) {
  UNITY_BEGIN();
  RUN_TEST(test_roll_call_goes_out_on_both_ports_and_finds_boards);
  RUN_TEST(test_found_boards_are_not_pinged_until_registered);
  RUN_TEST(test_non_capi_lines_and_bad_checksums_are_ignored);
  RUN_TEST(test_registering_reads_capabilities);
  RUN_TEST(test_registered_board_is_not_periodically_pinged);
  RUN_TEST(test_board_that_stops_answering_is_marked_not_reporting);
  RUN_TEST(test_mesh_board_gets_requests_by_unicast_to_its_node);
  RUN_TEST(test_main_port_held_by_maestro_sends_nothing_there);
  RUN_TEST(test_duplicate_id_is_logged);
  RUN_TEST(test_bridged_here_mesh_then_main_is_not_duplicate);
  RUN_TEST(test_bridged_here_main_then_mesh_promotes_to_mesh);
  RUN_TEST(test_bridged_here_main_then_mesh_round2_mesh_lost_stays_reporting);
  RUN_TEST(test_duplicate_id_same_port_mesh_still_flagged);
  RUN_TEST(test_duplicate_id_different_info_across_main_and_mesh_still_flagged);
  RUN_TEST(test_duplicate_id_across_can_and_mesh_still_flagged);
  RUN_TEST(test_forget_stops_pings_and_unregisters);
  RUN_TEST(test_forget_offline_and_unknown_board_removes_immediately);
  RUN_TEST(test_reread_sends_caps_again);
  RUN_TEST(test_manual_ping_board_checks_single_board_and_recovers_status);
  RUN_TEST(test_registry_round_trip_and_startup_ping);
  RUN_TEST(test_registry_rejects_malformed_lines);
  RUN_TEST(test_reflash_after_restart_rereads_and_resaves);
  RUN_TEST(test_roll_call_goes_out_on_can_only_when_can_is_up);
  RUN_TEST(test_can_board_shows_its_node_and_is_pinged_on_can);
  RUN_TEST(test_board_on_can_is_found_and_its_capabilities_read);
  RUN_TEST(test_prefixes_collected_and_replaced_on_reread);
  RUN_TEST(test_invalid_prefixes_and_duplicates_ignored);
  RUN_TEST(test_prefix_cap_is_sixteen);
  RUN_TEST(test_prefix_flags_case_insensitive_and_whole_word);
  RUN_TEST(test_prefix_case_insensitive_clash_routes_to_neither);
  RUN_TEST(test_wifiap_v2_status_and_toggle);
  RUN_TEST(test_wifiap_v2_error_timeout_and_reconnect_refresh);
  RUN_TEST(test_wifiap_v1_flag_only_is_not_controllable);
  RUN_TEST(test_ten_plus_capabilities_keep_wifiap);
  RUN_TEST(test_sys_broadcast_stop_sends_all_ready_transports);
  RUN_TEST(test_sys_ops_save_reset_reboot_stop_and_refusal);
  RUN_TEST(test_longest_prefix_match_wins);
  RUN_TEST(test_prefix_matching_is_case_sensitive);
  RUN_TEST(test_prefix_clash_routes_to_neither_and_logs_once);
  RUN_TEST(test_unregistered_and_not_reporting_boards_do_not_route);
  RUN_TEST(test_each_link_type_picks_right_send);
  RUN_TEST(test_maestro_held_main_port_falls_back);
  RUN_TEST(test_failed_send_falls_back);
  RUN_TEST(test_manual_canroute_beats_declared_prefix);
  RUN_TEST(test_am_commands_are_never_routed);
  RUN_TEST(test_multi_piece_command_splits_across_boards_and_fallback);
  RUN_TEST(test_load_registry_pings_immediately_near_millis_rollover);
  RUN_TEST(test_cache_round_trip_all_capabilities_no_boot_pings);
  RUN_TEST(test_cache_ignores_corrupt_unknown_and_truncated_lines);
  return UNITY_END();
}
