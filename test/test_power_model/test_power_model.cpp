// test_power_model.cpp
// Tests for include/power_model.h -- the per-circuit DroidPowerSense state
// that both links (CAN and serial) feed.

#include "power/power_model.h"
#include <stdio.h>
#include <unity.h>

using namespace dps;

void setUp(void) {}
void tearDown(void) {}

static const LinkRef kCan61 = {LinkType::kCan, 61};
static const LinkRef kCan62 = {LinkType::kCan, 62};
static const LinkRef kSerial1 = {LinkType::kSerial, 1};
static const LinkRef kSerial2 = {LinkType::kSerial, 2};

void test_flag_helpers_decode_cutoff_reason() {
  TEST_ASSERT_EQUAL(0, cutoffReasonCode(0x0003));
  TEST_ASSERT_EQUAL(1, cutoffReasonCode(0x1002));
  TEST_ASSERT_EQUAL(4, cutoffReasonCode(0x4006));
  TEST_ASSERT_EQUAL_STRING("overcurrent", cutoffReasonName(1));
  TEST_ASSERT_EQUAL_STRING("LM5060 fault", cutoffReasonName(4));
  TEST_ASSERT_EQUAL_STRING("low battery", cutoffReasonName(2));
  TEST_ASSERT_EQUAL_STRING("command", cutoffReasonName(3));
  TEST_ASSERT_EQUAL_STRING("none", cutoffReasonName(0));
  TEST_ASSERT_EQUAL_STRING("unknown", cutoffReasonName(9));
}

void test_event_names_round_trip_and_unknown_codes() {
  for (uint8_t code = 1; code <= 11; code++) {
    uint8_t back = 0;
    TEST_ASSERT_NOT_NULL(eventName(code));
    TEST_ASSERT_TRUE(eventFromName(eventName(code), &back));
    TEST_ASSERT_EQUAL(code, back);
  }
  TEST_ASSERT_EQUAL_STRING("LOW_BATT_CRITICAL", eventName(kEventLowBattCritical));
  TEST_ASSERT_NULL(eventName(0));
  TEST_ASSERT_NULL(eventName(12));  // a newer board's event: tolerated
  uint8_t code = 99;
  TEST_ASSERT_FALSE(eventFromName("NOT_AN_EVENT", &code));
  TEST_ASSERT_EQUAL(99, code);
}

void test_invalid_circuit_or_link_is_ignored() {
  PowerModel m;
  Reading r;
  r.circuit = 3;
  r.flags = 1;
  TEST_ASSERT_FALSE(m.apply(r, kCan61, 100));
  r.circuit = 0;
  TEST_ASSERT_FALSE(m.apply(r, kCan61, 100));
  r.circuit = 1;
  TEST_ASSERT_FALSE(m.apply(r, {LinkType::kNone, 0}, 100));
  TEST_ASSERT_FALSE(m.circuit(1)->everSeen);
  TEST_ASSERT_NULL(m.circuit(0));
  TEST_ASSERT_NULL(m.circuit(3));
}

void test_apply_updates_only_present_fields() {
  PowerModel m;
  Reading full;
  full.circuit = 1;
  full.flags = 0x0001;
  full.vbatMv = 24100;
  full.voutMv = 24000;
  full.currentMa = 3500;
  full.socPct = 80;
  TEST_ASSERT_TRUE(m.apply(full, kSerial1, 1000));

  // A CircuitStatus-like message: VOUT and current only.
  Reading fast;
  fast.circuit = 1;
  fast.voutMv = 23800;
  fast.currentMa = 12000;
  m.apply(fast, kCan61, 1100);

  const CircuitState *c = m.circuit(1);
  TEST_ASSERT_EQUAL(0x0001, c->flags);
  TEST_ASSERT_EQUAL(24100, c->vbatMv);
  TEST_ASSERT_EQUAL(23800, c->voutMv);
  TEST_ASSERT_EQUAL(12000, c->currentMa);
  TEST_ASSERT_EQUAL(80, c->socPct);
  TEST_ASSERT_EQUAL(kAbsent, c->usedMah);
  TEST_ASSERT_TRUE(c->everSeen);
}

void test_flags_are_masked_to_16_bits() {
  PowerModel m;
  Reading r;
  r.circuit = 2;
  r.flags = 0x1F00FF;
  m.apply(r, kCan62, 5);
  TEST_ASSERT_EQUAL(0x00FF, m.circuit(2)->flags);
}

