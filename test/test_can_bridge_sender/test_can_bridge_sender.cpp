// Tests for sending text to a DroidCANBridge by label (can_bridge_sender.h),
// on real PunderCAN nodes: Amidala's (AmidalaNode, CanBridgeHost,
// CanBridges) and bridges built from the library's own SerialBridge, on an
// in-memory bus. What reaches each bridge's UART is what its device gets.
#include <string.h>
#include <string>
#include <vector>

#include "arduino_mock.h"
#include "can/can_bridge_sender.h"
#include "can/can_bridges.h"
#include "punder_can/serial_bridge.h"
#include "punder_can/static_node.h"
#include "web/network_json.h"
#include <unity.h>

using punder_can::serial::kProfileMaestro;
using punder_can::serial::kProfilePsiPro;
using sequence_store::BridgeEol;
typedef CanBridgeSender::Result Result;

void setUp() {}
void tearDown() {}

struct Port : punder_can::CanBus {
  std::vector<CanardCANFrame> out;
  bool up = true;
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

struct Bridge {
  punder_can::BridgeNode node;
  punder_can::SerialBridge serial;
  FakeUart uart;
  uint8_t rx[64], tx[512];
  punder_can::SerialBridgePort port{0, rx, sizeof(rx), tx, sizeof(tx), uart};
  Port bus;
  uint8_t id;
  std::string device;  // every byte its UART sent the device
  uint8_t profile;
  std::string label;

  Bridge(uint8_t nodeId, uint8_t prof, const char *lbl, uint32_t baud, const char *name = CanBridges::kNodeName)
      : uart(baud), id(nodeId), profile(prof), label(lbl) {
    punder_can::Identity ident;
    ident.name = name;
    node.setIdentity(ident);
    TEST_ASSERT_TRUE(serial.add(port));
    TEST_ASSERT_TRUE(serial.attach(node));
    TEST_ASSERT_TRUE(port.setInfo(profile, label.c_str()));
  }
  // A reboot: the claim and buffers live in RAM.
  void reboot(uint32_t now) {
    node.stop();
    port.~SerialBridgePort();
    new (&port) punder_can::SerialBridgePort(0, rx, sizeof(rx), tx, sizeof(tx), uart);
    serial.~SerialBridge();
    new (&serial) punder_can::SerialBridge();
    TEST_ASSERT_TRUE(serial.add(port));
    TEST_ASSERT_TRUE(serial.attach(node));
    TEST_ASSERT_TRUE(port.setInfo(profile, label.c_str()));  // from its flash
    node.start(id, &bus, now);
  }
};

static uint32_t sNow = 1000;

struct Rig {
  punder_can::AmidalaNode amidala;
  CanBridgeHost host;
  CanBridges bridges;
  CanBridgeSender *sender = new CanBridgeSender();  // large: off the stack
  Port pa;
  std::vector<Bridge *> boards;

