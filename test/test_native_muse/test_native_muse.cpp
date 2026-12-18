// test_native_muse.cpp
// Unit tests for native_muse.h: random sounds from a folder on Amidala's own
// player, at a random interval, never twice in a row, and quiet while busy.

#include <string.h>
#include <initializer_list>
#include "audio/native_muse.h"
#include <unity.h>

// Hands out the numbers it's given, in turn, then repeats the last.
struct Rng {
    uint32_t vals[16] = {};
    int n = 0, next = 0;
    void set(std::initializer_list<uint32_t> v) {
        n = 0;
        next = 0;
        for (uint32_t x : v) vals[n++] = x;
    }
    uint32_t random() {
        if (n == 0) return 0;
        uint32_t v = vals[next < n ? next : n - 1];
        next++;
        return v;
    }
};

// SoundLibrary is ~90 KB: too big for the stack.
static SoundLibrary *gLib = nullptr;

void setUp() {
    if (!gLib) gLib = new SoundLibrary();
    gLib->clear();
    gLib->add("", "beep.mp3", 100);       // 0
    gLib->add("happy", "a.wav", 100);     // 1
    gLib->add("happy", "b.wav", 100);     // 2
    gLib->add("happy", "c.wav", 100);     // 3
    gLib->add("sad", "moan.wav", 100);    // 4
    gLib->finish();
}
void tearDown() {}

static const char *nameOf(int i) { return i >= 0 ? gLib->at((uint16_t)i).name : "(none)"; }

// A muse that's on, 10-20 s, from `folder`, after the first tick at t=0.
static NativeMuse started(const char *folder, Rng &rng) {
    NativeMuse m;
    m.setRange(10, 20);
    m.setFolder(folder);
    m.setOn(true);
    TEST_ASSERT_EQUAL(-1, m.tick(0, false, gLib, rng));  // starts the wait
    return m;
}

void test_off_plays_nothing() {
    Rng rng;
    NativeMuse m;
    m.setRange(0, 0);
    for (uint32_t t = 0; t < 100000; t += 1000) TEST_ASSERT_EQUAL(-1, m.tick(t, false, gLib, rng));
    TEST_ASSERT_FALSE(m.on());
}

void test_waits_a_random_interval_between_min_and_max() {
    Rng rng;
    rng.set({3, 0});  // 10 + 3 % 11 = 13 s
    NativeMuse m = started("happy", rng);
    TEST_ASSERT_EQUAL(-1, m.tick(12999, false, gLib, rng));
    TEST_ASSERT_EQUAL(13000, m.waitMs());
    TEST_ASSERT_EQUAL_STRING("a", nameOf(m.tick(13000, false, gLib, rng)));
    TEST_ASSERT_EQUAL(NativeMuse::kNoWait, m.waitMs());  // a new one next time
}

void test_the_interval_stays_within_the_range() {
    Rng rng;
    rng.set({10});  // 10 % 11 = 10 -> 20 s, the max
    NativeMuse m = started("", rng);
    m.tick(1, false, gLib, rng);
    TEST_ASSERT_EQUAL(20000, m.waitMs());
}

void test_min_and_max_the_wrong_way_round_are_swapped() {
    Rng rng;
    rng.set({0});
    NativeMuse m;
    m.setRange(30, 5);
    m.setOn(true);
    m.tick(0, false, gLib, rng);
    m.tick(1, false, gLib, rng);
    TEST_ASSERT_EQUAL(5000, m.waitMs());
}

void test_busy_restarts_the_wait() {
    Rng rng;
    rng.set({0, 0});  // 10 s
    NativeMuse m = started("", rng);
    TEST_ASSERT_EQUAL(-1, m.tick(9000, false, gLib, rng));
    TEST_ASSERT_EQUAL(-1, m.tick(9500, true, gLib, rng));   // a sound plays
    TEST_ASSERT_EQUAL(-1, m.tick(15000, true, gLib, rng));  // ...until 15 s
    TEST_ASSERT_EQUAL(-1, m.tick(24999, false, gLib, rng));
    TEST_ASSERT_TRUE(m.tick(25000, false, gLib, rng) >= 0);  // 10 s after it
}

void test_turning_on_waits_a_full_interval() {
    Rng rng;
    rng.set({0, 0});
    NativeMuse m;
    m.setRange(10, 10);
    TEST_ASSERT_EQUAL(-1, m.tick(50000, false, gLib, rng));  // off
    m.setOn(true);
    TEST_ASSERT_EQUAL(-1, m.tick(60000, false, gLib, rng));
    TEST_ASSERT_EQUAL(-1, m.tick(69999, false, gLib, rng));
    TEST_ASSERT_TRUE(m.tick(70000, false, gLib, rng) >= 0);
    m.setOn(true);  // already on: nothing restarts
    TEST_ASSERT_EQUAL(-1, m.tick(70001, false, gLib, rng));
}

void test_never_the_same_sound_twice_in_a_row() {
    Rng rng;
    rng.set({0, 0});  // always the first candidate
    NativeMuse m;
    m.setRange(0, 0);
    m.setFolder("happy");
    m.setOn(true);
    m.tick(0, false, gLib, rng);
    TEST_ASSERT_EQUAL_STRING("a", nameOf(m.tick(1, false, gLib, rng)));
    TEST_ASSERT_EQUAL_STRING("b", nameOf(m.tick(2, false, gLib, rng)));  // "a" skipped
    TEST_ASSERT_EQUAL_STRING("a", nameOf(m.tick(3, false, gLib, rng)));
}

