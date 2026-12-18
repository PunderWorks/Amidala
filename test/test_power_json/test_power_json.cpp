// test_power_json.cpp
// Tests for include/power_json.h -- the /api/power JSON and the one-line
// power alert behind the banner on every page.

#include "arduino_mock.h"
#include "power/power_json.h"
#include <string.h>
#include <unity.h>

using namespace dps;

void setUp(void) {}
void tearDown(void) {}

static bool contains(const String &haystack, const char *needle) {
  return strstr(haystack.c_str(), needle) != nullptr;
}

static const LinkRef kCan61 = {LinkType::kCan, 61};

static void see(PowerModel &m, PowerSafetyPolicy &p, uint8_t circuit, uint16_t flags, uint32_t now) {
  Reading r;
  r.circuit = circuit;
  r.flags = flags;
  m.apply(r, kCan61, now);
  p.onFlags(circuit, flags, now);
}

void test_json_string_escaping() {
  String s;
  appendJsonString(s, "a\"b\\c\nd<");
  TEST_ASSERT_EQUAL_STRING("\"a\\\"b\\\\c\\nd<\"", s.c_str());
  String n;
  appendJsonString(n, nullptr);
  TEST_ASSERT_EQUAL_STRING("\"\"", n.c_str());
}

void test_absent_fields_are_null() {
  String s;
  appendJsonInt(s, "x", kAbsent);
  TEST_ASSERT_EQUAL_STRING("\"x\":null", s.c_str());
  String t;
  appendJsonInt(t, "y", -42);
  TEST_ASSERT_EQUAL_STRING("\"y\":-42", t.c_str());
}

void test_no_alert_for_unseen_or_healthy_boards() {
  PowerModel m;
  PowerSafetyPolicy p;
  TEST_ASSERT_EQUAL((int)AlertLevel::kNone, (int)worstAlert(m, p, 0).level);
  see(m, p, 1, kFlagLoadOn, 100);
  PowerAlert a = circuitAlert(m, p, 1, 100);
  TEST_ASSERT_EQUAL((int)AlertLevel::kNone, (int)a.level);
  TEST_ASSERT_EQUAL(0, a.circuit);
  TEST_ASSERT_EQUAL_STRING("null", buildPowerAlertJson(a).c_str());
}

void test_alert_texts_by_condition() {
  struct Case { uint16_t flags; AlertLevel level; const char *text; };
  const Case cases[] = {
    {kFlagHwFault | kFlagCutoff | (4u << 12), AlertLevel::kDanger, "Circuit 1: LM5060 fault, load is off"},
    {kFlagCutoff | (1u << 12), AlertLevel::kDanger, "Circuit 1: load cut off (overcurrent)"},
    {kFlagCutoffPendingRegen | kFlagLoadOn, AlertLevel::kDanger, "Circuit 1: cutoff waiting for regen to end"},
    {kFlagLowBattCritical | kFlagLoadOn, AlertLevel::kDanger, "Circuit 1: battery critical, cutoff in 5 s"},
    {kFlagSensorFault | kFlagLoadOn, AlertLevel::kDanger, "Circuit 1: current sensor fault"},
    {kFlagUnconfigured | kFlagLoadOn, AlertLevel::kWarn, "Circuit 1: no battery chosen, no low-battery protection"},
    {kFlagLowBattWarning | kFlagLoadOn, AlertLevel::kWarn, "Circuit 1: battery low"},
  };
  for (const Case &c : cases) {
    PowerModel m;
    PowerSafetyPolicy p;
    see(m, p, 1, c.flags, 1000);
    PowerAlert a = circuitAlert(m, p, 1, 1000);
    TEST_ASSERT_EQUAL_MESSAGE((int)c.level, (int)a.level, c.text);
    TEST_ASSERT_EQUAL_STRING(c.text, a.text);
    TEST_ASSERT_EQUAL(1, a.circuit);
  }
}

void test_critical_without_countdown() {
  PowerModel m;
  PowerSafetyPolicy p;
  Reading r;
  r.circuit = 2;
  r.flags = kFlagLowBattCritical;
  m.apply(r, kCan61, 0);  // the policy never saw it
  TEST_ASSERT_EQUAL_STRING("Circuit 2: battery critical", circuitAlert(m, p, 2, 0).text);
}

