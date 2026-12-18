// test_power_safety_policy.cpp
// Tests for include/power_safety_policy.h -- how Amidala stops the drive and
// parks/stops the dome when a DroidPowerSense board reports low battery or a
// cutoff, depending on what each circuit powers.

#include "power/power_safety_policy.h"
#include <unity.h>

using namespace dps;

void setUp(void) {}
void tearDown(void) {}

static const DomeParkStatus kParkable = {true, false};
static const DomeParkStatus kParkableBusy = {true, true};
static const DomeParkStatus kCantPark = {false, false};

void test_powers_mask_helpers() {
  TEST_ASSERT_TRUE(powersStopDrive(kPowersAmidala));
  TEST_ASSERT_TRUE(powersStopDome(kPowersAmidala));
  TEST_ASSERT_TRUE(powersStopDrive(kPowersDrive));
  TEST_ASSERT_FALSE(powersStopDome(kPowersDrive));
  TEST_ASSERT_FALSE(powersStopDrive(kPowersDome));
  TEST_ASSERT_TRUE(powersStopDome(kPowersDome));
  TEST_ASSERT_FALSE(powersStopDrive(kPowersOther));
  TEST_ASSERT_FALSE(powersStopDome(kPowersOther));
  TEST_ASSERT_FALSE(powersStopDrive(0));
}

void test_defaults_to_powering_everything() {
  PowerSafetyPolicy p;
  TEST_ASSERT_EQUAL(kPowersAll, p.powers(1));
  TEST_ASSERT_EQUAL(kPowersAll, p.powers(2));
  TEST_ASSERT_EQUAL(0, p.powers(3));
  p.setPowers(1, 0xFF);  // unknown bits dropped
  TEST_ASSERT_EQUAL(kPowersAll, p.powers(1));
}

void test_nothing_happens_without_a_trigger() {
  PowerSafetyPolicy p;
  p.onFlags(1, kFlagLoadOn, 100);
  p.onEvent(1, kEventBoot, 0, 100);
  p.onEvent(1, kEventLowBattWarning, 9, 100);
  PolicyActions a = p.tick(100, kParkable);
  TEST_ASSERT_FALSE(a.any());
  TEST_ASSERT_FALSE(p.active());
  TEST_ASSERT_EQUAL((int)PolicyTrigger::kNone, (int)p.lastTrigger());
}

void test_critical_event_stops_drive_and_parks_dome() {
  PowerSafetyPolicy p;
  p.onEvent(2, kEventLowBattCritical, 30, 1000);
  PolicyActions a = p.tick(1000, kParkable);
  TEST_ASSERT_TRUE(a.stopDrive);
  TEST_ASSERT_TRUE(a.parkDome);
  TEST_ASSERT_FALSE(a.stopDome);
  TEST_ASSERT_TRUE(p.active());
  TEST_ASSERT_EQUAL((int)PolicyTrigger::kLowBattCritical, (int)p.lastTrigger());
  TEST_ASSERT_EQUAL(2, p.lastCircuit());
  TEST_ASSERT_EQUAL(30000, p.countdownRemainingMs(2, 1000));
  TEST_ASSERT_EQUAL(-1, p.countdownRemainingMs(1, 1000));

  // Still moving: nothing more. Drive stop is an edge, not repeated.
  a = p.tick(1010, kParkableBusy);
  TEST_ASSERT_FALSE(a.any());
  a = p.tick(5000, kParkableBusy);
  TEST_ASSERT_FALSE(a.any());
  TEST_ASSERT_TRUE(p.domeParking());

  // Arrived: stop and lock the dome.
  a = p.tick(6000, kParkable);
  TEST_ASSERT_TRUE(a.stopDome);
  TEST_ASSERT_TRUE(p.domeStopped());
  a = p.tick(7000, kParkable);
  TEST_ASSERT_FALSE(a.any());
}

void test_dome_stops_before_countdown_even_if_still_moving() {
  PowerSafetyPolicy p;
  p.onEvent(1, kEventLowBattCritical, 10, 0);
  p.tick(0, kParkable);
  p.tick(10, kParkableBusy);
  PolicyActions a = p.tick(6999, kParkableBusy);
  TEST_ASSERT_FALSE(a.stopDome);
  a = p.tick(7000, kParkableBusy);  // 10 s countdown - 3 s margin
  TEST_ASSERT_TRUE(a.stopDome);
}

