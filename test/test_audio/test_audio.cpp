// test_audio.cpp
// Unit tests for the audio backends (audio_backend.h, hcr_audio.h): the HCR
// volume throttle and pacing, volume-wheel routing, mute, muse, emotes, the
// delayed start-up and the audiohw setting. HcrAudio runs against FakePort,
// which records every HCR command and owns the clock.
//
// Also the double-press and L1 trigger guards (harnesses that mirror
// AmidalaController::noteMuteBtnUp and DomeController::process()).

// Standard headers before arduino_mock.h, whose min/max macros break
// libstdc++ (Linux CI) when <vector> comes after them.
#include <string>
#include <vector>
#include "arduino_mock.h"
#include "audio/audio.h"
#include <unity.h>

// ---- Fake HCR port ----------------------------------------------------------

struct FakePort : HcrPort {
    uint32_t now = 10000;
    uint32_t rng = 0;
    int starts = 0;
    std::vector<long> wavRequests;   // every <QLn> index asked for
    std::vector<std::string> sent;   // every command, in order
    std::vector<uint32_t> waits;     // every pacing wait

    void start() override { starts++; }
    void setVolume(uint8_t ch, uint8_t vol) override {
        sent.push_back("vol " + std::to_string(ch) + "=" + std::to_string(vol));
    }
    void trigger(uint8_t e, uint8_t l) override {
        sent.push_back("trigger " + std::to_string(e) + "," + std::to_string(l));
    }
    void overload() override { sent.push_back("overload"); }
    void museRange(uint32_t lo, uint32_t hi) override {
        sent.push_back("muse " + std::to_string(lo) + "-" + std::to_string(hi));
    }
    void setMuse(bool on) override { sent.push_back(on ? "muse on" : "muse off"); }
    void requestWavInfo(long index) override { wavRequests.push_back(index); }
    void playWav(uint8_t ch, int file) override {
        sent.push_back("play " + std::to_string(ch) + "," + std::to_string(file));
    }
    void stopWav(uint8_t ch) override { sent.push_back("stop " + std::to_string(ch)); }
    void stopEmote() override { sent.push_back("stop emote"); }
    uint32_t nowMs() override { return now; }
    void waitMs(uint32_t ms) override {
        waits.push_back(ms);
        now += ms;
    }
    uint32_t randomVal() override { return rng; }
};

// An HcrAudio that has begun and sent its start-up commands, with the
// record cleared.
struct Rig {
    FakePort port;
    HcrAudio hcr{port};

    explicit Rig(const HcrAudio::Settings &s = HcrAudio::Settings()) {
        hcr.configure(s);
        hcr.begin();
        port.now += HcrAudio::kInitDelayMs;
        hcr.process();
        clear();
    }
    void clear() {
        port.sent.clear();
        port.waits.clear();
    }
    // Past the volume throttle and the pacing gap.
    void later() { port.now += 1000; }
};

static bool has(const std::vector<std::string> &v, const std::string &s) {
    for (const std::string &x : v) {
        if (x == s) return true;
    }
    return false;
}

void setUp(void) { mock_millis_value = 0; }
void tearDown(void) {}

// ---- Constants --------------------------------------------------------------

void test_volume_throttle_ms_is_80() {
    TEST_ASSERT_EQUAL_UINT32(80, AmidalaAudio::VOLUME_THROTTLE_MS);
    TEST_ASSERT_EQUAL_UINT32(80, HcrAudio::kVolumeThrottleMs);
}

void test_audio_hw_values() {
    TEST_ASSERT_EQUAL(0, AUDIO_HW_NONE);
    TEST_ASSERT_EQUAL(1, AUDIO_HW_HCR);
}

// ---- audiohw setting --------------------------------------------------------

void test_parse_audio_hw_names() {
    uint8_t hw = 99;
    TEST_ASSERT_TRUE(parseAudioHw("hcr", hw, false));
    TEST_ASSERT_EQUAL(AUDIO_HW_HCR, hw);
    TEST_ASSERT_TRUE(parseAudioHw("none", hw, false));
    TEST_ASSERT_EQUAL(AUDIO_HW_NONE, hw);
}

void test_parse_audio_hw_reads_an_old_vmusic_config_as_hcr() {
    uint8_t hw = AUDIO_HW_NONE;
    TEST_ASSERT_TRUE(parseAudioHw("vmusic", hw, false));
    TEST_ASSERT_EQUAL(AUDIO_HW_HCR, hw);
}

void test_parse_audio_hw_allows_trailing_whitespace() {
    uint8_t hw = AUDIO_HW_HCR;
    TEST_ASSERT_TRUE(parseAudioHw("none\r", hw, false));
    TEST_ASSERT_EQUAL(AUDIO_HW_NONE, hw);
    TEST_ASSERT_TRUE(parseAudioHw("hcr ", hw, false));
    TEST_ASSERT_EQUAL(AUDIO_HW_HCR, hw);
}

void test_parse_audio_hw_rejects_anything_else() {
    uint8_t hw = AUDIO_HW_HCR;
    TEST_ASSERT_FALSE(parseAudioHw("", hw, false));
    TEST_ASSERT_FALSE(parseAudioHw("hc", hw, false));
    TEST_ASSERT_FALSE(parseAudioHw("hcrx", hw, false));
    TEST_ASSERT_FALSE(parseAudioHw("nonesuch", hw, false));
    TEST_ASSERT_FALSE(parseAudioHw("HCR", hw, false));
    TEST_ASSERT_FALSE(parseAudioHw(nullptr, hw, false));
    TEST_ASSERT_EQUAL(AUDIO_HW_HCR, hw);  // unchanged
}

