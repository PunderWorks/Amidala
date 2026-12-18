// Tests for Amidala's commands over CAN: the routes (can_routes.h) and
// sending through PunderCAN's TextCommandSender (can_commands.h) to a board
// running a TextCommandServer, on a real node pair over an in-memory bus.
// The Text service's own encoding and slots are PunderCAN's and tested
// there.
#include <unity.h>
#include <string.h>
#include <string>
#include <vector>

#include "arduino_mock.h"
#include "can/can_commands.h"
#include "can/can_routes.h"
#include "web/network_json.h"
#include "punder_can/static_node.h"

using can_routes::Route;

void setUp() {}
void tearDown() {}

// ---- parseRoute / formatRoute -------------------------------------------------

static void test_a_route_parses_node_and_prefix() {
  Route r;
  TEST_ASSERT_TRUE(can_routes::parseRoute("30,BD:", r));
  TEST_ASSERT_EQUAL_UINT8(30, r.node);
  TEST_ASSERT_EQUAL_STRING("BD:", r.prefix);
  char buf[24];
  can_routes::formatRoute(r, buf, sizeof(buf));
  TEST_ASSERT_EQUAL_STRING("30,BD:", buf);
}

static void test_an_empty_value_clears_the_route() {
  Route r;
  TEST_ASSERT_TRUE(can_routes::parseRoute("30,BD:", r));
  TEST_ASSERT_TRUE(can_routes::parseRoute("", r));
  TEST_ASSERT_EQUAL_UINT8(0, r.node);
  char buf[24];
  can_routes::formatRoute(r, buf, sizeof(buf));
  TEST_ASSERT_EQUAL_STRING("", buf);
}

static void test_malformed_routes_are_rejected_and_leave_the_old_one() {
  Route r;
  TEST_ASSERT_TRUE(can_routes::parseRoute("30,BD:", r));
  const char *bad[] = {"BD:",          "30",       "30,",       "0,BD:",  "128,BD:", "x,BD:", "30;BD:",
                       "30,B D:",      "30,BD\"",  "30,BD\\",   "30,ABCDEFGHIJKLMNOP"};
  for (const char *b : bad) TEST_ASSERT_FALSE_MESSAGE(can_routes::parseRoute(b, r), b);
  TEST_ASSERT_FALSE(can_routes::parseRoute(nullptr, r));
  TEST_ASSERT_EQUAL_UINT8(30, r.node);
  TEST_ASSERT_EQUAL_STRING("BD:", r.prefix);
}

static void test_the_longest_matching_prefix_wins() {
  Route routes[can_routes::kMaxRoutes];
  can_routes::parseRoute("30,BD:", routes[0]);
  can_routes::parseRoute("31,BD:TOP", routes[3]);
  TEST_ASSERT_EQUAL_UINT8(30, can_routes::match(routes, can_routes::kMaxRoutes, "BD:STOP")->node);
  TEST_ASSERT_EQUAL_UINT8(31, can_routes::match(routes, can_routes::kMaxRoutes, "BD:TOPARMPCT50")->node);
  TEST_ASSERT_NULL(can_routes::match(routes, can_routes::kMaxRoutes, ":OP01"));
  TEST_ASSERT_TRUE(can_routes::anyRoute(routes, can_routes::kMaxRoutes));
  Route none[can_routes::kMaxRoutes];
  TEST_ASSERT_FALSE(can_routes::anyRoute(none, can_routes::kMaxRoutes));
}

static void test_canroute_settings_set_their_slot() {
  Route routes[can_routes::kMaxRoutes];
  TEST_ASSERT_EQUAL(can_routes::Setting::kOk, can_routes::applySetting("canroute1=30,BD:", routes));
  TEST_ASSERT_EQUAL(can_routes::Setting::kOk, can_routes::applySetting("canroute8=41,PS:", routes));
  TEST_ASSERT_EQUAL_UINT8(30, routes[0].node);
  TEST_ASSERT_EQUAL_UINT8(41, routes[7].node);
  TEST_ASSERT_EQUAL(can_routes::Setting::kOk, can_routes::applySetting("canroute1=", routes));
  TEST_ASSERT_EQUAL_UINT8(0, routes[0].node);
  TEST_ASSERT_EQUAL(can_routes::Setting::kBad, can_routes::applySetting("canroute9=30,BD:", routes));
  TEST_ASSERT_EQUAL(can_routes::Setting::kBad, can_routes::applySetting("canroute0=30,BD:", routes));
  TEST_ASSERT_EQUAL(can_routes::Setting::kBad, can_routes::applySetting("canroute2=BD:", routes));
  TEST_ASSERT_EQUAL(can_routes::Setting::kNotMine, can_routes::applySetting("can=y", routes));
  TEST_ASSERT_EQUAL(can_routes::Setting::kNotMine, can_routes::applySetting("canroutes=1", routes));
  TEST_ASSERT_EQUAL(can_routes::Setting::kNotMine, can_routes::applySetting("cannode=10", routes));
}

