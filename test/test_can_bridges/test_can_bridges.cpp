// Tests for the DroidCANBridge registry (can_bridges.h), on real PunderCAN
// nodes: Amidala's (AmidalaNode, with CanBridgeHost) and bridges built from
// the library's own SerialBridge (BridgeNode), joined by an in-memory bus.
// So GetNodeInfo, GetPortInfo, the node table and its events are the real
// ones; only the bus and the UART are fakes.
#include <string.h>
#include <string>
#include <vector>

#include "arduino_mock.h"
#include "can/bridge_slots.h"
#include "can/can_bridges.h"
#include "web/network_json.h"
#include "punder_can/node_ids.h"
#include "punder_can/serial_bridge.h"
#include "punder_can/static_node.h"
#include <unity.h>

using punder_can::serial::kProfileMaestro;
using punder_can::serial::kProfilePsiPro;

void setUp() {}
void tearDown() {}

struct Port : punder_can::CanBus {
  std::vector<CanardCANFrame> out;
  bool up = true;  // false: unplugged, frames are lost
  bool send(const CanardCANFrame &f) override {
    if (up) out.push_back(f);
    return true;
  }
};

struct FakeUart : punder_can::UartControl {
  uint32_t rate;
  explicit FakeUart(uint32_t r) : rate(r) {}
  uint8_t apply(uint32_t baud, uint8_t, uint32_t *actual) override {
    if (baud) rate = baud;
    *actual = rate;
    return punder_can::serial::kResultOk;
  }
  uint32_t baud() const override { return rate; }
  uint8_t format() const override { return punder_can::serial::kFormat8N1; }
};

// One DroidCANBridge: its node, one port, a profile and a label.
struct Bridge {
  punder_can::BridgeNode node;
  punder_can::SerialBridge serial;
  FakeUart uart;
  uint8_t rx[64], tx[512];
  punder_can::SerialBridgePort port{0, rx, sizeof(rx), tx, sizeof(tx), uart};
  Port bus;
  uint8_t id;

  Bridge(uint8_t nodeId, uint8_t profile, const char *label, uint32_t baud, const char *name = CanBridges::kNodeName)
      : uart(baud), id(nodeId) {
    punder_can::Identity ident;
    ident.name = name;
    node.setIdentity(ident);
    TEST_ASSERT_TRUE(serial.add(port));
    TEST_ASSERT_TRUE(serial.attach(node));
    TEST_ASSERT_TRUE(port.setInfo(profile, label));
  }
};

static uint32_t sNow = 1000;

struct Rig {
  punder_can::AmidalaNode amidala;
  CanBridgeHost host;
  CanBridges bridges;
  Port pa;
  std::vector<Bridge *> boards;
  std::vector<std::string> log;

  Rig() {
    TEST_ASSERT_TRUE(host.attach(amidala));
    TEST_ASSERT_TRUE(bridges.attach(amidala, host));
    bridges.setLogger(
        [](void *ctx, const CanBridges::Bridge &b, CanBridges::Event ev) {
          static const char *kNames[] = {"known", "no answer", "no port", "offline", "bootloader"};
          std::string line = std::to_string(b.id) + " " + kNames[(int)ev] + " " + b.label;
          static_cast<Rig *>(ctx)->log.push_back(line);
        },
        this);
    amidala.start(10, &pa, sNow);
  }

  void add(Bridge &b) {
    boards.push_back(&b);
    b.node.start(b.id, &b.bus, sNow);
  }

  void run(uint32_t ms) {
    uint32_t to = sNow + ms;
    for (uint32_t now = sNow + 10; now <= to; now += 10) {
      sNow = now;
      amidala.tick(now);
      host.tick(now);
      bridges.tick(now);
      for (Bridge *b : boards) {
        b->node.tick(now);
        b->serial.tick(now);
      }
      for (int guard = 0; guard < 200; guard++) {
        bool any = !pa.out.empty();
        for (Bridge *b : boards) any = any || !b->bus.out.empty();
        if (!any) break;
        std::vector<CanardCANFrame> fromAmidala;
        fromAmidala.swap(pa.out);
        for (Bridge *b : boards) {
          std::vector<CanardCANFrame> fromBridge;
          fromBridge.swap(b->bus.out);
          for (const CanardCANFrame &f : fromBridge) {
            amidala.onFrame(f, now);
            for (Bridge *o : boards)
              if (o != b) o->node.onFrame(f, now);
          }
        }
        for (const CanardCANFrame &f : fromAmidala)
          for (Bridge *b : boards) b->node.onFrame(f, now);
      }
    }
  }
};