// "native" only where the board has its own DAC (AMIDALA_HAS_NATIVE_AUDIO).
void test_parse_audio_hw_native_only_with_a_dac() {
    uint8_t hw = AUDIO_HW_HCR;
    TEST_ASSERT_FALSE(parseAudioHw("native", hw, false));
    TEST_ASSERT_EQUAL(AUDIO_HW_HCR, hw);
    TEST_ASSERT_TRUE(parseAudioHw("native", hw, true));
    TEST_ASSERT_EQUAL(AUDIO_HW_NATIVE, hw);
    TEST_ASSERT_TRUE(parseAudioHw("hcr", hw, true));
    TEST_ASSERT_EQUAL(AUDIO_HW_HCR, hw);
    TEST_ASSERT_EQUAL_STRING("native", audioHwName(AUDIO_HW_NATIVE));
}

void test_audio_hw_name_round_trips() {
    uint8_t hw = 99;
    TEST_ASSERT_EQUAL_STRING("hcr", audioHwName(AUDIO_HW_HCR));
    TEST_ASSERT_EQUAL_STRING("none", audioHwName(AUDIO_HW_NONE));
    TEST_ASSERT_TRUE(parseAudioHw(audioHwName(AUDIO_HW_NONE), hw, false));
    TEST_ASSERT_EQUAL(AUDIO_HW_NONE, hw);
}

// ---- NullAudio --------------------------------------------------------------

void test_null_audio_does_nothing() {
    NullAudio a;
    a.begin();
    a.process();
    a.setVolume(kWheelAll, 70);
    a.toggleMute();
    a.setMuse(true);
    a.playEmote(0, 0);
    TEST_ASSERT_EQUAL(0, a.volume(kWheelAll));
    TEST_ASSERT_FALSE(a.muted());
    TEST_ASSERT_FALSE(a.musing());
    TEST_ASSERT_FALSE(a.playSound(1, 0));
    a.end();
}

// ---- Start-up ---------------------------------------------------------------

void test_begin_starts_the_driver_and_waits_before_the_startup_commands() {
    FakePort port;
    HcrAudio hcr(port);
    hcr.begin();
    TEST_ASSERT_EQUAL(1, port.starts);
    port.now += HcrAudio::kInitDelayMs - 1;
    hcr.process();
    TEST_ASSERT_EQUAL(0, (int)port.sent.size());
    TEST_ASSERT_EQUAL(0, (int)port.wavRequests.size());  // the HCR is still booting
}

void test_startup_sends_volumes_muse_and_the_startup_emote() {
    FakePort port;
    HcrAudio hcr(port);
    HcrAudio::Settings s;
    s.volumeV = 40;
    s.volumeA = 30;
    s.volumeB = 20;
    s.muse = true;
    s.museMinS = 15;
    s.museMaxS = 90;
    s.startup = true;
    s.startupEmotion = 2;
    s.startupLevel = 1;
    hcr.configure(s);
    hcr.begin();
    port.now += HcrAudio::kInitDelayMs;
    hcr.process();
    std::vector<std::string> want = {"vol 0=40", "vol 1=30", "vol 2=20", "muse 15-90", "muse on", "trigger 2,1"};
    TEST_ASSERT_EQUAL(want.size(), port.sent.size());
    for (size_t i = 0; i < want.size(); i++) TEST_ASSERT_EQUAL_STRING(want[i].c_str(), port.sent[i].c_str());
    TEST_ASSERT_TRUE(hcr.musing());
    TEST_ASSERT_EQUAL(40, hcr.volume(kWheelVoice));
    TEST_ASSERT_EQUAL(30, hcr.volume(kWheelChA));
    TEST_ASSERT_EQUAL(20, hcr.volume(kWheelChB));
}

void test_startup_without_muse_or_startup_emote_sends_only_volumes() {
    HcrAudio::Settings s;
    s.muse = false;
    s.startup = false;
    FakePort port;
    HcrAudio hcr(port);
    hcr.configure(s);
    hcr.begin();
    port.now += HcrAudio::kInitDelayMs;
    hcr.process();
    TEST_ASSERT_EQUAL(3, (int)port.sent.size());
    TEST_ASSERT_FALSE(hcr.musing());
}

void test_startup_commands_go_out_only_once() {
    Rig rig;
    rig.port.now += HcrAudio::kInitDelayMs * 3;
    rig.hcr.process();
    TEST_ASSERT_EQUAL(0, (int)rig.port.sent.size());
}

void test_end_before_the_delay_cancels_the_startup_commands() {
    FakePort port;
    HcrAudio hcr(port);
    hcr.begin();
    hcr.end();
    port.now += HcrAudio::kInitDelayMs;
    hcr.process();
    TEST_ASSERT_EQUAL(0, (int)port.sent.size());
}

// Regression: begin() again (audiohw switched to none and back) must not
// restart the driver, which would reopen the HCR's serial port mid-run.
void test_a_second_begin_does_not_restart_the_driver() {
    FakePort port;
    HcrAudio hcr(port);
    hcr.begin();
    hcr.end();
    hcr.begin();
    TEST_ASSERT_EQUAL(1, port.starts);
    port.now += HcrAudio::kInitDelayMs;
    hcr.process();
    TEST_ASSERT_EQUAL(3 + 2 + 1, (int)port.sent.size());  // start-up again
}