void test_short_countdown_stops_dome_at_once() {
  PowerSafetyPolicy p;
  p.onEvent(1, kEventLowBattCritical, 3, 500);
  PolicyActions a = p.tick(500, kParkable);
  TEST_ASSERT_TRUE(a.stopDrive);
  TEST_ASSERT_FALSE(a.parkDome);
  TEST_ASSERT_TRUE(a.stopDome);
}

void test_dome_that_cant_park_stops_at_once() {
  PowerSafetyPolicy p;
  p.onEvent(1, kEventLowBattCritical, 30, 0);
  PolicyActions a = p.tick(0, kCantPark);
  TEST_ASSERT_TRUE(a.stopDrive);
  TEST_ASSERT_FALSE(a.parkDome);
  TEST_ASSERT_TRUE(a.stopDome);
}

void test_dome_that_gets_obstructed_while_parking_stops() {
  PowerSafetyPolicy p;
  p.onEvent(1, kEventLowBattCritical, 30, 0);
  p.tick(0, kParkable);
  p.tick(10, kParkableBusy);
  PolicyActions a = p.tick(20, {false, true});
  TEST_ASSERT_TRUE(a.stopDome);
}

void test_park_refused_by_dome_stops_on_next_check() {
  // goToAngle() refused (not homed after all): the dome never reports busy.
  PowerSafetyPolicy p;
  p.onEvent(1, kEventLowBattCritical, 30, 0);
  PolicyActions a = p.tick(0, kParkable);
  TEST_ASSERT_TRUE(a.parkDome);
  a = p.tick(10, kParkable);  // grace tick
  TEST_ASSERT_FALSE(a.stopDome);
  a = p.tick(20, kParkable);
  TEST_ASSERT_TRUE(a.stopDome);
}

void test_critical_flag_without_event_uses_hint_or_fallback() {
  PowerSafetyPolicy p;
  p.onFlags(1, kFlagLoadOn | kFlagLowBattCritical, 1000);
  TEST_ASSERT_EQUAL(PowerSafetyPolicy::kFallbackCountdownS * 1000, p.countdownRemainingMs(1, 1000));

  PowerSafetyPolicy q;
  q.setCountdownHint(2, 45);
  q.onFlags(2, kFlagLowBattCritical, 1000);
  TEST_ASSERT_EQUAL(45000, q.countdownRemainingMs(2, 1000));
  TEST_ASSERT_TRUE(q.tick(1000, kParkable).stopDrive);
}

void test_flag_then_event_never_extends_the_deadline() {
  PowerSafetyPolicy p;
  p.onFlags(1, kFlagLowBattCritical, 1000);         // fallback 5 s
  p.onEvent(1, kEventLowBattCritical, 30, 1010);    // the real 30 s
  TEST_ASSERT_EQUAL(5000, p.countdownRemainingMs(1, 1000));
  // A later report that's sooner does shorten it.
  PowerSafetyPolicy q;
  q.onEvent(1, kEventLowBattCritical, 30, 0);
  q.onEvent(1, kEventLowBattCritical, 10, 1000);
  TEST_ASSERT_EQUAL(11000, q.countdownRemainingMs(1, 0));
}

void test_event_and_flag_for_the_same_critical_act_once() {
  PowerSafetyPolicy p;
  p.onEvent(1, kEventLowBattCritical, 30, 0);
  p.onFlags(1, kFlagLowBattCritical, 5);
  PolicyActions a = p.tick(5, kParkable);
  TEST_ASSERT_TRUE(a.stopDrive);
  a = p.tick(6, kParkable);
  TEST_ASSERT_FALSE(a.stopDrive);
}

void test_recovery_ends_countdown_but_stop_stays_latched() {
  PowerSafetyPolicy p;
  p.onEvent(1, kEventLowBattCritical, 30, 0);
  p.tick(0, kCantPark);
  p.onEvent(1, kEventLowBattRecovered, 8, 2000);
  TEST_ASSERT_EQUAL(-1, p.countdownRemainingMs(1, 2000));
  TEST_ASSERT_TRUE(p.active());
  TEST_ASSERT_TRUE(p.driveStopped());

  PowerSafetyPolicy q;
  q.onFlags(1, kFlagLowBattCritical, 0);
  q.onFlags(1, 0, 100);  // flag falls
  TEST_ASSERT_EQUAL(-1, q.countdownRemainingMs(1, 100));
  TEST_ASSERT_TRUE(q.active());
}

