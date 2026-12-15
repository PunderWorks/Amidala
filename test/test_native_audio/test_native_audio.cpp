// test_native_audio.cpp
// Unit tests for native_audio.h: Amidala's own player as an AudioBackend.
// One sound at a time with a short queue, "play now" interrupting, folder
// references picking a random sound, volume and mute. NativeAudio runs
// against FakePlayer, which records every call and decides when a sound ends.

#include <string>
#include <vector>
#include "native_audio.h"
#include <unity.h>

struct FakePlayer : NativePlayerPort {
    bool isPlaying = false;
    bool failNext = false;
    uint32_t rnd = 0;
    std::vector<std::string> started;
    int stops = 0;
    std::vector<int> volumes;

    bool start(const char *path) override {
        if (failNext) {
            failNext = false;
            isPlaying = false;
            return false;
        }
        started.push_back(path);
        isPlaying = true;
        return true;
    }
    void stop() override {
        stops++;
        isPlaying = false;
    }
    bool playing() override { return isPlaying; }
    void setVolume(uint8_t p) override { volumes.push_back(p); }
    uint32_t random() override { return rnd; }
};

// SoundLibrary is ~90 KB: too big for the stack.
static SoundLibrary *gLib = nullptr;

struct Rig {
    FakePlayer port;
    NativeAudio audio{port};
    Rig() {
        audio.setLibrary(gLib);
        audio.setInitialVolume(60);
        audio.begin();
    }
    void finish() {  // the playing sound ends
        port.isPlaying = false;
        audio.process();
    }
};

void setUp() {
    if (!gLib) gLib = new SoundLibrary();
    gLib->clear();
    gLib->add("", "beep.mp3", 100);
    gLib->add("", "scream.wav", 100);
    gLib->add("happy", "a.wav", 100);
    gLib->add("happy", "b.wav", 100);
    gLib->finish();
}
void tearDown() {}

void test_begin_sets_the_volume() {
    Rig r;
    TEST_ASSERT_EQUAL(1, (int)r.port.volumes.size());
    TEST_ASSERT_EQUAL(60, r.port.volumes[0]);
    TEST_ASSERT_EQUAL(60, r.audio.volume(kWheelVoice));
}

void test_play_starts_a_sound_by_name() {
    Rig r;
    TEST_ASSERT_EQUAL(NativeAudio::kPlaying, r.audio.play("beep", false));
    TEST_ASSERT_EQUAL_STRING("/sounds/beep.mp3", r.port.started[0].c_str());
    TEST_ASSERT_EQUAL_STRING("/sounds/beep.mp3", r.audio.current());
    TEST_ASSERT_EQUAL(NativeAudio::kPlaying, r.audio.play("happy/b", true));
    TEST_ASSERT_EQUAL_STRING("/sounds/happy/b.wav", r.port.started[1].c_str());
}

// A folder is a random sound from it, picked when it's asked for.
void test_a_folder_plays_a_random_sound_from_it() {
    Rig r;
    r.port.rnd = 1;
    r.audio.play("happy", true);
    TEST_ASSERT_EQUAL_STRING("/sounds/happy/b.wav", r.port.started[0].c_str());
    r.port.rnd = 2;
    r.audio.play("happy", true);
    TEST_ASSERT_EQUAL_STRING("/sounds/happy/a.wav", r.port.started[1].c_str());
}

void test_unknown_sounds_and_no_library_play_nothing() {
    Rig r;
    TEST_ASSERT_EQUAL(NativeAudio::kNotFound, r.audio.play("nope", true));
    TEST_ASSERT_EQUAL(NativeAudio::kNotFound, r.audio.play("", false));
    TEST_ASSERT_EQUAL(NativeAudio::kNotFound, r.audio.play(nullptr, false));
    r.audio.setLibrary(nullptr);
    TEST_ASSERT_EQUAL(NativeAudio::kNotFound, r.audio.play("beep", true));
    TEST_ASSERT_EQUAL(0, (int)r.port.started.size());
}

// One sound at a time: the next waits until the first ends.
void test_sounds_queue_and_play_in_turn() {
    Rig r;
    r.audio.play("beep", false);
    TEST_ASSERT_EQUAL(NativeAudio::kQueued, r.audio.play("scream", false));
    TEST_ASSERT_EQUAL(1, r.audio.queued());
    r.audio.process();  // still playing
    TEST_ASSERT_EQUAL(1, (int)r.port.started.size());
    r.finish();
    TEST_ASSERT_EQUAL(2, (int)r.port.started.size());
    TEST_ASSERT_EQUAL_STRING("/sounds/scream.wav", r.audio.current());
    r.finish();
    TEST_ASSERT_EQUAL_STRING("", r.audio.current());
    TEST_ASSERT_EQUAL(0, r.audio.queued());
}

