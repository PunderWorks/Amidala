#include "arduino_mock.h"
#include <memory>
#include <unity.h>

#include "capi/capi_hub.h"
#include "capi/capi_lights.h"

namespace cap = capabilities;

static cap::Span sp(const char *s) { return cap::Span::of(s, strlen(s)); }

void test_board_lights_list_modes_and_json() {
  capi_lights::BoardLights bl;
  bl.beginList();
  TEST_ASSERT_TRUE(bl.loading());

  cap::LightRecord r0 = {};
  r0.index = 0;
  r0.group = sp("Head/Periscope");
  r0.flags = sp("PBCMR");
  r0.state = cap::LightState::kOn;
  r0.hasBrightness = true;
  r0.brightness = 75;
  r0.hasColor = true;
  r0.color = 0x0A84FFu;
  r0.hasMode = true;
  r0.mode = 1;
  r0.modeCount = 2;
  r0.label = sp("Top Ring");
  bl.addRecord(r0);

  cap::LightRecord r1 = {};
  r1.index = 1;
  r1.group = sp("Head/Periscope");
  r1.flags = sp("PB");
  r1.state = cap::LightState::kOff;
  r1.hasBrightness = false;
  r1.hasColor = false;
  r1.hasMode = false;
  r1.modeCount = 0;
  r1.label = sp("Beacon");
  bl.addRecord(r1);
  bl.finishList(true);

  TEST_ASSERT_TRUE(bl.loaded());
  TEST_ASSERT_EQUAL_UINT8(2, bl.count());

  uint8_t nextZone = 99;
  TEST_ASSERT_TRUE(bl.nextUnloadedModesZone(nextZone));
  TEST_ASSERT_EQUAL_UINT8(0, nextZone);

  bl.beginModes(0);
  cap::LightModeRecord m0 = {0, 0, sp("Solid")};
  cap::LightModeRecord m1 = {0, 1, sp("Scan")};
  bl.addMode(m0);
  bl.addMode(m1);
  bl.finishModes(true);
  TEST_ASSERT_FALSE(bl.nextUnloadedModesZone(nextZone));
  TEST_ASSERT_EQUAL_UINT8(2, bl.modeCountTotal());

  String json;
  bl.appendJsonFields(json);
  TEST_ASSERT_NOT_NULL(strstr(json.c_str(), "\"loaded\":true"));
  TEST_ASSERT_NOT_NULL(strstr(json.c_str(), "\"Top Ring\""));
  TEST_ASSERT_NOT_NULL(strstr(json.c_str(), "\"color\":\"0A84FF\""));
  TEST_ASSERT_NOT_NULL(strstr(json.c_str(), "\"canRandom\":true"));
  TEST_ASSERT_NOT_NULL(strstr(json.c_str(), "\"label\":\"Scan\""));
  TEST_ASSERT_NOT_NULL(strstr(json.c_str(), "\"color\":null"));
}