void test_countdown_reads_zero_once_expired() {
  PowerSafetyPolicy p;
  p.onEvent(1, kEventLowBattCritical, 5, 0);
  TEST_ASSERT_EQUAL(0, p.countdownRemainingMs(1, 9000));
  TEST_ASSERT_EQUAL(-1, p.countdownRemainingMs(7, 0));
}

void test_every_cutoff_event_stops_drive_and_dome_at_once() {
  const uint8_t codes[] = {kEventOvercurrentCutoff, kEventLowBattCutoff, kEventCommandCutoff,
                           kEventHwFault, kEventCutoffHeldRegen};
  for (uint8_t code : codes) {
    PowerSafetyPolicy p;
    p.onEvent(1, code, 0, 100);
    PolicyActions a = p.tick(100, kParkable);
    TEST_ASSERT_TRUE_MESSAGE(a.stopDrive, eventName(code));
    TEST_ASSERT_TRUE_MESSAGE(a.stopDome, eventName(code));
    TEST_ASSERT_FALSE_MESSAGE(a.parkDome, eventName(code));
    TEST_ASSERT_EQUAL((int)PolicyTrigger::kCutoff, (int)p.lastTrigger());
  }
}

void test_cutoff_flags_trigger_without_events() {
  const uint16_t flags[] = {kFlagCutoff, kFlagHwFault, kFlagCutoffPendingRegen};
  for (uint16_t f : flags) {
    PowerSafetyPolicy p;
    p.onFlags(2, kFlagLoadOn, 0);
    p.onFlags(2, f, 10);
    PolicyActions a = p.tick(10, kParkable);
    TEST_ASSERT_TRUE(a.stopDrive);
    TEST_ASSERT_TRUE(a.stopDome);
  }
}

void test_board_already_cut_off_when_first_seen_triggers() {
  // Amidala booted after the board cut off: a RESTORE must not wake the
  // motors with whatever they were last told.
  PowerSafetyPolicy p;
  p.onFlags(1, kFlagCutoff | (1u << 12), 0);
  TEST_ASSERT_TRUE(p.tick(0, kParkable).stopDrive);
}

void test_flags_that_stay_set_dont_retrigger() {
  PowerSafetyPolicy p;
  p.onFlags(1, kFlagCutoff, 0);
  p.tick(0, kParkable);
  p.resume();
  p.onFlags(1, kFlagCutoff, 100);
  p.onFlags(1, kFlagCutoff, 200);
  TEST_ASSERT_FALSE(p.tick(200, kParkable).any());
  TEST_ASSERT_FALSE(p.active());
  // Cleared and cut again: triggers.
  p.onFlags(1, kFlagLoadOn, 300);
  p.onFlags(1, kFlagCutoff, 400);
  TEST_ASSERT_TRUE(p.tick(400, kParkable).stopDrive);
}

void test_cutoff_during_park_stops_dome_at_once() {
  PowerSafetyPolicy p;
  p.onEvent(1, kEventLowBattCritical, 30, 0);
  p.tick(0, kParkable);
  p.tick(10, kParkableBusy);
  p.onEvent(1, kEventLowBattCutoff, 4, 20);
  PolicyActions a = p.tick(20, kParkableBusy);
  TEST_ASSERT_TRUE(a.stopDome);
  TEST_ASSERT_FALSE(a.stopDrive);  // already stopped
  TEST_ASSERT_EQUAL((int)PolicyTrigger::kCutoff, (int)p.lastTrigger());
}

void test_cutoff_outranks_a_later_countdown_in_last_trigger() {
  PowerSafetyPolicy p;
  p.onEvent(2, kEventOvercurrentCutoff, 45, 0);
  p.onEvent(1, kEventLowBattCritical, 30, 10);
  TEST_ASSERT_EQUAL((int)PolicyTrigger::kCutoff, (int)p.lastTrigger());
  TEST_ASSERT_EQUAL(2, p.lastCircuit());
}