void test_preset_change_without_name_clears_old_name() {
  PowerModel m;
  Reading r;
  r.circuit = 1;
  r.presetId = 1;
  r.presetName = "18V/20V Max tool pack";
  m.apply(r, kSerial1, 10);
  TEST_ASSERT_EQUAL_STRING("18V/20V Max tool pack", m.circuit(1)->presetName);

  Reading idOnly;  // BoardStatus carries the id but not the name
  idOnly.circuit = 1;
  idOnly.presetId = 3;
  m.apply(idOnly, kCan61, 20);
  TEST_ASSERT_EQUAL(3, m.circuit(1)->presetId);
  TEST_ASSERT_EQUAL_STRING("", m.circuit(1)->presetName);

  // The same id again keeps a name that has since arrived.
  Reading name;
  name.circuit = 1;
  name.presetName = "6S LiPo";
  m.apply(name, kCan61, 30);
  m.apply(idOnly, kCan61, 40);
  TEST_ASSERT_EQUAL_STRING("6S LiPo", m.circuit(1)->presetName);
}

void test_long_preset_name_is_truncated_safely() {
  PowerModel m;
  Reading r;
  r.circuit = 1;
  r.presetName = "This preset name is far longer than thirty-one characters";
  m.apply(r, kSerial1, 10);
  TEST_ASSERT_EQUAL(kNameLen - 1, strlen(m.circuit(1)->presetName));
}

void test_offline_after_three_seconds_without_data() {
  PowerModel m;
  Reading r;
  r.circuit = 1;
  r.flags = 1;
  m.apply(r, kCan61, 10000);
  TEST_ASSERT_TRUE(m.online(1, 10000));
  TEST_ASSERT_TRUE(m.online(1, 12999));
  TEST_ASSERT_FALSE(m.online(1, 13000));
  TEST_ASSERT_FALSE(m.online(2, 10000));  // never seen
}

void test_time_zero_still_counts_as_seen() {
  PowerModel m;
  Reading r;
  r.circuit = 1;
  m.apply(r, kSerial1, 0);
  TEST_ASSERT_TRUE(m.online(1, 0));
}

void test_online_survives_millis_wraparound() {
  PowerModel m;
  Reading r;
  r.circuit = 1;
  m.apply(r, kCan61, 0xFFFFFF00u);
  TEST_ASSERT_TRUE(m.online(1, 0x00000100u));  // 512 ms later
}

void test_preferred_link_is_can_then_serial() {
  PowerModel m;
  Reading r;
  r.circuit = 1;
  TEST_ASSERT_EQUAL((int)LinkType::kNone, (int)m.preferredLink(1, 0).type);
  m.apply(r, kSerial2, 1000);
  LinkRef l = m.preferredLink(1, 1000);
  TEST_ASSERT_EQUAL((int)LinkType::kSerial, (int)l.type);
  TEST_ASSERT_EQUAL(2, l.id);
  m.apply(r, kCan61, 1500);
  l = m.preferredLink(1, 1500);
  TEST_ASSERT_EQUAL((int)LinkType::kCan, (int)l.type);
  TEST_ASSERT_EQUAL(61, l.id);
  // CAN goes quiet; serial is still fresh.
  m.apply(r, kSerial2, 4000);
  l = m.preferredLink(1, 4600);
  TEST_ASSERT_EQUAL((int)LinkType::kSerial, (int)l.type);
}

void test_two_boards_claiming_one_circuit_is_a_conflict() {
  PowerModel m;
  Reading r;
  r.circuit = 1;
  m.apply(r, kCan61, 1000);
  TEST_ASSERT_FALSE(m.conflict(1, 1000));
  m.apply(r, kCan62, 1100);  // a second board with the same jumper
  TEST_ASSERT_TRUE(m.conflict(1, 1100));
  TEST_ASSERT_TRUE(m.conflict(1, 4000));
  TEST_ASSERT_FALSE(m.conflict(1, 4100));
}

void test_same_board_on_both_links_is_not_a_conflict() {
  PowerModel m;
  Reading r;
  r.circuit = 1;
  m.apply(r, kCan61, 1000);
  m.apply(r, kSerial1, 1001);
  m.apply(r, kCan61, 1002);
  TEST_ASSERT_FALSE(m.conflict(1, 1002));
}