void test_offline_outranks_stale_flags() {
  PowerModel m;
  PowerSafetyPolicy p;
  see(m, p, 2, kFlagCutoff, 0);
  PowerAlert a = circuitAlert(m, p, 2, 5000);
  TEST_ASSERT_EQUAL((int)AlertLevel::kWarn, (int)a.level);
  TEST_ASSERT_EQUAL_STRING("Circuit 2: power board offline", a.text);
}

void test_conflict_alert() {
  PowerModel m;
  PowerSafetyPolicy p;
  Reading r;
  r.circuit = 1;
  r.flags = kFlagLoadOn;
  m.apply(r, kCan61, 0);
  m.apply(r, {LinkType::kCan, 62}, 10);
  TEST_ASSERT_EQUAL_STRING("Circuit 1: two boards report this circuit", circuitAlert(m, p, 1, 10).text);
}

void test_worst_alert_picks_most_serious_circuit() {
  PowerModel m;
  PowerSafetyPolicy p;
  see(m, p, 1, kFlagUnconfigured, 0);
  see(m, p, 2, kFlagCutoff | (2u << 12), 0);
  PowerAlert a = worstAlert(m, p, 0);
  TEST_ASSERT_EQUAL(2, a.circuit);
  TEST_ASSERT_EQUAL((int)AlertLevel::kDanger, (int)a.level);
  String j = buildPowerAlertJson(a);
  TEST_ASSERT_EQUAL_STRING(
      "{\"level\":\"danger\",\"circuit\":2,\"text\":\"Circuit 2: load cut off (low battery)\"}", j.c_str());
}

void test_full_json_shape() {
  PowerModel m;
  PowerSafetyPolicy p;
  PowerManager mgr(m);
  Reading r;
  r.circuit = 1;
  r.flags = kFlagLoadOn | kFlagLowBattWarning;
  r.vbatMv = 24100;
  r.voutMv = 23900;
  r.currentMa = -800;
  r.socPct = 9;
  r.presetId = 2;
  r.presetName = "FLEX \"24V\" tool pack";
  r.boardTempC = 41;
  m.apply(r, kCan61, 1000);
  m.addEvent(1, kEventLowBattWarning, 9, kCan61, 1000);
  m.addEvent(1, 42, 7, kCan61, 1200);  // unknown to this firmware
  Preset pr = {};
  pr.id = 2;
  pr.chemistry = Chemistry::kLiIon;
  pr.cells = 6;
  pr.fullMv = 24600;
  pr.emptyMv = 19200;
  strcpy(pr.name, "FLEX 24V tool pack");
  m.setPreset(1, 1, pr);
  Param prm = {};
  strcpy(prm.name, "OC_LIMIT_A");
  prm.isReal = true;
  prm.value = 40;
  prm.def = 40;
  prm.min = 5;
  prm.max = 60;
  m.setParam(1, prm);
  p.setPowers(2, kPowersDrive | kPowersDome);

  PowerLinksInfo links;
  links.canAvailable = true;
  links.canEnabled = true;
  links.canBusOn = true;
  links.canNode = 10;
  links.canState = "running";
  links.canBoards = 1;
  links.serialPorts[1] = "Serial 2";
  String j = buildPowerJson(m, p, mgr, links, 1500);
  const char *expect[] = {
    "{\"can_available\":true,\"can\":{\"enabled\":true,\"bus_on\":true,\"node\":10,\"state\":\"running\",\"boards\":1},"
    "\"serial_ports\":[null,\"Serial 2\"],",
    "\"powerstop\":{\"active\":false,\"trigger\":\"none\",\"circuit\":0,\"drive_stopped\":false,\"dome\":\"running\"}",
    "{\"id\":1,\"seen\":true,\"online\":true,\"can_node\":61,\"serial_slot\":null,\"conflict\":false,\"age_ms\":300,",
    "\"flags\":33,\"reason\":\"none\",\"vbat_mv\":24100,\"vout_mv\":23900,\"ma\":-800,\"peak_ma\":null,\"soc\":9,",
    "\"preset_id\":2,\"preset_name\":\"FLEX \\\"24V\\\" tool pack\"",
    "\"used_mah\":null,",
    "\"temp_c\":41,\"countdown_ms\":null,\"powers\":15,",
    "\"alert\":{\"level\":\"warn\",\"circuit\":1,\"text\":\"Circuit 1: battery low\"}",
    "\"events\":[{\"age_ms\":300,\"code\":42,\"arg\":7,\"name\":null},{\"age_ms\":500,\"code\":3,\"arg\":9,\"name\":\"LOW_BATT_WARNING\"}]",
    "\"catalog_complete\":true,\"presets\":[{\"id\":2,\"cells\":6,\"full_mv\":24600,\"empty_mv\":19200,\"chemistry\":\"Li-ion\",\"name\":\"FLEX 24V tool pack\"}]",
    "\"params_complete\":false,\"params\":[{\"name\":\"OC_LIMIT_A\",\"real\":true,\"value\":40,\"def\":40,\"min\":5,\"max\":60}]",
    "\"op\":{\"kind\":\"none\",\"state\":\"idle\",\"detail\":\"\"}}",
    "{\"id\":2,\"seen\":false,\"online\":false,\"can_node\":null,",
    "\"age_ms\":null,",
    "\"powers\":6,\"alert\":null,\"events\":[],\"catalog_complete\":false,\"presets\":[],\"params_complete\":false,\"params\":[]",
  };
  for (const char *e : expect) TEST_ASSERT_TRUE_MESSAGE(contains(j, e), e);
  TEST_ASSERT_TRUE(j.endsWith("]}"));
}

