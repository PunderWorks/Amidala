// Tests for include/servo_channels.h: which servo outputs the drive and dome
// own, for every DRIVE_SYSTEM and DOME_DRIVE.
#include <unity.h>
#include <initializer_list>

#include "servos/servo_channels.h"

using namespace servo_channels;

void setUp() {}
void tearDown() {}

static const int kDrives[] = {DRIVE_SYSTEM_PWM, DRIVE_SYSTEM_SABER, DRIVE_SYSTEM_ROBOTEQ_PWM,
                              DRIVE_SYSTEM_ROBOTEQ_SERIAL, DRIVE_SYSTEM_ROBOTEQ_PWM_SERIAL};
static const int kDomes[] = {DOME_DRIVE_SABER, DOME_DRIVE_PWM, DOME_DRIVE_ROBOCLAW};

// The channels AmidalaController::setup() hands each drive's constructor.
void test_pwm_drives_own_left_right_and_throttle() {
  for (int drive : {DRIVE_SYSTEM_PWM, DRIVE_SYSTEM_ROBOTEQ_PWM}) {
    Channels c = forBuild(drive, DOME_DRIVE_ROBOCLAW);
    TEST_ASSERT_EQUAL(1, c.driveLeft);
    TEST_ASSERT_EQUAL(0, c.driveRight);
    TEST_ASSERT_EQUAL(2, c.driveThrottle);
  }
  Channels c = forBuild(DRIVE_SYSTEM_ROBOTEQ_PWM_SERIAL, DOME_DRIVE_ROBOCLAW);
  TEST_ASSERT_EQUAL(1, c.driveLeft);
  TEST_ASSERT_EQUAL(0, c.driveRight);
  TEST_ASSERT_EQUAL(4, c.driveThrottle);
}

// Regression: emergencyStop() used to centre channels 0 and 1 on every
// build, and domeEmergencyStop() channel 3 on a Sabertooth dome too. On a
// serial drive or dome those outputs are someone else's servos.
void test_serial_drives_and_domes_own_no_channel() {
  for (int drive : {DRIVE_SYSTEM_SABER, DRIVE_SYSTEM_ROBOTEQ_SERIAL}) {
    for (int dome : {DOME_DRIVE_SABER, DOME_DRIVE_ROBOCLAW}) {
      Channels c = forBuild(drive, dome);
      uint8_t out[3];
      TEST_ASSERT_EQUAL(0, motorChannels(c, out));
      for (int ch = 0; ch < 8; ch++) TEST_ASSERT_TRUE(isFree(c, ch));
    }
  }
  // No drive or dome at all.
  Channels none = forBuild(0, 0);
  for (int ch = 0; ch < 8; ch++) TEST_ASSERT_TRUE(isFree(none, ch));
}

void test_only_a_pwm_dome_owns_channel_3() {
  for (int drive : kDrives) {
    TEST_ASSERT_EQUAL(3, forBuild(drive, DOME_DRIVE_PWM).dome);
    TEST_ASSERT_EQUAL(kNone, forBuild(drive, DOME_DRIVE_SABER).dome);
    TEST_ASSERT_EQUAL(kNone, forBuild(drive, DOME_DRIVE_ROBOCLAW).dome);
  }
}

// What a stop centres: the motors, never the throttle input.
void test_motor_channels_leave_out_the_throttle() {
  uint8_t out[3];
  TEST_ASSERT_EQUAL(3, motorChannels(forBuild(DRIVE_SYSTEM_PWM, DOME_DRIVE_PWM), out));
  TEST_ASSERT_EQUAL(1, out[0]);
  TEST_ASSERT_EQUAL(0, out[1]);
  TEST_ASSERT_EQUAL(3, out[2]);
  TEST_ASSERT_EQUAL(2, motorChannels(forBuild(DRIVE_SYSTEM_ROBOTEQ_PWM_SERIAL, DOME_DRIVE_ROBOCLAW), out));
  TEST_ASSERT_EQUAL(1, out[0]);
  TEST_ASSERT_EQUAL(0, out[1]);
  TEST_ASSERT_EQUAL(1, motorChannels(forBuild(DRIVE_SYSTEM_SABER, DOME_DRIVE_PWM), out));
  TEST_ASSERT_EQUAL(3, out[0]);
}

// Every combination: no channel has two owners, and the owners are where
// forBuild() says.
void test_every_build_has_distinct_owners() {
  for (int drive : kDrives) {
    for (int dome : kDomes) {
      Channels c = forBuild(drive, dome);
      int owned = 0;
      for (int ch = 0; ch < 8; ch++)
        if (!isFree(c, ch)) owned++;
      int expected = (c.driveLeft != kNone) + (c.driveRight != kNone) + (c.driveThrottle != kNone) +
                     (c.dome != kNone);
      TEST_ASSERT_EQUAL(expected, owned);
      if (c.driveLeft != kNone) TEST_ASSERT_EQUAL((int)Owner::kDriveLeft, (int)ownerOf(c, c.driveLeft));
      if (c.driveThrottle != kNone) TEST_ASSERT_EQUAL((int)Owner::kDriveThrottle, (int)ownerOf(c, c.driveThrottle));
      if (c.dome != kNone) TEST_ASSERT_EQUAL((int)Owner::kDome, (int)ownerOf(c, c.dome));
    }
  }
}

void test_labels_and_out_of_range_channels() {
  TEST_ASSERT_EQUAL_STRING("Drive left", label(Owner::kDriveLeft));
  TEST_ASSERT_EQUAL_STRING("Drive right", label(Owner::kDriveRight));
  TEST_ASSERT_EQUAL_STRING("Drive throttle", label(Owner::kDriveThrottle));
  TEST_ASSERT_EQUAL_STRING("Dome", label(Owner::kDome));
  TEST_ASSERT_EQUAL_STRING("", label(Owner::kFree));
  Channels c = forBuild(DRIVE_SYSTEM_PWM, DOME_DRIVE_PWM);
  TEST_ASSERT_TRUE(isFree(c, -1));
  TEST_ASSERT_TRUE(isFree(c, 7));
}

// This native build (drive_config.h's defaults) is the one build() reports.
void test_build_matches_the_compiled_drive_and_dome() {
  Channels b = build(), f = forBuild(DRIVE_SYSTEM, DOME_DRIVE);
  TEST_ASSERT_EQUAL(f.driveLeft, b.driveLeft);
  TEST_ASSERT_EQUAL(f.driveRight, b.driveRight);
  TEST_ASSERT_EQUAL(f.driveThrottle, b.driveThrottle);
  TEST_ASSERT_EQUAL(f.dome, b.dome);
}

int main(int, char **) {
  UNITY_BEGIN();
  RUN_TEST(test_pwm_drives_own_left_right_and_throttle);
  RUN_TEST(test_serial_drives_and_domes_own_no_channel);
  RUN_TEST(test_only_a_pwm_dome_owns_channel_3);
  RUN_TEST(test_motor_channels_leave_out_the_throttle);
  RUN_TEST(test_every_build_has_distinct_owners);
  RUN_TEST(test_labels_and_out_of_range_channels);
  RUN_TEST(test_build_matches_the_compiled_drive_and_dome);
  return UNITY_END();
}
