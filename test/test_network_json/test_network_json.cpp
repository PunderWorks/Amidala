// test_network_json.cpp
// The Network page's JSON (network_json.h): Amidala's CAN settings, its own
// node, the bus, and the node table, from a real PunderCAN node that hears a
// board over an in-memory bus.

#include <string>
#include <vector>
#include "arduino_mock.h"
#include <uavcan.protocol.GetNodeInfo.h>
#include <uavcan.protocol.NodeStatus.h>
#include "web/network_json.h"
#include "punder_can/static_node.h"
#include <unity.h>

void setUp(void) {}
void tearDown(void) {}

struct FakeBus : punder_can::CanBus {
  std::vector<CanardCANFrame> frames;
  bool send(const CanardCANFrame &f) override { frames.push_back(f); return true; }
};

// Another board: answers GetNodeInfo, sends NodeStatus.
struct Board {
  CanardInstance ins;
  alignas(8) uint8_t pool[2048];
  const char *name;
  bool answers = true;
  uint8_t health = 0, mode = 0, tid = 0;
  uint32_t uptime = 75;

  Board(uint8_t id, const char *n) : name(n) {
    canardInit(&ins, pool, sizeof(pool), onRx, accept, this);
    canardSetLocalNodeID(&ins, id);
  }
  static bool accept(const CanardInstance *, uint64_t *sig, uint16_t id, CanardTransferType type, uint8_t) {
    if (type != CanardTransferTypeRequest || id != UAVCAN_PROTOCOL_GETNODEINFO_ID) return false;
    *sig = UAVCAN_PROTOCOL_GETNODEINFO_SIGNATURE;
    return true;
  }
  static void onRx(CanardInstance *ins, CanardRxTransfer *t) {
    Board *b = static_cast<Board *>(canardGetUserReference(ins));
    if (!b->answers) return;
    uavcan_protocol_GetNodeInfoResponse r;
    memset(&r, 0, sizeof(r));
    r.status.uptime_sec = b->uptime;
    r.software_version.major = 1;
    r.software_version.minor = 2;
    r.software_version.optional_field_flags = 1;
    r.software_version.vcs_commit = 0x1a2b3c4d;
    r.hardware_version.major = 1;
    r.hardware_version.minor = 1;
    r.name.len = (uint8_t)strlen(b->name);
    memcpy(r.name.data, b->name, r.name.len);
    uint8_t buf[UAVCAN_PROTOCOL_GETNODEINFO_RESPONSE_MAX_SIZE];
    uint8_t id = t->transfer_id;
    canardRequestOrRespond(ins, t->source_node_id, UAVCAN_PROTOCOL_GETNODEINFO_SIGNATURE,
                           UAVCAN_PROTOCOL_GETNODEINFO_ID, &id, t->priority, CanardResponse, buf,
                           (uint16_t)uavcan_protocol_GetNodeInfoResponse_encode(&r, buf));
  }
  void status() {
    uavcan_protocol_NodeStatus m;
    memset(&m, 0, sizeof(m));
    m.uptime_sec = uptime;
    m.health = health;
    m.mode = mode;
    uint8_t buf[UAVCAN_PROTOCOL_NODESTATUS_MAX_SIZE];
    canardBroadcast(&ins, UAVCAN_PROTOCOL_NODESTATUS_SIGNATURE, UAVCAN_PROTOCOL_NODESTATUS_ID, &tid,
                    CANARD_TRANSFER_PRIORITY_LOW, buf, (uint16_t)uavcan_protocol_NodeStatus_encode(&m, buf));
  }
};

struct Rig {
  punder_can::AmidalaNode node;
  FakeBus bus;
  std::vector<Board *> boards;
  uint32_t now = 1000;

