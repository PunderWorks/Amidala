// test_ota_guard.cpp
// The Wi-Fi update's board check (ota_guard.h): an uploaded image must carry
// exactly one app descriptor, for Amidala, on this board's hardware. Images
// are built here as filler with descriptors copied in, and fed in uneven
// chunks the way the upload arrives.

#include <string.h>
#include <vector>
#include "core/board.h"
#include "core/ota_guard.h"
#include "version.h"
#include <unity.h>

void setUp(void) {}
void tearDown(void) {}

// Ours: Amidala V2 (2.0-2.99), and the descriptors uploads might carry.
PUNDERCAN_APP_DESCRIPTOR(kV2, "com.punderworks.amidala", 2, 0, 99, 1, 5, 0, 0x1234abcd);
PUNDERCAN_APP_DESCRIPTOR(kV2New, "com.punderworks.amidala", 2, 0, 99, 2, 0, 0, 0x55aa55aa);
PUNDERCAN_APP_DESCRIPTOR(kLite, "com.punderworks.amidala", 2, 100, 199, 2, 0, 0, 0x1);
PUNDERCAN_APP_DESCRIPTOR(kV1, "com.punderworks.amidala", 1, 0, 99, 2, 0, 0, 0x2);
PUNDERCAN_APP_DESCRIPTOR(kDps, "com.punderworks.droidpowersense", 1, 0, 9, 1, 2, 0, 0x3);

static std::vector<uint8_t> image(std::initializer_list<const punder_can::AppDescriptor *> descs,
                                  size_t size = 4096) {
    std::vector<uint8_t> img(size);
    for (size_t i = 0; i < size; i++) img[i] = (uint8_t)(i * 7 + 3);
    size_t at = 0x120;  // where an ESP32 image's first data segment starts
    for (const punder_can::AppDescriptor *d : descs) {
        memcpy(&img[at], d, sizeof(*d));
        at += 1024;
    }
    return img;
}

// Feeds it in pieces of `chunk` bytes and returns the verdict.
static const char *check(OtaImageGuard &g, const std::vector<uint8_t> &img, bool force = false,
                         size_t chunk = 333) {
    g.begin(force);
    for (size_t off = 0; off < img.size(); off += chunk)
        g.feed(&img[off], off + chunk <= img.size() ? chunk : img.size() - off);
    return g.verdict();
}

void test_accepts_amidala_for_this_board() {
    OtaImageGuard g(kV2, 0);
    TEST_ASSERT_NULL(check(g, image({&kV2New})));
    TEST_ASSERT_NOT_NULL(g.found());
    TEST_ASSERT_EQUAL(2, g.found()->swMajor);
    // Any chunking, including one byte at a time.
    TEST_ASSERT_NULL(check(g, image({&kV2New}), false, 1));
    TEST_ASSERT_NULL(check(g, image({&kV2New}), false, 4096));
}

void test_refuses_v2_lite_on_v2_and_the_reverse() {
    OtaImageGuard v2(kV2, 0);
    TEST_ASSERT_EQUAL_STRING("This image is for Amidala V2 Lite, and this board is Amidala V2.",
                             check(v2, image({&kLite})));
    OtaImageGuard lite(kLite, 100);
    TEST_ASSERT_EQUAL_STRING("This image is for Amidala V2, and this board is Amidala V2 Lite.",
                             check(lite, image({&kV2New})));
}

void test_refuses_v1_on_v2() {
    OtaImageGuard g(kV2, 0);
    TEST_ASSERT_EQUAL_STRING("This image is for Amidala V1, and this board is Amidala V2.",
                             check(g, image({&kV1})));
}

void test_refuses_another_boards_image_even_with_force() {
    OtaImageGuard g(kV2, 0);
    TEST_ASSERT_EQUAL_STRING("This image is for another board (com.punderworks.droidpowersense), not Amidala.",
                             check(g, image({&kDps}), true));
    OtaImageGuard v2(kV2, 0);
    TEST_ASSERT_NOT_NULL(check(v2, image({&kLite}), true));  // wrong hardware: force doesn't help
}

void test_no_descriptor_needs_force() {
    OtaImageGuard g(kV2, 0);
    const char *why = check(g, image({}));
    TEST_ASSERT_NOT_NULL(why);
    TEST_ASSERT_NOT_NULL(strstr(why, "doesn't say which board"));
    TEST_ASSERT_NOT_NULL(strstr(why, "Install anyway"));
    TEST_ASSERT_NULL(g.found());
    TEST_ASSERT_NULL(check(g, image({}), true));
}

void test_two_descriptors_need_force() {
    OtaImageGuard g(kV2, 0);
    TEST_ASSERT_NOT_NULL(strstr(check(g, image({&kV2New, &kV2New})), "more than one board"));
    TEST_ASSERT_NULL(g.found());
    TEST_ASSERT_NULL(check(g, image({&kV2New, &kV2New}), true));
}

void test_begin_starts_over() {
    OtaImageGuard g(kV2, 0);
    TEST_ASSERT_NOT_NULL(check(g, image({&kDps})));
    TEST_ASSERT_NULL(check(g, image({&kV2New})));   // the last upload's descriptor is forgotten
}

void test_board_names() {
    TEST_ASSERT_EQUAL_STRING("Amidala V1", amidalaBoardName(1, 0));
    TEST_ASSERT_EQUAL_STRING("Amidala V2", amidalaBoardName(2, 0));
    TEST_ASSERT_EQUAL_STRING("Amidala V2 Lite", amidalaBoardName(2, 150));
    TEST_ASSERT_NULL(amidalaBoardName(3, 0));
}

// This build's own identity (V1 in env:native): its hardware is in its range,
// and the version text matches the numbers.
PUNDERCAN_APP_DESCRIPTOR(kThisBuild, AMIDALA_NODE_NAME, AMIDALA_HW_MAJOR, AMIDALA_HW_MINOR_MIN,
                         AMIDALA_HW_MINOR_MAX, FIRMWARE_MAJOR, FIRMWARE_MINOR, FIRMWARE_PATCH, 0);

void test_this_build_accepts_its_own_image() {
    TEST_ASSERT_EQUAL(1, AMIDALA_HW_MAJOR);
    TEST_ASSERT_TRUE(kThisBuild.fits(AMIDALA_HW_MAJOR, AMIDALA_HW_MINOR));
    OtaImageGuard g(kThisBuild, AMIDALA_HW_MINOR);
    TEST_ASSERT_NULL(check(g, image({&kThisBuild})));
    TEST_ASSERT_NOT_NULL(check(g, image({&kV2New})));
    char text[16];
    snprintf(text, sizeof(text), "%d.%d.%d", FIRMWARE_MAJOR, FIRMWARE_MINOR, FIRMWARE_PATCH);
    TEST_ASSERT_EQUAL_STRING(text, FIRMWARE_VERSION);
}

int main(int argc, char **argv) {
    (void)argc; (void)argv;
    UNITY_BEGIN();
    RUN_TEST(test_accepts_amidala_for_this_board);
    RUN_TEST(test_refuses_v2_lite_on_v2_and_the_reverse);
    RUN_TEST(test_refuses_v1_on_v2);
    RUN_TEST(test_refuses_another_boards_image_even_with_force);
    RUN_TEST(test_no_descriptor_needs_force);
    RUN_TEST(test_two_descriptors_need_force);
    RUN_TEST(test_begin_starts_over);
    RUN_TEST(test_board_names);
    RUN_TEST(test_this_build_accepts_its_own_image);
    return UNITY_END();
}