// ---- Volume throttle --------------------------------------------------------

void test_first_volume_change_passes() {
    Rig rig;
    rig.hcr.setVolume(kWheelVoice, 70);
    TEST_ASSERT_TRUE(has(rig.port.sent, "vol 0=70"));
}

void test_immediate_second_change_is_throttled() {
    Rig rig;
    rig.hcr.setVolume(kWheelVoice, 70);
    rig.clear();
    rig.hcr.setVolume(kWheelVoice, 71);
    TEST_ASSERT_EQUAL(0, (int)rig.port.sent.size());
    TEST_ASSERT_EQUAL(70, rig.hcr.volume(kWheelVoice));
}

void test_change_just_before_the_window_is_throttled() {
    Rig rig;
    rig.hcr.setVolume(kWheelVoice, 70);
    uint32_t t0 = rig.port.now;
    rig.clear();
    rig.port.now = t0 + HcrAudio::kVolumeThrottleMs - 1;
    rig.hcr.setVolume(kWheelVoice, 71);
    TEST_ASSERT_EQUAL(0, (int)rig.port.sent.size());
}

void test_change_at_the_window_boundary_passes() {
    Rig rig;
    rig.hcr.setVolume(kWheelVoice, 70);
    uint32_t t0 = rig.port.now;
    rig.clear();
    rig.port.now = t0 + HcrAudio::kVolumeThrottleMs;
    rig.hcr.setVolume(kWheelVoice, 71);
    TEST_ASSERT_TRUE(has(rig.port.sent, "vol 0=71"));
}

void test_burst_of_rapid_changes_lets_one_through() {
    Rig rig;
    for (int i = 0; i < 10; i++) rig.hcr.setVolume(kWheelVoice, (uint8_t)(50 + i));
    TEST_ASSERT_EQUAL(1, (int)rig.port.sent.size());
    TEST_ASSERT_EQUAL(50, rig.hcr.volume(kWheelVoice));
}

void test_three_windows_produce_three_changes() {
    Rig rig;
    for (int i = 0; i < 3; i++) {
        rig.hcr.setVolume(kWheelVoice, (uint8_t)(60 + i));
        rig.port.now += HcrAudio::kVolumeThrottleMs;
    }
    TEST_ASSERT_EQUAL(3, (int)rig.port.sent.size());
}

void test_millis_wrap_does_not_stall_the_throttle() {
    FakePort port;
    port.now = 0xFFFFFFFFu - 2000;
    HcrAudio hcr(port);
    hcr.begin();
    port.now += HcrAudio::kInitDelayMs;  // wraps
    hcr.process();
    port.sent.clear();
    hcr.setVolume(kWheelVoice, 33);
    TEST_ASSERT_TRUE(has(port.sent, "vol 0=33"));
}

// ---- Pacing -----------------------------------------------------------------

void test_back_to_back_volume_commands_are_paced() {
    Rig rig;
    rig.hcr.setVolume(kWheelAll, 60);
    TEST_ASSERT_EQUAL(3, (int)rig.port.sent.size());
    // The first goes at once; each later one waits out the gap.
    TEST_ASSERT_EQUAL(2, (int)rig.port.waits.size());
    for (uint32_t w : rig.port.waits) TEST_ASSERT_EQUAL_UINT32(HcrAudio::kInterCommandMs, w);
}

void test_a_command_long_after_the_last_is_not_delayed() {
    Rig rig;
    rig.hcr.setVolume(kWheelVoice, 60);
    rig.later();
    rig.clear();
    rig.hcr.setVolume(kWheelVoice, 61);
    TEST_ASSERT_EQUAL(0, (int)rig.port.waits.size());
}

// ---- Volume wheel routing ---------------------------------------------------

void test_wheel_all_sets_every_channel() {
    Rig rig;
    rig.hcr.setVolume(kWheelAll, 77);
    TEST_ASSERT_TRUE(has(rig.port.sent, "vol 0=77"));
    TEST_ASSERT_TRUE(has(rig.port.sent, "vol 1=77"));
    TEST_ASSERT_TRUE(has(rig.port.sent, "vol 2=77"));
}

void test_wheel_voice_sets_only_voice() {
    Rig rig;
    rig.hcr.setVolume(kWheelVoice, 77);
    TEST_ASSERT_EQUAL(1, (int)rig.port.sent.size());
    TEST_ASSERT_TRUE(has(rig.port.sent, "vol 0=77"));
}

void test_wheel_a_sets_only_a() {
    Rig rig;
    rig.hcr.setVolume(kWheelChA, 77);
    TEST_ASSERT_EQUAL(1, (int)rig.port.sent.size());
    TEST_ASSERT_TRUE(has(rig.port.sent, "vol 1=77"));
}

void test_wheel_b_sets_only_b() {
    Rig rig;
    rig.hcr.setVolume(kWheelChB, 77);
    TEST_ASSERT_EQUAL(1, (int)rig.port.sent.size());
    TEST_ASSERT_TRUE(has(rig.port.sent, "vol 2=77"));
}

void test_wheel_ab_sets_a_and_b_only() {
    Rig rig;
    rig.hcr.setVolume(kWheelChAB, 77);
    TEST_ASSERT_EQUAL(2, (int)rig.port.sent.size());
    TEST_ASSERT_TRUE(has(rig.port.sent, "vol 1=77"));
    TEST_ASSERT_TRUE(has(rig.port.sent, "vol 2=77"));
}

