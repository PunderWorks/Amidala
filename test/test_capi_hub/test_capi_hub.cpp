// test_capi_hub.cpp
// Amidala's Capabilities API hub (capi_hub.h): the roll call over the main
// port and the mesh, registering and forgetting boards, pings, reading
// capabilities, the registry file and the Network page's JSON.

#include <string>
#include <vector>
#include "arduino_mock.h"
#include "capi_hub.h"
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

void test_registered_board_is_pinged_on_its_port_every_interval() {
  FakeTransport t;
  capi_hub::Hub hub(t, 1);
  uint32_t now = 0;
  findAndRegister(hub, t, "ASTRO", now);
  hub.tick(now);  // CAPS?
  feedMainLine(hub, signed_("CAPI,ASTRO,CAPS,END"), now + 10);
  t.clear();
  uint32_t start = now;
  for (; now < start + capi_hub::kPingMs + 1000; now += 100) hub.tick(now);
  TEST_ASSERT_EQUAL(1, (int)t.mainLines.size());
  TEST_ASSERT_EQUAL(0, t.mainLines[0].find("CAPI,ASTRO,WHO?,"));
  TEST_ASSERT_EQUAL(0, (int)t.meshBroadcasts.size());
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
  hub.feedMesh(4, here("ASTRO", nonce).c_str(), 60);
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
  TEST_ASSERT_TRUE(hub.forgetBoard("ASTRO"));
  TEST_ASSERT_TRUE(hub.takeRegistryChanged());
  TEST_ASSERT_FALSE(hub.forgetBoard("ASTRO"));
  TEST_ASSERT_FALSE(hub.forgetBoard("NOPE"));
  TEST_ASSERT_FALSE(hub.registerBoard("NOPE", now));
  t.clear();
  for (uint32_t end = now + 2 * capi_hub::kPingMs; now < end; now += 500) hub.tick(now);
  TEST_ASSERT_EQUAL(0, (int)t.mainLines.size());
  TEST_ASSERT_EQUAL(0, hub.registeredCount());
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
      "BODY", "Body board", "ESP32-S3", "2.1+gdef", "2026-12-16", "", 0};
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
}

int main(int, char **) {
  UNITY_BEGIN();
  RUN_TEST(test_roll_call_goes_out_on_both_ports_and_finds_boards);
  RUN_TEST(test_found_boards_are_not_pinged_until_registered);
  RUN_TEST(test_non_capi_lines_and_bad_checksums_are_ignored);
  RUN_TEST(test_registering_reads_capabilities);
  RUN_TEST(test_registered_board_is_pinged_on_its_port_every_interval);
  RUN_TEST(test_board_that_stops_answering_is_marked_not_reporting);
  RUN_TEST(test_mesh_board_gets_requests_by_unicast_to_its_node);
  RUN_TEST(test_main_port_held_by_maestro_sends_nothing_there);
  RUN_TEST(test_duplicate_id_is_logged);
  RUN_TEST(test_forget_stops_pings_and_unregisters);
  RUN_TEST(test_reread_sends_caps_again);
  RUN_TEST(test_registry_round_trip_and_startup_ping);
  RUN_TEST(test_registry_rejects_malformed_lines);
  RUN_TEST(test_reflash_after_restart_rereads_and_resaves);
  RUN_TEST(test_roll_call_goes_out_on_can_only_when_can_is_up);
  RUN_TEST(test_can_board_shows_its_node_and_is_pinged_on_can);
  RUN_TEST(test_board_on_can_is_found_and_its_capabilities_read);
  return UNITY_END();
}
