// test_power_system.cpp
// Tests for include/power_system.h -- that what the links deliver reaches
// both the model and the safety policy, and that tick() applies the
// per-circuit "powers" settings live.

#include "power/power_system.h"
#include <unity.h>

using namespace dps;

void setUp(void) {}
void tearDown(void) {}

static const LinkRef kCan61 = {LinkType::kCan, 61};
static const LinkRef kSerial1 = {LinkType::kSerial, 1};
static const DomeParkStatus kParkable = {true, false};

void test_flags_in_a_reading_reach_the_policy() {
  PowerSystem sys;
  Reading r;
  r.circuit = 2;
  r.flags = kFlagCutoff | (1u << 12);
  sys.ingest(r, kCan61, 100);
  TEST_ASSERT_EQUAL(r.flags, sys.model().circuit(2)->flags);
  PolicyActions a = sys.tick(100, 15, 15, kParkable);
  TEST_ASSERT_TRUE(a.stopDrive);
  TEST_ASSERT_TRUE(a.stopDome);
}

void test_reading_without_flags_or_bad_circuit_doesnt_trigger() {
  PowerSystem sys;
  Reading r;
  r.circuit = 1;
  r.voutMv = 23000;
  sys.ingest(r, kCan61, 100);
  Reading bad;
  bad.circuit = 9;
  bad.flags = kFlagCutoff;
  sys.ingest(bad, kCan61, 100);
  TEST_ASSERT_FALSE(sys.tick(100, 15, 15, kParkable).any());
}

void test_events_reach_model_and_policy_once() {
  PowerSystem sys;
  TEST_ASSERT_TRUE(sys.ingestEvent(1, kEventLowBattCritical, 30, kCan61, 0));
  TEST_ASSERT_FALSE(sys.ingestEvent(1, kEventLowBattCritical, 30, kSerial1, 100));
  TEST_ASSERT_FALSE(sys.ingestEvent(0, kEventBoot, 0, kCan61, 0));
  TEST_ASSERT_EQUAL(1, sys.model().circuit(1)->eventCount);
  TEST_ASSERT_EQUAL(30000, sys.policy().countdownRemainingMs(1, 0));
  TEST_ASSERT_TRUE(sys.tick(0, 15, 15, kParkable).stopDrive);
}

void test_countdown_param_becomes_the_policy_hint() {
  PowerSystem sys;
  Param p = {};
  strcpy(p.name, "LOWBATT_COUNTDOWN_S");
  p.value = 60;
  sys.ingestParam(2, p);
  TEST_ASSERT_TRUE(sys.model().param(2, "LOWBATT_COUNTDOWN_S")->value == 60.0);
  Reading r;
  r.circuit = 2;
  r.flags = kFlagLowBattCritical;
  sys.ingest(r, kCan61, 1000);
  TEST_ASSERT_EQUAL(60000, sys.policy().countdownRemainingMs(2, 1000));
}

void test_out_of_range_countdown_param_is_not_a_hint() {
  PowerSystem sys;
  Param p = {};
  strcpy(p.name, "LOWBATT_COUNTDOWN_S");
  p.value = 0;
  sys.ingestParam(1, p);
  Param other = {};
  strcpy(other.name, "OC_LIMIT_A");
  other.value = 40;
  sys.ingestParam(1, other);
  sys.ingestParam(5, other);  // invalid circuit: ignored
  Reading r;
  r.circuit = 1;
  r.flags = kFlagLowBattCritical;
  sys.ingest(r, kCan61, 0);
  TEST_ASSERT_EQUAL(PowerSafetyPolicy::kFallbackCountdownS * 1000, sys.policy().countdownRemainingMs(1, 0));
}

void test_presets_reach_the_model() {
  PowerSystem sys;
  Preset p = {};
  p.id = 1;
  sys.ingestPreset(1, 1, p);
  TEST_ASSERT_TRUE(sys.model().catalogComplete(1));
}

void test_powers_settings_apply_live() {
  PowerSystem sys;
  sys.tick(0, kPowersOther, kPowersOther, kParkable);
  sys.ingestEvent(1, kEventOvercurrentCutoff, 50, kCan61, 0);
  TEST_ASSERT_FALSE(sys.tick(0, kPowersOther, kPowersOther, kParkable).any());
  // Changed to foot motors (picked up on the next loop's tick): the next
  // cutoff stops the drive only.
  sys.tick(1000, kPowersDrive, kPowersOther, kParkable);
  sys.ingestEvent(1, kEventLowBattCutoff, 4, kCan61, 2000);
  PolicyActions a = sys.tick(2000, kPowersDrive, kPowersOther, kParkable);
  TEST_ASSERT_TRUE(a.stopDrive);
  TEST_ASSERT_FALSE(a.stopDome);
  TEST_ASSERT_EQUAL(kPowersDrive, sys.policy().powers(1));
}

void test_resume_and_manager_timeouts_run_in_tick() {
  PowerSystem sys;
  sys.ingestEvent(1, kEventHwFault, 0, kCan61, 0);
  sys.tick(0, 15, 15, kParkable);
  TEST_ASSERT_TRUE(sys.policy().active());
  sys.resume();
  TEST_ASSERT_FALSE(sys.policy().active());
  const PowerSystem &c = sys;
  TEST_ASSERT_FALSE(c.manager().busy(1));
  TEST_ASSERT_TRUE(c.model().circuit(1)->everSeen);
}

int main(int, char **) {
  UNITY_BEGIN();
  RUN_TEST(test_flags_in_a_reading_reach_the_policy);
  RUN_TEST(test_reading_without_flags_or_bad_circuit_doesnt_trigger);
  RUN_TEST(test_events_reach_model_and_policy_once);
  RUN_TEST(test_countdown_param_becomes_the_policy_hint);
  RUN_TEST(test_out_of_range_countdown_param_is_not_a_hint);
  RUN_TEST(test_presets_reach_the_model);
  RUN_TEST(test_powers_settings_apply_live);
  RUN_TEST(test_resume_and_manager_timeouts_run_in_tick);
  return UNITY_END();
}