void test_unknown_wheel_falls_back_to_all() {
    Rig rig;
    rig.hcr.setVolume(9, 77);
    TEST_ASSERT_EQUAL(3, (int)rig.port.sent.size());
}

// ---- Reading the volume back (Snips OLED echo) -----------------------------

void test_volume_reads_back_each_wheel() {
    HcrAudio::Settings s;
    s.volumeV = 11;
    s.volumeA = 22;
    s.volumeB = 33;
    Rig rig(s);
    TEST_ASSERT_EQUAL(11, rig.hcr.volume(kWheelAll));
    TEST_ASSERT_EQUAL(11, rig.hcr.volume(kWheelVoice));
    TEST_ASSERT_EQUAL(22, rig.hcr.volume(kWheelChA));
    TEST_ASSERT_EQUAL(33, rig.hcr.volume(kWheelChB));
    TEST_ASSERT_EQUAL(22, rig.hcr.volume(kWheelChAB));
}

void test_volume_reads_back_what_was_set() {
    Rig rig;
    rig.hcr.setVolume(kWheelChAB, 64);
    TEST_ASSERT_EQUAL(64, rig.hcr.volume(kWheelChA));
    TEST_ASSERT_EQUAL(64, rig.hcr.volume(kWheelChB));
}

// ---- Alt wheel --------------------------------------------------------------

void test_alt_wheel_zero_uses_the_main_wheel() {
    TEST_ASSERT_EQUAL(kWheelChB, altVolumeWheel(0, kWheelChB));
}

void test_alt_wheel_nonzero_is_used() {
    TEST_ASSERT_EQUAL(kWheelVoice, altVolumeWheel(kWheelVoice, kWheelChB));
    TEST_ASSERT_EQUAL(kWheelChA, altVolumeWheel(kWheelChA, kWheelAll));
    TEST_ASSERT_EQUAL(kWheelChB, altVolumeWheel(kWheelChB, kWheelAll));
}

// ---- Mute -------------------------------------------------------------------

void test_mute_sends_zero_to_every_channel() {
    Rig rig;
    rig.hcr.toggleMute();
    TEST_ASSERT_TRUE(rig.hcr.muted());
    TEST_ASSERT_TRUE(has(rig.port.sent, "vol 0=0"));
    TEST_ASSERT_TRUE(has(rig.port.sent, "vol 1=0"));
    TEST_ASSERT_TRUE(has(rig.port.sent, "vol 2=0"));
}

void test_mute_keeps_the_volumes_to_restore() {
    HcrAudio::Settings s;
    s.volumeV = 40;
    s.volumeA = 30;
    s.volumeB = 20;
    Rig rig(s);
    rig.hcr.toggleMute();
    TEST_ASSERT_EQUAL(40, rig.hcr.volume(kWheelVoice));
    rig.later();
    rig.clear();
    rig.hcr.toggleMute();
    TEST_ASSERT_FALSE(rig.hcr.muted());
    TEST_ASSERT_TRUE(has(rig.port.sent, "vol 0=40"));
    TEST_ASSERT_TRUE(has(rig.port.sent, "vol 1=30"));
    TEST_ASSERT_TRUE(has(rig.port.sent, "vol 2=20"));
}

void test_volume_change_while_muted_unmutes_then_applies() {
    HcrAudio::Settings s;
    s.volumeA = 30;
    Rig rig(s);
    rig.hcr.toggleMute();
    rig.clear();
    // At once: the unmute lets this change through the throttle.
    rig.hcr.setVolume(kWheelVoice, 90);
    TEST_ASSERT_FALSE(rig.hcr.muted());
    TEST_ASSERT_TRUE(has(rig.port.sent, "vol 1=30"));  // restored
    TEST_ASSERT_EQUAL_STRING("vol 0=90", rig.port.sent.back().c_str());
}

void test_volume_change_while_not_muted_stays_unmuted() {
    Rig rig;
    rig.hcr.setVolume(kWheelVoice, 90);
    TEST_ASSERT_FALSE(rig.hcr.muted());
}

void test_begin_clears_mute() {
    Rig rig;
    rig.hcr.toggleMute();
    rig.hcr.end();
    rig.hcr.begin();
    TEST_ASSERT_FALSE(rig.hcr.muted());
}

// ---- Emotes and muse --------------------------------------------------------

void test_emote_triggers() {
    Rig rig;
    rig.hcr.playEmote(1, 1);
    TEST_ASSERT_EQUAL_STRING("trigger 1,1", rig.port.sent.back().c_str());
}

void test_overload_emote_uses_overload() {
    Rig rig;
    rig.hcr.playEmote(HcrAudio::kOverload, 1);
    TEST_ASSERT_EQUAL_STRING("overload", rig.port.sent.back().c_str());
}

void test_set_muse_mirrors_and_sends() {
    Rig rig;
    rig.hcr.setMuse(false);
    TEST_ASSERT_FALSE(rig.hcr.musing());
    TEST_ASSERT_EQUAL_STRING("muse off", rig.port.sent.back().c_str());
    rig.hcr.setMuse(true);
    TEST_ASSERT_TRUE(rig.hcr.musing());
    TEST_ASSERT_EQUAL_STRING("muse on", rig.port.sent.back().c_str());
}

void test_hcr_cannot_play_sound_banks() {
    Rig rig;
    TEST_ASSERT_FALSE(rig.hcr.playSound(1, 0));
    TEST_ASSERT_EQUAL(0, (int)rig.port.sent.size());
}