void test_board_lights_coalescing_and_optimistic_updates() {
  capi_lights::BoardLights bl;
  bl.beginList();
  cap::LightRecord r0 = {};
  r0.index = 0;
  r0.flags = sp("PBCMR");
  r0.state = cap::LightState::kOff;
  r0.brightness = 20;
  r0.hasBrightness = true;
  r0.hasColor = true;
  r0.color = 0x112233u;
  r0.modeCount = 3;
  r0.label = sp("Ring");
  bl.addRecord(r0);
  bl.finishList(true);

  capi_lights::PendingOp b1 = {1, cap::Verb::kBright, 0, 30, 0, false};
  capi_lights::PendingOp b2 = {2, cap::Verb::kBright, 0, 85, 0, false};
  TEST_ASSERT_TRUE(bl.enqueue(b1));
  TEST_ASSERT_TRUE(bl.enqueue(b2));  // coalesced

  capi_lights::PendingOp c1 = {3, cap::Verb::kColor, 0, 0, 0xFF0000u, false};
  capi_lights::PendingOp c2 = {4, cap::Verb::kColor, 0, 0, 0x00FF00u, false};
  TEST_ASSERT_TRUE(bl.enqueue(c1));
  TEST_ASSERT_TRUE(bl.enqueue(c2));  // coalesced

  capi_lights::PendingOp p1 = {5, cap::Verb::kPower, 0, 0, 0, false};
  capi_lights::PendingOp p2 = {6, cap::Verb::kPower, 0, 1, 0, false};
  TEST_ASSERT_TRUE(bl.enqueue(p1));
  TEST_ASSERT_TRUE(bl.enqueue(p2));  // power NOT coalesced

  cap::Request req;
  TEST_ASSERT_TRUE(bl.startNext(req));
  TEST_ASSERT_EQUAL_INT((int)cap::Verb::kBright, (int)req.verb);
  TEST_ASSERT_EQUAL_UINT16(85, req.value);
  bl.finishOp(true, cap::ErrorReason::kUnknown, false);
  TEST_ASSERT_EQUAL_UINT8(85, bl.item(0).brightness);
  TEST_ASSERT_EQUAL_INT((int)cap::LightState::kOn, (int)bl.item(0).state);

  TEST_ASSERT_TRUE(bl.startNext(req));
  TEST_ASSERT_EQUAL_INT((int)cap::Verb::kColor, (int)req.verb);
  TEST_ASSERT_EQUAL_UINT32(0x00FF00u, req.color);
  bl.finishOp(true, cap::ErrorReason::kUnknown, false);
  TEST_ASSERT_EQUAL_UINT32(0x00FF00u, bl.item(0).color);

  TEST_ASSERT_TRUE(bl.startNext(req));
  TEST_ASSERT_EQUAL_INT((int)cap::Verb::kPower, (int)req.verb);
  TEST_ASSERT_EQUAL_UINT16(0, req.value);
  bl.finishOp(true, cap::ErrorReason::kUnknown, false);
  TEST_ASSERT_EQUAL_INT((int)cap::LightState::kOff, (int)bl.item(0).state);

  TEST_ASSERT_TRUE(bl.startNext(req));
  TEST_ASSERT_EQUAL_UINT16(1, req.value);
  bl.finishOp(false, cap::ErrorReason::kReadonly, false);
  TEST_ASSERT_FALSE(bl.lastOp().ok);
  TEST_ASSERT_EQUAL_INT((int)cap::LightState::kOff, (int)bl.item(0).state);
  TEST_ASSERT_FALSE(bl.hasPendingOp());
}

void test_board_lights_mode_random_and_wildcard_power() {
  capi_lights::BoardLights bl;
  bl.beginList();
  cap::LightRecord r0 = {};
  r0.index = 0; r0.flags = sp("PBMR"); r0.state = cap::LightState::kOn; r0.modeCount = 2; r0.label = sp("A");
  cap::LightRecord r1 = {};
  r1.index = 1; r1.flags = sp("P"); r1.state = cap::LightState::kOn; r1.label = sp("B");
  bl.addRecord(r0);
  bl.addRecord(r1);
  bl.finishList(true);

  capi_lights::PendingOp rm = {10, cap::Verb::kMode, 0, 0, 0, true};
  TEST_ASSERT_TRUE(bl.enqueue(rm));
  cap::Request req;
  TEST_ASSERT_TRUE(bl.startNext(req));
  TEST_ASSERT_TRUE(req.randomMode);
  bl.finishOp(true, cap::ErrorReason::kUnknown, false);

  capi_lights::PendingOp bo = {11, cap::Verb::kPower, cap::kAllItems, 0, 0, false};
  TEST_ASSERT_TRUE(bl.enqueue(bo));
  TEST_ASSERT_TRUE(bl.startNext(req));
  TEST_ASSERT_EQUAL_UINT8(cap::kAllItems, req.index);
  bl.finishOp(true, cap::ErrorReason::kUnknown, false);
  TEST_ASSERT_EQUAL_INT((int)cap::LightState::kOff, (int)bl.item(0).state);
  TEST_ASSERT_EQUAL_INT((int)cap::LightState::kOff, (int)bl.item(1).state);
}