void test_resume_releases_everything() {
  PowerSafetyPolicy p;
  p.onEvent(1, kEventOvercurrentCutoff, 45, 0);
  p.tick(0, kParkable);
  TEST_ASSERT_TRUE(p.driveStopped());
  TEST_ASSERT_TRUE(p.domeStopped());
  p.resume();
  TEST_ASSERT_FALSE(p.active());
  TEST_ASSERT_FALSE(p.driveStopped());
  TEST_ASSERT_FALSE(p.domeStopped());
  TEST_ASSERT_EQUAL((int)PolicyTrigger::kNone, (int)p.lastTrigger());
  TEST_ASSERT_FALSE(p.tick(10, kParkable).any());
  // A new event after resuming triggers again.
  p.onEvent(1, kEventOvercurrentCutoff, 45, 20);
  TEST_ASSERT_TRUE(p.tick(20, kParkable).stopDrive);
}

// ---- What each circuit powers ------------------------------------------------

void test_other_electronics_only_never_stops_motors() {
  PowerSafetyPolicy p;
  p.setPowers(1, kPowersOther);
  p.onEvent(1, kEventLowBattCritical, 30, 0);
  p.onEvent(1, kEventOvercurrentCutoff, 50, 0);
  p.onFlags(1, kFlagCutoff, 0);
  TEST_ASSERT_FALSE(p.tick(0, kParkable).any());
  TEST_ASSERT_FALSE(p.active());
  // The countdown is still tracked for the page.
  TEST_ASSERT_EQUAL(30000, p.countdownRemainingMs(1, 0));
}

void test_nothing_ticked_behaves_like_other() {
  PowerSafetyPolicy p;
  p.setPowers(2, 0);
  p.onEvent(2, kEventOvercurrentCutoff, 50, 0);
  TEST_ASSERT_FALSE(p.tick(0, kParkable).any());
}

void test_foot_motors_only_stops_drive_not_dome() {
  PowerSafetyPolicy p;
  p.setPowers(1, kPowersDrive);
  p.onEvent(1, kEventLowBattCritical, 30, 0);
  PolicyActions a = p.tick(0, kParkable);
  TEST_ASSERT_TRUE(a.stopDrive);
  TEST_ASSERT_FALSE(a.parkDome);
  TEST_ASSERT_FALSE(a.stopDome);
  p.onEvent(1, kEventLowBattCutoff, 4, 30000);
  a = p.tick(30000, kParkable);
  TEST_ASSERT_FALSE(a.stopDome);
}

void test_dome_motor_only_parks_dome_not_drive() {
  PowerSafetyPolicy p;
  p.setPowers(2, kPowersDome);
  p.onEvent(2, kEventLowBattCritical, 30, 0);
  PolicyActions a = p.tick(0, kParkable);
  TEST_ASSERT_FALSE(a.stopDrive);
  TEST_ASSERT_TRUE(a.parkDome);
}

void test_amidala_powered_circuit_stops_everything() {
  PowerSafetyPolicy p;
  p.setPowers(1, kPowersAmidala);
  p.onEvent(1, kEventLowBattCritical, 30, 0);
  PolicyActions a = p.tick(0, kParkable);
  TEST_ASSERT_TRUE(a.stopDrive);
  TEST_ASSERT_TRUE(a.parkDome);
}

void test_two_circuit_droid_amidala_on_one_motors_on_two() {
  // Circuit 1: Amidala + body/dome electronics. Circuit 2: feet + dome motor.
  PowerSafetyPolicy p;
  p.setPowers(1, kPowersAmidala | kPowersOther);
  p.setPowers(2, kPowersDrive | kPowersDome);

  // Circuit 1 critical: Amidala is about to go dark, so stop and park.
  p.onEvent(1, kEventLowBattCritical, 30, 0);
  PolicyActions a = p.tick(0, kParkable);
  TEST_ASSERT_TRUE(a.stopDrive);
  TEST_ASSERT_TRUE(a.parkDome);
  p.resume();

  // Circuit 2 overcurrent: the motors lost power; stop both.
  p.onEvent(2, kEventOvercurrentCutoff, 52, 1000);
  a = p.tick(1000, kParkable);
  TEST_ASSERT_TRUE(a.stopDrive);
  TEST_ASSERT_TRUE(a.stopDome);
}

