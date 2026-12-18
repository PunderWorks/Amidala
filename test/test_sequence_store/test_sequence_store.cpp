// test_sequence_store.cpp
// Unit tests for include/sequence_store.h.

#include <memory>
#include <string>
#include <unity.h>

#include "arduino_mock.h"
#include "sequences/sequence_store.h"

using namespace sequence_store;

void setUp(void) {}
void tearDown(void) {}

void test_round_trip_all_event_types_and_parallel_tracks() {
  const char *src =
      "# Amidala sequences\n"
      "seq=Scream & Panels\n"
      "track=0|audio|Audio\n"
      "track=1|anim|Dome Panels\n"
      "track=2|anim|Lights & Dome\n"
      "ev=2|500|1200|dome|goto|90|Dome to 90\n"
      "ev=0|0|2400|audio_native|scream|scream.wav\n"
      "ev=0|3000|0|audio_emote|0|1|Happy Strong\n"
      "ev=0|6500|1800|audio_hcr|B|42|HCR #0042\n"
      "ev=1|200|800|servo|capi|DOME|0|0|100|ease-in-out|Top Panel 1\n"
      "ev=1|1500|700|servo|amidala|AMIDALA|2|-1|0|bounce|Gripper Close\n"
      "ev=1|2500|900|servo|manual||12|10|90|linear|Utility Arm\n"
      "ev=2|100|2500|capi|ASTRO|DM:ALARM|ASTRO Alarm\n"
      "ev=2|2800|500|serial|@0T5|PSI Red Alert\n";

  config_restore::Report rep = SequenceStore::checkText(src, strlen(src));
  TEST_ASSERT_TRUE(rep.ok());
  TEST_ASSERT_EQUAL_UINT32(0, rep.problemCount);

  std::unique_ptr<SequenceStore> store(new SequenceStore());
  store->loadText(src, strlen(src));
  TEST_ASSERT_EQUAL_UINT8(1, store->count());

  const Sequence &s = store->at(0);
  TEST_ASSERT_EQUAL_STRING("Scream & Panels", s.name);
  TEST_ASSERT_EQUAL_UINT8(3, s.trackCount);
  TEST_ASSERT_EQUAL_UINT8(9, s.eventCount);
  // Events sorted by startMs: 0, 100, 200, 500, 1500, 2500, 2800, 3000, 6500
  TEST_ASSERT_EQUAL_UINT32(0, s.events[0].startMs);
  TEST_ASSERT_EQUAL_UINT32(100, s.events[1].startMs);
  TEST_ASSERT_EQUAL_UINT32(200, s.events[2].startMs);
  TEST_ASSERT_EQUAL_UINT32(500, s.events[3].startMs);
  // audio_emote duration 0 defaults to 1000 ms
  TEST_ASSERT_EQUAL_UINT32(1000, s.events[7].durationMs);
  TEST_ASSERT_EQUAL_UINT32(8300, s.totalDurationMs());  // 6500 + 1800

  String serialized = store->serialize();
  std::unique_ptr<SequenceStore> store2(new SequenceStore());
  store2->loadText(serialized.c_str(), serialized.length());
  TEST_ASSERT_EQUAL_UINT8(1, store2->count());
  TEST_ASSERT_EQUAL_STRING(serialized.c_str(), store2->serialize().c_str());

  // Case-insensitive lookup
  TEST_ASSERT_NOT_NULL(store2->findByName("scream & panels"));
  TEST_ASSERT_NULL(store2->findByName("missing"));
}

void test_rejects_foot_drive_and_recursive_seq_commands() {
  TEST_ASSERT_TRUE(isForbiddenCommand("AM,DRIVE,100"));
  TEST_ASSERT_TRUE(isForbiddenCommand("  am,drive,stop"));
  TEST_ASSERT_TRUE(isForbiddenCommand("AM,SEQ,Other"));
  TEST_ASSERT_TRUE(isForbiddenCommand("am,seq,stop"));
  TEST_ASSERT_FALSE(isForbiddenCommand("AM,DOME,90"));
  TEST_ASSERT_FALSE(isForbiddenCommand("@0T5"));

  const char *bad =
      "seq=Bad\n"
      "ev=1|0|500|serial|AM,DRIVE,50|Drive\n"
      "ev=1|100|500|serial|AM,SEQ,Loop|Loop\n"
      "ev=1|200|500|capi|DRIVE|AM,DRIVE,1|CapiDrive\n";

  config_restore::Report rep = SequenceStore::checkText(bad, strlen(bad));
  TEST_ASSERT_FALSE(rep.ok());
  TEST_ASSERT_EQUAL_UINT32(3, rep.problemCount);

  std::unique_ptr<SequenceStore> store(new SequenceStore());
  store->loadText(bad, strlen(bad));
  TEST_ASSERT_EQUAL_UINT8(1, store->count());
  TEST_ASSERT_EQUAL_UINT8(0, store->at(0).eventCount);
}