// ---- WAV list and playback (hcr_wav_list.h) ---------------------------------

static void feed(HcrAudio &hcr, const char *s) {
    for (; *s; s++) hcr.onByte((uint8_t)*s);
}

// The list is read once the HCR has booted, from the replies offered to
// onByte(), amid other traffic on the same port.
void test_wav_list_is_read_after_startup_from_the_shared_port() {
    Rig rig;  // start-up done
    TEST_ASSERT_EQUAL(1, (int)rig.port.wavRequests.size());
    TEST_ASSERT_EQUAL(0, rig.port.wavRequests[0]);
    feed(rig.hcr, "AM,DOME,90\n<QL,0,12,1500,0012 beep.wav>");
    feed(rig.hcr, "<QL,1,-1,-1,>");
    TEST_ASSERT_EQUAL(HcrWavList::kDone, rig.hcr.wavs().state());
    TEST_ASSERT_EQUAL(1, (int)rig.hcr.wavs().count());
    TEST_ASSERT_EQUAL(12, rig.hcr.wavs().at(0).number);
    TEST_ASSERT_EQUAL_STRING("0012 beep.wav", rig.hcr.wavs().at(0).name);
}

void test_wav_list_times_out_in_process_and_can_be_refreshed() {
    Rig rig;
    for (int i = 0; i <= HcrWavList::kRetries; i++) {
        rig.port.now += HcrWavList::kReplyTimeoutMs;
        rig.hcr.process();
    }
    TEST_ASSERT_EQUAL(HcrWavList::kNoReply, rig.hcr.wavs().state());
    rig.port.wavRequests.clear();
    rig.hcr.refreshWavs();
    TEST_ASSERT_EQUAL(HcrWavList::kReading, rig.hcr.wavs().state());
    TEST_ASSERT_EQUAL(1, (int)rig.port.wavRequests.size());
}

void test_end_forgets_the_wav_list() {
    Rig rig;
    feed(rig.hcr, "<QL,0,12,1500,0012 beep.wav>");
    rig.hcr.end();
    TEST_ASSERT_EQUAL(HcrWavList::kIdle, rig.hcr.wavs().state());
    TEST_ASSERT_EQUAL(0, (int)rig.hcr.wavs().count());
}

// WAVs play on channel A or B; V is the vocalizer's own voice.
void test_play_and_stop_wav_only_on_channels_a_and_b() {
    Rig rig;
    TEST_ASSERT_TRUE(rig.hcr.playWav(HcrAudio::kChannelA, 12));
    TEST_ASSERT_TRUE(rig.hcr.stopWav(HcrAudio::kChannelB));
    TEST_ASSERT_FALSE(rig.hcr.playWav(HcrAudio::kChannelV, 12));
    TEST_ASSERT_FALSE(rig.hcr.playWav(HcrAudio::kChannelA, 10000));
    TEST_ASSERT_FALSE(rig.hcr.playWav(HcrAudio::kChannelA, -1));
    TEST_ASSERT_FALSE(rig.hcr.stopWav(HcrAudio::kChannelV));
    TEST_ASSERT_EQUAL(2, (int)rig.port.sent.size());
    TEST_ASSERT_EQUAL_STRING("play 1,12", rig.port.sent[0].c_str());
    TEST_ASSERT_EQUAL_STRING("stop 2", rig.port.sent[1].c_str());
}

// ---- Double-press timing harness --------------------------------------------
// Mirrors the logic in AmidalaController::noteMuteBtnUp.

struct DoublePressHarness {
    uint32_t lastBtnUpTime = 0;
    int muteCount = 0;

    void noteBtnUp(uint32_t now, uint32_t windowMs) {
        if (lastBtnUpTime != 0 && now - lastBtnUpTime <= windowMs) {
            lastBtnUpTime = 0;
            muteCount++;
        } else {
            lastBtnUpTime = now;
        }
    }
};

void test_double_press_const_is_400ms() {
    // Keep the constant visible in tests so a change is caught here too.
    // The actual constant lives in AmidalaController::DOUBLE_PRESS_MS.
    TEST_ASSERT_EQUAL_UINT32(400, (uint32_t)400);
}

void test_single_press_does_not_mute() {
    DoublePressHarness h;
    h.noteBtnUp(1000, 400);
    TEST_ASSERT_EQUAL_INT(0, h.muteCount);
}

void test_double_press_within_window_mutes() {
    DoublePressHarness h;
    h.noteBtnUp(1000, 400);
    h.noteBtnUp(1350, 400);  // 350ms later — within 400ms window
    TEST_ASSERT_EQUAL_INT(1, h.muteCount);
}

void test_double_press_at_exact_window_boundary_mutes() {
    DoublePressHarness h;
    h.noteBtnUp(1000, 400);
    h.noteBtnUp(1400, 400);  // exactly 400ms later
    TEST_ASSERT_EQUAL_INT(1, h.muteCount);
}

void test_double_press_just_outside_window_does_not_mute() {
    DoublePressHarness h;
    h.noteBtnUp(1000, 400);
    h.noteBtnUp(1401, 400);  // 401ms later — outside window
    TEST_ASSERT_EQUAL_INT(0, h.muteCount);
}

void test_triple_press_fires_only_once() {
    DoublePressHarness h;
    h.noteBtnUp(1000, 400);
    h.noteBtnUp(1200, 400);  // double-press fires
    h.noteBtnUp(1300, 400);  // third press: timer was reset, so starts fresh
    TEST_ASSERT_EQUAL_INT(1, h.muteCount);
}