void test_the_queue_has_a_limit() {
    Rig r;
    r.audio.play("beep", false);
    for (int i = 0; i < NativeAudio::kQueueLen; i++)
        TEST_ASSERT_EQUAL(NativeAudio::kQueued, r.audio.play("beep", false));
    TEST_ASSERT_EQUAL(NativeAudio::kQueueFull, r.audio.play("beep", false));
}

// "Now" (the web UI's play button) interrupts and drops the queue.
void test_play_now_interrupts_and_clears_the_queue() {
    Rig r;
    r.audio.play("beep", false);
    r.audio.play("scream", false);
    TEST_ASSERT_EQUAL(NativeAudio::kPlaying, r.audio.play("happy/a", true));
    TEST_ASSERT_EQUAL(0, r.audio.queued());
    TEST_ASSERT_EQUAL_STRING("/sounds/happy/a.wav", r.audio.current());
    r.finish();
    TEST_ASSERT_EQUAL(2, (int)r.port.started.size());  // scream never played
}

void test_stop_stops_and_forgets_the_queue() {
    Rig r;
    r.audio.play("beep", false);
    r.audio.play("scream", false);
    r.audio.stop();
    TEST_ASSERT_EQUAL(1, r.port.stops);
    TEST_ASSERT_EQUAL_STRING("", r.audio.current());
    r.audio.process();
    TEST_ASSERT_EQUAL(1, (int)r.port.started.size());
}

// A file the player can't open is skipped; the queue carries on.
void test_a_file_that_fails_is_skipped() {
    Rig r;
    r.port.failNext = true;
    TEST_ASSERT_EQUAL(NativeAudio::kFailed, r.audio.play("beep", true));
    TEST_ASSERT_EQUAL_STRING("", r.audio.current());
    r.audio.play("beep", false);
    r.audio.play("scream", false);
    r.audio.play("happy/a", false);
    r.port.failNext = true;  // scream fails
    r.finish();
    TEST_ASSERT_EQUAL_STRING("/sounds/happy/a.wav", r.audio.current());
}

// One output: every wheel sets and reads the same volume, clamped to 100.
void test_every_wheel_drives_the_one_volume() {
    Rig r;
    r.audio.setVolume(kWheelChA, 30);
    TEST_ASSERT_EQUAL(30, r.audio.volume(kWheelVoice));
    TEST_ASSERT_EQUAL(30, r.port.volumes.back());
    r.audio.setVolume(kWheelAll, 200);
    TEST_ASSERT_EQUAL(100, r.audio.volume(kWheelChB));
}

void test_mute_silences_and_restores() {
    Rig r;
    r.audio.toggleMute();
    TEST_ASSERT_TRUE(r.audio.muted());
    TEST_ASSERT_EQUAL(0, r.port.volumes.back());
    r.audio.toggleMute();
    TEST_ASSERT_FALSE(r.audio.muted());
    TEST_ASSERT_EQUAL(60, r.port.volumes.back());
    // A volume change unmutes, as on the HCR.
    r.audio.toggleMute();
    r.audio.setVolume(kWheelAll, 40);
    TEST_ASSERT_FALSE(r.audio.muted());
    TEST_ASSERT_EQUAL(40, r.port.volumes.back());
}

void test_end_stops_and_sound_banks_are_refused() {
    Rig r;
    r.audio.play("beep", false);
    r.audio.play("scream", false);
    r.audio.end();
    TEST_ASSERT_EQUAL(1, r.port.stops);
    TEST_ASSERT_EQUAL(0, r.audio.queued());
    TEST_ASSERT_FALSE(r.audio.playSound(1, 2));
}

int main() {
    UNITY_BEGIN();
    RUN_TEST(test_begin_sets_the_volume);
    RUN_TEST(test_play_starts_a_sound_by_name);
    RUN_TEST(test_a_folder_plays_a_random_sound_from_it);
    RUN_TEST(test_unknown_sounds_and_no_library_play_nothing);
    RUN_TEST(test_sounds_queue_and_play_in_turn);
    RUN_TEST(test_the_queue_has_a_limit);
    RUN_TEST(test_play_now_interrupts_and_clears_the_queue);
    RUN_TEST(test_stop_stops_and_forgets_the_queue);
    RUN_TEST(test_a_file_that_fails_is_skipped);
    RUN_TEST(test_every_wheel_drives_the_one_volume);
    RUN_TEST(test_mute_silences_and_restores);
    RUN_TEST(test_end_stops_and_sound_banks_are_refused);
    int r = UNITY_END();
    delete gLib;
    return r;
}
