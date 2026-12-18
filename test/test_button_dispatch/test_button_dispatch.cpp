// test_button_dispatch.cpp
// Tests for include/button_dispatch.h -- the shared long-press timer and
// alt-modifier dispatch used by XBeePocketRemote, BTGamepad, and SnipsRemote
// (issue #204). Previously each of the three hand-rolled its own copy of
// this logic; test_bt_gamepad.cpp's old test_dispatch_* section (a
// hand-duplicated mirror, since BTGamepad itself sits behind BLE headers
// that don't compile natively) covered the same ground -- this is now the
// real coverage against the actual production code, since button_dispatch.h
// has no BLE/Arduino dependency and compiles natively as-is.

#include "arduino_mock.h"
#include "buttons/button_dispatch.h"
#include <unity.h>

void setUp(void) { mock_millis_value = 0; }
void tearDown(void) {}

struct FakeDriver {
    int buttonUpCount[25]   = {0};  // 1-based, index 0 unused
    int altButtonCount[25]  = {0};
    int longButtonCount[25] = {0};

    void noteButtonUp(unsigned num)      { buttonUpCount[num]++; }
    void processAltButton(unsigned num)  { altButtonCount[num]++; }
    void processLongButton(unsigned num) { longButtonCount[num]++; }
    int toggleMuteCount = 0;
    int muteBtnUpCount = 0;
    void toggleMute()    { toggleMuteCount++; }
    void noteMuteBtnUp() { muteBtnUpCount++; }
};

// ---- ButtonLongPress ---------------------------------------------------------

void test_longpress_no_event_when_never_pressed() {
    ButtonLongPress lp;
    auto r = lp.update(false, false, false, 100, 3000);
    TEST_ASSERT_FALSE(r.up);
    TEST_ASSERT_FALSE(r.longUp);
}

void test_longpress_quick_tap_reports_up_no_long() {
    ButtonLongPress lp;
    lp.update(true, false, true, 0, 3000);       // down at t=0
    auto r = lp.update(false, true, false, 100, 3000);  // up at t=100 (short hold)
    TEST_ASSERT_TRUE(r.up);
    TEST_ASSERT_FALSE(r.longUp);
}

void test_longpress_fires_once_after_threshold_while_held() {
    ButtonLongPress lp;
    lp.update(true, false, true, 1, 3000);  // down at t=1 (not 0 -- see note below)
    auto r1 = lp.update(false, false, true, 3002, 3000);  // still held, past threshold
    TEST_ASSERT_TRUE(r1.longUp);

    // Must not fire again on a subsequent tick while still held.
    auto r2 = lp.update(false, false, true, 4000, 3000);
    TEST_ASSERT_FALSE(r2.longUp);
}

void test_longpress_suppresses_trailing_up_after_firing() {
    ButtonLongPress lp;
    lp.update(true, false, true, 1, 3000);
    lp.update(false, false, true, 3002, 3000);  // long-press fires

    auto r = lp.update(false, true, false, 3100, 3000);  // release after long-press
    TEST_ASSERT_FALSE(r.up);  // suppressed
    TEST_ASSERT_FALSE(r.longUp);
}

void test_longpress_released_before_threshold_does_not_fire() {
    ButtonLongPress lp;
    lp.update(true, false, true, 1, 3000);
    auto r = lp.update(false, true, false, 2999, 3000);  // released just under threshold
    TEST_ASSERT_TRUE(r.up);
    TEST_ASSERT_FALSE(r.longUp);
}

void test_longpress_custom_threshold_respected() {
    ButtonLongPress lp;
    lp.update(true, false, true, 1, 500);
    auto r = lp.update(false, false, true, 502, 500);
    TEST_ASSERT_TRUE(r.longUp);
}