// ---- routeCommand -------------------------------------------------------------

struct Sends {
  std::vector<std::pair<uint8_t, std::string>> sent;
  bool accept = true;
  uint8_t offline = 0;  // a node that isn't on the bus
};

static bool fakeSend(void *ctx, uint8_t node, const char *text) {
  Sends *s = static_cast<Sends *>(ctx);
  if (!s->accept || node == s->offline) return false;
  s->sent.push_back({node, text});
  return true;
}

static void test_a_compound_command_splits_between_can_and_serial() {
  Route routes[can_routes::kMaxRoutes];
  can_routes::parseRoute("30,BD:", routes[0]);
  Sends s;
  char rest[64];
  uint8_t n = can_routes::routeCommand("BD:STOP|:OP01|BD:DOOR1|:SE00", '|', routes, can_routes::kMaxRoutes, fakeSend,
                                       &s, rest, sizeof(rest));
  TEST_ASSERT_EQUAL_UINT8(2, n);
  TEST_ASSERT_EQUAL(2, (int)s.sent.size());
  TEST_ASSERT_EQUAL_UINT8(30, s.sent[0].first);
  TEST_ASSERT_EQUAL_STRING("BD:STOP", s.sent[0].second.c_str());
  TEST_ASSERT_EQUAL_STRING("BD:DOOR1", s.sent[1].second.c_str());
  TEST_ASSERT_EQUAL_STRING(":OP01|:SE00", rest);
}

static void test_everything_routed_leaves_nothing_for_serial() {
  Route routes[can_routes::kMaxRoutes];
  can_routes::parseRoute("30,BD:", routes[0]);
  Sends s;
  char rest[64];
  TEST_ASSERT_EQUAL_UINT8(1, can_routes::routeCommand("BD:STOP", '|', routes, can_routes::kMaxRoutes, fakeSend, &s,
                                                      rest, sizeof(rest)));
  TEST_ASSERT_EQUAL_STRING("", rest);
}

static void test_a_board_off_the_bus_gets_its_commands_over_serial() {
  Route routes[can_routes::kMaxRoutes];
  can_routes::parseRoute("30,BD:", routes[0]);
  Sends s;
  s.offline = 30;
  char rest[64];
  TEST_ASSERT_EQUAL_UINT8(0, can_routes::routeCommand("BD:STOP|BD:DOOR1", '|', routes, can_routes::kMaxRoutes,
                                                      fakeSend, &s, rest, sizeof(rest)));
  TEST_ASSERT_EQUAL_STRING("BD:STOP|BD:DOOR1", rest);
}

static void test_a_piece_too_long_for_can_goes_over_serial() {
  Route routes[can_routes::kMaxRoutes];
  can_routes::parseRoute("30,BD:", routes[0]);
  std::string longCmd = "BD:" + std::string(130, 'X');
  Sends s;
  char rest[256];
  TEST_ASSERT_EQUAL_UINT8(0, can_routes::routeCommand(longCmd.c_str(), '|', routes, can_routes::kMaxRoutes, fakeSend,
                                                      &s, rest, sizeof(rest)));
  TEST_ASSERT_EQUAL_STRING(longCmd.c_str(), rest);
}

static void test_empty_pieces_are_dropped() {
  Route routes[can_routes::kMaxRoutes];
  can_routes::parseRoute("30,BD:", routes[0]);
  Sends s;
  char rest[64];
  can_routes::routeCommand("|BD:STOP||:OP01|", '|', routes, can_routes::kMaxRoutes, fakeSend, &s, rest, sizeof(rest));
  TEST_ASSERT_EQUAL(1, (int)s.sent.size());
  TEST_ASSERT_EQUAL_STRING(":OP01", rest);
}

