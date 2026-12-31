// test_v1_config_v2.cpp
// A V1 board's config.txt on a V2 board (dropV1PinRoles(), config_file.h).
//
// Regression coverage: V1's pin lines name GPIOs that V2 wires to other
// headers. V2 refused the analog ones at every boot ("pin role rejected") and
// took the servo ones, which turned GP 1-3 into servo outputs.

#include "arduino_mock.h"
#include "config/config.h"
#include "config/config_file.h"
#include <unity.h>
#include <string>

void setUp(void) { SD.reset(); }
void tearDown(void) {}

static std::string configTxt() { return SD.getFile("/config.txt"); }
static void seedFile(const std::string &s) { SD._fs["/config.txt"] = s; }
static bool has(const char *s) { return configTxt().find(s) != std::string::npos; }

static const char *const kV1Pins =
    "pin1role=analog\npin2role=analog\npin3role=servo\npin4role=servo\n"
    "pin5role=servo\npin6role=servo\npin39role=dout\npin40role=hall\n"
    "pin41role=dout\npin42role=dout\npin47role=ppm\n";

// Applies each pin line as config parsing does.
struct PinConsole {
    AmidalaParameters params;
    std::string line, out;
    PinConsole() { memset(&params, 0, sizeof(params)); defaultPinRoles(params.pinRole); }
    void process(char ch, bool) {
        if (ch != '\n') { line += ch; return; }
        for (uint8_t pin : kAssignablePins) {
            char match[16];
            snprintf(match, sizeof(match), "pin%urole=", (unsigned)pin);
            if (line.compare(0, strlen(match), match) != 0) continue;
            PinRoleType role;
            if (!pinRoleFromString(line.c_str() + strlen(match), &role) ||
                !applyPinRoleChange(params.pinRole, pin, role, true).ok)
                out += "rejected ";
        }
        line.clear();
    }
    void print(const char *s) { out += s; }
    void print(int n) { out += std::to_string(n); }
    void println(const char *s) { out += s; out += '\n'; }
};

void test_v1_config_boots_with_v2s_own_pins() {
    seedFile(std::string("#START\nvolumeChA=40\n") + kV1Pins + "#END\n");
    PinConsole c;
    TEST_ASSERT_TRUE(readConfig(c));

    PinRoleType want[kAssignablePinCount];
    defaultPinRoles(want);
    for (uint8_t i = 0; i < kAssignablePinCount; i++)
        TEST_ASSERT_EQUAL_MESSAGE((int)want[i], (int)c.params.pinRole[i], kAssignablePinLabels[i]);
    TEST_ASSERT_TRUE(c.out.find("rejected") == std::string::npos);
    TEST_ASSERT_TRUE(c.out.find("removed 11 V1 pin settings") != std::string::npos);
    TEST_ASSERT_EQUAL_STRING("#START\nvolumeChA=40\n#END\n", configTxt().c_str());

    // The next boot has nothing to do and says nothing.
    PinConsole again;
    TEST_ASSERT_TRUE(readConfig(again));
    TEST_ASSERT_EQUAL_STRING("", again.out.c_str());
}

// A file that has already booted a V2 board has V2's lines added to it.
void test_v1_config_already_used_on_v2_keeps_choices_made_there() {
    seedFile(std::string(kV1Pins) + "pin7role=servo\npin15role=dout\npin14role=hall\n");
    TEST_ASSERT_EQUAL(11, dropV1PinRoles());
    TEST_ASSERT_EQUAL_STRING("pin7role=servo\npin15role=dout\npin14role=hall\n", configTxt().c_str());

    // GP 3 was set to PPM and Servo 2 to a digital output on the V2 board.
    seedFile("pin1role=dout\npin3role=servo\npin4role=ppm\npin5role=servo\npin14role=hall\n");
    TEST_ASSERT_EQUAL(2, dropV1PinRoles());
    TEST_ASSERT_EQUAL_STRING("pin1role=dout\npin4role=ppm\npin14role=hall\n", configTxt().c_str());
}

// Before the file has been on a V2 board, even customised V1 roles go.
void test_customised_v1_roles_are_dropped() {
    seedFile("pin2role=dout\r\npin4role=hall\r\npin40role=dout\r\nwifion=y\r\n");
    TEST_ASSERT_EQUAL(3, dropV1PinRoles());
    TEST_ASSERT_EQUAL_STRING("wifion=y\n", configTxt().c_str());
}

void test_v2_config_is_left_alone() {
    const char *v2 = "# pin3role=servo\npin2role=servo\npin1role=servo\npin7role=servo\n"
                     "pin4role=servo\npin5role=servo\npin14role=hall\n";
    seedFile(v2);
    TEST_ASSERT_EQUAL(0, dropV1PinRoles());
    TEST_ASSERT_EQUAL_STRING(v2, configTxt().c_str());
    SD.reset();
    TEST_ASSERT_EQUAL(0, dropV1PinRoles());  // no file
    TEST_ASSERT_FALSE(has("pin"));
}

// A refused role says which header it was.
void test_rejection_names_the_header() {
    PinRoleType roles[kAssignablePinCount];
    defaultPinRoles(roles);
    PinRoleValidationResult r = applyPinRoleChange(roles, 2, PinRoleType::kAnalog, true);
    TEST_ASSERT_FALSE(r.ok);
    char why[96];
    describePinRoleRejection(why, sizeof(why), 2, PinRoleType::kAnalog, r.reason);
    TEST_ASSERT_EQUAL_STRING("Servo 1 can't be analog: not supported by this header's circuit", why);
}

int main(int argc, char **argv) {
    (void)argc; (void)argv;
    UNITY_BEGIN();
    RUN_TEST(test_v1_config_boots_with_v2s_own_pins);
    RUN_TEST(test_v1_config_already_used_on_v2_keeps_choices_made_there);
    RUN_TEST(test_customised_v1_roles_are_dropped);
    RUN_TEST(test_v2_config_is_left_alone);
    RUN_TEST(test_rejection_names_the_header);
    return UNITY_END();
}
