// test_hcr_wav_list.cpp
// Unit tests for hcr_wav_list.h: picking HCR frames out of a shared serial
// stream, parsing <QL> replies, and stepping through the vocalizer's WAV list
// one request per reply, with retries and a timeout.

#include <string>
#include <vector>
#include "arduino_mock.h"
#include "audio/hcr_wav_list.h"
#include "audio/hcr_wavs_json.h"
#include <unity.h>

void setUp() {}
void tearDown() {}

// ---- HcrFrameReader ---------------------------------------------------------

static std::vector<std::string> frames(const char *s) {
    HcrFrameReader r;
    std::vector<std::string> out;
    for (; *s; s++)
        if (r.feed((uint8_t)*s)) out.push_back(r.frame());
    return out;
}

void test_frames_are_picked_out_of_other_traffic() {
    auto f = frames("AM,DOME,90\nhello <QL,0,12,1500,a.wav> world<QPA,1>\n");
    TEST_ASSERT_EQUAL(2, (int)f.size());
    TEST_ASSERT_EQUAL_STRING("QL,0,12,1500,a.wav", f[0].c_str());
    TEST_ASSERT_EQUAL_STRING("QPA,1", f[1].c_str());
}

// A '<' restarts the frame; a newline or an over-long frame drops it.
void test_broken_and_overlong_frames_are_dropped() {
    TEST_ASSERT_EQUAL(0, (int)frames("<QL,0\n,1,2,x>").size());
    std::string longFrame = "<" + std::string(HcrFrameReader::kMax + 1, 'x') + ">";
    TEST_ASSERT_EQUAL(0, (int)frames(longFrame.c_str()).size());
    auto f = frames("<QL,0<QD,1>");
    TEST_ASSERT_EQUAL(1, (int)f.size());
    TEST_ASSERT_EQUAL_STRING("QD,1", f[0].c_str());
    // A frame of exactly kMax still fits.
    std::string fits = "<" + std::string(HcrFrameReader::kMax, 'y') + ">";
    TEST_ASSERT_EQUAL(1, (int)frames(fits.c_str()).size());
}

// ---- hcrParseQl -------------------------------------------------------------

void test_ql_reply_parses_with_commas_in_the_name() {
    long index = 0;
    HcrWav w;
    TEST_ASSERT_TRUE(hcrParseQl("QL,3,12,1500,0012 hi, there.wav", index, w));
    TEST_ASSERT_EQUAL(3, index);
    TEST_ASSERT_EQUAL(12, w.number);
    TEST_ASSERT_EQUAL(1500, w.durationMs);
    TEST_ASSERT_EQUAL_STRING("0012 hi, there.wav", w.name);
}

void test_ql_end_of_list_and_unknown_length() {
    long index = 0;
    HcrWav w;
    TEST_ASSERT_TRUE(hcrParseQl("QL,9,-1,-1,", index, w));
    TEST_ASSERT_EQUAL(-1, w.number);
    TEST_ASSERT_EQUAL_STRING("", w.name);
    TEST_ASSERT_TRUE(hcrParseQl("QL,0,7,-1,0007 x.wav", index, w));
    TEST_ASSERT_EQUAL(-1, w.durationMs);
}

void test_malformed_ql_replies_are_refused() {
    long index = 0;
    HcrWav w;
    TEST_ASSERT_FALSE(hcrParseQl(nullptr, index, w));
    TEST_ASSERT_FALSE(hcrParseQl("QD,1,2,3,4", index, w));
    TEST_ASSERT_FALSE(hcrParseQl("QL,0,12,1500", index, w));   // no name field
    TEST_ASSERT_FALSE(hcrParseQl("QL,,12,1500,a", index, w));  // empty field
    TEST_ASSERT_FALSE(hcrParseQl("QL,0,1x,1500,a", index, w));
    TEST_ASSERT_FALSE(hcrParseQl("QLX,0,1,1,a", index, w));
}