  Rig() {
    node.start(10, &bus, now);
    step(punder_can::Node::kListenMs + 10);
  }
  void pump() {
    for (int round = 0; round < 50; round++) {
      bool moved = false;
      std::vector<CanardCANFrame> out;
      out.swap(bus.frames);
      for (const CanardCANFrame &f : out) {
        for (Board *b : boards) canardHandleRxFrame(&b->ins, &f, (uint64_t)now * 1000);
        moved = true;
      }
      for (Board *b : boards) {
        for (const CanardCANFrame *f; (f = canardPeekTxQueue(&b->ins)) != nullptr;) {
          CanardCANFrame copy = *f;
          canardPopTxQueue(&b->ins);
          node.onFrame(copy, now);
          moved = true;
        }
      }
      if (!moved) return;
    }
  }
  void step(uint32_t ms) {
    now += ms;
    node.tick(now);
    pump();
  }
  void hear(Board &b) {
    boards.push_back(&b);
    b.status();
    pump();
    step(node.askDelayMs() + 1);  // the node waits before asking GetNodeInfo
    step(1);
  }
};

static bool has(const String &s, const char *part) { return strstr(s.c_str(), part) != nullptr; }

void test_unavailable_without_can() {
    TEST_ASSERT_EQUAL_STRING("{\"available\":false}", buildNetworkJsonUnavailable().c_str());
}

void test_off_node_and_no_bus_stats() {
    punder_can::AmidalaNode node;
    NetworkInfo info;
    info.nodeId = 10;
    String j = buildNetworkJson(node, info);
    TEST_ASSERT_EQUAL_STRING(
        "{\"available\":true,\"enabled\":false,\"node\":10,\"self\":{\"state\":\"off\",\"id\":0},"
        "\"bus\":{\"state\":\"off\"},\"nodes\":[],"
        "\"wireless\":{\"enabled\":false,\"mode\":\"gateway\",\"net\":\"\",\"key_set\":false,\"wcb\":false,\"wcb_running\":false}}",
        j.c_str());
}

// WirelessCAN's settings, and never its key: the JSON has no field for it.
void test_wireless_settings_without_the_key() {
    punder_can::AmidalaNode node;
    NetworkInfo info;
    info.wireless.enabled = true;
    info.wireless.mode = (uint8_t)wcan::Mode::kNode;
    info.wireless.net = 0xBEEF;
    info.wireless.keySet = true;
    info.wireless.wcb = false;
    info.wireless.wcbRunning = true;  // still joined until a restart
    String j = buildNetworkJson(node, info);
    TEST_ASSERT_TRUE(j.indexOf("\"wireless\":{\"enabled\":true,\"mode\":\"node\",\"net\":\"0x0000BEEF\","
                               "\"key_set\":true,\"wcb\":false,\"wcb_running\":true}") >= 0);
    TEST_ASSERT_TRUE(j.indexOf("\"key\"") < 0);
}

void test_settings_self_and_bus() {
    Rig rig;
    punder_can::BusStats stats;
    stats.txFrames = 12;
    stats.rxFrames = 34;
    stats.txFailed = 1;
    stats.busOff = 2;
    stats.tec = 5;
    stats.rec = 6;
    NetworkInfo info;
    info.enabled = true;
    info.nodeId = 10;
    info.busState = "running";
    info.bus = &stats;
    String j = buildNetworkJson(rig.node, info);
    TEST_ASSERT_TRUE(has(j, "\"enabled\":true,\"node\":10,\"self\":{\"state\":\"online\",\"id\":10}"));
    TEST_ASSERT_TRUE(has(j, "\"bus\":{\"state\":\"running\",\"tx\":12,\"rx\":34,\"tx_failed\":1,\"bus_off\":2,\"tec\":5,\"rec\":6}"));
}

void test_lists_an_identified_board() {
    Rig rig;
    Board b(61, "com.punderworks.droidpowersense");
    b.health = 1;
    rig.hear(b);
    NetworkInfo info;
    info.enabled = true;
    String j = buildNetworkJson(rig.node, info);
    TEST_ASSERT_TRUE(has(j,
        "\"nodes\":[{\"id\":61,\"online\":true,\"health\":\"warning\",\"mode\":\"operational\",\"uptime_s\":75,"
        "\"info\":\"known\",\"name\":\"com.punderworks.droidpowersense\",\"sw\":\"1.2\",\"vcs\":\"1a2b3c4d\",\"hw\":\"1.1\"}]"));
}