void test_rejects_malformed_lines_and_track_mismatches() {
  const char *bad =
      "track=0|audio|OrphanTrack\n"
      "ev=0|0|100|audio_native|beep|Beep\n"
      "seq=Test\n"
      "track=0|anim|WrongKind\n"
      "track=1|audio|WrongKind\n"
      "ev=1|0|100|audio_native|beep|AudioOnAnimTrack\n"
      "ev=0|0|100|dome|goto|90|DomeOnAudioTrack\n"
      "ev=1|0|100|dome|goto|360|AngleOutOfRange\n"
      "ev=1|0|100|dome|turn|0|ZeroTurn\n"
      "ev=1|0|100|servo|capi||0|0|100|linear|MissingBoard\n"
      "ev=1|0|100|servo|amidala|AMIDALA|0|-2|100|linear|BadStart\n"
      "ev=1|0|100|servo|amidala|AMIDALA|0|0|101|linear|BadEnd\n"
      "ev=1|0|100|servo|amidala|AMIDALA|0|0|100|elastic|BadEase\n";

  config_restore::Report rep = SequenceStore::checkText(bad, strlen(bad));
  TEST_ASSERT_FALSE(rep.ok());
  TEST_ASSERT_EQUAL_UINT32(12, rep.problemCount);

  std::unique_ptr<SequenceStore> store(new SequenceStore());
  store->loadText(bad, strlen(bad));
  TEST_ASSERT_EQUAL_UINT8(1, store->count());
  TEST_ASSERT_EQUAL_UINT8(0, store->at(0).eventCount);
}

void test_parse_single_sequence_and_build_json() {
  const char *one =
      "seq=Preview\n"
      "track=0|audio|Audio\n"
      "track=1|anim|Panels\n"
      "ev=0|0|1500|audio_native|happy/chirp|Chirp\n"
      "ev=1|100|500|dome|front|0|Front\n";

  std::unique_ptr<Sequence> seq(new Sequence());
  TEST_ASSERT_TRUE(SequenceStore::parseSingleSequence(one, strlen(one), *seq));
  TEST_ASSERT_EQUAL_STRING("Preview", seq->name);
  TEST_ASSERT_EQUAL_UINT8(2, seq->eventCount);

  // Multiple sequences fails parseSingleSequence
  const char *two = "seq=A\nseq=B\n";
  TEST_ASSERT_FALSE(SequenceStore::parseSingleSequence(two, strlen(two), *seq));

  std::unique_ptr<SequenceStore> store(new SequenceStore());
  store->loadText(one, strlen(one));
  String json = store->buildJson(true, "Preview", 500, 1500, "");
  TEST_ASSERT_NOT_NULL(strstr(json.c_str(), "\"running\":true"));
  TEST_ASSERT_NOT_NULL(strstr(json.c_str(), "\"active\":\"Preview\""));
  TEST_ASSERT_NOT_NULL(strstr(json.c_str(), "\"ref\":\"happy/chirp\""));
  TEST_ASSERT_NOT_NULL(strstr(json.c_str(), "\"op\":\"front\""));
}

void test_parse_single_sequence_clears_out_on_failure() {
  const char *one =
      "seq=Good\n"
      "track=0|audio|Audio\n"
      "ev=0|0|500|audio_native|beep|Beep\n";
  std::unique_ptr<Sequence> seq(new Sequence());
  TEST_ASSERT_TRUE(SequenceStore::parseSingleSequence(one, strlen(one), *seq));
  TEST_ASSERT_EQUAL_UINT8(1, seq->eventCount);

  // Failing input (two sequences, unknown line, empty) must clear `seq`.
  const char *dup = "seq=Good\nseq=Good\n";
  TEST_ASSERT_FALSE(SequenceStore::parseSingleSequence(dup, strlen(dup), *seq));
  TEST_ASSERT_EQUAL_UINT8(0, seq->eventCount);
  TEST_ASSERT_EQUAL_STRING("", seq->name);

  TEST_ASSERT_FALSE(SequenceStore::parseSingleSequence(nullptr, 0, *seq));
  TEST_ASSERT_EQUAL_UINT8(0, seq->eventCount);
}

int main(int argc, char **argv) {
  (void)argc; (void)argv;
  UNITY_BEGIN();
  RUN_TEST(test_round_trip_all_event_types_and_parallel_tracks);
  RUN_TEST(test_rejects_foot_drive_and_recursive_seq_commands);
  RUN_TEST(test_rejects_malformed_lines_and_track_mismatches);
  RUN_TEST(test_parse_single_sequence_and_build_json);
  RUN_TEST(test_parse_single_sequence_clears_out_on_failure);
  return UNITY_END();
}