void test_a_bridge_is_found_and_its_port_info_read() {
  Rig r;
  Bridge psi(72, kProfilePsiPro, "dome-front-psi", 2400);
  r.add(psi);
  r.run(4000);
  const CanBridges::Bridge *b = r.bridges.bridge(72);
  TEST_ASSERT_NOT_NULL(b);
  TEST_ASSERT_EQUAL((int)CanBridges::Info::kKnown, (int)b->info);
  TEST_ASSERT_EQUAL_STRING("dome-front-psi", b->label);
  TEST_ASSERT_EQUAL(kProfilePsiPro, b->profile);
  TEST_ASSERT_EQUAL_UINT32(2400, b->baud);
  TEST_ASSERT_EQUAL_STRING("8N1", CanBridges::formatName(b->format));
  TEST_ASSERT_EQUAL(0, b->host);  // nobody has claimed the port yet
  TEST_ASSERT_EQUAL(1, r.bridges.count());
  TEST_ASSERT_EQUAL(1, (int)r.log.size());
  TEST_ASSERT_EQUAL_STRING("72 known dome-front-psi", r.log[0].c_str());
}

void test_other_boards_are_not_bridges() {
  Rig r;
  // Named something else, though in the bridge block.
  Bridge other(73, kProfilePsiPro, "x", 2400, "com.punderworks.droidpowersense");
  // Named a bridge, but outside the block (a bridge never takes one).
  Bridge stray(40, kProfilePsiPro, "y", 2400);
  r.add(other);
  r.add(stray);
  r.run(4000);
  TEST_ASSERT_EQUAL(0, r.bridges.count());
  TEST_ASSERT_NULL(r.bridges.bridge(73));
  TEST_ASSERT_NULL(r.bridges.bridge(40));
}

void test_find_by_label_ignores_case() {
  Rig r;
  Bridge psi(72, kProfilePsiPro, "Dome-Front-PSI", 2400);
  Bridge maestro(80, kProfileMaestro, "body-maestro", 9600);
  r.add(psi);
  r.add(maestro);
  r.run(4000);
  uint8_t id = 0;
  TEST_ASSERT_EQUAL((int)CanBridges::Find::kFound, (int)r.bridges.find("dome-front-psi", &id));
  TEST_ASSERT_EQUAL(72, id);
  TEST_ASSERT_EQUAL((int)CanBridges::Find::kFound, (int)r.bridges.find("BODY-MAESTRO", &id));
  TEST_ASSERT_EQUAL(80, id);
  TEST_ASSERT_EQUAL((int)CanBridges::Find::kNotFound, (int)r.bridges.find("dome-rear-psi", &id));
  TEST_ASSERT_EQUAL(0, id);
  TEST_ASSERT_EQUAL((int)CanBridges::Find::kNotFound, (int)r.bridges.find("", &id));
  TEST_ASSERT_EQUAL((int)CanBridges::Find::kNotFound, (int)r.bridges.find(nullptr, &id));
}

void test_two_bridges_with_one_label_are_a_duplicate() {
  Rig r;
  Bridge a(75, kProfilePsiPro, "dome-front-psi", 2400);
  Bridge b(72, kProfilePsiPro, "DOME-FRONT-PSI", 2400);
  r.add(a);
  r.add(b);
  r.run(4000);
  uint8_t id = 0;
  TEST_ASSERT_EQUAL((int)CanBridges::Find::kDuplicate, (int)r.bridges.find("dome-front-psi", &id));
  TEST_ASSERT_EQUAL(72, id);  // the lowest, for the message
  TEST_ASSERT_EQUAL(72, r.bridges.sharesLabel(*r.bridges.bridge(75)));
  TEST_ASSERT_EQUAL(75, r.bridges.sharesLabel(*r.bridges.bridge(72)));
}