// A learned capacity is marked, so the page shows it as learned and doesn't
// offer it back as the configured capacity.
void test_learned_capacity_is_marked() {
  PowerModel m;
  PowerSafetyPolicy p;
  PowerManager mgr(m);
  Reading r;
  r.circuit = 1;
  r.flags = kFlagLoadOn | kFlagCapacityLearned;
  r.capacityMah = 9600;
  m.apply(r, kCan61, 0);
  String j = buildPowerJson(m, p, mgr, PowerLinksInfo(), 0);
  TEST_ASSERT_TRUE(contains(j, "\"capacity_mah\":9600,\"capacity_learned\":true,"));

  // A configured capacity: the flag is clear.
  r.flags = kFlagLoadOn;
  r.capacityMah = 5000;
  m.apply(r, kCan61, 0);
  j = buildPowerJson(m, p, mgr, PowerLinksInfo(), 0);
  TEST_ASSERT_TRUE(contains(j, "\"capacity_mah\":5000,\"capacity_learned\":false,"));
}

// Behind a WCB: which slots are, and why one at the wrong port gets no
// commands.
void test_wcb_slots_and_problems_in_json() {
  PowerModel m;
  PowerSafetyPolicy p;
  PowerManager mgr(m);
  PowerLinksInfo links;
  String j = buildPowerJson(m, p, mgr, links, 0);
  TEST_ASSERT_TRUE(contains(j, "\"serial_wcb\":[false,false],\"serial_problems\":[null,null],"));
  links.serialPorts[0] = "WCB S3";
  links.serialWcb[0] = true;
  links.wcbWrongCircuit[0] = 2;
  links.serialWcb[1] = true;
  links.wcbWrongCircuit[1] = 1;  // no label: still says where
  j = buildPowerJson(m, p, mgr, links, 0);
  TEST_ASSERT_TRUE(contains(j, "\"serial_wcb\":[true,true]"));
  TEST_ASSERT_TRUE(contains(j, "\"the board at WCB S3 is circuit 2, but power board 1 behind a WCB must be circuit 1"));
  TEST_ASSERT_TRUE(contains(j, "\"the board at its WCB port is circuit 1, but power board 2"));
  // Only a WCB slot can be at the wrong port.
  links.serialWcb[0] = false;
  links.serialWcb[1] = false;
  j = buildPowerJson(m, p, mgr, links, 0);
  TEST_ASSERT_TRUE(contains(j, "\"serial_problems\":[null,null]"));
}