void test_longpress_survives_millis_rollover() {
    ButtonLongPress lp;
    lp.update(true, false, true, 0xFFFFFC00u, 3000);
    auto r1 = lp.update(false, false, true, 0xFFFFFC01u, 3000);
    TEST_ASSERT_FALSE(r1.longUp);
    auto r2 = lp.update(false, false, true, 0x000007B8u, 3000);  // +3000 ms (exact boundary)
    TEST_ASSERT_FALSE(r2.longUp);
    auto r3 = lp.update(false, false, true, 0x000007B9u, 3000);  // +3001 ms
    TEST_ASSERT_TRUE(r3.longUp);
    auto r4 = lp.update(false, true, false, 0x00000800u, 3000);  // release after long-press
    TEST_ASSERT_FALSE(r4.up);
    TEST_ASSERT_FALSE(r4.longUp);
}

void test_longpress_starting_at_time_zero_fires() {
    ButtonLongPress lp;
    lp.update(true, false, true, 0, 3000);
    auto r = lp.update(false, false, true, 3001, 3000);
    TEST_ASSERT_TRUE(r.longUp);
}

// ---- dispatchButtonPress ------------------------------------------------------

void test_dispatch_up_with_no_alt_fires_notebuttonup() {
    FakeDriver driver;
    dispatchButtonPress(driver, 3, /*up=*/true, /*longUp=*/false, /*altbtn=*/0, /*altHeld=*/false, /*mutebtn=*/0);
    TEST_ASSERT_EQUAL(1, driver.buttonUpCount[3]);
    TEST_ASSERT_EQUAL(0, driver.altButtonCount[3]);
}

void test_dispatch_up_while_alt_held_routes_to_alt_layer() {
    FakeDriver driver;
    dispatchButtonPress(driver, 2, true, false, /*altbtn=*/1, /*altHeld=*/true, /*mutebtn=*/0);
    TEST_ASSERT_EQUAL(1, driver.altButtonCount[2]);
    TEST_ASSERT_EQUAL(0, driver.buttonUpCount[2]);
}

void test_dispatch_suppresses_the_alt_buttons_own_press() {
    FakeDriver driver;
    // altbtn==num: neither noteButtonUp nor processAltButton should fire.
    dispatchButtonPress(driver, 1, true, false, /*altbtn=*/1, /*altHeld=*/true, /*mutebtn=*/0);
    TEST_ASSERT_EQUAL(0, driver.buttonUpCount[1]);
    TEST_ASSERT_EQUAL(0, driver.altButtonCount[1]);
}

void test_dispatch_long_press_fires_when_alt_not_held() {
    FakeDriver driver;
    dispatchButtonPress(driver, 4, false, /*longUp=*/true, /*altbtn=*/0, /*altHeld=*/false, /*mutebtn=*/0);
    TEST_ASSERT_EQUAL(1, driver.longButtonCount[4]);
}

void test_dispatch_long_press_suppressed_while_alt_held() {
    FakeDriver driver;
    dispatchButtonPress(driver, 4, false, true, /*altbtn=*/1, /*altHeld=*/true, /*mutebtn=*/0);
    TEST_ASSERT_EQUAL(0, driver.longButtonCount[4]);
}

void test_dispatch_long_press_suppressed_for_alt_buttons_own_button() {
    FakeDriver driver;
    dispatchButtonPress(driver, 1, false, true, /*altbtn=*/1, /*altHeld=*/false, /*mutebtn=*/0);
    TEST_ASSERT_EQUAL(0, driver.longButtonCount[1]);
}

void test_dispatch_button_24_supported() {
    // MAX_BUTTONS (issue #204) is 24 -- confirm the dispatch path isn't
    // hardcoded to the old 9-button range.
    FakeDriver driver;
    dispatchButtonPress(driver, 24, true, false, 0, false, /*mutebtn=*/0);
    TEST_ASSERT_EQUAL(1, driver.buttonUpCount[24]);
}

// ---- mute button ---------------------------------------------------------------