void test_an_empty_label_is_never_found_or_shared() {
  Rig r;
  Bridge a(70, kProfilePsiPro, "", 2400);
  Bridge b(71, kProfilePsiPro, "", 2400);
  r.add(a);
  r.add(b);
  r.run(4000);
  TEST_ASSERT_EQUAL(2, r.bridges.count());
  TEST_ASSERT_EQUAL(0, r.bridges.sharesLabel(*r.bridges.bridge(70)));
  uint8_t id;
  TEST_ASSERT_EQUAL((int)CanBridges::Find::kNotFound, (int)r.bridges.find("", &id));
}

void test_an_offline_bridge_is_not_found_but_kept() {
  Rig r;
  Bridge psi(72, kProfilePsiPro, "dome-front-psi", 2400);
  r.add(psi);
  r.run(4000);
  psi.bus.up = false;
  r.run(punder_can::Node::kOfflineMs + 500);
  uint8_t id;
  TEST_ASSERT_EQUAL((int)CanBridges::Find::kNotFound, (int)r.bridges.find("dome-front-psi", &id));
  const CanBridges::Bridge *b = r.bridges.bridge(72);
  TEST_ASSERT_NOT_NULL(b);  // still listed, with what it last said
  TEST_ASSERT_EQUAL_STRING("dome-front-psi", b->label);
  TEST_ASSERT_EQUAL_STRING("72 offline dome-front-psi", r.log.back().c_str());
}

void test_a_bridge_that_comes_back_is_read_again() {
  Rig r;
  Bridge psi(72, kProfilePsiPro, "dome-front-psi", 2400);
  r.add(psi);
  r.run(4000);
  psi.bus.up = false;
  r.run(punder_can::Node::kOfflineMs + 500);
  // Its installer relabelled it while it was away.
  TEST_ASSERT_TRUE(psi.port.setInfo(kProfilePsiPro, "dome-rear-psi"));
  psi.bus.up = true;
  r.run(4000);
  uint8_t id;
  TEST_ASSERT_EQUAL((int)CanBridges::Find::kFound, (int)r.bridges.find("dome-rear-psi", &id));
  TEST_ASSERT_EQUAL(72, id);
  TEST_ASSERT_EQUAL_STRING("72 known dome-rear-psi", r.log.back().c_str());
}

void test_a_restarted_bridge_is_read_again() {
  Rig r;
  Bridge psi(72, kProfilePsiPro, "dome-front-psi", 2400);
  r.add(psi);
  r.run(4000);
  size_t before = r.log.size();
  // A restart: its uptime starts over, and it has a new baud.
  psi.node.stop();
  psi.uart.rate = 9600;
  psi.node.start(72, &psi.bus, sNow);
  r.run(4000);
  TEST_ASSERT_EQUAL(before + 1, r.log.size());
  TEST_ASSERT_EQUAL_UINT32(9600, r.bridges.bridge(72)->baud);
}

void test_the_host_is_reported() {
  Rig r;
  Bridge psi(72, kProfilePsiPro, "dome-front-psi", 2400);
  r.add(psi);
  r.run(4000);
  // Amidala claims the port; the next read shows it as the host.
  uint8_t buf[64];
  punder_can::SerialLink link(72, 0, buf, sizeof(buf));
  TEST_ASSERT_TRUE(r.host.add(link));
  TEST_ASSERT_NOT_EQUAL(0, link.configure(0, punder_can::serial::kFormat8N1, nullptr, nullptr));
  r.run(1000);
  TEST_ASSERT_TRUE(link.configured());
  // Read again after the bridge drops off the bus for a moment.
  psi.bus.up = false;
  r.run(punder_can::Node::kOfflineMs + 500);
  psi.bus.up = true;
  r.run(4000);
  TEST_ASSERT_EQUAL(10, r.bridges.bridge(72)->host);
}