void test_a_board_moving_node_after_going_offline_is_not_a_conflict() {
  PowerModel m;
  Reading r;
  r.circuit = 1;
  m.apply(r, kCan61, 1000);
  m.apply(r, kCan62, 5000);  // renumbered and rebooted
  TEST_ASSERT_FALSE(m.conflict(1, 5000));
  TEST_ASSERT_EQUAL(62, m.circuit(1)->canNode);
}

void test_serial_slot_conflict() {
  PowerModel m;
  Reading r;
  r.circuit = 2;
  m.apply(r, kSerial1, 1000);
  m.apply(r, kSerial2, 1200);
  TEST_ASSERT_TRUE(m.conflict(2, 1200));
}

void test_event_log_keeps_newest_sixteen() {
  PowerModel m;
  for (uint16_t i = 0; i < 20; i++) m.addEvent(1, kEventLowBattWarning, i, kSerial1, 1000 + i * 1000);
  const CircuitState *c = m.circuit(1);
  TEST_ASSERT_EQUAL(kEventLogSize, c->eventCount);
  TEST_ASSERT_EQUAL(20, c->eventTotal);
  TEST_ASSERT_EQUAL(19, m.recentEvent(1, 0)->arg);
  TEST_ASSERT_EQUAL(4, m.recentEvent(1, 15)->arg);
  TEST_ASSERT_NULL(m.recentEvent(1, 16));
  TEST_ASSERT_NULL(m.recentEvent(3, 0));
}

void test_same_event_over_both_links_is_kept_once() {
  PowerModel m;
  TEST_ASSERT_TRUE(m.addEvent(1, kEventLowBattCritical, 30, kCan61, 1000));
  TEST_ASSERT_FALSE(m.addEvent(1, kEventLowBattCritical, 30, kSerial1, 1200));
  TEST_ASSERT_EQUAL(1, m.circuit(1)->eventCount);
  // The same event again on the same link is a real repeat.
  TEST_ASSERT_TRUE(m.addEvent(1, kEventLowBattCritical, 30, kCan61, 1300));
  // A different argument is a different event.
  TEST_ASSERT_TRUE(m.addEvent(1, kEventLowBattCritical, 25, kSerial1, 1350));
  // Long after, the other link's copy counts again.
  TEST_ASSERT_TRUE(m.addEvent(1, kEventLowBattCritical, 25, kCan61, 2000));
  TEST_ASSERT_EQUAL(4, m.circuit(1)->eventCount);
}

void test_events_mark_the_circuit_seen() {
  PowerModel m;
  m.addEvent(2, kEventBoot, 1, kCan62, 50);
  TEST_ASSERT_TRUE(m.circuit(2)->everSeen);
  TEST_ASSERT_TRUE(m.online(2, 60));
  TEST_ASSERT_FALSE(m.addEvent(5, kEventBoot, 1, kCan62, 50));
}

static Preset preset(uint8_t id, const char *name) {
  Preset p = {};
  p.id = id;
  p.chemistry = Chemistry::kLiIon;
  p.cells = 5;
  p.fullMv = 20500;
  p.emptyMv = 16000;
  strncpy(p.name, name, sizeof(p.name) - 1);
  return p;
}

void test_catalog_completes_when_count_reached() {
  PowerModel m;
  TEST_ASSERT_FALSE(m.catalogComplete(1));
  TEST_ASSERT_TRUE(m.setPreset(1, 2, preset(1, "A")));
  TEST_ASSERT_FALSE(m.catalogComplete(1));
  TEST_ASSERT_TRUE(m.setPreset(1, 2, preset(1, "A again")));  // a repeat replaces
  TEST_ASSERT_FALSE(m.catalogComplete(1));
  TEST_ASSERT_TRUE(m.setPreset(1, 2, preset(2, "B")));
  TEST_ASSERT_TRUE(m.catalogComplete(1));
  TEST_ASSERT_EQUAL_STRING("A again", m.circuit(1)->presets[0].name);
}