void test_long_names_are_cut_short() {
    long index = 0;
    HcrWav w;
    std::string reply = "QL,0,1,10," + std::string(100, 'n');
    TEST_ASSERT_TRUE(hcrParseQl(reply.c_str(), index, w));
    TEST_ASSERT_EQUAL((int)HcrWav::kNameMax, (int)strlen(w.name));
}

// ---- HcrWavList -------------------------------------------------------------

struct ListRig {
    HcrWavList list;
    std::vector<long> asked;
    uint32_t now = 1000;
    ListRig() {
        list.setRequest([](void *ctx, long i) { static_cast<ListRig *>(ctx)->asked.push_back(i); }, this);
    }
    void reply(long index, int number, const char *name = "x.wav") {
        std::string f = "QL," + std::to_string(index) + "," + std::to_string(number) + ",100," + name;
        list.onFrame(f.c_str(), now);
    }
};

void test_list_reads_one_entry_per_reply_until_the_end() {
    ListRig r;
    TEST_ASSERT_EQUAL(HcrWavList::kIdle, r.list.state());
    r.list.start(r.now);
    TEST_ASSERT_EQUAL(1, (int)r.asked.size());
    r.reply(0, 5, "0005 a.wav");
    TEST_ASSERT_EQUAL(2, (int)r.asked.size());
    TEST_ASSERT_EQUAL(1, r.asked[1]);
    r.reply(1, 9, "0009 b.wav");
    r.reply(2, -1, "");
    TEST_ASSERT_EQUAL(HcrWavList::kDone, r.list.state());
    TEST_ASSERT_EQUAL(2, (int)r.list.count());
    TEST_ASSERT_EQUAL(9, r.list.at(1).number);
    TEST_ASSERT_EQUAL(3, (int)r.asked.size());  // nothing after the end
}

// Only the awaited entry counts: a repeat or a stray reply can't skip one.
void test_stray_and_repeated_replies_are_ignored() {
    ListRig r;
    r.list.start(r.now);
    r.reply(0, 5);
    r.reply(0, 5);  // a late repeat of entry 0
    r.reply(7, 3);  // not the one asked for
    r.list.onFrame("QD,1,2,3", r.now);
    TEST_ASSERT_EQUAL(1, (int)r.list.count());
    TEST_ASSERT_EQUAL(HcrWavList::kReading, r.list.state());
    // Replies before start() or after the end are ignored too.
    HcrWavList idle;
    idle.onFrame("QL,0,1,1,a", 0);
    TEST_ASSERT_EQUAL(0, (int)idle.count());
}

void test_no_reply_retries_then_gives_up() {
    ListRig r;
    r.list.start(r.now);
    r.now += HcrWavList::kReplyTimeoutMs - 1;
    r.list.tick(r.now);
    TEST_ASSERT_EQUAL(1, (int)r.asked.size());  // not yet
    for (int i = 0; i < HcrWavList::kRetries; i++) {
        r.now += HcrWavList::kReplyTimeoutMs;
        r.list.tick(r.now);
    }
    TEST_ASSERT_EQUAL(1 + HcrWavList::kRetries, (int)r.asked.size());
    TEST_ASSERT_EQUAL(0, r.asked.back());  // the same entry again
    r.now += HcrWavList::kReplyTimeoutMs;
    r.list.tick(r.now);
    TEST_ASSERT_EQUAL(HcrWavList::kNoReply, r.list.state());
    TEST_ASSERT_EQUAL_STRING("noreply", HcrWavList::stateName(r.list.state()));
}

void test_replies_stopping_partway_leave_an_incomplete_list() {
    ListRig r;
    r.list.start(r.now);
    r.reply(0, 1);
    for (int i = 0; i <= HcrWavList::kRetries; i++) {
        r.now += HcrWavList::kReplyTimeoutMs;
        r.list.tick(r.now);
    }
    TEST_ASSERT_EQUAL(HcrWavList::kIncomplete, r.list.state());
    TEST_ASSERT_EQUAL(1, (int)r.list.count());
}