// Regression: a single press of the mute button ran its own Press action (a
// volume step) and mute needed a double-press.
void test_dispatch_mute_button_press_toggles_mute_instead_of_its_action() {
    FakeDriver driver;
    dispatchButtonPress(driver, 4, true, false, /*altbtn=*/0, /*altHeld=*/false, /*mutebtn=*/4);
    TEST_ASSERT_EQUAL(1, driver.toggleMuteCount);
    TEST_ASSERT_EQUAL(0, driver.buttonUpCount[4]);
}

void test_dispatch_mute_button_long_press_still_fires() {
    FakeDriver driver;
    dispatchButtonPress(driver, 4, false, true, 0, false, /*mutebtn=*/4);
    TEST_ASSERT_EQUAL(1, driver.longButtonCount[4]);
    TEST_ASSERT_EQUAL(0, driver.toggleMuteCount);
}

void test_dispatch_mute_button_with_alt_held_fires_its_alt_layer() {
    FakeDriver driver;
    dispatchButtonPress(driver, 4, true, false, /*altbtn=*/1, /*altHeld=*/true, /*mutebtn=*/4);
    TEST_ASSERT_EQUAL(1, driver.altButtonCount[4]);
    TEST_ASSERT_EQUAL(0, driver.toggleMuteCount);
}

void test_dispatch_other_buttons_unaffected_by_mute_button() {
    FakeDriver driver;
    dispatchButtonPress(driver, 3, true, false, 0, false, /*mutebtn=*/4);
    TEST_ASSERT_EQUAL(1, driver.buttonUpCount[3]);
    TEST_ASSERT_EQUAL(0, driver.toggleMuteCount);
}

void test_dispatch_mute_on_alt_button_counts_taps_for_double_tap() {
    FakeDriver driver;
    dispatchButtonPress(driver, 1, true, false, /*altbtn=*/1, /*altHeld=*/true, /*mutebtn=*/1);
    TEST_ASSERT_EQUAL(1, driver.muteBtnUpCount);
    TEST_ASSERT_EQUAL(0, driver.toggleMuteCount);
    TEST_ASSERT_EQUAL(0, driver.buttonUpCount[1]);
    TEST_ASSERT_EQUAL(0, driver.altButtonCount[1]);
}

// ---- main -------------------------------------------------------------------

int main(int argc, char **argv) {
    (void)argc; (void)argv;
    UNITY_BEGIN();

    RUN_TEST(test_longpress_no_event_when_never_pressed);
    RUN_TEST(test_longpress_quick_tap_reports_up_no_long);
    RUN_TEST(test_longpress_fires_once_after_threshold_while_held);
    RUN_TEST(test_longpress_suppresses_trailing_up_after_firing);
    RUN_TEST(test_longpress_released_before_threshold_does_not_fire);
    RUN_TEST(test_longpress_custom_threshold_respected);
    RUN_TEST(test_longpress_survives_millis_rollover);
    RUN_TEST(test_longpress_starting_at_time_zero_fires);

    RUN_TEST(test_dispatch_up_with_no_alt_fires_notebuttonup);
    RUN_TEST(test_dispatch_up_while_alt_held_routes_to_alt_layer);
    RUN_TEST(test_dispatch_suppresses_the_alt_buttons_own_press);
    RUN_TEST(test_dispatch_long_press_fires_when_alt_not_held);
    RUN_TEST(test_dispatch_long_press_suppressed_while_alt_held);
    RUN_TEST(test_dispatch_long_press_suppressed_for_alt_buttons_own_button);
    RUN_TEST(test_dispatch_button_24_supported);
    RUN_TEST(test_dispatch_mute_button_press_toggles_mute_instead_of_its_action);
    RUN_TEST(test_dispatch_mute_button_long_press_still_fires);
    RUN_TEST(test_dispatch_mute_button_with_alt_held_fires_its_alt_layer);
    RUN_TEST(test_dispatch_other_buttons_unaffected_by_mute_button);
    RUN_TEST(test_dispatch_mute_on_alt_button_counts_taps_for_double_tap);

    return UNITY_END();
}
