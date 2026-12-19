#include "arduino_mock.h"
#include <memory>
#include <unity.h>

#include "capi/capi_hub.h"
#include "capi/capi_params.h"
#include "capi/capi_telem.h"

namespace cap = capabilities;

static cap::Span sp(const char *s) { return cap::Span::of(s, strlen(s)); }

void test_board_telem_list_poll_counts_and_rollover() {
  capi_telem::BoardTelem bt;
  TEST_ASSERT_TRUE(bt.canPoll(0xFFFFF000u));  // never polled yet

  bt.beginList();
  cap::TelemRecord r0 = {};
  r0.index = 0; r0.group = sp("Power"); r0.key = sp("rail_v");
  r0.type = cap::TelemType::kDec; r0.unit = sp("V"); r0.flags = sp("");
  r0.value = sp("12.4"); r0.label = sp("Rail Voltage");
  cap::TelemRecord r1 = {};
  r1.index = 1; r1.group = sp("Power"); r1.key = sp("temp_c");
  r1.type = cap::TelemType::kInt; r1.unit = sp("C"); r1.flags = sp("W");
  r1.value = sp("68"); r1.label = sp("Driver Temp");
  bt.addRecord(r0);
  bt.addRecord(r1);
  bt.finishList(true, 0xFFFFFA00u);

  TEST_ASSERT_TRUE(bt.loaded());
  TEST_ASSERT_EQUAL_UINT8(2, bt.count());
  TEST_ASSERT_EQUAL_UINT8(0, bt.faultCount());
  TEST_ASSERT_EQUAL_UINT8(1, bt.warnCount());

  // 32-bit millis() rollover check across UINT32_MAX:
  // 0xFFFFFA00 + 1500ms = 0xFFFFFDDC (under 2000ms -> false)
  TEST_ASSERT_FALSE(bt.canPoll(0xFFFFFFDCu, 2000));
  // 0xFFFFFA00 + 2000ms wraps past UINT32_MAX to 0x000001D0 -> true
  TEST_ASSERT_TRUE(bt.canPoll(0x000001D0u, 2000));

  bt.beginPoll();
  cap::TelemValRecord v1 = {1, sp("F"), sp("95")};
  bt.applyVal(v1);
  bt.finishPoll(true, 0x000001D0u);
  TEST_ASSERT_EQUAL_UINT8(1, bt.faultCount());
  TEST_ASSERT_EQUAL_UINT8(0, bt.warnCount());
  TEST_ASSERT_EQUAL_STRING("95", bt.item(1).value);

  String json;
  bt.appendJsonFields(json);
  TEST_ASSERT_NOT_NULL(strstr(json.c_str(), "\"faults\":1"));
  TEST_ASSERT_NOT_NULL(strstr(json.c_str(), "\"Rail Voltage\""));
}

void test_board_params_list_opts_set_save_reset() {
  capi_params::BoardParams bp;
  bp.beginList();
  cap::ParamRecord p0 = {};
  p0.index = 0; p0.group = sp("Motion"); p0.key = sp("max_spd");
  p0.type = cap::ParamType::kInt; p0.flags = sp(""); p0.hasMin = true; p0.min = 10;
  p0.hasMax = true; p0.max = 100; p0.optCount = 0; p0.value = sp("80"); p0.label = sp("Max Speed");
  cap::ParamRecord p1 = {};
  p1.index = 1; p1.group = sp("Safety"); p1.key = sp("mode");
  p1.type = cap::ParamType::kEnum; p1.flags = sp("B"); p1.optCount = 2;
  p1.value = sp("normal"); p1.label = sp("Mode");
  bp.addRecord(p0);
  bp.addRecord(p1);
  bp.finishList(true);

  uint8_t nextOpt = 99;
  TEST_ASSERT_TRUE(bp.nextUnloadedOptsParam(nextOpt));
  TEST_ASSERT_EQUAL_UINT8(1, nextOpt);
  bp.beginOpts(1);
  cap::ParamOptionRecord o0 = {1, 0, sp("slow")};
  cap::ParamOptionRecord o1 = {1, 1, sp("normal")};
  bp.addOpt(o0);
  bp.addOpt(o1);
  bp.finishOpts(true);
  TEST_ASSERT_FALSE(bp.nextUnloadedOptsParam(nextOpt));

  bool dirty = false;
  capi_params::PendingOp setOp = {1, cap::Verb::kSet, 0, "65"};
  TEST_ASSERT_TRUE(bp.enqueue(setOp));
  cap::Request req;
  TEST_ASSERT_TRUE(bp.startNext(req));
  TEST_ASSERT_EQUAL_INT((int)cap::Verb::kSet, (int)req.verb);
  TEST_ASSERT_EQUAL_STRING("65", std::string(req.text.data, req.text.size).c_str());
  TEST_ASSERT_FALSE(bp.finishOp(true, cap::ErrorReason::kUnknown, false, dirty));
  TEST_ASSERT_TRUE(dirty);
  TEST_ASSERT_EQUAL_STRING("65", bp.item(0).value);

  capi_params::PendingOp saveOp = {2, cap::Verb::kSave, 0, ""};
  TEST_ASSERT_TRUE(bp.enqueue(saveOp));
  TEST_ASSERT_TRUE(bp.startNext(req));
  TEST_ASSERT_FALSE(bp.finishOp(true, cap::ErrorReason::kUnknown, false, dirty));
  TEST_ASSERT_FALSE(dirty);

  capi_params::PendingOp rstOp = {3, cap::Verb::kReset, cap::kAllItems, ""};
  TEST_ASSERT_TRUE(bp.enqueue(rstOp));
  TEST_ASSERT_TRUE(bp.startNext(req));
  TEST_ASSERT_TRUE(bp.finishOp(true, cap::ErrorReason::kUnknown, false, dirty));  // requests LIST? refresh
  TEST_ASSERT_TRUE(dirty);

  String json;
  bp.appendJsonFields(json);
  TEST_ASSERT_NOT_NULL(strstr(json.c_str(), "\"rebootRequired\":true"));
  TEST_ASSERT_NOT_NULL(strstr(json.c_str(), "\"options\":[\"slow\",\"normal\"]"));
}