void test_invalid_circuits_are_ignored() {
  PowerSafetyPolicy p;
  p.setPowers(0, kPowersAll);
  p.setCountdownHint(3, 10);
  p.onFlags(3, kFlagCutoff, 0);
  p.onEvent(0, kEventOvercurrentCutoff, 1, 0);
  TEST_ASSERT_FALSE(p.tick(0, kParkable).any());
}

void test_countdown_latches_zero_past_rollover_and_25_days() {
  PowerSafetyPolicy p;
  // Critical 10s countdown starting near UINT32_MAX -> deadline wraps past 0.
  p.onEvent(1, kEventLowBattCritical, 10, 0xFFFFF000u);
  p.tick(0xFFFFF000u, kParkable);
  TEST_ASSERT_EQUAL(10000, p.countdownRemainingMs(1, 0xFFFFF000u));

  // Cross UINT32_MAX cleanly: 4096 ms elapsed -> 5904 ms remaining.
  TEST_ASSERT_EQUAL(5904, p.countdownRemainingMs(1, 0u));

  // Past deadline: tick() latches criticalExpired and countdown stays 0.
  uint32_t expiredAt = 0xFFFFF000u + 15000u;
  p.tick(expiredAt, kParkable);
  TEST_ASSERT_EQUAL(0, p.countdownRemainingMs(1, expiredAt));

  // Advance > 24.85 days (+ 0x90000000u): signed subtraction alone would flip
  // positive again, so latched criticalExpired must keep it at 0.
  uint32_t wayLater = expiredAt + 0x90000000u;
  TEST_ASSERT_EQUAL(0, p.countdownRemainingMs(1, wayLater));

  // A repeated critical event while already expired must not revive countdown.
  p.onEvent(1, kEventLowBattCritical, 5, wayLater);
  TEST_ASSERT_EQUAL(0, p.countdownRemainingMs(1, wayLater));

  // Recovery clears criticalActive/criticalExpired back to -1.
  p.onEvent(1, kEventLowBattRecovered, 0, wayLater + 100u);
  TEST_ASSERT_EQUAL(-1, p.countdownRemainingMs(1, wayLater + 100u));
}

int main(int, char **) {
  UNITY_BEGIN();
  RUN_TEST(test_powers_mask_helpers);
  RUN_TEST(test_defaults_to_powering_everything);
  RUN_TEST(test_nothing_happens_without_a_trigger);
  RUN_TEST(test_critical_event_stops_drive_and_parks_dome);
  RUN_TEST(test_dome_stops_before_countdown_even_if_still_moving);
  RUN_TEST(test_short_countdown_stops_dome_at_once);
  RUN_TEST(test_dome_that_cant_park_stops_at_once);
  RUN_TEST(test_dome_that_gets_obstructed_while_parking_stops);
  RUN_TEST(test_park_refused_by_dome_stops_on_next_check);
  RUN_TEST(test_critical_flag_without_event_uses_hint_or_fallback);
  RUN_TEST(test_flag_then_event_never_extends_the_deadline);
  RUN_TEST(test_event_and_flag_for_the_same_critical_act_once);
  RUN_TEST(test_recovery_ends_countdown_but_stop_stays_latched);
  RUN_TEST(test_countdown_reads_zero_once_expired);
  RUN_TEST(test_every_cutoff_event_stops_drive_and_dome_at_once);
  RUN_TEST(test_cutoff_flags_trigger_without_events);
  RUN_TEST(test_board_already_cut_off_when_first_seen_triggers);
  RUN_TEST(test_flags_that_stay_set_dont_retrigger);
  RUN_TEST(test_cutoff_during_park_stops_dome_at_once);
  RUN_TEST(test_cutoff_outranks_a_later_countdown_in_last_trigger);
  RUN_TEST(test_resume_releases_everything);
  RUN_TEST(test_other_electronics_only_never_stops_motors);
  RUN_TEST(test_nothing_ticked_behaves_like_other);
  RUN_TEST(test_foot_motors_only_stops_drive_not_dome);
  RUN_TEST(test_dome_motor_only_parks_dome_not_drive);
  RUN_TEST(test_amidala_powered_circuit_stops_everything);
  RUN_TEST(test_two_circuit_droid_amidala_on_one_motors_on_two);
  RUN_TEST(test_invalid_circuits_are_ignored);
  RUN_TEST(test_countdown_latches_zero_past_rollover_and_25_days);
  return UNITY_END();
}