void test_a_bridge_that_never_answers_is_marked() {
  Rig r;
  // A bridge whose firmware predates GetPortInfo: identifies, never answers.
  punder_can::BridgeNode old;
  punder_can::Identity ident;
  ident.name = CanBridges::kNodeName;
  old.setIdentity(ident);
  struct Lone {
    punder_can::BridgeNode &node;
    Port bus;
  } lone{old, {}};
  old.start(77, &lone.bus, sNow);
  for (uint32_t now = sNow + 10; now <= sNow + 20000; now += 10) {
    r.amidala.tick(now);
    r.host.tick(now);
    r.bridges.tick(now);
    old.tick(now);
    for (int guard = 0; guard < 50 && (!r.pa.out.empty() || !lone.bus.out.empty()); guard++) {
      std::vector<CanardCANFrame> a, b;
      a.swap(r.pa.out);
      b.swap(lone.bus.out);
      for (const CanardCANFrame &f : b) r.amidala.onFrame(f, now);
      for (const CanardCANFrame &f : a) old.onFrame(f, now);
    }
  }
  sNow += 20000;
  const CanBridges::Bridge *b = r.bridges.bridge(77);
  TEST_ASSERT_NOT_NULL(b);
  TEST_ASSERT_EQUAL((int)CanBridges::Info::kNoAnswer, (int)b->info);
  TEST_ASSERT_EQUAL_STRING("77 no answer ", r.log.back().c_str());
  TEST_ASSERT_EQUAL(1, (int)r.log.size());  // said once, not every retry
}

void test_amidala_leaving_the_bus_forgets_bridges() {
  Rig r;
  Bridge psi(72, kProfilePsiPro, "dome-front-psi", 2400);
  r.add(psi);
  r.run(4000);
  r.amidala.stop();
  r.bridges.tick(sNow);
  TEST_ASSERT_EQUAL(0, r.bridges.count());
  r.amidala.start(10, &r.pa, sNow);
  r.run(4000);
  TEST_ASSERT_EQUAL(1, r.bridges.count());
  TEST_ASSERT_EQUAL_STRING("dome-front-psi", r.bridges.bridge(72)->label);
}

void test_requests_beyond_the_free_slots_wait_their_turn() {
  Rig r;
  // More bridges than CanBridgeHost's GetPortInfo slots, all at once.
  Bridge b0(70, kProfilePsiPro, "a", 2400), b1(71, kProfilePsiPro, "b", 2400), b2(72, kProfilePsiPro, "c", 2400),
      b3(73, kProfilePsiPro, "d", 2400), b4(74, kProfilePsiPro, "e", 2400), b5(75, kProfilePsiPro, "f", 2400);
  Bridge *all[] = {&b0, &b1, &b2, &b3, &b4, &b5};
  for (Bridge *b : all) r.add(*b);
  r.run(8000);
  TEST_ASSERT_EQUAL(6, r.bridges.count());
  for (Bridge *b : all) {
    const CanBridges::Bridge *k = r.bridges.bridge(b->id);
    TEST_ASSERT_NOT_NULL(k);
    TEST_ASSERT_EQUAL((int)CanBridges::Info::kKnown, (int)k->info);
  }
}

void test_network_json_names_bridges_by_label() {
  Rig r;
  Bridge psi(72, kProfilePsiPro, "dome \"front\" psi", 2400);
  Bridge twin(75, kProfilePsiPro, "DOME \"FRONT\" PSI", 2400);
  r.add(psi);
  r.add(twin);
  r.run(4000);
  NetworkInfo info;
  info.enabled = true;
  info.nodeId = 10;
  info.bridges = &r.bridges;
  std::string j = buildNetworkJson(r.amidala, info).c_str();
  TEST_ASSERT_TRUE(j.find("\"id\":72,") != std::string::npos);
  TEST_ASSERT_TRUE(j.find("\"bridge\":{\"info\":\"known\",\"label\":\"dome \\\"front\\\" psi\",\"profile\":\"PSI Pro\",\"profile_id\":2,"
                          "\"baud\":2400,\"format\":\"8N1\",\"host\":0,\"shares\":75}") != std::string::npos);
  // Without a registry, no bridge objects.
  info.bridges = nullptr;
  j = buildNetworkJson(r.amidala, info).c_str();
  TEST_ASSERT_TRUE(j.find("\"bridge\"") == std::string::npos);
}

void test_network_json_shows_an_unknown_profile_by_number() {
  Rig r;
  Bridge future(72, 9, "dome-gizmo", 115200);
  r.add(future);
  r.run(4000);
  NetworkInfo info;
  info.enabled = true;
  info.bridges = &r.bridges;
  std::string j = buildNetworkJson(r.amidala, info).c_str();
  TEST_ASSERT_TRUE(j.find("\"profile\":\"profile 9\",\"profile_id\":9,\"baud\":115200") != std::string::npos);
}