void test_catalog_restarts_when_count_changes() {
  PowerModel m;
  m.setPreset(1, 2, preset(1, "A"));
  m.setPreset(1, 2, preset(2, "B"));
  m.setPreset(1, 3, preset(1, "A"));  // a firmware update added one
  TEST_ASSERT_EQUAL(1, m.circuit(1)->presetCount);
  TEST_ASSERT_FALSE(m.catalogComplete(1));
  m.clearCatalog(1);
  TEST_ASSERT_EQUAL(0, m.circuit(1)->presetCount);
  TEST_ASSERT_EQUAL(0, m.circuit(1)->presetExpected);
}

void test_catalog_rejects_oversized_count_and_bad_circuit() {
  PowerModel m;
  TEST_ASSERT_FALSE(m.setPreset(1, kMaxPresets + 1, preset(1, "A")));
  TEST_ASSERT_FALSE(m.setPreset(0, 2, preset(1, "A")));
}

void test_catalog_ignores_entries_past_capacity() {
  PowerModel m;
  for (uint8_t i = 1; i <= kMaxPresets; i++) TEST_ASSERT_TRUE(m.setPreset(1, kMaxPresets, preset(i, "P")));
  TEST_ASSERT_TRUE(m.catalogComplete(1));
  TEST_ASSERT_FALSE(m.setPreset(1, kMaxPresets, preset(99, "extra")));
}

static Param param(const char *name, double value) {
  Param p = {};
  strncpy(p.name, name, sizeof(p.name) - 1);
  p.value = value;
  p.def = 0;
  p.min = 0;
  p.max = 100;
  return p;
}

void test_params_add_and_replace_by_name() {
  PowerModel m;
  TEST_ASSERT_TRUE(m.setParam(1, param("OC_LIMIT_A", 40)));
  TEST_ASSERT_TRUE(m.setParam(1, param("BATT_PRESET", 0)));
  TEST_ASSERT_TRUE(m.setParam(1, param("OC_LIMIT_A", 35)));
  TEST_ASSERT_EQUAL(2, m.circuit(1)->paramCount);
  TEST_ASSERT_TRUE(m.param(1, "OC_LIMIT_A")->value == 35.0);
  TEST_ASSERT_NULL(m.param(1, "NOPE"));
  TEST_ASSERT_NULL(m.param(4, "OC_LIMIT_A"));
  TEST_ASSERT_FALSE(m.setParam(1, param("", 1)));
  TEST_ASSERT_FALSE(m.setParam(9, param("X", 1)));
}

void test_params_cap_at_max() {
  PowerModel m;
  char name[8];
  for (uint8_t i = 0; i < kMaxParams; i++) {
    snprintf(name, sizeof(name), "P%u", i);
    TEST_ASSERT_TRUE(m.setParam(1, param(name, i)));
  }
  TEST_ASSERT_FALSE(m.setParam(1, param("ONE_TOO_MANY", 1)));
}

void test_lowest_soc_across_online_boards() {
  PowerModel m;
  TEST_ASSERT_EQUAL(-1, m.lowestSocPct(0));
  Reading r;
  r.circuit = 1;
  r.socPct = kSocUnknown;  // unconfigured
  m.apply(r, kCan61, 0);
  TEST_ASSERT_EQUAL(-1, m.lowestSocPct(0));
  r.socPct = 64;
  m.apply(r, kCan61, 0);
  TEST_ASSERT_EQUAL(64, m.lowestSocPct(0));
  Reading r2;
  r2.circuit = 2;
  r2.socPct = 41;
  m.apply(r2, kCan62, 0);
  TEST_ASSERT_EQUAL(41, m.lowestSocPct(0));
  // Circuit 2 goes offline: only circuit 1 counts.
  m.apply(r, kCan61, 4000);
  TEST_ASSERT_EQUAL(64, m.lowestSocPct(4000));
  Reading noSoc;
  noSoc.circuit = 2;
  m.apply(noSoc, kCan62, 4000);
  TEST_ASSERT_EQUAL(41, m.lowestSocPct(4000));
}

void test_has_flag() {
  CircuitState c;
  c.flags = kFlagLoadOn | kFlagUnconfigured;
  TEST_ASSERT_TRUE(hasFlag(c, kFlagUnconfigured));
  TEST_ASSERT_FALSE(hasFlag(c, kFlagCutoff));
  TEST_ASSERT_EQUAL_STRING("LiFePO4", chemistryName(Chemistry::kLiFePO4));
  TEST_ASSERT_EQUAL_STRING("LiPo", chemistryName(Chemistry::kLiPo));
  TEST_ASSERT_EQUAL_STRING("Li-ion", chemistryName(Chemistry::kLiIon));
  TEST_ASSERT_EQUAL_STRING("unknown", chemistryName(Chemistry::kUnknown));
}