void test_a_board_that_wont_say_has_no_name() {
    Rig rig;
    Board b(40, "x");
    b.answers = false;
    rig.hear(b);
    for (int i = 0; i < 5; i++) {
        rig.step(punder_can::Node::kInfoTimeoutMs);
        b.status();
        rig.pump();
    }
    String j = buildNetworkJson(rig.node, NetworkInfo());
    TEST_ASSERT_TRUE(has(j, "{\"id\":40,\"online\":true,"));
    TEST_ASSERT_TRUE(has(j, "\"info\":\"none\"}"));
    TEST_ASSERT_FALSE(has(j, "\"name\""));
}

void test_nodes_are_in_id_order_and_go_offline() {
    Rig rig;
    Board b2(62, "b"), b1(30, "a");
    b2.mode = 3;   // updating
    rig.hear(b2);
    rig.hear(b1);
    String j = buildNetworkJson(rig.node, NetworkInfo());
    const char *p30 = strstr(j.c_str(), "\"id\":30");
    const char *p62 = strstr(j.c_str(), "\"id\":62");
    TEST_ASSERT_NOT_NULL(p30);
    TEST_ASSERT_NOT_NULL(p62);
    TEST_ASSERT_TRUE(p30 < p62);
    TEST_ASSERT_TRUE(has(j, "\"mode\":\"updating\""));
    rig.step(punder_can::Node::kOfflineMs + 1);
    j = buildNetworkJson(rig.node, NetworkInfo());
    TEST_ASSERT_TRUE(has(j, "{\"id\":30,\"online\":false,"));
}

void test_names_are_escaped() {
    Rig rig;
    Board b(50, "evil\"name\\");
    rig.hear(b);
    String j = buildNetworkJson(rig.node, NetworkInfo());
    TEST_ASSERT_TRUE(has(j, "\"name\":\"evil\\\"name\\\\\""));
}

void test_state_and_code_names() {
    using namespace network_json;
    TEST_ASSERT_EQUAL_STRING("critical", healthName(3));
    TEST_ASSERT_EQUAL_STRING("unknown", healthName(9));
    TEST_ASSERT_EQUAL_STRING("starting", modeName(1));
    TEST_ASSERT_EQUAL_STRING("maintenance", modeName(2));
    TEST_ASSERT_EQUAL_STRING("offline", modeName(7));
    TEST_ASSERT_EQUAL_STRING("unknown", modeName(5));
    TEST_ASSERT_EQUAL_STRING("listening", nodeStateName(punder_can::Node::State::kListening));
    TEST_ASSERT_EQUAL_STRING("ID conflict", nodeStateName(punder_can::Node::State::kIdConflict));
    TEST_ASSERT_EQUAL_STRING("asking", infoName(punder_can::NodeInfo::Info::kAsking));
    TEST_ASSERT_EQUAL_STRING("unknown", infoName(punder_can::NodeInfo::Info::kUnknown));
}

int main(int argc, char **argv) {
    (void)argc; (void)argv;
    UNITY_BEGIN();
    RUN_TEST(test_unavailable_without_can);
    RUN_TEST(test_off_node_and_no_bus_stats);
    RUN_TEST(test_settings_self_and_bus);
    RUN_TEST(test_lists_an_identified_board);
    RUN_TEST(test_a_board_that_wont_say_has_no_name);
    RUN_TEST(test_nodes_are_in_id_order_and_go_offline);
    RUN_TEST(test_names_are_escaped);
    RUN_TEST(test_state_and_code_names);
    RUN_TEST(test_wireless_settings_without_the_key);
    return UNITY_END();
}