void test_network_json_before_the_answer_gives_only_info() {
  Rig r;
  Bridge psi(72, kProfilePsiPro, "dome-front-psi", 2400);
  r.add(psi);
  // Long enough to be identified, not to have the port info back.
  for (int i = 0; i < 400 && !(r.bridges.bridge(72)); i++) r.run(10);
  TEST_ASSERT_NOT_NULL(r.bridges.bridge(72));
  NetworkInfo info;
  info.enabled = true;
  info.bridges = &r.bridges;
  std::string j = buildNetworkJson(r.amidala, info).c_str();
  TEST_ASSERT_TRUE(j.find("\"bridge\":{\"info\":\"asking\"}") != std::string::npos);
}

void test_a_bridge_in_its_bootloader_is_not_asked() {
  Rig r;
  Bridge psi(72, kProfilePsiPro, "dome-front-psi", 2400);
  psi.node.setMode(2);  // MODE_MAINTENANCE: its app is gone
  r.add(psi);
  r.run(8000);
  const CanBridges::Bridge *b = r.bridges.bridge(72);
  TEST_ASSERT_NOT_NULL(b);
  TEST_ASSERT_EQUAL((int)CanBridges::Info::kBootloader, (int)b->info);
  TEST_ASSERT_EQUAL(1, (int)r.log.size());  // no "no answer" after it
  TEST_ASSERT_EQUAL_STRING("72 bootloader ", r.log[0].c_str());
  uint8_t id;
  TEST_ASSERT_EQUAL((int)CanBridges::Find::kNotFound, (int)r.bridges.find("dome-front-psi", &id));
  NetworkInfo info;
  info.enabled = true;
  info.bridges = &r.bridges;
  std::string j = buildNetworkJson(r.amidala, info).c_str();
  TEST_ASSERT_TRUE(j.find("\"bridge\":{\"info\":\"bootloader\"}") != std::string::npos);
  // The update done, it restarts into its app and is read.
  psi.node.stop();
  psi.node.setMode(0);
  psi.node.start(72, &psi.bus, sNow);
  r.run(4000);
  TEST_ASSERT_EQUAL((int)CanBridges::Info::kKnown, (int)r.bridges.bridge(72)->info);
  TEST_ASSERT_EQUAL((int)CanBridges::Find::kFound, (int)r.bridges.find("dome-front-psi", &id));
}

void test_every_bridge_in_the_block_is_found() {
  Rig r;
  // A full bridge block: 30 bridges, more than the old 16-row node table.
  std::vector<Bridge *> all;
  char label[16];
  for (uint8_t id = punder_can::node_ids::kBridgeMin; id <= punder_can::node_ids::kBridgeMax; id++) {
    snprintf(label, sizeof(label), "bridge-%u", (unsigned)id);
    all.push_back(new Bridge(id, kProfilePsiPro, label, 2400));
    r.add(*all.back());
  }
  r.run(15000);
  TEST_ASSERT_EQUAL(bridge_slots::kBlock, r.bridges.count());
  uint8_t id;
  TEST_ASSERT_EQUAL((int)CanBridges::Find::kFound, (int)r.bridges.find("BRIDGE-99", &id));
  TEST_ASSERT_EQUAL(99, id);
  TEST_ASSERT_EQUAL_UINT32(0, r.amidala.stats().evicted);
  for (Bridge *b : all) delete b;
}