void test_hub_telem_and_param_end_to_end() {
  struct FakeTransport : capi_hub::Transport {
    char lastMain[128] = {};
    bool mainReady() override { return true; }
    void writeMain(const char *line) override { strncpy(lastMain, line, sizeof(lastMain) - 1); }
    bool meshReady() override { return false; }
    bool meshBroadcast(const char *) override { return false; }
    bool meshSend(uint8_t, const char *) override { return false; }
  } tr;

  std::unique_ptr<capi_hub::Hub> hubPtr(new capi_hub::Hub(tr, 99));
  capi_hub::Hub &hub = *hubPtr;
  auto feedCrc = [&](const char *body, uint32_t t) {
    char buf[220];
    char sum[3];
    cap::writeChecksum(body, strlen(body), sum);
    snprintf(buf, sizeof(buf), "%s%.3s\r", body, sum);
    for (const char *p = buf; *p; p++) hub.feedMain(*p, t);
  };

  hub.startRollCall(100);
  const char *comma = strrchr(tr.lastMain, ',');
  char nonce[16] = {};
  if (comma) {
    const char *s = comma + 1;
    const char *e = strchr(s, '*');
    size_t len = e ? (size_t)(e - s) : strlen(s);
    if (len < sizeof(nonce)) memcpy(nonce, s, len);
  }
  char hereLine[160];
  snprintf(hereLine, sizeof(hereLine), "CAPI,P1,CAPS,HERE,%s,1,Peri,0.5.0,2026-12-19,1", nonce);
  feedCrc(hereLine, 110);
  for (uint32_t t = 150; t <= 2200; t += 50) hub.tick(t);
  TEST_ASSERT_TRUE(hub.registerBoard("P1", 2250));
  hub.tick(2250);
  feedCrc("CAPI,P1,CAPS,HDR,1,ESP32,0.5.0,2026-12-19,1,0,Peri", 2260);
  feedCrc("CAPI,P1,CAPS,CAP,TELEM,1,1", 2261);
  feedCrc("CAPI,P1,CAPS,CAP,PARAM,1,1", 2262);
  feedCrc("CAPI,P1,CAPS,END", 2263);

  hub.tick(2300);
  TEST_ASSERT_NOT_NULL_MESSAGE(strstr(tr.lastMain, "TELEM,LIST?"), tr.lastMain);
  feedCrc("CAPI,P1,TELEM,REC,0,Power,batt_v,dec,V,W,11.2,Battery", 2310);
  feedCrc("CAPI,P1,TELEM,END", 2311);

  hub.tick(2400);
  TEST_ASSERT_NOT_NULL_MESSAGE(strstr(tr.lastMain, "PARAM,LIST?"), tr.lastMain);
  feedCrc("CAPI,P1,PARAM,REC,0,Safety,mode,enum,,,,2,slow,Mode", 2410);
  feedCrc("CAPI,P1,PARAM,END", 2420);

  hub.tick(2430);
  TEST_ASSERT_NOT_NULL_MESSAGE(strstr(tr.lastMain, "PARAM,OPTS?,0"), tr.lastMain);
  feedCrc("CAPI,P1,PARAM,OPT,0,0,slow", 2435);
  feedCrc("CAPI,P1,PARAM,OPT,0,1,fast", 2438);
  feedCrc("CAPI,P1,PARAM,END", 2440);
  TEST_ASSERT_EQUAL_UINT8(2, hub.params(0).optCountTotal());

  // Reject '*' inside PARAM,SET value.
  TEST_ASSERT_EQUAL_UINT32(0, hub.queueParamSet("P1", 0, "bad*val", 2500));

  // Verify appendJson exposes telemWarnings.
  String netJson;
  hub.appendJson(netJson);
  TEST_ASSERT_NOT_NULL(strstr(netJson.c_str(), "\"telemFaults\":0,\"telemWarnings\":1"));

  // Poll rate limit: skipped at 2600ms, sent when forced or after 2000ms.
  TEST_ASSERT_FALSE(hub.requestTelemPoll("P1", 2600, false));
  TEST_ASSERT_TRUE(hub.requestTelemPoll("P1", 4350, false));
  TEST_ASSERT_NOT_NULL_MESSAGE(strstr(tr.lastMain, "TELEM,POLL?"), tr.lastMain);
  feedCrc("CAPI,P1,TELEM,VAL,0,F,10.1", 4360);
  feedCrc("CAPI,P1,TELEM,END", 4361);
  TEST_ASSERT_EQUAL_UINT8(1, hub.telem(0).faultCount());
}

int main() {
  UNITY_BEGIN();
  RUN_TEST(test_board_telem_list_poll_counts_and_rollover);
  RUN_TEST(test_board_params_list_opts_set_save_reset);
  RUN_TEST(test_hub_telem_and_param_end_to_end);
  return UNITY_END();
}