// CAPACITY_LEARNED is bit 9; it marks a capacity only when one is reported.
void test_capacity_learned() {
  CircuitState c;
  TEST_ASSERT_EQUAL_HEX16(0x0200, kFlagCapacityLearned);
  c.flags = kFlagCapacityLearned;
  c.capacityMah = 9600;
  TEST_ASSERT_TRUE(capacityLearned(c));
  c.capacityMah = 0;
  TEST_ASSERT_FALSE(capacityLearned(c));
  c.capacityMah = kAbsent;
  TEST_ASSERT_FALSE(capacityLearned(c));
  c.flags = kFlagLoadOn;
  c.capacityMah = 9600;
  TEST_ASSERT_FALSE(capacityLearned(c));
}


static Param intParam(const char *name, double v) {
  Param p = {};
  strcpy(p.name, name);
  p.value = v;
  return p;
}

void test_board_node_id_from_parameter_or_default() {
  PowerModel m;
  Reading r;
  r.circuit = 2;
  m.apply(r, kSerial1, 10);
  TEST_ASSERT_EQUAL(62, m.boardNodeId(2));        // 60 + circuit
  m.setParam(2, intParam("CAN_NODE_ID", 0));
  TEST_ASSERT_EQUAL(62, m.boardNodeId(2));        // 0 means the default
  m.setParam(2, intParam("CAN_NODE_ID", 40));
  TEST_ASSERT_EQUAL(40, m.boardNodeId(2));
  TEST_ASSERT_EQUAL(0, m.boardNodeId(3));
  // Seen on the bus, with the parameter unknown: that node.
  r.circuit = 1;
  m.apply(r, {LinkType::kCan, 70}, 10);
  TEST_ASSERT_EQUAL(70, m.boardNodeId(1));
}

void test_node_id_clashes() {
  PowerModel m;
  Reading r;
  r.circuit = 1;
  m.apply(r, kCan61, 10);
  // Circuit 2 not seen yet: only Amidala's own ID can clash.
  TEST_ASSERT_NULL(m.nodeIdClash(1, 62, 10));
  TEST_ASSERT_EQUAL_STRING("Amidala uses that node ID", m.nodeIdClash(1, 10, 10));
  TEST_ASSERT_NULL(m.nodeIdClash(1, 10, 0));      // Amidala not on the bus
  r.circuit = 2;
  m.apply(r, kCan62, 10);
  TEST_ASSERT_EQUAL_STRING("the other power board uses that node ID", m.nodeIdClash(1, 62, 10));
  TEST_ASSERT_EQUAL_STRING("the other power board uses that node ID", m.nodeIdClash(2, 61, 10));
  TEST_ASSERT_NULL(m.nodeIdClash(1, 0, 10));      // back to its own default, 61
  TEST_ASSERT_NULL(m.nodeIdClash(1, 61, 10));
  TEST_ASSERT_NULL(m.nodeIdClash(1, 126, 10));    // out of range: the board refuses it
  TEST_ASSERT_NULL(m.nodeIdClash(3, 5, 10));
  // Amidala's own ID against the boards.
  TEST_ASSERT_EQUAL(1, m.circuitUsingNode(61));
  TEST_ASSERT_EQUAL(2, m.circuitUsingNode(62));
  TEST_ASSERT_EQUAL(0, m.circuitUsingNode(10));
}

void test_begin_and_end_params() {
  PowerModel m;
  m.setParam(1, intParam("OC_LIMIT_A", 40));
  m.endParams(1);
  TEST_ASSERT_TRUE(m.circuit(1)->paramsComplete);
  m.beginParams(1);
  TEST_ASSERT_FALSE(m.circuit(1)->paramsComplete);
  TEST_ASSERT_EQUAL(0, m.circuit(1)->paramCount);
  m.beginParams(9);  // ignored
  m.endParams(9);
}