void test_names() {
  char buf[16];
  TEST_ASSERT_EQUAL_STRING("PSI Pro", CanBridges::profileName(kProfilePsiPro, buf, sizeof(buf)));
  TEST_ASSERT_EQUAL_STRING("Maestro", CanBridges::profileName(kProfileMaestro, buf, sizeof(buf)));
  TEST_ASSERT_EQUAL_STRING("AstroPixels", CanBridges::profileName(punder_can::serial::kProfileAstroPixels, buf, sizeof(buf)));
  TEST_ASSERT_EQUAL_STRING("Custom", CanBridges::profileName(punder_can::serial::kProfileCustom, buf, sizeof(buf)));
  TEST_ASSERT_EQUAL_STRING("HCR Vocalizer", CanBridges::profileName(4, buf, sizeof(buf)));
  // A profile a newer bridge knows and this firmware doesn't: its number.
  TEST_ASSERT_EQUAL_STRING("profile 42", CanBridges::profileName(42, buf, sizeof(buf)));
  TEST_ASSERT_EQUAL_STRING("8E1", CanBridges::formatName(punder_can::serial::kFormat8E1));
  TEST_ASSERT_EQUAL_STRING("8O1", CanBridges::formatName(punder_can::serial::kFormat8O1));
  TEST_ASSERT_EQUAL_STRING("8N2", CanBridges::formatName(punder_can::serial::kFormat8N2));
  TEST_ASSERT_EQUAL_STRING("?", CanBridges::formatName(9));
  TEST_ASSERT_EQUAL_STRING("known", CanBridges::infoName(CanBridges::Info::kKnown));
  TEST_ASSERT_EQUAL_STRING("asking", CanBridges::infoName(CanBridges::Info::kAsking));
  TEST_ASSERT_EQUAL_STRING("no answer", CanBridges::infoName(CanBridges::Info::kNoAnswer));
  TEST_ASSERT_EQUAL_STRING("no port", CanBridges::infoName(CanBridges::Info::kNoPort));
  TEST_ASSERT_EQUAL_STRING("none", CanBridges::infoName(CanBridges::Info::kNone));
  TEST_ASSERT_EQUAL_STRING("bootloader", CanBridges::infoName(CanBridges::Info::kBootloader));
  TEST_ASSERT_EQUAL(51, CanBridges::kMaxBridges);  // 70-99, 100-119 and Vocalizer CAN
}

void test_vocalizer_can_at_node_50_is_a_bridge() {
  Rig r;
  // Vocalizer CAN: an HCR with a CAN wrapper, one HCR-profile port.
  Bridge voc(punder_can::node_ids::kVocalizer, CanBridges::kProfileHcr, "vocalizer", 9600,
             CanBridges::kVocalizerName);
  Bridge psi(72, kProfilePsiPro, "dome-front-psi", 2400);
  r.add(voc);
  r.add(psi);
  r.run(4000);
  const CanBridges::Bridge *b = r.bridges.bridge(50);
  TEST_ASSERT_NOT_NULL(b);
  TEST_ASSERT_EQUAL(50, b->id);
  TEST_ASSERT_EQUAL((int)CanBridges::Info::kKnown, (int)b->info);
  TEST_ASSERT_EQUAL(CanBridges::kProfileHcr, b->profile);
  TEST_ASSERT_EQUAL_UINT32(9600, b->baud);
  TEST_ASSERT_EQUAL(2, r.bridges.count());
  // hcrbridge=vocalizer finds it, ignoring case, beside the bridges' block.
  uint8_t id = 0;
  TEST_ASSERT_EQUAL((int)CanBridges::Find::kFound, (int)r.bridges.find("Vocalizer", &id));
  TEST_ASSERT_EQUAL(50, id);
  TEST_ASSERT_EQUAL((int)CanBridges::Find::kFound, (int)r.bridges.find("dome-front-psi", &id));
  TEST_ASSERT_EQUAL(72, id);
  // Listed first: at() runs in node-ID order.
  TEST_ASSERT_EQUAL(50, r.bridges.at(0).id);
}

void test_each_id_takes_only_its_own_board() {
  Rig r;
  // A DroidCANBridge never takes node 50, and Vocalizer CAN never takes an
  // ID in the bridges' block: either one there is something else.
  Bridge bridgeAt50(50, CanBridges::kProfileHcr, "vocalizer", 9600);
  Bridge vocAt72(72, CanBridges::kProfileHcr, "vocalizer", 9600, CanBridges::kVocalizerName);
  r.add(bridgeAt50);
  r.add(vocAt72);
  r.run(4000);
  TEST_ASSERT_EQUAL(0, r.bridges.count());
  TEST_ASSERT_NULL(r.bridges.bridge(50));
  TEST_ASSERT_NULL(r.bridges.bridge(72));
}