void test_unknown_soc_reads_null() {
  PowerModel m;
  PowerSafetyPolicy p;
  PowerManager mgr(m);
  Reading r;
  r.circuit = 1;
  r.socPct = kSocUnknown;
  m.apply(r, kCan61, 0);
  String j = buildPowerJson(m, p, mgr, PowerLinksInfo(), 0);
  TEST_ASSERT_TRUE(contains(j, "\"soc\":null"));
  TEST_ASSERT_TRUE(contains(j, "\"can_available\":false"));
  // Without a transceiver there's no CAN state to report.
  TEST_ASSERT_FALSE(contains(j, "\"can\":"));
}

void test_powerstop_and_countdown_and_op_in_json() {
  PowerModel m;
  PowerSafetyPolicy p;
  PowerManager mgr(m);
  see(m, p, 2, kFlagLoadOn, 0);
  p.onEvent(2, kEventLowBattCritical, 30, 0);
  p.tick(0, {true, false});
  mgr.startCommand(2, BoardCommand::kCutoff, 0);  // no link registered: fails
  String j = buildPowerJson(m, p, mgr, PowerLinksInfo(), 1000);
  TEST_ASSERT_TRUE(contains(j, "\"powerstop\":{\"active\":true,\"trigger\":\"lowbatt\",\"circuit\":2,"
                               "\"drive_stopped\":true,\"dome\":\"parking\"}"));
  TEST_ASSERT_TRUE(contains(j, "\"countdown_ms\":29000"));
  TEST_ASSERT_TRUE(contains(j, "\"op\":{\"kind\":\"cutoff\",\"state\":\"failed\",\"detail\":\"board offline\"}"));

  p.onEvent(2, kEventOvercurrentCutoff, 50, 1000);
  p.tick(1000, {true, true});
  j = buildPowerJson(m, p, mgr, PowerLinksInfo(), 1000);
  TEST_ASSERT_TRUE(contains(j, "\"trigger\":\"cutoff\""));
  TEST_ASSERT_TRUE(contains(j, "\"dome\":\"stopped\""));
}

void test_name_helpers() {
  TEST_ASSERT_EQUAL_STRING("danger", alertLevelName(AlertLevel::kDanger));
  TEST_ASSERT_EQUAL_STRING("warn", alertLevelName(AlertLevel::kWarn));
  TEST_ASSERT_EQUAL_STRING("none", alertLevelName(AlertLevel::kNone));
  TEST_ASSERT_EQUAL_STRING("none", policyTriggerName(PolicyTrigger::kNone));
}

void test_age_ms_picks_newest_link_across_millis_rollover() {
  PowerModel m;
  PowerSafetyPolicy p;
  PowerManager mgr(m);
  Reading r;
  r.circuit = 1;
  r.flags = kFlagLoadOn;
  m.apply(r, {LinkType::kSerial, 1}, 0xFFFFFF00u);
  m.apply(r, kCan61, 0x00000100u);
  String j = buildPowerJson(m, p, mgr, PowerLinksInfo(), 0x00000200u);
  TEST_ASSERT_TRUE(contains(j, "\"age_ms\":256,"));
}

int main(int, char **) {
  UNITY_BEGIN();
  RUN_TEST(test_json_string_escaping);
  RUN_TEST(test_absent_fields_are_null);
  RUN_TEST(test_no_alert_for_unseen_or_healthy_boards);
  RUN_TEST(test_alert_texts_by_condition);
  RUN_TEST(test_critical_without_countdown);
  RUN_TEST(test_offline_outranks_stale_flags);
  RUN_TEST(test_conflict_alert);
  RUN_TEST(test_worst_alert_picks_most_serious_circuit);
  RUN_TEST(test_full_json_shape);
  RUN_TEST(test_learned_capacity_is_marked);
  RUN_TEST(test_wcb_slots_and_problems_in_json);
  RUN_TEST(test_unknown_soc_reads_null);
  RUN_TEST(test_powerstop_and_countdown_and_op_in_json);
  RUN_TEST(test_name_helpers);
  RUN_TEST(test_age_ms_picks_newest_link_across_millis_rollover);
  return UNITY_END();
}