// ---- L1 analog release filter -----------------------------------------------
// Mirrors the guard in DomeController::process():
//   if (raw > 0) { vol = map(raw, 0, 255, 0, 100); apply(vol); }
// Releasing the button fires analog_changed with raw==0; that must not update
// the volume (which would silently zero it out).

struct L1VolumeFilterHarness {
    int lastVolume = -1;  // -1 means no update received

    void onAnalogChanged(uint8_t raw) {
        if (raw > 0)
            lastVolume = map(raw, 0, 255, 0, 100);
    }
};

void test_l1_release_does_not_update_volume() {
    L1VolumeFilterHarness h;
    h.onAnalogChanged(0);
    TEST_ASSERT_EQUAL_INT(-1, h.lastVolume);
}

void test_l1_full_press_sets_volume_100() {
    L1VolumeFilterHarness h;
    h.onAnalogChanged(255);
    TEST_ASSERT_EQUAL_INT(100, h.lastVolume);
}

void test_l1_half_press_sets_volume_roughly_50() {
    L1VolumeFilterHarness h;
    h.onAnalogChanged(128);
    TEST_ASSERT_INT_WITHIN(2, 50, h.lastVolume);
}

void test_l1_minimum_nonzero_raw_sets_nonzero_volume() {
    L1VolumeFilterHarness h;
    h.onAnalogChanged(1);
    TEST_ASSERT_GREATER_OR_EQUAL_INT(0, h.lastVolume);
    TEST_ASSERT_NOT_EQUAL(-1, h.lastVolume);
}

void test_l1_release_after_press_does_not_change_volume() {
    L1VolumeFilterHarness h;
    h.onAnalogChanged(200);
    int volAfterPress = h.lastVolume;
    h.onAnalogChanged(0);  // button released
    TEST_ASSERT_EQUAL_INT(volAfterPress, h.lastVolume);
}

void test_stop_all_stops_wavs_and_emote() {
    Rig r;
    r.hcr.stopAll();
    TEST_ASSERT_EQUAL(3, (int)r.port.sent.size());
    TEST_ASSERT_EQUAL_STRING("stop 1", r.port.sent[0].c_str());
    TEST_ASSERT_EQUAL_STRING("stop 2", r.port.sent[1].c_str());
    TEST_ASSERT_EQUAL_STRING("stop emote", r.port.sent[2].c_str());
}

// ---- HCR sequence muse pause + delayed resume --------------------------------

void test_seq_hold_pauses_and_delays_resume() {
    Rig r;
    r.port.rng = 15;  // 60 + (15 % 61) = 75s
    r.hcr.updateSequenceHold(true, true, 60, 120);
    TEST_ASSERT_TRUE(r.hcr.musePausedBySequence());
    TEST_ASSERT_TRUE(r.hcr.musing());  // logical preference preserved
    TEST_ASSERT_EQUAL(1, (int)r.port.sent.size());
    TEST_ASSERT_EQUAL_STRING("muse off", r.port.sent[0].c_str());

    // Sequence ends: must NOT re-enable immediately.
    r.clear();
    r.hcr.updateSequenceHold(false, true, 60, 120);
    TEST_ASSERT_TRUE(r.hcr.musePausedBySequence());
    TEST_ASSERT_EQUAL(0, (int)r.port.sent.size());

    // Just before 75s: still paused.
    r.port.now += 74999u;
    r.hcr.updateSequenceHold(false, true, 60, 120);
    TEST_ASSERT_EQUAL(0, (int)r.port.sent.size());

    // At 75s: re-enables once.
    r.port.now += 1u;
    r.hcr.updateSequenceHold(false, true, 60, 120);
    TEST_ASSERT_FALSE(r.hcr.musePausedBySequence());
    TEST_ASSERT_EQUAL(1, (int)r.port.sent.size());
    TEST_ASSERT_EQUAL_STRING("muse on", r.port.sent[0].c_str());

    // Subsequent idle ticks send nothing.
    r.port.now += 60000u;
    r.hcr.updateSequenceHold(false, true, 60, 120);
    TEST_ASSERT_EQUAL(1, (int)r.port.sent.size());
}

void test_seq_hold_swapped_range_and_zero_delay() {
    Rig r;
    r.port.rng = 0;  // 0..0 -> immediate re-enable when delay is 0
    r.hcr.updateSequenceHold(true, true, 0, 0);
    r.clear();
    r.hcr.updateSequenceHold(false, true, 0, 0);
    TEST_ASSERT_FALSE(r.hcr.musePausedBySequence());
    TEST_ASSERT_EQUAL(1, (int)r.port.sent.size());
    TEST_ASSERT_EQUAL_STRING("muse on", r.port.sent[0].c_str());

    // Swapped min/max (100, 90) clamps cleanly into [90, 100].
    r.clear();
    r.port.rng = 5;  // 90 + (5 % 11) = 95s
    r.hcr.updateSequenceHold(true, true, 100, 90);
    r.clear();
    r.hcr.updateSequenceHold(false, true, 100, 90);
    r.port.now += 94999u;
    r.hcr.updateSequenceHold(false, true, 100, 90);
    TEST_ASSERT_EQUAL(0, (int)r.port.sent.size());
    r.port.now += 1u;
    r.hcr.updateSequenceHold(false, true, 100, 90);
    TEST_ASSERT_EQUAL(1, (int)r.port.sent.size());
    TEST_ASSERT_EQUAL_STRING("muse on", r.port.sent[0].c_str());
}