void test_conflict_survives_zero_deadline_and_millis_rollover() {
  // Clash when nowMs + kOfflineMs wraps to exactly 0 (0xFFFFF448u).
  {
    PowerModel m;
    Reading r;
    r.circuit = 1;
    const uint32_t clashStart = (uint32_t)(0u - kOfflineMs);
    m.apply(r, kCan61, clashStart - 10);
    m.apply(r, kCan62, clashStart);
    TEST_ASSERT_TRUE(m.conflict(1, clashStart));
    TEST_ASSERT_TRUE(m.conflict(1, 0xFFFFFFFFu));
    TEST_ASSERT_FALSE(m.conflict(1, 0x00000000u));
  }

  // Clash across UINT32_MAX rollover, and verify it does not resurrect 25 days later.
  {
    PowerModel m;
    Reading r;
    r.circuit = 2;
    m.apply(r, kSerial1, 0xFFFFFF00u);
    m.apply(r, kSerial2, 0xFFFFFF80u);
    TEST_ASSERT_TRUE(m.conflict(2, 0x00000100u));
    TEST_ASSERT_FALSE(m.conflict(2, 0x00000B38u));  // +3000 ms from 0xFFFFFF80u

    // Continue normal traffic long after (~25 days); old conflict must stay cleared.
    m.apply(r, kSerial2, 0x00001000u);
    TEST_ASSERT_FALSE(m.conflict(2, 0x80000000u));
  }
}

void test_time_zero_expires_across_rollover() {
  PowerModel m;
  Reading r;
  r.circuit = 1;
  m.apply(r, kCan61, 0u);
  TEST_ASSERT_TRUE(m.online(1, 0u));
  TEST_ASSERT_TRUE(m.online(1, 2999u));
  TEST_ASSERT_FALSE(m.online(1, 3500u));

  // Touch near UINT32_MAX, wrap past 0 -> stays online, then expires normally.
  m.apply(r, kSerial1, 0xFFFFFF00u);
  TEST_ASSERT_TRUE(m.online(1, 0u));
  TEST_ASSERT_TRUE(m.online(1, 0x00000500u));
  TEST_ASSERT_FALSE(m.online(1, 0x00002000u));
}

int main(int, char **) {
  UNITY_BEGIN();
  RUN_TEST(test_flag_helpers_decode_cutoff_reason);
  RUN_TEST(test_event_names_round_trip_and_unknown_codes);
  RUN_TEST(test_invalid_circuit_or_link_is_ignored);
  RUN_TEST(test_apply_updates_only_present_fields);
  RUN_TEST(test_flags_are_masked_to_16_bits);
  RUN_TEST(test_preset_change_without_name_clears_old_name);
  RUN_TEST(test_long_preset_name_is_truncated_safely);
  RUN_TEST(test_offline_after_three_seconds_without_data);
  RUN_TEST(test_time_zero_still_counts_as_seen);
  RUN_TEST(test_online_survives_millis_wraparound);
  RUN_TEST(test_preferred_link_is_can_then_serial);
  RUN_TEST(test_two_boards_claiming_one_circuit_is_a_conflict);
  RUN_TEST(test_same_board_on_both_links_is_not_a_conflict);
  RUN_TEST(test_a_board_moving_node_after_going_offline_is_not_a_conflict);
  RUN_TEST(test_serial_slot_conflict);
  RUN_TEST(test_event_log_keeps_newest_sixteen);
  RUN_TEST(test_same_event_over_both_links_is_kept_once);
  RUN_TEST(test_events_mark_the_circuit_seen);
  RUN_TEST(test_catalog_completes_when_count_reached);
  RUN_TEST(test_catalog_restarts_when_count_changes);
  RUN_TEST(test_catalog_rejects_oversized_count_and_bad_circuit);
  RUN_TEST(test_catalog_ignores_entries_past_capacity);
  RUN_TEST(test_params_add_and_replace_by_name);
  RUN_TEST(test_params_cap_at_max);
  RUN_TEST(test_lowest_soc_across_online_boards);
  RUN_TEST(test_has_flag);
  RUN_TEST(test_capacity_learned);
  RUN_TEST(test_board_node_id_from_parameter_or_default);
  RUN_TEST(test_node_id_clashes);
  RUN_TEST(test_begin_and_end_params);
  RUN_TEST(test_conflict_survives_zero_deadline_and_millis_rollover);
  RUN_TEST(test_time_zero_expires_across_rollover);
  return UNITY_END();
}