// ---- CanCommands on a bus -----------------------------------------------------

struct Port : punder_can::CanBus {
  std::vector<CanardCANFrame> out;
  bool send(const CanardCANFrame &f) override {
    out.push_back(f);
    return true;
  }
};

struct LogLine {
  uint8_t node;
  std::string text;
  std::string outcome;  // "" when sent
};

// Amidala, and a body board (node 30) that runs commands the way its serial
// dispatcher would.
struct Rig {
  punder_can::AmidalaNode amidala;
  punder_can::SmallNode board;
  punder_can::TextCommandServer server;
  CanCommands commands;
  Port pa, pb;
  std::vector<std::string> received;
  std::vector<LogLine> log;
  bool answer = true;
  uint32_t now = 1000;

  static uint8_t handle(void *ctx, uint8_t, const char *text, char *reply, uint8_t cap, uint8_t *replyLen) {
    Rig *r = static_cast<Rig *>(ctx);
    r->received.push_back(text);
    if (strcmp(text, "BD:VER") == 0) {
      const char *v = "body 2.1";
      *replyLen = (uint8_t)strlen(v);
      memcpy(reply, v, *replyLen < cap ? *replyLen : cap);
      return punder_can::text::kOk;
    }
    if (strncmp(text, "BD:", 3) != 0) return punder_can::text::kUnknown;
    if (strcmp(text, "BD:DOOR1") == 0) return punder_can::text::kRefused;
    return punder_can::text::kOk;
  }

  static void onLog(void *ctx, uint8_t node, const char *text, const char *outcome) {
    static_cast<Rig *>(ctx)->log.push_back({node, text, outcome ? outcome : ""});
  }

  Rig() {
    TEST_ASSERT_TRUE(server.attach(board, handle, this));
    commands.setLog(onLog, this);
    amidala.start(10, &pa, now);
    board.start(30, &pb, now);
    run(now + 3000);
  }

  void deliver(uint32_t t) {
    for (int guard = 0; guard < 100 && (!pa.out.empty() || !pb.out.empty()); guard++) {
      std::vector<CanardCANFrame> a, b;
      a.swap(pa.out);
      b.swap(pb.out);
      if (answer)
        for (const CanardCANFrame &f : b) amidala.onFrame(f, t);
      for (const CanardCANFrame &f : a) board.onFrame(f, t);
    }
  }

  void run(uint32_t to) {
    for (uint32_t t = now + 10; t <= to; t += 10) {
      amidala.tick(t);
      board.tick(t);
      deliver(t);
    }
    now = to;
  }
};

static void test_a_command_reaches_the_board_and_an_ok_isnt_logged_twice() {
  Rig r;
  TEST_ASSERT_TRUE(r.commands.send(r.amidala, 30, "BD:STOP"));
  r.run(r.now + 50);
  TEST_ASSERT_EQUAL(1, (int)r.received.size());
  TEST_ASSERT_EQUAL_STRING("BD:STOP", r.received[0].c_str());
  TEST_ASSERT_EQUAL(1, (int)r.log.size());  // "sent" only
  TEST_ASSERT_EQUAL_UINT8(30, r.log[0].node);
  TEST_ASSERT_EQUAL_STRING("", r.log[0].outcome.c_str());
}

static void test_a_refusal_and_a_reply_are_logged() {
  Rig r;
  r.commands.send(r.amidala, 30, "BD:DOOR1");
  r.commands.send(r.amidala, 30, "BD:VER");
  r.commands.send(r.amidala, 30, ":OP01");
  r.run(r.now + 50);
  std::vector<std::string> outcomes;
  for (const LogLine &l : r.log)
    if (!l.outcome.empty()) outcomes.push_back(l.text + " -> " + l.outcome);
  TEST_ASSERT_EQUAL(3, (int)outcomes.size());
  TEST_ASSERT_EQUAL_STRING("BD:DOOR1 -> refused", outcomes[0].c_str());
  TEST_ASSERT_EQUAL_STRING("BD:VER -> body 2.1", outcomes[1].c_str());
  TEST_ASSERT_EQUAL_STRING(":OP01 -> unknown command", outcomes[2].c_str());
}