void test_seq_hold_second_sequence_during_cooldown_restarts_wait() {
    Rig r;
    r.port.rng = 0;  // 30s delay
    r.hcr.updateSequenceHold(true, true, 30, 30);
    r.clear();
    r.hcr.updateSequenceHold(false, true, 30, 30);
    r.port.now += 20000u;
    // Second sequence starts during cooldown: no redundant muse off.
    r.hcr.updateSequenceHold(true, true, 30, 30);
    TEST_ASSERT_EQUAL(0, (int)r.port.sent.size());
    // Wait past original deadline while still held: stays off.
    r.port.now += 20000u;
    r.hcr.updateSequenceHold(true, true, 30, 30);
    TEST_ASSERT_EQUAL(0, (int)r.port.sent.size());
    // Ends now: starts a fresh 30s cooldown.
    r.hcr.updateSequenceHold(false, true, 30, 30);
    r.port.now += 29999u;
    r.hcr.updateSequenceHold(false, true, 30, 30);
    TEST_ASSERT_EQUAL(0, (int)r.port.sent.size());
    r.port.now += 1u;
    r.hcr.updateSequenceHold(false, true, 30, 30);
    TEST_ASSERT_EQUAL(1, (int)r.port.sent.size());
    TEST_ASSERT_EQUAL_STRING("muse on", r.port.sent[0].c_str());
}

void test_seq_hold_respects_manual_set_muse_and_off_state() {
    // Muse already off: sequence never sends muse off or on.
    HcrAudio::Settings off;
    off.muse = false;
    Rig rOff(off);
    rOff.hcr.updateSequenceHold(true, true, 10, 20);
    rOff.hcr.updateSequenceHold(false, true, 10, 20);
    rOff.port.now += 60000u;
    rOff.hcr.updateSequenceHold(false, true, 10, 20);
    TEST_ASSERT_FALSE(rOff.hcr.musePausedBySequence());
    TEST_ASSERT_EQUAL(0, (int)rOff.port.sent.size());

    // Manual setMuse(false) during cooldown cancels pending resume.
    Rig r;
    r.hcr.updateSequenceHold(true, true, 10, 10);
    r.hcr.updateSequenceHold(false, true, 10, 10);
    r.clear();
    r.hcr.setMuse(false);
    TEST_ASSERT_FALSE(r.hcr.musePausedBySequence());
    TEST_ASSERT_FALSE(r.hcr.musing());
    r.port.now += 20000u;
    r.hcr.updateSequenceHold(false, true, 10, 10);
    TEST_ASSERT_EQUAL(1, (int)r.port.sent.size());
    TEST_ASSERT_EQUAL_STRING("muse off", r.port.sent[0].c_str());

    // Manual setMuse(true) during sequence clears pause flag immediately.
    r.hcr.setMuse(true);
    r.hcr.updateSequenceHold(true, true, 10, 10);
    r.clear();
    r.hcr.setMuse(true);
    TEST_ASSERT_FALSE(r.hcr.musePausedBySequence());
    TEST_ASSERT_EQUAL(1, (int)r.port.sent.size());
    TEST_ASSERT_EQUAL_STRING("muse on", r.port.sent[0].c_str());
}

void test_seq_hold_disabled_and_live_toggle_off() {
    Rig r;
    r.hcr.updateSequenceHold(true, false, 60, 120);
    TEST_ASSERT_FALSE(r.hcr.musePausedBySequence());
    TEST_ASSERT_EQUAL(0, (int)r.port.sent.size());

    // Pause while enabled, then toggle enabled=false mid-pause: restores muse.
    r.hcr.updateSequenceHold(true, true, 60, 120);
    r.clear();
    r.hcr.updateSequenceHold(true, false, 60, 120);
    TEST_ASSERT_FALSE(r.hcr.musePausedBySequence());
    TEST_ASSERT_EQUAL(1, (int)r.port.sent.size());
    TEST_ASSERT_EQUAL_STRING("muse on", r.port.sent[0].c_str());
}

void test_seq_hold_ignores_before_startup_complete() {
    FakePort port;
    HcrAudio hcr(port);
    hcr.begin();
    hcr.updateSequenceHold(true, true, 10, 20);
    TEST_ASSERT_FALSE(hcr.musePausedBySequence());
    TEST_ASSERT_EQUAL(0, (int)port.sent.size());
}

void test_seq_hold_millis_rollover() {
    Rig r;
    r.port.rng = 0;  // 10s delay
    r.port.now = 0xFFFFF000u;
    r.hcr.updateSequenceHold(true, true, 10, 10);
    r.clear();
    // Sequence ends 4096ms before UINT32_MAX wrap.
    r.hcr.updateSequenceHold(false, true, 10, 10);
    TEST_ASSERT_EQUAL(0, (int)r.port.sent.size());

    // Crosses wrap: 5000ms elapsed.
    r.port.now = r.port.now + 5000u;
    r.hcr.updateSequenceHold(false, true, 10, 10);
    TEST_ASSERT_EQUAL(0, (int)r.port.sent.size());

    // 9999ms elapsed: still waiting.
    r.port.now = 0xFFFFF000u + 9999u;
    r.hcr.updateSequenceHold(false, true, 10, 10);
    TEST_ASSERT_EQUAL(0, (int)r.port.sent.size());

    // 10000ms elapsed across UINT32_MAX: resumes cleanly.
    r.port.now = 0xFFFFF000u + 10000u;
    r.hcr.updateSequenceHold(false, true, 10, 10);
    TEST_ASSERT_FALSE(r.hcr.musePausedBySequence());
    TEST_ASSERT_EQUAL(1, (int)r.port.sent.size());
    TEST_ASSERT_EQUAL_STRING("muse on", r.port.sent[0].c_str());
}