void test_a_full_block_of_maestrocans_is_found() {
  Rig r;
  std::vector<Bridge *> all;
  char label[16];
  for (uint8_t id = punder_can::node_ids::kMaestroMin; id <= punder_can::node_ids::kMaestroMax; id++) {
    snprintf(label, sizeof(label), "maestro-%u", (unsigned)id);
    // All four sizes' names, in turn.
    all.push_back(new Bridge(id, kProfileMaestro, label, 9600, bridge_slots::kMaestroModels[id % 4].name));
    r.add(*all.back());
  }
  r.run(15000);
  TEST_ASSERT_EQUAL(bridge_slots::kMaestroBlock, r.bridges.count());
  uint8_t id;
  TEST_ASSERT_EQUAL((int)CanBridges::Find::kFound, (int)r.bridges.find("Maestro-119", &id));
  TEST_ASSERT_EQUAL(119, id);
  TEST_ASSERT_EQUAL(kProfileMaestro, r.bridges.bridge(100)->profile);
  for (Bridge *b : all) delete b;
}

void test_a_droidcanbridge_in_maestrocans_block_is_ignored() {
  Rig r;
  Bridge stray(105, kProfileMaestro, "stray", 9600);
  r.add(stray);
  r.run(4000);
  TEST_ASSERT_EQUAL(0, r.bridges.count());
  TEST_ASSERT_NULL(r.bridges.bridge(105));
}

void test_a_maestrocan_that_changes_id_is_found_by_its_label() {
  Rig r;
  Bridge m(100, kProfileMaestro, "maestro24-7F3A", 9600, "com.punderworks.maestrocan.mini24");
  r.add(m);
  r.run(4000);
  uint8_t id;
  TEST_ASSERT_EQUAL((int)CanBridges::Find::kFound, (int)r.bridges.find("maestro24-7f3a", &id));
  TEST_ASSERT_EQUAL(100, id);
  // It moves, as after an ID conflict. Once 100 has gone quiet, only the new
  // ID has the label.
  m.node.stop();
  m.node.start(107, &m.bus, sNow);
  r.run(8000);
  TEST_ASSERT_EQUAL((int)CanBridges::Find::kFound, (int)r.bridges.find("maestro24-7f3a", &id));
  TEST_ASSERT_EQUAL(107, id);
  TEST_ASSERT_EQUAL(0, r.bridges.sharesLabel(*r.bridges.bridge(107)));
}

void test_a_maestrocans_channels_come_from_its_name() {
  Rig r;
  Bridge micro(100, kProfileMaestro, "micro", 9600, "com.punderworks.maestrocan.micro6");
  Bridge mini(101, kProfileMaestro, "mini", 9600, "com.punderworks.maestrocan.mini18");
  Bridge twinA(102, kProfileMaestro, "twin", 9600, "com.punderworks.maestrocan.mini12");
  Bridge twinB(103, kProfileMaestro, "Twin", 9600, "com.punderworks.maestrocan.mini24");
  Bridge bridge(73, kProfileMaestro, "bridge", 9600);
  r.add(micro);
  r.add(mini);
  r.add(twinA);
  r.add(twinB);
  r.add(bridge);
  r.run(4000);
  TEST_ASSERT_EQUAL(6, r.bridges.maestroChannels("Micro"));
  TEST_ASSERT_EQUAL(18, r.bridges.maestroChannels("mini"));
  // Not known: a shared label, a DroidCANBridge, and no such board.
  TEST_ASSERT_EQUAL(0, r.bridges.maestroChannels("twin"));
  TEST_ASSERT_EQUAL(0, r.bridges.maestroChannels("bridge"));
  TEST_ASSERT_EQUAL(0, r.bridges.maestroChannels("nope"));
}