static void test_a_lost_answer_is_logged_and_frees_its_slot() {
  Rig r;
  r.answer = false;
  for (int i = 0; i < 8; i++) TEST_ASSERT_TRUE(r.commands.send(r.amidala, 30, "BD:STOP"));
  TEST_ASSERT_FALSE(r.commands.send(r.amidala, 30, "BD:STOP"));  // every slot waiting
  r.run(r.now + CanCommands::kTimeoutMs + 100);
  int noAnswer = 0;
  for (const LogLine &l : r.log) noAnswer += l.outcome == "no answer";
  TEST_ASSERT_EQUAL(8, noAnswer);
  r.answer = true;
  TEST_ASSERT_TRUE(r.commands.send(r.amidala, 30, "BD:STOP"));
}

static void test_a_node_thats_not_online_isnt_sent_to() {
  Rig r;
  TEST_ASSERT_FALSE(r.commands.send(r.amidala, 31, "BD:STOP"));
  r.board.stop();
  r.run(r.now + punder_can::Node::kOfflineMs + 100);
  TEST_ASSERT_FALSE(r.commands.send(r.amidala, 30, "BD:STOP"));
  TEST_ASSERT_TRUE(r.log.empty());
}

static void test_amidala_off_the_bus_sends_nothing() {
  Rig r;
  r.amidala.stop();
  TEST_ASSERT_FALSE(r.commands.send(r.amidala, 30, "BD:STOP"));
}

static void test_result_names() {
  TEST_ASSERT_EQUAL_STRING("ok", CanCommands::resultName(punder_can::text::kOk));
  TEST_ASSERT_EQUAL_STRING("busy", CanCommands::resultName(punder_can::text::kBusy));
  TEST_ASSERT_EQUAL_STRING("invalid", CanCommands::resultName(punder_can::text::kInvalid));
  TEST_ASSERT_EQUAL_STRING("unknown result", CanCommands::resultName(99));
}

// ---- JSON ---------------------------------------------------------------------

static void test_network_json_lists_every_route_slot() {
  Rig r;
  Route routes[can_routes::kMaxRoutes];
  can_routes::parseRoute("30,BD:", routes[0]);
  can_routes::parseRoute("41,PS:", routes[2]);
  NetworkInfo info;
  info.enabled = true;
  info.routes = routes;
  String json = buildNetworkJson(r.amidala, info);
  TEST_ASSERT_NOT_NULL(strstr(json.c_str(), "\"routes\":[\"30,BD:\",\"\",\"41,PS:\",\"\",\"\",\"\",\"\",\"\"]"));
  info.routes = nullptr;
  TEST_ASSERT_NULL(strstr(buildNetworkJson(r.amidala, info).c_str(), "\"routes\""));
}

int main(int, char **) {
  UNITY_BEGIN();
  RUN_TEST(test_a_route_parses_node_and_prefix);
  RUN_TEST(test_an_empty_value_clears_the_route);
  RUN_TEST(test_malformed_routes_are_rejected_and_leave_the_old_one);
  RUN_TEST(test_the_longest_matching_prefix_wins);
  RUN_TEST(test_canroute_settings_set_their_slot);
  RUN_TEST(test_a_compound_command_splits_between_can_and_serial);
  RUN_TEST(test_everything_routed_leaves_nothing_for_serial);
  RUN_TEST(test_a_board_off_the_bus_gets_its_commands_over_serial);
  RUN_TEST(test_a_piece_too_long_for_can_goes_over_serial);
  RUN_TEST(test_empty_pieces_are_dropped);
  RUN_TEST(test_a_command_reaches_the_board_and_an_ok_isnt_logged_twice);
  RUN_TEST(test_a_refusal_and_a_reply_are_logged);
  RUN_TEST(test_a_lost_answer_is_logged_and_frees_its_slot);
  RUN_TEST(test_a_node_thats_not_online_isnt_sent_to);
  RUN_TEST(test_amidala_off_the_bus_sends_nothing);
  RUN_TEST(test_result_names);
  RUN_TEST(test_network_json_lists_every_route_slot);
  return UNITY_END();
}