  Rig() {
    TEST_ASSERT_TRUE(host.attach(amidala));
    TEST_ASSERT_TRUE(bridges.attach(amidala, host));
    sender->attach(amidala, host, bridges);
    amidala.start(10, &pa, sNow);
  }
  ~Rig() { delete sender; }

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
      sender->tick();
      for (Bridge *b : boards) {
        b->node.tick(now);
        b->serial.tick(now);
        uint8_t buf[64];
        for (uint16_t n; (n = b->port.nextUartTx(buf, sizeof(buf))) > 0;) b->device.append((const char *)buf, n);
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

void test_text_reaches_the_device_behind_the_labelled_bridge() {
  Rig r;
  Bridge psi(72, kProfilePsiPro, "dome-front-psi", 2400);
  Bridge other(73, kProfilePsiPro, "dome-rear-psi", 2400);
  r.add(psi);
  r.add(other);
  r.run(4000);
  CanBridgeSender::Outcome o = r.sender->send("Dome-Front-PSI", "4T6|20", BridgeEol::kAuto);
  TEST_ASSERT_EQUAL((int)Result::kQueued, (int)o.result);
  TEST_ASSERT_EQUAL(72, o.node);
  TEST_ASSERT_EQUAL(7, o.written);
  r.run(1000);
  TEST_ASSERT_EQUAL_STRING("4T6|20\r", psi.device.c_str());  // auto: CR for a PSI Pro
  TEST_ASSERT_EQUAL_STRING("", other.device.c_str());
  TEST_ASSERT_EQUAL(10, psi.port.host());  // Amidala claimed the port
  TEST_ASSERT_TRUE(r.sender->used(72));
  TEST_ASSERT_FALSE(r.sender->used(73));
}

void test_line_endings() {
  Rig r;
  Bridge psi(72, kProfilePsiPro, "psi", 2400);
  Bridge hcr(74, CanBridges::kProfileHcr, "hcr", 9600);
  Bridge maestro(75, kProfileMaestro, "maestro", 9600);
  r.add(psi);
  r.add(hcr);
  r.add(maestro);
  r.run(4000);
  r.sender->send("hcr", "<SH1>", BridgeEol::kAuto);
  r.sender->send("maestro", "x", BridgeEol::kAuto);
  r.sender->send("psi", "a", BridgeEol::kNone);
  r.sender->send("psi", "b", BridgeEol::kLf);
  r.sender->send("psi", "c", BridgeEol::kCrLf);
  r.sender->send("psi", "d", BridgeEol::kCr);
  r.run(1000);
  TEST_ASSERT_EQUAL_STRING("<SH1>", hcr.device.c_str());  // auto: none for the HCR
  TEST_ASSERT_EQUAL_STRING("x", maestro.device.c_str());  // and a Maestro
  TEST_ASSERT_EQUAL_STRING("ab\nc\r\nd\r", psi.device.c_str());
  TEST_ASSERT_TRUE(BridgeEol::kCr == CanBridgeSender::autoEol(punder_can::serial::kProfileAstroPixels));
  TEST_ASSERT_TRUE(BridgeEol::kCr == CanBridgeSender::autoEol(punder_can::serial::kProfileCustom));
  TEST_ASSERT_TRUE(BridgeEol::kCr == CanBridgeSender::autoEol(42));
}

// A Maestro behind a bridge: binary packets (zero bytes included) arrive
// exactly, with no line ending; a bridge set up for a PSI Pro, AstroPixels
// or an HCR refuses them, a Maestro or custom profile takes them.
void test_maestro_packets_reach_a_maestro_bridge_untouched() {
  Rig r;
  Bridge maestro(73, kProfileMaestro, "body-maestro", 9600);
  Bridge custom(74, punder_can::serial::kProfileCustom, "custom", 9600);
  Bridge psi(72, kProfilePsiPro, "psi", 2400);
  Bridge hcr(75, CanBridges::kProfileHcr, "hcr", 9600);
  r.add(maestro);
  r.add(custom);
  r.add(psi);
  r.add(hcr);
  r.run(4000);
  const uint8_t move[] = {0xAA, 0x0C, 0x07, 0x00, 0x00, 0x00, 0xAA, 0x0C, 0x04, 0x00, 0x70, 0x2E};
  CanBridgeSender::Outcome o = r.sender->sendMaestro("Body-Maestro", 0, move, sizeof(move));
  TEST_ASSERT_EQUAL((int)Result::kQueued, (int)o.result);
  TEST_ASSERT_EQUAL(73, o.node);
  TEST_ASSERT_EQUAL((int)sizeof(move), o.written);
  TEST_ASSERT_EQUAL((int)Result::kQueued, (int)r.sender->sendMaestro("custom", 0, move, sizeof(move)).result);
  TEST_ASSERT_EQUAL((int)Result::kNotMaestro, (int)r.sender->sendMaestro("psi", 0, move, sizeof(move)).result);
  TEST_ASSERT_EQUAL((int)Result::kNotMaestro, (int)r.sender->sendMaestro("hcr", 0, move, sizeof(move)).result);
  TEST_ASSERT_EQUAL((int)Result::kBadText, (int)r.sender->sendMaestro("body-maestro", 0, move, 0).result);
  TEST_ASSERT_EQUAL((int)Result::kNotFound, (int)r.sender->sendMaestro("dome-maestro", 0, move, sizeof(move)).result);
  r.run(1000);
  TEST_ASSERT_EQUAL(sizeof(move), maestro.device.size());
  TEST_ASSERT_EQUAL_HEX8_ARRAY(move, (const uint8_t *)maestro.device.data(), sizeof(move));
  TEST_ASSERT_EQUAL(sizeof(move), custom.device.size());
  TEST_ASSERT_EQUAL_STRING("", psi.device.c_str());
  TEST_ASSERT_EQUAL_STRING("", hcr.device.c_str());
  TEST_ASSERT_FALSE(r.sender->used(72));  // refused before claiming

  // The e-stop stops Maestro moves too.
  r.sender->setEstop(true);
  TEST_ASSERT_EQUAL((int)Result::kEstop, (int)r.sender->sendMaestro("body-maestro", 0, move, sizeof(move)).result);
  r.sender->setEstop(false);
  TEST_ASSERT_EQUAL((int)Result::kQueued, (int)r.sender->sendMaestro("body-maestro", 0, move, sizeof(move)).result);
  TEST_ASSERT_TRUE(CanBridgeSender::takesMaestro(kProfileMaestro));
  TEST_ASSERT_TRUE(CanBridgeSender::takesMaestro(punder_can::serial::kProfileCustom));
  TEST_ASSERT_FALSE(CanBridgeSender::takesMaestro(punder_can::serial::kProfileAstroPixels));
}

void test_a_missing_or_shared_label_sends_nothing() {
  Rig r;
  Bridge a(72, kProfilePsiPro, "dome-psi", 2400);
  Bridge b(75, kProfilePsiPro, "DOME-PSI", 2400);
  r.add(a);
  r.add(b);
  r.run(4000);
  CanBridgeSender::Outcome o = r.sender->send("dome-psi", "x", BridgeEol::kCr);
  TEST_ASSERT_EQUAL((int)Result::kDuplicate, (int)o.result);
  TEST_ASSERT_EQUAL(72, o.node);
  o = r.sender->send("body-psi", "x", BridgeEol::kCr);
  TEST_ASSERT_EQUAL((int)Result::kNotFound, (int)o.result);
  TEST_ASSERT_EQUAL((int)Result::kBadText, (int)r.sender->send("dome-psi", "", BridgeEol::kCr).result);
  TEST_ASSERT_EQUAL((int)Result::kBadText, (int)r.sender->send("", "x", BridgeEol::kCr).result);
  TEST_ASSERT_EQUAL((int)Result::kBadText, (int)r.sender->send(nullptr, "x", BridgeEol::kCr).result);
  r.run(1000);
  TEST_ASSERT_EQUAL_STRING("", a.device.c_str());
  TEST_ASSERT_EQUAL_STRING("", b.device.c_str());
  TEST_ASSERT_EQUAL(0, a.port.host());  // never claimed
}

void test_the_estop_stops_everything_until_lifted() {
  Rig r;
  Bridge psi(72, kProfilePsiPro, "psi", 2400);
  r.add(psi);
  r.run(4000);
  // Queued but not yet sent when the e-stop comes: dropped.
  TEST_ASSERT_EQUAL((int)Result::kQueued, (int)r.sender->send("psi", "before", BridgeEol::kCr).result);
  r.sender->setEstop(true);
  TEST_ASSERT_EQUAL(0, r.sender->linkFor(72).queued());
  TEST_ASSERT_EQUAL((int)Result::kEstop, (int)r.sender->send("psi", "during", BridgeEol::kCr).result);
  r.run(2000);
  TEST_ASSERT_EQUAL_STRING("", psi.device.c_str());
  r.sender->setEstop(false);
  TEST_ASSERT_EQUAL((int)Result::kQueued, (int)r.sender->send("psi", "after", BridgeEol::kCr).result);
  r.run(1000);
  TEST_ASSERT_EQUAL_STRING("after\r", psi.device.c_str());
}

void test_a_restarted_bridge_is_claimed_again() {
  Rig r;
  Bridge psi(72, kProfilePsiPro, "psi", 2400);
  r.add(psi);
  r.run(4000);
  r.sender->send("psi", "one", BridgeEol::kCr);
  r.run(1000);
  psi.reboot(sNow);
  TEST_ASSERT_EQUAL(0, psi.port.host());  // its RAM, and the claim, are gone
  r.run(4000);
  TEST_ASSERT_EQUAL(10, psi.port.host());  // claimed again without a send
  r.sender->send("psi", "two", BridgeEol::kCr);
  r.run(1000);
  TEST_ASSERT_EQUAL_STRING("one\rtwo\r", psi.device.c_str());
}

void test_text_waits_while_the_buffer_is_full() {
  Rig r;
  Bridge psi(72, kProfilePsiPro, "psi", 2400);
  r.add(psi);
  r.run(4000);
  psi.bus.up = false;  // the bridge can't give credit: everything waits
  std::string chunk(70, 'x');
  int queued = 0;
  for (int i = 0; i < 10; i++)
    if (r.sender->send("psi", chunk.c_str(), BridgeEol::kCr).result == Result::kQueued) queued++;
  TEST_ASSERT_EQUAL(CanBridgeSender::kTxBytes / 71, queued);  // whole commands only
  TEST_ASSERT_EQUAL((int)Result::kFull, (int)r.sender->send("psi", chunk.c_str(), BridgeEol::kCr).result);
  TEST_ASSERT_EQUAL(queued * 71, r.sender->linkFor(72).queued());
}

void test_nothing_is_sent_while_amidala_is_off_the_bus() {
  Rig r;
  Bridge psi(72, kProfilePsiPro, "psi", 2400);
  r.add(psi);
  r.run(4000);
  r.amidala.stop();
  r.bridges.tick(sNow);
  TEST_ASSERT_EQUAL((int)Result::kOff, (int)r.sender->send("psi", "x", BridgeEol::kCr).result);
  CanBridgeSender unattached;
  TEST_ASSERT_EQUAL((int)Result::kOff, (int)unattached.send("psi", "x", BridgeEol::kCr).result);
}

// What's been sent each bridge, for the Network page: sends and bytes once
// queued, refusals once the label found the bridge, whether the port is held,
// and the "amidala" object in /api/network.
void test_stats_count_what_each_bridge_was_sent() {
  Rig r;
  Bridge psi(72, kProfilePsiPro, "psi", 2400);
  Bridge other(73, kProfilePsiPro, "other", 2400);
  r.add(psi);
  r.add(other);
  r.run(4000);
  TEST_ASSERT_FALSE(r.sender->claimed(72));
  TEST_ASSERT_EQUAL(0u, r.sender->stats(72).sent);
  r.sender->send("psi", "0T1", BridgeEol::kAuto);  // 4 bytes with the CR
  r.sender->send("PSI", "4T6", BridgeEol::kNone);  // 3
  const uint8_t move[] = {0xAA, 0x0C, 0x04, 0x00, 0x70, 0x2E};
  r.sender->sendMaestro("psi", 0, move, sizeof(move));  // refused: a PSI Pro
  r.sender->send("nobody", "x", BridgeEol::kCr);     // no bridge: counts against none
  r.run(1000);
  CanBridgeSender::Stats st = r.sender->stats(72);
  TEST_ASSERT_EQUAL(2u, st.sent);
  TEST_ASSERT_EQUAL(7u, st.bytes);
  TEST_ASSERT_EQUAL(1u, st.refused);
  TEST_ASSERT_TRUE(r.sender->claimed(72));
  TEST_ASSERT_EQUAL(0u, r.sender->stats(73).sent);
  TEST_ASSERT_FALSE(r.sender->claimed(73));
  TEST_ASSERT_EQUAL(0u, r.sender->stats(5).sent);  // not a bridge ID

  NetworkInfo info;
  info.enabled = true;
  info.bridges = &r.bridges;
  info.bridgeSender = r.sender;
  std::string j = buildNetworkJson(r.amidala, info).c_str();
  TEST_ASSERT_TRUE(j.find("\"label\":\"psi\"") != std::string::npos);
  TEST_ASSERT_TRUE(j.find("\"amidala\":{\"claimed\":true,\"sent\":2,\"bytes\":7,\"refused\":1,\"received\":0}") != std::string::npos);
  TEST_ASSERT_TRUE(j.find("\"amidala\":{\"claimed\":false,\"sent\":0,\"bytes\":0,\"refused\":0,\"received\":0}") != std::string::npos);
  // Without a sender, no "amidala" object.
  info.bridgeSender = nullptr;
  j = buildNetworkJson(r.amidala, info).c_str();
  TEST_ASSERT_TRUE(j.find("\"amidala\"") == std::string::npos);
}

// What the device behind a bridge sends back reaches the reply sink, tagged
// with the bridge, and counts in its stats; a bridge Amidala hasn't sent to
// (and so hasn't claimed) passes nothing on.
struct Replies {
  std::string bytes;
  std::vector<uint8_t> from;
};
static void collect(void *ctx, uint8_t bridge, const uint8_t *data, uint8_t len) {
  Replies &r = *static_cast<Replies *>(ctx);
  r.bytes.append((const char *)data, len);
  r.from.push_back(bridge);
}

void test_replies_from_a_claimed_bridge_reach_the_sink() {
  Rig r;
  Replies got;
  r.sender->setReplySink(collect, &got);
  Bridge hcr(74, CanBridges::kProfileHcr, "hcr", 9600);
  Bridge quiet(75, kProfilePsiPro, "psi", 2400);
  r.add(hcr);
  r.add(quiet);
  r.run(4000);
  TEST_ASSERT_EQUAL((int)Result::kQueued, (int)r.sender->send("hcr", "<QH>", BridgeEol::kAuto).result);
  r.run(1000);
  const uint8_t answer[] = {'H', 'C', 'R', '1', '\r'};
  hcr.port.onUartRx(answer, sizeof(answer), sNow);
  const uint8_t stray[] = {'x', '\r'};
  quiet.port.onUartRx(stray, sizeof(stray), sNow);  // never claimed
  r.run(1000);
  TEST_ASSERT_EQUAL_STRING("HCR1\r", got.bytes.c_str());
  TEST_ASSERT_TRUE(got.from.size() >= 1);
  for (uint8_t id : got.from) TEST_ASSERT_EQUAL(74, id);
  TEST_ASSERT_EQUAL_UINT32(5, r.sender->stats(74).received);
  TEST_ASSERT_EQUAL_UINT32(0, r.sender->stats(75).received);
}

// Vocalizer CAN (node 50) is driven like an HCR behind a bridge:
// hcrbridge=vocalizer sends to it, and its replies come back tagged 50.
void test_vocalizer_can_at_node_50_takes_text_and_replies() {
  Rig r;
  Replies got;
  r.sender->setReplySink(collect, &got);
  Bridge voc(punder_can::node_ids::kVocalizer, CanBridges::kProfileHcr, "vocalizer", 9600,
             CanBridges::kVocalizerName);
  Bridge psi(99, kProfilePsiPro, "psi", 2400);
  r.add(voc);
  r.add(psi);
  r.run(4000);
  CanBridgeSender::Outcome o = r.sender->send("vocalizer", "<SH1>", BridgeEol::kAuto);
  TEST_ASSERT_EQUAL((int)Result::kQueued, (int)o.result);
  TEST_ASSERT_EQUAL(50, o.node);
  TEST_ASSERT_EQUAL((int)Result::kQueued, (int)r.sender->send("psi", "0T1", BridgeEol::kAuto).result);
  r.run(1000);
  TEST_ASSERT_EQUAL_STRING("<SH1>", voc.device.c_str());  // auto: none for an HCR
  TEST_ASSERT_EQUAL_STRING("0T1\r", psi.device.c_str());
  TEST_ASSERT_EQUAL(10, voc.port.host());
  TEST_ASSERT_TRUE(r.sender->used(50));
  TEST_ASSERT_TRUE(r.sender->claimed(50));
  TEST_ASSERT_EQUAL_UINT32(1, r.sender->stats(50).sent);
  TEST_ASSERT_EQUAL_UINT32(1, r.sender->stats(99).sent);  // its own slot, not 50's
  const uint8_t answer[] = {'O', 'K', '\r'};
  voc.port.onUartRx(answer, sizeof(answer), sNow);
  r.run(1000);
  TEST_ASSERT_EQUAL_STRING("OK\r", got.bytes.c_str());
  for (uint8_t id : got.from) TEST_ASSERT_EQUAL(50, id);
  TEST_ASSERT_EQUAL_UINT32(3, r.sender->stats(50).received);
  // IDs Amidala doesn't track have no stats.
  TEST_ASSERT_FALSE(r.sender->used(51));
  TEST_ASSERT_EQUAL_UINT32(0, r.sender->stats(51).sent);
}

void test_maestro_packets_reach_a_maestrocan() {
  Rig r;
  Bridge m(104, kProfileMaestro, "maestro12-0001", 9600, "com.punderworks.maestrocan.mini12");
  r.add(m);
  r.run(4000);
  const uint8_t move[] = {0x84, 0x02, 0x70, 0x2E};
  CanBridgeSender::Outcome o = r.sender->sendMaestro("Maestro12-0001", 0, move, sizeof(move));
  TEST_ASSERT_EQUAL((int)Result::kQueued, (int)o.result);
  TEST_ASSERT_EQUAL(104, o.node);
  r.run(1000);
  TEST_ASSERT_EQUAL(sizeof(move), m.device.size());
  TEST_ASSERT_EQUAL_MEMORY(move, m.device.data(), sizeof(move));
}

// A MaestroCAN's ID can pass to another board. Moves still waiting for the
// first one must not reach the second.
void test_moves_waiting_for_one_maestrocan_never_reach_another_at_its_id() {
  Rig r;
  Bridge a(100, kProfileMaestro, "maestro24-AAAA", 9600, "com.punderworks.maestrocan.mini24");
  Bridge b(100, kProfileMaestro, "maestro24-BBBB", 9600, "com.punderworks.maestrocan.mini24");
  r.add(a);
  r.run(4000);
  const uint8_t first[] = {0x84, 0x01, 0x70, 0x2E};
  r.sender->sendMaestro("maestro24-AAAA", 0, first, sizeof(first));
  r.run(1000);
  TEST_ASSERT_EQUAL(sizeof(first), a.device.size());
  // A leaves the bus. Before Amidala notices, moves for it fill its buffer
  // on the board's side and wait in Amidala.
  a.node.stop();
  a.bus.up = false;
  r.boards.clear();
  const uint8_t late[] = {0x84, 0x05, 0x00, 0x20};
  for (int i = 0; i < 128; i++) r.sender->sendMaestro("maestro24-AAAA", 0, late, sizeof(late));
  TEST_ASSERT_TRUE(r.sender->linkFor(100).queued() > 0);
  r.run(4000);
  // B comes up at the same ID.
  r.add(b);
  r.run(6000);
  uint8_t id;
  TEST_ASSERT_EQUAL((int)CanBridges::Find::kFound, (int)r.bridges.find("maestro24-BBBB", &id));
  TEST_ASSERT_EQUAL(0, b.device.size());
  TEST_ASSERT_EQUAL(0, r.sender->linkFor(100).queued());
  // B's own moves go through.
  const uint8_t own[] = {0x84, 0x03, 0x10, 0x30};
  TEST_ASSERT_EQUAL((int)Result::kQueued, (int)r.sender->sendMaestro("maestro24-BBBB", 0, own, sizeof(own)).result);
  r.run(1000);
  TEST_ASSERT_EQUAL(sizeof(own), b.device.size());
  TEST_ASSERT_EQUAL_MEMORY(own, b.device.data(), sizeof(own));
}

// A MaestroCAN's name says how many channels its Maestro has; a
// DroidCANBridge can't tell, so any channel goes.
void test_a_channel_the_maestro_hasnt_got_is_refused() {
  Rig r;
  Bridge mini(104, kProfileMaestro, "mini", 9600, "com.punderworks.maestrocan.mini12");
  Bridge bridge(73, kProfileMaestro, "bridge", 9600);
  r.add(mini);
  r.add(bridge);
  r.run(4000);
  const uint8_t move[] = {0x84, 0x0C, 0x70, 0x2E};
  TEST_ASSERT_EQUAL((int)Result::kNoChannel, (int)r.sender->sendMaestro("mini", 12, move, sizeof(move)).result);
  TEST_ASSERT_EQUAL_UINT32(1, r.sender->stats(104).refused);
  r.run(1000);
  TEST_ASSERT_EQUAL(0, mini.device.size());
  TEST_ASSERT_EQUAL((int)Result::kQueued, (int)r.sender->sendMaestro("mini", 11, move, sizeof(move)).result);
  TEST_ASSERT_EQUAL((int)Result::kQueued, (int)r.sender->sendMaestro("bridge", 23, move, sizeof(move)).result);
}

void test_result_text() {
  TEST_ASSERT_EQUAL_STRING("sent", CanBridgeSender::resultText(Result::kQueued));
  TEST_ASSERT_EQUAL_STRING("not sent: the e-stop is on", CanBridgeSender::resultText(Result::kEstop));
  TEST_ASSERT_EQUAL_STRING("not sent: two bridges have that label", CanBridgeSender::resultText(Result::kDuplicate));
  TEST_ASSERT_EQUAL_STRING("not sent: no bridge on the bus has that label", CanBridgeSender::resultText(Result::kNotFound));
  TEST_ASSERT_EQUAL_STRING("not sent: CAN is off", CanBridgeSender::resultText(Result::kOff));
  TEST_ASSERT_EQUAL_STRING("not sent: nothing to send", CanBridgeSender::resultText(Result::kBadText));
  TEST_ASSERT_EQUAL_STRING("not sent: that bridge isn't set up for a Maestro", CanBridgeSender::resultText(Result::kNotMaestro));
  TEST_ASSERT_EQUAL_STRING("not sent: that Maestro doesn't have that channel", CanBridgeSender::resultText(Result::kNoChannel));
  TEST_ASSERT_EQUAL_STRING("not sent: the bridge is still busy with earlier text", CanBridgeSender::resultText(Result::kFull));
}

int main() {
  UNITY_BEGIN();
  RUN_TEST(test_text_reaches_the_device_behind_the_labelled_bridge);
  RUN_TEST(test_line_endings);
  RUN_TEST(test_maestro_packets_reach_a_maestro_bridge_untouched);
  RUN_TEST(test_a_missing_or_shared_label_sends_nothing);
  RUN_TEST(test_the_estop_stops_everything_until_lifted);
  RUN_TEST(test_a_restarted_bridge_is_claimed_again);
  RUN_TEST(test_text_waits_while_the_buffer_is_full);
  RUN_TEST(test_nothing_is_sent_while_amidala_is_off_the_bus);
  RUN_TEST(test_stats_count_what_each_bridge_was_sent);
  RUN_TEST(test_replies_from_a_claimed_bridge_reach_the_sink);
  RUN_TEST(test_vocalizer_can_at_node_50_takes_text_and_replies);
  RUN_TEST(test_maestro_packets_reach_a_maestrocan);
  RUN_TEST(test_moves_waiting_for_one_maestrocan_never_reach_another_at_its_id);
  RUN_TEST(test_a_channel_the_maestro_hasnt_got_is_refused);
  RUN_TEST(test_result_text);
  return UNITY_END();
}
