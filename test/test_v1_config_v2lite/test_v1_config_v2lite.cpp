// test_v1_config_v2lite.cpp
// A V1 board's config.txt on a V2 Lite board (dropV1PinRoles(),
// config_file.h). The rules are tested in test_v1_config_v2; this checks that
// Lite's smaller pin pool gets them too.

#include "arduino_mock.h"
#include "config/config_file.h"
#include <unity.h>

void setUp(void) { SD.reset(); }
void tearDown(void) {}

void test_v1_pin_lines_are_dropped() {
    SD._fs["/config.txt"] = "pin1role=analog\npin3role=servo\npin5role=servo\npin47role=ppm\nwifion=y\n";
    TEST_ASSERT_EQUAL(4, dropV1PinRoles());
    TEST_ASSERT_EQUAL_STRING("wifion=y\n", SD.getFile("/config.txt").c_str());
}

int main(int argc, char **argv) {
    (void)argc; (void)argv;
    UNITY_BEGIN();
    RUN_TEST(test_v1_pin_lines_are_dropped);
    return UNITY_END();
}
