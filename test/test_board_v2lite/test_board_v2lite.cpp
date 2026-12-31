// test_board_v2lite.cpp
// The V2 Lite build (-DAMIDALA_BOARD=2 -DAMIDALA_V2_LITE=1, env:native-v2lite):
// its board identity, the reassignable pin pool without the GP headers, its
// defaults, and native audio compiled out.

#include "arduino_mock.h"
#include "config/params.h"
#include "version.h"
#include <unity.h>
#include <string.h>

void setUp(void) {}
void tearDown(void) {}

void test_board_identity() {
    TEST_ASSERT_EQUAL(AMIDALA_BOARD_V2, AMIDALA_BOARD);
    TEST_ASSERT_EQUAL(1, AMIDALA_V2_LITE);
    TEST_ASSERT_EQUAL_STRING("V2 Lite", BOARD_NAME);
    TEST_ASSERT_EQUAL_STRING("2.0", BOARD_REV);
    // The silkscreen counts from 1: main (WCB), RoboClaw, extra.
    TEST_ASSERT_EQUAL_STRING("Serial 1", MAIN_SERIAL_LABEL);
    TEST_ASSERT_EQUAL_STRING("S1", MAIN_SERIAL_TAG);
    TEST_ASSERT_EQUAL_STRING("Serial 2", UART1_SERIAL_LABEL);
    TEST_ASSERT_EQUAL_STRING("S2", UART1_SERIAL_TAG);
    TEST_ASSERT_EQUAL_STRING("Serial 3", UART2_SERIAL_LABEL);
    TEST_ASSERT_EQUAL_STRING("S3", UART2_SERIAL_TAG);
}

void test_hardware_id_is_its_own_range() {
    // V2 Lite's minors (100-199) don't overlap V2's (0-99), so the Wi-Fi
    // update's board check (ota_guard.h) can tell their images apart.
    TEST_ASSERT_EQUAL(2, AMIDALA_HW_MAJOR);
    TEST_ASSERT_EQUAL(100, AMIDALA_HW_MINOR);
    TEST_ASSERT_EQUAL(100, AMIDALA_HW_MINOR_MIN);
    TEST_ASSERT_EQUAL(199, AMIDALA_HW_MINOR_MAX);
}

void test_lite_has_can_but_no_native_audio() {
    TEST_ASSERT_EQUAL(1, AMIDALA_HAS_CAN);
    TEST_ASSERT_EQUAL(0, AMIDALA_HAS_NATIVE_AUDIO);
    // No streaming audio, so the SD card keeps the safe clock.
    TEST_ASSERT_EQUAL_UINT32(SD_SPI_SAFE_HZ, sdClockForAttempt(1));
}

void test_pool_is_the_servo_and_hall_headers() {
    const uint8_t expected[] = {2, 1, 7, 15, 14};
    TEST_ASSERT_EQUAL(5, kAssignablePinCount);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(expected, kAssignablePins, 5);
    TEST_ASSERT_EQUAL_STRING("Servo 1", pinLabelFor(2));
    TEST_ASSERT_EQUAL_STRING("Servo 4", pinLabelFor(15));
    TEST_ASSERT_EQUAL_STRING("Hall", pinLabelFor(14));
    TEST_ASSERT_EQUAL(14, kDefaultHallPin);
}

void test_gp_headers_are_not_offered() {
    // GP 1-3 (GPIO 6, 5, 4) aren't fitted on Lite.
    for (uint8_t pin : {6, 5, 4}) {
        TEST_ASSERT_NULL(pinLabelFor(pin));
        TEST_ASSERT_EQUAL(kAssignablePinCount, pinIndexOf(pin));   // not in the pool
        TEST_ASSERT_FALSE(isRoleValidForPin(pin, PinRoleType::kDout));
    }
}

void test_ppm_goes_on_a_servo_header() {
    // No GP 3 / PPM header, so an RC receiver uses a servo header.
    for (uint8_t pin : {2, 1, 7, 15})
        TEST_ASSERT_TRUE(isRoleValidForPin(pin, PinRoleType::kPpm));
    TEST_ASSERT_FALSE(isRoleValidForPin(14, PinRoleType::kPpm));
    TEST_ASSERT_FALSE(isRoleValidForPin(2, PinRoleType::kAnalog));
}

void test_defaults() {
    PinRoleType roles[kAssignablePinCount];
    defaultPinRoles(roles);
    for (uint8_t i = 0; i < 4; i++) TEST_ASSERT_TRUE(PinRoleType::kServo == roles[i]);
#if DOME_DRIVE == DOME_DRIVE_ROBOCLAW
    TEST_ASSERT_TRUE(PinRoleType::kHall == roles[4]);
#else
    TEST_ASSERT_TRUE(PinRoleType::kDout == roles[4]);
#endif
    // No pin defaults to PPM: there's no dedicated header for it.
    for (uint8_t i = 0; i < kAssignablePinCount; i++)
        TEST_ASSERT_FALSE(PinRoleType::kPpm == roles[i]);
    TEST_ASSERT_EQUAL(2, nthPinWithRole(roles, PinRoleType::kServo, 0));
    TEST_ASSERT_EQUAL(15, nthPinWithRole(roles, PinRoleType::kServo, 3));
}

void test_sanitize_reverts_invalid_role_and_restores_hall() {
    PinRoleType roles[kAssignablePinCount];
    defaultPinRoles(roles);
    roles[0] = PinRoleType::kAnalog;   // Servo 1 can't be analog
    roles[4] = PinRoleType::kDout;     // hall moved away, nothing holds it
    sanitizePinRoles(roles, true);
    TEST_ASSERT_TRUE(PinRoleType::kServo == roles[0]);
    TEST_ASSERT_TRUE(PinRoleType::kHall == roles[pinIndexOf(14)]);
}

int main(int argc, char **argv) {
    (void)argc; (void)argv;
    UNITY_BEGIN();
    RUN_TEST(test_board_identity);
    RUN_TEST(test_hardware_id_is_its_own_range);
    RUN_TEST(test_lite_has_can_but_no_native_audio);
    RUN_TEST(test_pool_is_the_servo_and_hall_headers);
    RUN_TEST(test_gp_headers_are_not_offered);
    RUN_TEST(test_ppm_goes_on_a_servo_header);
    RUN_TEST(test_defaults);
    RUN_TEST(test_sanitize_reverts_invalid_role_and_restores_hall);
    return UNITY_END();
}
