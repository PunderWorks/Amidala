// test_capi_commands.cpp
// Tests for CAPI CMD discovery, CMD,LIST? caching, optional duration/DESC
// pairing, truncation cap, reload on config_rev, clear on forget/timeout,
// coexistence with SERVO, and /api/capi/commands JSON (#368).

#include <memory>
#include <string>
#include <vector>

#include "arduino_mock.h"
#include "capi/capi_hub.h"
#include <unity.h>

void setUp(void) {}
void tearDown(void) {}

namespace cap = capabilities;

struct FakeTransport : capi_hub::Transport {
  bool main = true, mesh = true, can = false;
  std::vector<std::string> mainLines;
  std::vector<std::pair<uint8_t, std::string>> meshSends;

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
  void clear() {
    mainLines.clear();
    meshSends.clear();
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

static std::unique_ptr<capi_hub::Hub> makeHub(capi_hub::Transport &t, uint32_t seed = 1) {
  return std::unique_ptr<capi_hub::Hub>(new capi_hub::Hub(t, seed));
}

static void findRegisterAndCaps(capi_hub::Hub &hub, FakeTransport &t, const char *id,
                                bool hasCmdCap, bool hasServoCap, uint32_t &now) {
  hub.startRollCall(now);
  feedMainLine(hub, here(id, nonceOf(t.mainLines.back())), now + 50);
  for (uint32_t end = now + 2000; now <= end; now += 50) hub.tick(now);
  TEST_ASSERT_TRUE(hub.registerBoard(id, now));
  t.clear();
  hub.tick(now);
  TEST_ASSERT_EQUAL_STRING((std::string("CAPI,") + id + ",CAPS?").c_str(), t.mainLines.back().c_str());
  feedMainLine(hub, signed_(std::string("CAPI,") + id + ",CAPS,HDR,1,ESP32,1.0+gabc,2026-12-16,7,0," + id), now + 10);
  if (hasServoCap) {
    feedMainLine(hub, signed_(std::string("CAPI,") + id + ",CAPS,CAP,SERVO,1,1"), now + 15);
  }
  if (hasCmdCap) {
    feedMainLine(hub, signed_(std::string("CAPI,") + id + ",CAPS,CAP,CMD,1,3"), now + 20);
  }
  feedMainLine(hub, signed_(std::string("CAPI,") + id + ",CAPS,END"), now + 30);
  now += 40;
}

static bool contains(const std::string &hay, const char *needle) {
  return hay.find(needle) != std::string::npos;
}

// ---- Discovery, caching, descriptions & durations ----

void test_caps_with_cmd_capability_fetches_cmd_list_automatically() {
  FakeTransport t;
  auto hub = makeHub(t);
  uint32_t now = 0;
  findRegisterAndCaps(*hub, t, "BODY", true, false, now);
  t.clear();

  hub->tick(now);
  TEST_ASSERT_TRUE(t.mainLines.size() >= 1);
  TEST_ASSERT_EQUAL_STRING("CAPI,BODY,CMD,LIST?", t.mainLines.back().c_str());
  TEST_ASSERT_TRUE(hub->commands(0).loading());

  feedMainLine(*hub, signed_("CAPI,BODY,CMD,REC,0,,BD:STOP"), now + 10);
  feedMainLine(*hub, signed_("CAPI,BODY,CMD,DESC,0,Stop all body motion"), now + 15);
  feedMainLine(*hub, signed_("CAPI,BODY,CMD,REC,1,3200,BD:WAVE"), now + 20);
  // Command 1 has no DESC line; command 2 has both duration and DESC.
  feedMainLine(*hub, signed_("CAPI,BODY,CMD,REC,2,34000,BD:LEIAFULL"), now + 25);
  feedMainLine(*hub, signed_("CAPI,BODY,CMD,DESC,2,Play full \"Leia\" clip"), now + 30);
  feedMainLine(*hub, signed_("CAPI,BODY,CMD,END"), now + 35);

  const capi_commands::BoardCommands &bc = hub->commands(0);
  TEST_ASSERT_TRUE(bc.loaded());
  TEST_ASSERT_FALSE(bc.loading());
  TEST_ASSERT_FALSE(bc.truncated());
  TEST_ASSERT_EQUAL(3, bc.count());

  TEST_ASSERT_EQUAL_STRING("BD:STOP", bc.item(0).command);
  TEST_ASSERT_FALSE(bc.item(0).hasDuration);
  TEST_ASSERT_EQUAL_STRING("Stop all body motion", bc.item(0).description);

  TEST_ASSERT_EQUAL_STRING("BD:WAVE", bc.item(1).command);
  TEST_ASSERT_TRUE(bc.item(1).hasDuration);
  TEST_ASSERT_EQUAL_UINT16(3200, bc.item(1).durationMs);
  TEST_ASSERT_EQUAL_STRING("", bc.item(1).description);

  const capi_commands::CommandItem *c2 = bc.findByIndex(2);
  TEST_ASSERT_NOT_NULL(c2);
  TEST_ASSERT_EQUAL_STRING("BD:LEIAFULL", c2->command);
  TEST_ASSERT_EQUAL_UINT16(34000, c2->durationMs);
  TEST_ASSERT_EQUAL_STRING("Play full \"Leia\" clip", c2->description);
  TEST_ASSERT_NULL(bc.findByIndex(99));

  String json;
  hub->appendCommandsBoardsJson(json);
  std::string j(json.c_str());
  TEST_ASSERT_TRUE(contains(j, "\"id\":\"BODY\""));
  TEST_ASSERT_TRUE(contains(j, "\"loaded\":true,\"loading\":false,\"truncated\":false"));
  TEST_ASSERT_TRUE(contains(j, "\"cmd\":\"BD:STOP\",\"desc\":\"Stop all body motion\",\"duration_ms\":null"));
  TEST_ASSERT_TRUE(contains(j, "\"cmd\":\"BD:WAVE\",\"desc\":\"\",\"duration_ms\":3200"));
  TEST_ASSERT_TRUE(contains(j, "\\\"Leia\\\""));
}

void test_board_without_cmd_capability_does_not_fetch_and_omitted_from_json() {
  FakeTransport t;
  auto hub = makeHub(t);
  uint32_t now = 0;
  findRegisterAndCaps(*hub, t, "SERVOB", false, true, now);
  t.clear();
  hub->tick(now);
  TEST_ASSERT_EQUAL(1, (int)t.mainLines.size());
  TEST_ASSERT_EQUAL_STRING("CAPI,SERVOB,SERVO,LIST?", t.mainLines[0].c_str());
  feedMainLine(*hub, signed_("CAPI,SERVOB,SERVO,END"), now + 10);
  now += 20;
  t.clear();
  hub->tick(now);
  TEST_ASSERT_EQUAL(0, (int)t.mainLines.size());

  String json;
  hub->appendCommandsBoardsJson(json);
  TEST_ASSERT_EQUAL_STRING("[]", json.c_str());
}

void test_both_servo_and_cmd_capabilities_load_in_turn() {
  FakeTransport t;
  auto hub = makeHub(t);
  uint32_t now = 0;
  findRegisterAndCaps(*hub, t, "ASTRO", true, true, now);
  t.clear();

  // SERVO,LIST? goes out first.
  hub->tick(now);
  TEST_ASSERT_EQUAL(1, (int)t.mainLines.size());
  TEST_ASSERT_EQUAL_STRING("CAPI,ASTRO,SERVO,LIST?", t.mainLines[0].c_str());
  feedMainLine(*hub, signed_("CAPI,ASTRO,SERVO,REC,0,P1,Dome/Panels,0,P,1100,1900,150,,idle,Door 1"), now + 10);
  feedMainLine(*hub, signed_("CAPI,ASTRO,SERVO,END"), now + 20);
  now += 30;
  t.clear();

  // Next tick fetches CMD,LIST?.
  hub->tick(now);
  TEST_ASSERT_EQUAL(1, (int)t.mainLines.size());
  TEST_ASSERT_EQUAL_STRING("CAPI,ASTRO,CMD,LIST?", t.mainLines[0].c_str());
  feedMainLine(*hub, signed_("CAPI,ASTRO,CMD,REC,0,5000,DM:ALARM"), now + 10);
  feedMainLine(*hub, signed_("CAPI,ASTRO,CMD,DESC,0,Alarm flash"), now + 15);
  feedMainLine(*hub, signed_("CAPI,ASTRO,CMD,END"), now + 20);

  TEST_ASSERT_TRUE(hub->servos(0).loaded());
  TEST_ASSERT_EQUAL(1, hub->servos(0).count());
  TEST_ASSERT_TRUE(hub->commands(0).loaded());
  TEST_ASSERT_EQUAL(1, hub->commands(0).count());
  TEST_ASSERT_EQUAL_STRING("DM:ALARM", hub->commands(0).item(0).command);
}

// ---- Reload, forget, timeout & truncation ----

void test_config_rev_change_and_request_cmd_list_reload() {
  FakeTransport t;
  auto hub = makeHub(t);
  uint32_t now = 0;
  findRegisterAndCaps(*hub, t, "BODY", true, false, now);
  hub->tick(now);
  feedMainLine(*hub, signed_("CAPI,BODY,CMD,REC,0,,BD:OLD"), now + 10);
  feedMainLine(*hub, signed_("CAPI,BODY,CMD,END"), now + 20);
  now += 30;
  TEST_ASSERT_EQUAL_STRING("BD:OLD", hub->commands(0).item(0).command);

  // Explicit requestCmdList() fails on unknown / missing-cap board, works on BODY.
  TEST_ASSERT_FALSE(hub->requestCmdList(nullptr, now));
  TEST_ASSERT_FALSE(hub->requestCmdList("NOPE", now));
  t.clear();
  TEST_ASSERT_TRUE(hub->requestCmdList("BODY", now));
  TEST_ASSERT_EQUAL_STRING("CAPI,BODY,CMD,LIST?", t.mainLines.back().c_str());
  feedMainLine(*hub, signed_("CAPI,BODY,CMD,REC,0,,BD:MID"), now + 10);
  feedMainLine(*hub, signed_("CAPI,BODY,CMD,END"), now + 20);
  now += 30;
  TEST_ASSERT_EQUAL(1, hub->commands(0).count());
  TEST_ASSERT_EQUAL_STRING("BD:MID", hub->commands(0).item(0).command);

  // Explicit roll call reporting a new config_rev (8 vs 7) triggers another CMD,LIST?.
  t.clear();
  TEST_ASSERT_TRUE(hub->startRollCall(now));
  std::string rcWho = t.mainLines.back();
  t.clear();
  feedMainLine(*hub, here("BODY", nonceOf(rcWho), "1.0+gabc", "8"), now + 10);
  while (hub->rollCallRunning()) {
    now += 50;
    hub->tick(now);
  }
  TEST_ASSERT_TRUE(t.mainLines.size() >= 1);
  TEST_ASSERT_EQUAL_STRING("CAPI,BODY,CMD,LIST?", t.mainLines.back().c_str());
  feedMainLine(*hub, signed_("CAPI,BODY,CMD,REC,0,1500,BD:NEW"), now + 10);
  feedMainLine(*hub, signed_("CAPI,BODY,CMD,END"), now + 20);
  TEST_ASSERT_EQUAL(1, hub->commands(0).count());
  TEST_ASSERT_EQUAL_STRING("BD:NEW", hub->commands(0).item(0).command);
}

void test_forget_and_not_reporting_during_cmd_list() {
  FakeTransport t;
  auto hub = makeHub(t);
  uint32_t now = 0;
  findRegisterAndCaps(*hub, t, "BODY", true, false, now);
  hub->tick(now);
  feedMainLine(*hub, signed_("CAPI,BODY,CMD,REC,0,,BD:STOP"), now + 10);
  feedMainLine(*hub, signed_("CAPI,BODY,CMD,END"), now + 20);
  now += 30;
  TEST_ASSERT_EQUAL(1, hub->commands(0).count());

  // Forget clears the command cache and omits from JSON.
  TEST_ASSERT_TRUE(hub->forgetBoard("BODY"));
  TEST_ASSERT_EQUAL(0, hub->commands(0).count());
  TEST_ASSERT_FALSE(hub->commands(0).loaded());
  TEST_ASSERT_FALSE(hub->requestCmdList("BODY", now));

  // Re-register, start CMD,LIST?, and time out -> finishes incomplete.
  TEST_ASSERT_TRUE(hub->registerBoard("BODY", now));
  hub->tick(now);
  feedMainLine(*hub, signed_("CAPI,BODY,CAPS,HDR,1,ESP32,1.0+gabc,2026-12-16,7,0,BODY"), now + 10);
  feedMainLine(*hub, signed_("CAPI,BODY,CAPS,CAP,CMD,1,1"), now + 20);
  feedMainLine(*hub, signed_("CAPI,BODY,CAPS,END"), now + 30);
  now += 40;
  hub->tick(now);  // sends CMD,LIST?
  TEST_ASSERT_TRUE(hub->commands(0).loading());
  for (uint32_t end = now + 2000; now < end; now += 50) hub->tick(now);
  TEST_ASSERT_FALSE(hub->commands(0).loading());
  TEST_ASSERT_FALSE(hub->commands(0).loaded());
}

void test_board_commands_cap_truncation_and_empty_record_guard() {
  capi_commands::BoardCommands bc;
  bc.beginList();

  cap::CommandRecord emptyRec = {};
  bc.addRecord(emptyRec);
  TEST_ASSERT_EQUAL(0, bc.count());

  char cmdBuf[16];
  for (uint8_t i = 0; i < capi_commands::kMaxCommandsPerBoard + 3; i++) {
    snprintf(cmdBuf, sizeof(cmdBuf), "C:%02u", (unsigned)i);
    cap::CommandRecord rec = {};
    rec.index = i;
    rec.command = cap::Span::of(cmdBuf);
    bc.addRecord(rec);
  }
  bc.finishList(true);
  TEST_ASSERT_TRUE(bc.loaded());
  TEST_ASSERT_TRUE(bc.truncated());
  TEST_ASSERT_EQUAL(capi_commands::kMaxCommandsPerBoard, bc.count());
}

// ---- End-to-end against capabilities::Board ----

class FakeBoardCommandHandler : public cap::CommandHandler {
public:
  uint8_t commandCount() override { return 3; }
  void commandRecord(uint8_t index, cap::CommandRecord &rec, cap::Span &desc) override {
    static const char *const kCmds[] = {"DM:STOP", "DM:ALARM", "DM:LEIA"};
    static const char *const kDescs[] = {"Stop panels", "", "Leia message"};
    static const bool kHasDur[] = {false, true, true};
    static const uint16_t kDur[] = {0, 5000, 12000};
    rec.command = cap::Span::of(kCmds[index]);
    rec.hasDuration = kHasDur[index];
    rec.durationMs = kDur[index];
    desc = cap::Span::of(kDescs[index]);
  }
};

struct WireTransport : capi_hub::Transport {
  cap::Board &board;
  capi_hub::Hub *hub = nullptr;
  uint32_t now = 0;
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

void test_end_to_end_with_capi_board_command_handler() {
  static const cap::BoardDescription kDesc = {
      "ASTRO", "AstroPixels Plus", "ESP32", "1.4+g1", "2026-12-16", "", 0, "DM:"};
  FakeBoardCommandHandler handler;
  cap::Board board(kDesc, nullptr, &handler, 7);
  WireTransport t(board);
  auto hub = makeHub(t, 5);
  t.hub = hub.get();

  t.now = 100;
  hub->startRollCall(t.now);
  for (int k = 0; k < 45; k++) {
    t.now += 50;
    hub->tick(t.now);
  }
  TEST_ASSERT_TRUE(hub->registerBoard("ASTRO", t.now));
  hub->tick(t.now);  // CAPS?
  hub->tick(t.now);  // CMD,LIST?

  TEST_ASSERT_TRUE(hub->commands(0).loaded());
  TEST_ASSERT_EQUAL(3, hub->commands(0).count());
  TEST_ASSERT_EQUAL_STRING("DM:STOP", hub->commands(0).item(0).command);
  TEST_ASSERT_EQUAL_STRING("Stop panels", hub->commands(0).item(0).description);
  TEST_ASSERT_EQUAL_STRING("DM:ALARM", hub->commands(0).item(1).command);
  TEST_ASSERT_EQUAL_UINT16(5000, hub->commands(0).item(1).durationMs);
  TEST_ASSERT_EQUAL_STRING("", hub->commands(0).item(1).description);
  TEST_ASSERT_EQUAL_STRING("DM:LEIA", hub->commands(0).item(2).command);
  TEST_ASSERT_EQUAL_UINT16(12000, hub->commands(0).item(2).durationMs);
  TEST_ASSERT_EQUAL_STRING("Leia message", hub->commands(0).item(2).description);
}

void test_cmd_v1_groups_flags_and_arg_descriptors() {
  FakeTransport t;
  auto hub = makeHub(t);
  uint32_t now = 0;
  findRegisterAndCaps(*hub, t, "PERI", true, false, now);
  t.clear();

  hub->tick(now);
  TEST_ASSERT_EQUAL_STRING("CAPI,PERI,CMD,LIST?", t.mainLines[0].c_str());

  feedMainLine(*hub, signed_("CAPI,PERI,CMD,REC,0,,PS:RESET,Safety,AD"), now + 10);
  feedMainLine(*hub, signed_("CAPI,PERI,CMD,DESC,0,Factory reset"), now + 12);
  feedMainLine(*hub, signed_("CAPI,PERI,CMD,REC,1,1500,PS:SET:{deg}:{col}:{mode}:{en},Motion,T"), now + 15);
  feedMainLine(*hub, signed_("CAPI,PERI,CMD,ARG,1,0,deg,int,,-180,180,45,deg"), now + 18);
  feedMainLine(*hub, signed_("CAPI,PERI,CMD,ARG,1,1,col,rgb,,,,0A84FF,"), now + 20);
  feedMainLine(*hub, signed_("CAPI,PERI,CMD,ARG,1,2,mode,enum,,,,pulse,solid|pulse|scan"), now + 22);
  feedMainLine(*hub, signed_("CAPI,PERI,CMD,ARG,1,3,en,bool,O,,,1,"), now + 24);
  feedMainLine(*hub, signed_("CAPI,PERI,CMD,END"), now + 30);

  const capi_commands::BoardCommands &bc = hub->commands(0);
  TEST_ASSERT_TRUE(bc.loaded());
  TEST_ASSERT_EQUAL_UINT8(2, bc.count());
  TEST_ASSERT_EQUAL_UINT8(4, bc.argCount());
  TEST_ASSERT_EQUAL_STRING("Safety", bc.item(0).group);
  TEST_ASSERT_TRUE(bc.item(0).isAdmin);
  TEST_ASSERT_TRUE(bc.item(0).isDestructive);
  TEST_ASSERT_FALSE(bc.item(0).isTemplate);
  TEST_ASSERT_EQUAL_STRING("Motion", bc.item(1).group);
  TEST_ASSERT_TRUE(bc.item(1).isTemplate);

  String json;
  bc.appendJsonFields(json);
  std::string js(json.c_str());
  TEST_ASSERT_TRUE(contains(js, "\"group\":\"Safety\""));
  TEST_ASSERT_TRUE(contains(js, "\"admin\":true"));
  TEST_ASSERT_TRUE(contains(js, "\"destructive\":true"));
  TEST_ASSERT_TRUE(contains(js, "\"template\":true"));
  TEST_ASSERT_TRUE(contains(js, "\"name\":\"deg\",\"type\":\"int\",\"optional\":false,\"min\":-180,\"max\":180,\"default\":\"45\",\"detail\":\"deg\""));
  TEST_ASSERT_TRUE(contains(js, "\"name\":\"col\",\"type\":\"rgb\""));
  TEST_ASSERT_TRUE(contains(js, "\"name\":\"mode\",\"type\":\"enum\""));
  TEST_ASSERT_TRUE(contains(js, "\"name\":\"en\",\"type\":\"bool\",\"optional\":true"));
}

int main(int, char **) {
  UNITY_BEGIN();
  RUN_TEST(test_caps_with_cmd_capability_fetches_cmd_list_automatically);
  RUN_TEST(test_board_without_cmd_capability_does_not_fetch_and_omitted_from_json);
  RUN_TEST(test_both_servo_and_cmd_capabilities_load_in_turn);
  RUN_TEST(test_config_rev_change_and_request_cmd_list_reload);
  RUN_TEST(test_forget_and_not_reporting_during_cmd_list);
  RUN_TEST(test_board_commands_cap_truncation_and_empty_record_guard);
  RUN_TEST(test_end_to_end_with_capi_board_command_handler);
  RUN_TEST(test_cmd_v1_groups_flags_and_arg_descriptors);
  return UNITY_END();
}