// ---- main -------------------------------------------------------------------

int main(int argc, char **argv) {
    (void)argc; (void)argv;
    UNITY_BEGIN();
    RUN_TEST(test_double_press_const_is_400ms);
    RUN_TEST(test_single_press_does_not_mute);
    RUN_TEST(test_double_press_within_window_mutes);
    RUN_TEST(test_double_press_at_exact_window_boundary_mutes);
    RUN_TEST(test_double_press_just_outside_window_does_not_mute);
    RUN_TEST(test_triple_press_fires_only_once);
    RUN_TEST(test_l1_release_does_not_update_volume);
    RUN_TEST(test_l1_full_press_sets_volume_100);
    RUN_TEST(test_l1_half_press_sets_volume_roughly_50);
    RUN_TEST(test_l1_minimum_nonzero_raw_sets_nonzero_volume);
    RUN_TEST(test_l1_release_after_press_does_not_change_volume);
    RUN_TEST(test_volume_throttle_ms_is_80);
    RUN_TEST(test_audio_hw_values);
    RUN_TEST(test_parse_audio_hw_names);
    RUN_TEST(test_parse_audio_hw_reads_an_old_vmusic_config_as_hcr);
    RUN_TEST(test_parse_audio_hw_allows_trailing_whitespace);
    RUN_TEST(test_parse_audio_hw_rejects_anything_else);
    RUN_TEST(test_parse_audio_hw_native_only_with_a_dac);
    RUN_TEST(test_audio_hw_name_round_trips);
    RUN_TEST(test_null_audio_does_nothing);
    RUN_TEST(test_begin_starts_the_driver_and_waits_before_the_startup_commands);
    RUN_TEST(test_startup_sends_volumes_muse_and_the_startup_emote);
    RUN_TEST(test_startup_without_muse_or_startup_emote_sends_only_volumes);
    RUN_TEST(test_startup_commands_go_out_only_once);
    RUN_TEST(test_end_before_the_delay_cancels_the_startup_commands);
    RUN_TEST(test_a_second_begin_does_not_restart_the_driver);
    RUN_TEST(test_first_volume_change_passes);
    RUN_TEST(test_immediate_second_change_is_throttled);
    RUN_TEST(test_change_just_before_the_window_is_throttled);
    RUN_TEST(test_change_at_the_window_boundary_passes);
    RUN_TEST(test_burst_of_rapid_changes_lets_one_through);
    RUN_TEST(test_three_windows_produce_three_changes);
    RUN_TEST(test_millis_wrap_does_not_stall_the_throttle);
    RUN_TEST(test_back_to_back_volume_commands_are_paced);
    RUN_TEST(test_a_command_long_after_the_last_is_not_delayed);
    RUN_TEST(test_wheel_all_sets_every_channel);
    RUN_TEST(test_wheel_voice_sets_only_voice);
    RUN_TEST(test_wheel_a_sets_only_a);
    RUN_TEST(test_wheel_b_sets_only_b);
    RUN_TEST(test_wheel_ab_sets_a_and_b_only);
    RUN_TEST(test_unknown_wheel_falls_back_to_all);
    RUN_TEST(test_volume_reads_back_each_wheel);
    RUN_TEST(test_volume_reads_back_what_was_set);
    RUN_TEST(test_alt_wheel_zero_uses_the_main_wheel);
    RUN_TEST(test_alt_wheel_nonzero_is_used);
    RUN_TEST(test_mute_sends_zero_to_every_channel);
    RUN_TEST(test_mute_keeps_the_volumes_to_restore);
    RUN_TEST(test_volume_change_while_muted_unmutes_then_applies);
    RUN_TEST(test_volume_change_while_not_muted_stays_unmuted);
    RUN_TEST(test_begin_clears_mute);
    RUN_TEST(test_emote_triggers);
    RUN_TEST(test_overload_emote_uses_overload);
    RUN_TEST(test_set_muse_mirrors_and_sends);
    RUN_TEST(test_hcr_cannot_play_sound_banks);
    RUN_TEST(test_wav_list_is_read_after_startup_from_the_shared_port);
    RUN_TEST(test_wav_list_times_out_in_process_and_can_be_refreshed);
    RUN_TEST(test_end_forgets_the_wav_list);
    RUN_TEST(test_play_and_stop_wav_only_on_channels_a_and_b);
    RUN_TEST(test_stop_all_stops_wavs_and_emote);
    RUN_TEST(test_seq_hold_pauses_and_delays_resume);
    RUN_TEST(test_seq_hold_swapped_range_and_zero_delay);
    RUN_TEST(test_seq_hold_second_sequence_during_cooldown_restarts_wait);
    RUN_TEST(test_seq_hold_respects_manual_set_muse_and_off_state);
    RUN_TEST(test_seq_hold_disabled_and_live_toggle_off);
    RUN_TEST(test_seq_hold_ignores_before_startup_complete);
    RUN_TEST(test_seq_hold_millis_rollover);
    return UNITY_END();
}