void test_skipping_the_last_still_reaches_every_other_sound() {
    Rng rng;
    NativeMuse m;
    m.setRange(0, 0);
    m.setFolder("HAPPY");  // case doesn't matter
    m.setOn(true);
    rng.set({0, 1});
    m.tick(0, false, gLib, rng);
    TEST_ASSERT_EQUAL_STRING("b", nameOf(m.tick(1, false, gLib, rng)));
    rng.set({0, 1});  // of a and c (b skipped): c
    TEST_ASSERT_EQUAL_STRING("c", nameOf(m.tick(2, false, gLib, rng)));
}

void test_a_folder_with_one_sound_repeats_it() {
    Rng rng;
    NativeMuse m;
    m.setRange(0, 0);
    m.setFolder("sad");
    m.setOn(true);
    m.tick(0, false, gLib, rng);
    TEST_ASSERT_EQUAL_STRING("moan", nameOf(m.tick(1, false, gLib, rng)));
    TEST_ASSERT_EQUAL_STRING("moan", nameOf(m.tick(2, false, gLib, rng)));
}

void test_no_folder_plays_from_the_whole_library() {
    Rng rng;
    rng.set({0, 4});
    NativeMuse m = started("", rng);
    TEST_ASSERT_EQUAL_STRING("moan", nameOf(m.tick(10000, false, gLib, rng)));
}

void test_a_missing_folder_or_library_plays_nothing_and_waits_again() {
    Rng rng;
    NativeMuse m;
    m.setRange(1, 1);
    m.setFolder("gone");
    m.setOn(true);
    m.tick(0, false, gLib, rng);
    TEST_ASSERT_EQUAL(-1, m.tick(1000, false, gLib, rng));
    TEST_ASSERT_EQUAL(-1, m.tick(1500, false, gLib, rng));  // a new wait began
    m.setFolder("");
    TEST_ASSERT_EQUAL(-1, m.tick(2000, false, nullptr, rng));
    TEST_ASSERT_TRUE(m.tick(3000, false, gLib, rng) >= 0);
}

void test_a_new_range_picks_a_new_interval() {
    Rng rng;
    rng.set({0});
    NativeMuse m = started("", rng);
    m.tick(1, false, gLib, rng);
    TEST_ASSERT_EQUAL(10000, m.waitMs());
    m.setRange(10, 20);  // the same: kept
    TEST_ASSERT_EQUAL(10000, m.waitMs());
    m.setRange(2, 2);
    TEST_ASSERT_EQUAL(NativeMuse::kNoWait, m.waitMs());
    TEST_ASSERT_EQUAL(-1, m.tick(1999, false, gLib, rng));  // 2 s, counted from t=0
    TEST_ASSERT_TRUE(m.tick(2000, false, gLib, rng) >= 0);
}

void test_folder_setting() {
    NativeMuse m;
    m.setFolder("happy");
    TEST_ASSERT_EQUAL_STRING("happy", m.folder());
    m.setFolder(nullptr);
    TEST_ASSERT_EQUAL_STRING("", m.folder());
    char tooLong[NativeMuse::kFolderLen + 1];
    memset(tooLong, 'x', sizeof(tooLong) - 1);
    tooLong[sizeof(tooLong) - 1] = '\0';
    m.setFolder(tooLong);
    TEST_ASSERT_EQUAL_STRING("", m.folder());
}

void test_valid_muse_folders() {
    TEST_ASSERT_TRUE(validMuseFolder(""));
    TEST_ASSERT_TRUE(validMuseFolder("happy"));
    TEST_ASSERT_TRUE(validMuseFolder("R2 chatter, 2"));
    TEST_ASSERT_FALSE(validMuseFolder(nullptr));
    TEST_ASSERT_FALSE(validMuseFolder("a/b"));
    TEST_ASSERT_FALSE(validMuseFolder("say \"hi\""));
    TEST_ASSERT_FALSE(validMuseFolder("back\\slash"));
    TEST_ASSERT_FALSE(validMuseFolder("tab\there"));
    char tooLong[NativeMuse::kFolderLen + 1];
    memset(tooLong, 'x', sizeof(tooLong) - 1);
    tooLong[sizeof(tooLong) - 1] = '\0';
    TEST_ASSERT_FALSE(validMuseFolder(tooLong));
}

int main(int, char **) {
    UNITY_BEGIN();
    RUN_TEST(test_off_plays_nothing);
    RUN_TEST(test_waits_a_random_interval_between_min_and_max);
    RUN_TEST(test_the_interval_stays_within_the_range);
    RUN_TEST(test_min_and_max_the_wrong_way_round_are_swapped);
    RUN_TEST(test_busy_restarts_the_wait);
    RUN_TEST(test_turning_on_waits_a_full_interval);
    RUN_TEST(test_never_the_same_sound_twice_in_a_row);
    RUN_TEST(test_skipping_the_last_still_reaches_every_other_sound);
    RUN_TEST(test_a_folder_with_one_sound_repeats_it);
    RUN_TEST(test_no_folder_plays_from_the_whole_library);
    RUN_TEST(test_a_missing_folder_or_library_plays_nothing_and_waits_again);
    RUN_TEST(test_a_new_range_picks_a_new_interval);
    RUN_TEST(test_folder_setting);
    RUN_TEST(test_valid_muse_folders);
    return UNITY_END();
}