void test_bridge_slots_map_ids_both_ways() {
  TEST_ASSERT_EQUAL(51, bridge_slots::kCount);
  TEST_ASSERT_TRUE(bridge_slots::has(50));
  TEST_ASSERT_TRUE(bridge_slots::has(70));
  TEST_ASSERT_TRUE(bridge_slots::has(99));
  TEST_ASSERT_FALSE(bridge_slots::has(49));
  TEST_ASSERT_FALSE(bridge_slots::has(51));
  TEST_ASSERT_FALSE(bridge_slots::has(69));
  TEST_ASSERT_TRUE(bridge_slots::has(100));
  TEST_ASSERT_TRUE(bridge_slots::has(119));
  TEST_ASSERT_FALSE(bridge_slots::has(120));
  TEST_ASSERT_FALSE(bridge_slots::has(0));
  TEST_ASSERT_EQUAL(0, bridge_slots::slot(50));
  TEST_ASSERT_EQUAL(1, bridge_slots::slot(70));
  TEST_ASSERT_EQUAL(30, bridge_slots::slot(99));
  TEST_ASSERT_EQUAL(31, bridge_slots::slot(100));
  TEST_ASSERT_EQUAL(50, bridge_slots::slot(119));
  // Every slot holds one ID, and every tracked ID one slot.
  bool seen[bridge_slots::kCount] = {};
  for (uint8_t i = 0; i < bridge_slots::kCount; i++) {
    uint8_t id = bridge_slots::id(i);
    TEST_ASSERT_TRUE(bridge_slots::has(id));
    TEST_ASSERT_EQUAL(i, bridge_slots::slot(id));
    TEST_ASSERT_FALSE(seen[i]);
    seen[i] = true;
    if (i) TEST_ASSERT_TRUE(id > bridge_slots::id(i - 1));  // in ID order
  }
  // Each ID takes only its own kind of board's name.
  TEST_ASSERT_TRUE(bridge_slots::nameFits(50, "com.punderworks.vocalizercan"));
  TEST_ASSERT_TRUE(bridge_slots::nameFits(85, "com.punderworks.droidcanbridge"));
  TEST_ASSERT_FALSE(bridge_slots::nameFits(50, "com.punderworks.droidcanbridge"));
  TEST_ASSERT_FALSE(bridge_slots::nameFits(100, "com.punderworks.droidcanbridge"));
  TEST_ASSERT_FALSE(bridge_slots::nameFits(100, "com.punderworks.maestrocan"));
  TEST_ASSERT_FALSE(bridge_slots::nameFits(120, "com.punderworks.maestrocan.mini12"));
  TEST_ASSERT_EQUAL(4, sizeof(bridge_slots::kMaestroModels) / sizeof(bridge_slots::kMaestroModels[0]));
  for (const bridge_slots::MaestroModel &m : bridge_slots::kMaestroModels) {
    TEST_ASSERT_TRUE(bridge_slots::nameFits(100, m.name));
    TEST_ASSERT_TRUE(bridge_slots::nameFits(119, m.name));
    TEST_ASSERT_FALSE(bridge_slots::nameFits(50, m.name));
    TEST_ASSERT_FALSE(bridge_slots::nameFits(85, m.name));
  }
  // Amidala's serial host has a link for every slot.
  TEST_ASSERT_TRUE(CanBridgeHost::kMaxLinks >= bridge_slots::kCount);
}

int main() {
  UNITY_BEGIN();
  RUN_TEST(test_a_bridge_is_found_and_its_port_info_read);
  RUN_TEST(test_other_boards_are_not_bridges);
  RUN_TEST(test_find_by_label_ignores_case);
  RUN_TEST(test_two_bridges_with_one_label_are_a_duplicate);
  RUN_TEST(test_an_empty_label_is_never_found_or_shared);
  RUN_TEST(test_an_offline_bridge_is_not_found_but_kept);
  RUN_TEST(test_a_bridge_that_comes_back_is_read_again);
  RUN_TEST(test_a_restarted_bridge_is_read_again);
  RUN_TEST(test_the_host_is_reported);
  RUN_TEST(test_a_bridge_that_never_answers_is_marked);
  RUN_TEST(test_amidala_leaving_the_bus_forgets_bridges);
  RUN_TEST(test_requests_beyond_the_free_slots_wait_their_turn);
  RUN_TEST(test_network_json_names_bridges_by_label);
  RUN_TEST(test_network_json_shows_an_unknown_profile_by_number);
  RUN_TEST(test_network_json_before_the_answer_gives_only_info);
  RUN_TEST(test_a_bridge_in_its_bootloader_is_not_asked);
  RUN_TEST(test_every_bridge_in_the_block_is_found);
  RUN_TEST(test_names);
  RUN_TEST(test_vocalizer_can_at_node_50_is_a_bridge);
  RUN_TEST(test_each_id_takes_only_its_own_board);
  RUN_TEST(test_a_full_block_of_maestrocans_is_found);
  RUN_TEST(test_a_droidcanbridge_in_maestrocans_block_is_ignored);
  RUN_TEST(test_a_maestrocan_that_changes_id_is_found_by_its_label);
  RUN_TEST(test_a_maestrocans_channels_come_from_its_name);
  RUN_TEST(test_bridge_slots_map_ids_both_ways);
  return UNITY_END();
}