void test_hub_light_flow_not_dropped_on_estop() {
  struct FakeTransport : capi_hub::Transport {
    bool stopped = false;
    char lastMain[128] = {};
    bool mainReady() override { return true; }
    void writeMain(const char *line) override { strncpy(lastMain, line, sizeof(lastMain) - 1); }
    bool meshReady() override { return false; }
    bool meshBroadcast(const char *) override { return false; }
    bool meshSend(uint8_t, const char *) override { return false; }
    bool motionStopped() override { return stopped; }
  } tr;

  std::unique_ptr<capi_hub::Hub> hubPtr(new capi_hub::Hub(tr, 42));
  capi_hub::Hub &hub = *hubPtr;
  auto feedCrc = [&](const char *body, uint32_t t) {
    char buf[200];
    char sum[3];
    cap::writeChecksum(body, strlen(body), sum);
    snprintf(buf, sizeof(buf), "%s%.3s\r", body, sum);
    for (const char *p = buf; *p; p++) hub.feedMain(*p, t);
  };

  hub.startRollCall(100);
  // Extract nonce from "CAPI,*,WHO?,<nonce>"
  const char *comma = strrchr(tr.lastMain, ',');
  char nonce[16] = {};
  if (comma) {
    const char *s = comma + 1;
    const char *e = strchr(s, '*');
    size_t len = e ? (size_t)(e - s) : strlen(s);
    if (len < sizeof(nonce)) memcpy(nonce, s, len);
  }
  char hereLine[160];
  snprintf(hereLine, sizeof(hereLine), "CAPI,L1,CAPS,HERE,%s,1,Lights,0.1.0,2026-12-01,1", nonce);
  feedCrc(hereLine, 110);
  for (uint32_t t = 150; t <= 2200; t += 50) hub.tick(t);  // finish roll call
  TEST_ASSERT_TRUE(hub.registerBoard("L1", 2250));
  hub.tick(2250);  // sends CAPS?
  feedCrc("CAPI,L1,CAPS,HDR,1,ESP32,0.1.0,2026-12-01,1,0,Lights", 2260);
  feedCrc("CAPI,L1,CAPS,CAP,LIGHT,1,1", 2261);
  feedCrc("CAPI,L1,CAPS,END", 2262);

  // Hub auto-requests LIGHT,LIST?
  hub.tick(2300);
  TEST_ASSERT_NOT_NULL_MESSAGE(strstr(tr.lastMain, "LIGHT,LIST?"), tr.lastMain);
  feedCrc("CAPI,L1,LIGHT,REC,0,Head,PBCMR,on,80,FF00AA,0,1,Ring", 2310);
  feedCrc("CAPI,L1,LIGHT,END", 2311);

  // Hub auto-requests LIGHT,MODES?,0
  hub.tick(2400);
  TEST_ASSERT_NOT_NULL_MESSAGE(strstr(tr.lastMain, "LIGHT,MODES?,0"), tr.lastMain);
  feedCrc("CAPI,L1,LIGHT,MODE,0,0,Solid", 2410);
  feedCrc("CAPI,L1,LIGHT,END", 2411);

  // Even while motionStopped() is true, LIGHT commands still send.
  tr.stopped = true;
  uint32_t seq = hub.queueLightPower("L1", cap::kAllItems, false, 2500);
  TEST_ASSERT_NOT_EQUAL(0, seq);
  TEST_ASSERT_NOT_NULL(strstr(tr.lastMain, "LIGHT,POWER,*,0"));
  feedCrc("CAPI,L1,LIGHT,OK,POWER,*", 2510);

  String json;
  hub.appendLightsBoardsJson(json);
  TEST_ASSERT_NOT_NULL(strstr(json.c_str(), "\"id\":\"L1\""));
  TEST_ASSERT_NOT_NULL(strstr(json.c_str(), "\"label\":\"Solid\""));
}

int main() {
  UNITY_BEGIN();
  RUN_TEST(test_board_lights_list_modes_and_json);
  RUN_TEST(test_board_lights_coalescing_and_optimistic_updates);
  RUN_TEST(test_board_lights_mode_random_and_wildcard_power);
  RUN_TEST(test_hub_light_flow_not_dropped_on_estop);
  return UNITY_END();
}
