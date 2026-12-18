// test_can_audio.cpp
// Unit tests for can_audio.h: PunderCAN's audio Play and Control requests
// as Amidala answers them, and when audio.Status goes out.

#include <string>
#include "can/can_audio.h"
#include <unity.h>

using namespace can_audio;

struct FakePlayer : NativePlayerPort {
    bool isPlaying = false;
    bool start(const char *) override { return isPlaying = true; }
    void stop() override { isPlaying = false; }
    bool playing() override { return isPlaying; }
    void setVolume(uint8_t) override {}
    uint32_t random() override { return 0; }
};

static SoundLibrary *gLib = nullptr;

void setUp() {
    if (!gLib) gLib = new SoundLibrary();
    gLib->clear();
    gLib->add("", "beep.mp3", 1);
    gLib->add("scream", "long.wav", 1);
    gLib->finish();
}
void tearDown() {}

static std::string ref(const char *name) {
    char out[kMaxName + 1];
    if (!soundRef((const uint8_t *)name, (uint8_t)strlen(name), out)) return "<refused>";
    return out;
}

void test_a_play_name_is_a_library_reference_with_the_extension_optional() {
    TEST_ASSERT_EQUAL_STRING("scream", ref("scream").c_str());
    TEST_ASSERT_EQUAL_STRING("scream/long", ref("scream/long").c_str());
    TEST_ASSERT_EQUAL_STRING("scream/long", ref("scream/long.wav").c_str());
    TEST_ASSERT_EQUAL_STRING("beep", ref("beep.MP3").c_str());
    TEST_ASSERT_EQUAL_STRING("a.ogg", ref("a.ogg").c_str());          // not ours to strip
    TEST_ASSERT_EQUAL_STRING(".wav", ref(".wav").c_str());            // nothing but an ending
    TEST_ASSERT_EQUAL_STRING("<refused>", ref("").c_str());
    TEST_ASSERT_EQUAL_STRING("<refused>", ref("a\nb").c_str());
    std::string longest(kMaxName, 'x');
    TEST_ASSERT_EQUAL(kMaxName, ref(longest.c_str()).size());
    char out[kMaxName + 1];
    TEST_ASSERT_FALSE(soundRef((const uint8_t *)longest.c_str(), kMaxName + 1, out));
}

void test_play_results_map_to_audio_play_results() {
    TEST_ASSERT_EQUAL(kResultOk, playResult(NativeAudio::kPlaying));
    TEST_ASSERT_EQUAL(kResultOk, playResult(NativeAudio::kQueued));
    TEST_ASSERT_EQUAL(kResultNotFound, playResult(NativeAudio::kNotFound));
    TEST_ASSERT_EQUAL(kResultQueueFull, playResult(NativeAudio::kQueueFull));
    TEST_ASSERT_EQUAL(kResultUnsupported, playResult(NativeAudio::kFailed));
}

void test_control_ops() {
    TEST_ASSERT_EQUAL((int)Action::kStop, (int)controlAction(kOpStop, 0, true));
    TEST_ASSERT_EQUAL((int)Action::kSetVolume, (int)controlAction(kOpSetVolume, 100, true));
    TEST_ASSERT_EQUAL((int)Action::kNone, (int)controlAction(kOpSetVolume, 101, true));
    TEST_ASSERT_EQUAL((int)Action::kMute, (int)controlAction(kOpMute, 0, true));
    TEST_ASSERT_EQUAL((int)Action::kUnmute, (int)controlAction(kOpUnmute, 0, true));
    TEST_ASSERT_EQUAL((int)Action::kToggleMute, (int)controlAction(kOpToggleMute, 0, true));
    TEST_ASSERT_EQUAL((int)Action::kNone, (int)controlAction(0, 0, true));
    TEST_ASSERT_EQUAL((int)Action::kNone, (int)controlAction(6, 0, true));
    TEST_ASSERT_EQUAL((int)Action::kNone, (int)controlAction(kOpStop, 0, false));  // no audio board
}

void test_status_follows_the_player() {
    FakePlayer port;
    NativeAudio a(port);
    a.setLibrary(gLib);
    a.setInitialVolume(40);
    a.begin();
    Status s = statusOf(a);
    TEST_ASSERT_EQUAL(0, s.state);
    TEST_ASSERT_EQUAL(40, s.volume);
    TEST_ASSERT_EQUAL(0, s.finishedReason);
    NativeAudio::Tag t;
    t.node = 12;
    t.token = 3;
    a.play("beep", false, t);
    a.play("scream", false);
    s = statusOf(a);
    TEST_ASSERT_EQUAL(1, s.state);
    TEST_ASSERT_EQUAL(1, s.queued);
    TEST_ASSERT_EQUAL(12, s.playingNode);
    TEST_ASSERT_EQUAL(3, s.playingToken);
    a.stop();
    a.toggleMute();
    s = statusOf(a);
    TEST_ASSERT_EQUAL(0, s.state);
    TEST_ASSERT_TRUE(s.muted);
    TEST_ASSERT_EQUAL(2, s.finishedReason);   // REASON_STOPPED
    TEST_ASSERT_EQUAL(12, s.finishedNode);
    TEST_ASSERT_EQUAL(3, s.finishedToken);
    TEST_ASSERT_EQUAL(0, s.playingNode);
}

void test_status_goes_out_on_change_and_every_second() {
    StatusTimer t;
    Status a, b;
    b.volume = 60;
    TEST_ASSERT_TRUE(t.due(a, 0));            // never sent
    t.sent(a, 0);
    TEST_ASSERT_FALSE(t.due(a, 999));
    TEST_ASSERT_TRUE(t.due(a, 1000));          // the 1 Hz one
    TEST_ASSERT_TRUE(t.due(b, 10));            // a change
    t.sent(b, 10);
    TEST_ASSERT_FALSE(t.due(b, 500));
    TEST_ASSERT_TRUE(a != b);
    t.reset();
    TEST_ASSERT_TRUE(t.due(b, 11));            // forgotten: out at once
    t.sent(b, 0xFFFFFF00u);
    TEST_ASSERT_TRUE(t.due(b, 0x00000300u));   // across the millis() wrap
}

int main(int, char **) {
    UNITY_BEGIN();
    RUN_TEST(test_a_play_name_is_a_library_reference_with_the_extension_optional);
    RUN_TEST(test_play_results_map_to_audio_play_results);
    RUN_TEST(test_control_ops);
    RUN_TEST(test_status_follows_the_player);
    RUN_TEST(test_status_goes_out_on_change_and_every_second);
    delete gLib;
    return UNITY_END();
}