// A retry that gets its reply carries on with fresh retries for the next.
void test_a_late_reply_resets_the_retries() {
    ListRig r;
    r.list.start(r.now);
    r.now += HcrWavList::kReplyTimeoutMs;
    r.list.tick(r.now);  // retry 1 for entry 0
    r.reply(0, 1);
    for (int i = 0; i < HcrWavList::kRetries; i++) {
        r.now += HcrWavList::kReplyTimeoutMs;
        r.list.tick(r.now);
    }
    TEST_ASSERT_EQUAL(HcrWavList::kReading, r.list.state());
}

void test_list_stops_at_its_cap() {
    ListRig r;
    r.list.start(r.now);
    for (size_t i = 0; i < HcrWavList::kMaxWavs; i++) r.reply((long)i, (int)i);
    TEST_ASSERT_EQUAL(HcrWavList::kDone, r.list.state());
    TEST_ASSERT_TRUE(r.list.truncated());
    TEST_ASSERT_EQUAL((int)HcrWavList::kMaxWavs, (int)r.list.count());
}

void test_restart_and_reset_clear_the_list() {
    ListRig r;
    r.list.start(r.now);
    r.reply(0, 1);
    r.list.start(r.now);
    TEST_ASSERT_EQUAL(0, (int)r.list.count());
    TEST_ASSERT_EQUAL(0, r.asked.back());
    r.reply(0, 1);
    r.list.reset();
    TEST_ASSERT_EQUAL(HcrWavList::kIdle, r.list.state());
    TEST_ASSERT_EQUAL(0, (int)r.list.count());
    TEST_ASSERT_EQUAL_STRING("idle", HcrWavList::stateName(r.list.state()));
}

// ---- JSON for GET /api/hcr/wavs ---------------------------------------------

void test_json_when_the_hcr_is_not_the_audio_board() {
    TEST_ASSERT_EQUAL_STRING(
        "{\"available\":false,\"state\":\"idle\",\"truncated\":false,\"count\":0,\"wavs\":[]}",
        buildHcrWavsJson(nullptr).c_str());
}

void test_json_lists_wavs_with_names_escaped() {
    ListRig r;
    r.list.start(r.now);
    r.list.onFrame("QL,0,12,1500,0012 beep.wav", r.now);
    r.list.onFrame("QL,1,7,-1,0007 \"hi\".wav", r.now);
    TEST_ASSERT_EQUAL_STRING(
        "{\"available\":true,\"state\":\"reading\",\"truncated\":false,\"count\":2,\"wavs\":["
        "{\"n\":12,\"ms\":1500,\"name\":\"0012 beep.wav\"},"
        "{\"n\":7,\"ms\":-1,\"name\":\"0007 \\\"hi\\\".wav\"}]}",
        buildHcrWavsJson(&r.list).c_str());
}

int main() {
    UNITY_BEGIN();
    RUN_TEST(test_frames_are_picked_out_of_other_traffic);
    RUN_TEST(test_broken_and_overlong_frames_are_dropped);
    RUN_TEST(test_ql_reply_parses_with_commas_in_the_name);
    RUN_TEST(test_ql_end_of_list_and_unknown_length);
    RUN_TEST(test_malformed_ql_replies_are_refused);
    RUN_TEST(test_long_names_are_cut_short);
    RUN_TEST(test_list_reads_one_entry_per_reply_until_the_end);
    RUN_TEST(test_stray_and_repeated_replies_are_ignored);
    RUN_TEST(test_no_reply_retries_then_gives_up);
    RUN_TEST(test_replies_stopping_partway_leave_an_incomplete_list);
    RUN_TEST(test_a_late_reply_resets_the_retries);
    RUN_TEST(test_list_stops_at_its_cap);
    RUN_TEST(test_restart_and_reset_clear_the_list);
    RUN_TEST(test_json_when_the_hcr_is_not_the_audio_board);
    RUN_TEST(test_json_lists_wavs_with_names_escaped);
    return UNITY_END();
}
