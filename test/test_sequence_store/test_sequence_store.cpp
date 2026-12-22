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

void test_opts_servo_op_and_streaming_io() {
  const char *src =
      "seq=Scream\n"
      "opt=pause_dome|1\n"
      "opt=home_on_stop|1\n"
      "opt=relax_on_end|1\n"
      "opt=on_stop|Reset All\n"
      "track=0|audio|Audio\n"
      "track=1|anim|Servos\n"
      "ev=1|0|300|servo_op|home|ASTRO|Home ASTRO\n"
      "ev=1|500|300|servo_op|relax|*|Relax All\n"
      "seq=Reset All\n"
      "track=1|anim|Servos\n"
      "ev=1|0|300|servo_op|home|*|Home All\n";

  // Legacy pause_dome and on_stop lines are accepted without error.
  config_restore::Report rep = SequenceStore::checkText(src, strlen(src));
  TEST_ASSERT_TRUE(rep.ok());

  std::unique_ptr<SequenceStore> store(new SequenceStore());
  store->loadText(src, strlen(src));
  TEST_ASSERT_EQUAL_UINT8(2, store->count());

  const Sequence &s = store->at(0);
  TEST_ASSERT_TRUE(s.homeOnStop);
  TEST_ASSERT_TRUE(s.relaxOnEnd);
  TEST_ASSERT_EQUAL_UINT8(2, s.eventCount);
  TEST_ASSERT_EQUAL(EventType::kServoOp, s.events[0].type);
  TEST_ASSERT_EQUAL(ServoOp::kHome, (ServoOp)s.events[0].subKind);
  TEST_ASSERT_EQUAL_STRING("ASTRO", s.events[0].board);
  TEST_ASSERT_EQUAL(ServoOp::kRelax, (ServoOp)s.events[1].subKind);
  TEST_ASSERT_EQUAL_STRING("*", s.events[1].board);

  // Re-serializing omits legacy pause_dome and on_stop lines.
  String ser = store->serialize();
  TEST_ASSERT_NOT_NULL(strstr(ser.c_str(), "opt=home_on_stop|1\n"));
  TEST_ASSERT_NOT_NULL(strstr(ser.c_str(), "opt=relax_on_end|1\n"));
  TEST_ASSERT_NULL(strstr(ser.c_str(), "opt=pause_dome"));
  TEST_ASSERT_NULL(strstr(ser.c_str(), "opt=on_stop"));

  // Streaming writeTo -> streaming beginLoad/loadLine/finishLoad round-trip
  std::string streamed;
  TEST_ASSERT_TRUE(store->writeTo([&](const char *d, size_t n) {
    streamed.append(d, n);
    return true;
  }));

  std::unique_ptr<SequenceStore> store2(new SequenceStore());
  store2->beginLoad();
  size_t pos = 0;
  while (pos < streamed.size()) {
    size_t nl = streamed.find('\n', pos);
    if (nl == std::string::npos) nl = streamed.size();
    std::string line = streamed.substr(pos, nl - pos);
    store2->loadLine(line.c_str());
    pos = nl + 1;
  }
  store2->finishLoad();
  TEST_ASSERT_EQUAL_UINT8(2, store2->count());
  TEST_ASSERT_EQUAL_STRING(store->serialize().c_str(), store2->serialize().c_str());

  // Index JSON omits full events array and removed legacy fields, keeps home/relax.
  String idxJson = store->buildIndexJson(false, "", 0, 0, "");
  TEST_ASSERT_NOT_NULL(strstr(idxJson.c_str(), "\"track_count\":2"));
  TEST_ASSERT_NOT_NULL(strstr(idxJson.c_str(), "\"event_count\":2"));
  TEST_ASSERT_NOT_NULL(strstr(idxJson.c_str(), "\"home_on_stop\":true"));
  TEST_ASSERT_NOT_NULL(strstr(idxJson.c_str(), "\"relax_on_end\":true"));
  TEST_ASSERT_NULL(strstr(idxJson.c_str(), "\"pause_dome\""));
  TEST_ASSERT_NULL(strstr(idxJson.c_str(), "\"on_stop\""));
  TEST_ASSERT_NULL(strstr(idxJson.c_str(), "\"events\":["));
}

void test_upsert_rename_delete_and_high_limits() {
  std::unique_ptr<SequenceStore> store(new SequenceStore());
  TEST_ASSERT_EQUAL_UINT8(100, kMaxSequences);
  TEST_ASSERT_EQUAL_UINT8(30, kMaxTracks);
  TEST_ASSERT_EQUAL_UINT8(192, kMaxEvents);

  // Fill all 100 sequences, verify 101st fails
  for (int i = 0; i < 100; i++) {
    Sequence s;
    snprintf(s.name, sizeof(s.name), "Seq %d", i);
    s.ensureDefaultTracks();
    TEST_ASSERT_TRUE(store->upsert(s));
  }
  TEST_ASSERT_EQUAL_UINT8(100, store->count());
  Sequence extra;
  strcpy(extra.name, "Seq 100");
  TEST_ASSERT_FALSE(store->upsert(extra));

  // Rename conflict fails
  Sequence conflict;
  strcpy(conflict.name, "Seq 1");
  TEST_ASSERT_FALSE(store->upsert(conflict, "Seq 0"));

  // Delete one, then upsert with 30 tracks and 192 events
  TEST_ASSERT_TRUE(store->removeByName("seq 0"));
  TEST_ASSERT_EQUAL_UINT8(99, store->count());

  Sequence big;
  strcpy(big.name, "Mega");
  big.ensureTrackForEvent(29, false);
  TEST_ASSERT_EQUAL_UINT8(30, big.trackCount);
  for (int i = 0; i < 192; i++) {
    Event ev;
    ev.track = (uint8_t)(1 + (i % 29));
    ev.startMs = (uint32_t)(i * 10);
    ev.durationMs = 50;
    ev.type = EventType::kSerial;
    strcpy(ev.text, "@0T1");
    strcpy(ev.label, "Step");
    TEST_ASSERT_TRUE(big.addEvent(ev));
  }
  Event over;
  over.track = 1;
  TEST_ASSERT_FALSE(big.addEvent(over));
  TEST_ASSERT_TRUE(store->upsert(big));
  TEST_ASSERT_EQUAL_UINT8(100, store->count());

  // Rename Mega -> Mega2
  Sequence renamed = *store->findByName("Mega");
  strcpy(renamed.name, "Mega2");
  TEST_ASSERT_TRUE(store->upsert(renamed, "Mega"));
  TEST_ASSERT_NULL(store->findByName("Mega"));
  TEST_ASSERT_NOT_NULL(store->findByName("Mega2"));
  TEST_ASSERT_EQUAL_UINT8(192, store->findByName("Mega2")->eventCount);

  String oneJson = SequenceStore::buildOneJson(*store->findByName("Mega2"));
  TEST_ASSERT_NOT_NULL(strstr(oneJson.c_str(), "\"name\":\"Mega2\""));
  TEST_ASSERT_NOT_NULL(strstr(oneJson.c_str(), "\"index\":29"));
}

void test_loop_regions_round_trip_validation_and_durations() {
  const char *src =
      "seq=CantinaLoop\n"
      "track=0|audio|Audio\n"
      "track=1|anim|Dome\n"
      "loop=1000|2800|4|Beat\n"
      "loop=4000|5000|2|Outro\n"
      "ev=0|0|10000|audio_native|cantina|Cantina\n"
      "ev=1|1200|300|serial|BEAT_A|Beat A\n"
      "ev=1|2000|300|serial|BEAT_B|Beat B\n"
      "ev=1|3000|200|serial|MID|Mid\n"
      "ev=1|4200|300|serial|OUT|Out\n";

  config_restore::Report rep = SequenceStore::checkText(src, strlen(src));
  TEST_ASSERT_TRUE(rep.ok());

  std::unique_ptr<SequenceStore> store(new SequenceStore());
  store->loadText(src, strlen(src));
  TEST_ASSERT_EQUAL_UINT8(1, store->count());

  const Sequence &s = store->at(0);
  TEST_ASSERT_EQUAL_UINT8(2, s.loopCount);
  TEST_ASSERT_EQUAL_UINT32(1000, s.loops[0].startMs);
  TEST_ASSERT_EQUAL_UINT32(2800, s.loops[0].endMs);
  TEST_ASSERT_EQUAL_UINT8(4, s.loops[0].count);
  TEST_ASSERT_EQUAL_STRING("Beat", s.loops[0].label);

  // Raw timeline ends at 10000 (audio clip), effective wall-clock duration:
  // loop0 adds (4-1)*1800 = 5400, loop1 adds (2-1)*1000 = 1000.
  // Loop1 wall end = 4000 + 5400 + 2*1000 = 11400 > 10000.
  TEST_ASSERT_EQUAL_UINT32(10000, s.timelineDurationMs());
  TEST_ASSERT_EQUAL_UINT32(11400, s.totalDurationMs());

  // Round-trip through serialize() and check JSON fields
  String serialized = store->serialize();
  TEST_ASSERT_NOT_NULL(strstr(serialized.c_str(), "loop=1000|2800|4|Beat\n"));
  std::unique_ptr<SequenceStore> store2(new SequenceStore());
  store2->loadText(serialized.c_str(), serialized.length());
  TEST_ASSERT_EQUAL_STRING(serialized.c_str(), store2->serialize().c_str());

  String oneJson = SequenceStore::buildOneJson(s);
  TEST_ASSERT_NOT_NULL(strstr(oneJson.c_str(), "\"loops\":[{\"start_ms\":1000,\"end_ms\":2800,\"count\":4,\"label\":\"Beat\"}"));
  String idxJson = store->buildIndexJson(false, "", 0, 0, "");
  TEST_ASSERT_NOT_NULL(strstr(idxJson.c_str(), "\"loop_count\":2"));

  // Rejects overlapping loops, bad span (<100ms), count out of 2..50, and > kMaxLoops
  const char *overlap =
      "seq=Bad\n"
      "loop=1000|2000|2|A\n"
      "loop=1900|3000|2|B\n";
  TEST_ASSERT_FALSE(SequenceStore::checkText(overlap, strlen(overlap)).ok());

  const char *badSpan = "seq=Bad\nloop=1000|1050|2|Tiny\n";
  TEST_ASSERT_FALSE(SequenceStore::checkText(badSpan, strlen(badSpan)).ok());

  const char *badCount1 = "seq=Bad\nloop=1000|2000|1|One\n";
  const char *badCount51 = "seq=Bad\nloop=1000|2000|51|Many\n";
  TEST_ASSERT_FALSE(SequenceStore::checkText(badCount1, strlen(badCount1)).ok());
  TEST_ASSERT_FALSE(SequenceStore::checkText(badCount51, strlen(badCount51)).ok());

  Sequence capped;
  strcpy(capped.name, "Cap");
  for (uint32_t i = 0; i < kMaxLoops; i++) {
    LoopRegion lp;
    lp.startMs = i * 500;
    lp.endMs = i * 500 + 300;
    lp.count = 2;
    TEST_ASSERT_TRUE(capped.addLoop(lp));
  }
  LoopRegion ninth;
  ninth.startMs = 10000;
  ninth.endMs = 10500;
  ninth.count = 2;
  TEST_ASSERT_FALSE(capped.addLoop(ninth));
}

void test_servo_group_event_round_trip_validation_and_json() {
  const char *txt =
      "seq=GroupWave\n"
      "track=0|audio|Audio\n"
      "track=1|anim|Pie\n"
      "ev=1|200|800|servo_group|Pie Panels|0|100|ease-in-out|80|Pie Wave\n";
  Sequence seq;
  TEST_ASSERT_TRUE(SequenceStore::parseSingleSequence(txt, strlen(txt), seq));
  TEST_ASSERT_EQUAL_UINT8(1, seq.eventCount);
  TEST_ASSERT_EQUAL(EventType::kServoGroup, seq.events[0].type);
  TEST_ASSERT_EQUAL_STRING("Pie Panels", seq.events[0].text);
  TEST_ASSERT_EQUAL_INT8(0, seq.events[0].startPct);
  TEST_ASSERT_EQUAL_UINT8(100, seq.events[0].endPct);
  TEST_ASSERT_EQUAL(EasingKind::kEaseInOut, (EasingKind)seq.events[0].subArg);
  TEST_ASSERT_EQUAL_INT16(80, seq.events[0].intArg);

  String ser = SequenceStore::serializeSequence(seq);
  TEST_ASSERT_NOT_NULL(strstr(ser.c_str(), "ev=1|200|800|servo_group|Pie Panels|0|100|ease-in-out|80|Pie Wave\n"));

  String j = SequenceStore::buildOneJson(seq);
  TEST_ASSERT_NOT_NULL(strstr(j.c_str(), "\"type\":\"servo_group\""));
  TEST_ASSERT_NOT_NULL(strstr(j.c_str(), "\"group\":\"Pie Panels\""));
  TEST_ASSERT_NOT_NULL(strstr(j.c_str(), "\"easing\":\"ease-in-out\""));
  TEST_ASSERT_NOT_NULL(strstr(j.c_str(), "\"stagger_ms\":80"));

  // Rejects track 0, empty group name, and stagger > 5000
  const char *badTr = "seq=Bad\nev=0|0|500|servo_group|Pie Panels|0|100|linear|0|Bad\n";
  const char *badGrp = "seq=Bad\nev=1|0|500|servo_group||0|100|linear|0|Bad\n";
  const char *badStag = "seq=Bad\nev=1|0|500|servo_group|Pie Panels|0|100|linear|5001|Bad\n";
  TEST_ASSERT_FALSE(SequenceStore::checkText(badTr, strlen(badTr)).ok());
  TEST_ASSERT_FALSE(SequenceStore::checkText(badGrp, strlen(badGrp)).ok());
  TEST_ASSERT_FALSE(SequenceStore::checkText(badStag, strlen(badStag)).ok());
}

void test_servo_group_randomization_round_trip_json_and_validation() {
  const char *txt =
      "seq=RandShow\n"
      "track=0|audio|Audio\n"
      "track=1|anim|Panels\n"
      "ev=1|0|600|servo_group|Pie Panels|-1|100|ease-out|50|Rand Sub|subset|3|40|95|180|1200\n"
      "ev=1|1000|1500|servo_group|Pie Panels|0|100|linear|80|Rand Flut|flutter|0|50|100|240|200\n";
  Sequence seq;
  TEST_ASSERT_TRUE(SequenceStore::parseSingleSequence(txt, strlen(txt), seq));
  TEST_ASSERT_EQUAL_UINT8(2, seq.eventCount);

  const Event &sub = seq.events[0];
  TEST_ASSERT_EQUAL(RandMode::kSubset, (RandMode)sub.subKind);
  TEST_ASSERT_EQUAL_UINT8(3, sub.randCount);
  TEST_ASSERT_EQUAL_UINT8(40, sub.randMinPct);
  TEST_ASSERT_EQUAL_UINT8(95, sub.randMaxPct);
  TEST_ASSERT_EQUAL_UINT16(180, sub.randStaggerMaxMs);
  TEST_ASSERT_EQUAL_UINT16(1200, sub.randSpeedMs);
  TEST_ASSERT_EQUAL_STRING("Rand Sub", sub.label);

  const Event &fl = seq.events[1];
  TEST_ASSERT_EQUAL(RandMode::kFlutter, (RandMode)fl.subKind);
  TEST_ASSERT_EQUAL_UINT8(50, fl.randMinPct);
  TEST_ASSERT_EQUAL_UINT8(100, fl.randMaxPct);
  TEST_ASSERT_EQUAL_UINT16(240, fl.randStaggerMaxMs);
  TEST_ASSERT_EQUAL_UINT16(200, fl.randSpeedMs);

  String ser = SequenceStore::serializeSequence(seq);
  TEST_ASSERT_NOT_NULL(strstr(ser.c_str(), "ev=1|0|600|servo_group|Pie Panels|-1|100|ease-out|50|Rand Sub|subset|3|40|95|180|1200\n"));
  TEST_ASSERT_NOT_NULL(strstr(ser.c_str(), "ev=1|1000|1500|servo_group|Pie Panels|0|100|linear|80|Rand Flut|flutter|0|50|100|240|200\n"));

  String j = SequenceStore::buildOneJson(seq);
  TEST_ASSERT_NOT_NULL(strstr(j.c_str(), "\"rand_mode\":\"subset\""));
  TEST_ASSERT_NOT_NULL(strstr(j.c_str(), "\"rand_count\":3"));
  TEST_ASSERT_NOT_NULL(strstr(j.c_str(), "\"rand_min_pct\":40"));
  TEST_ASSERT_NOT_NULL(strstr(j.c_str(), "\"rand_max_pct\":95"));
  TEST_ASSERT_NOT_NULL(strstr(j.c_str(), "\"rand_stagger_max_ms\":180"));
  TEST_ASSERT_NOT_NULL(strstr(j.c_str(), "\"rand_speed_ms\":1200"));
  TEST_ASSERT_NOT_NULL(strstr(j.c_str(), "\"rand_mode\":\"flutter\""));

  // Rejects bad rand mode, count > 24, pct > 100, stagger > 5000, wrong field count.
  const char *badMode = "seq=B\nev=1|0|600|servo_group|P|0|100|linear|0|L|chaos|1|0|100|0|0\n";
  const char *badCnt = "seq=B\nev=1|0|600|servo_group|P|0|100|linear|0|L|subset|25|0|100|0|0\n";
  const char *badPct = "seq=B\nev=1|0|600|servo_group|P|0|100|linear|0|L|subset|2|0|101|0|0\n";
  const char *badNf = "seq=B\nev=1|0|600|servo_group|P|0|100|linear|0|L|subset|2\n";
  TEST_ASSERT_FALSE(SequenceStore::checkText(badMode, strlen(badMode)).ok());
  TEST_ASSERT_FALSE(SequenceStore::checkText(badCnt, strlen(badCnt)).ok());
  TEST_ASSERT_FALSE(SequenceStore::checkText(badPct, strlen(badPct)).ok());
  TEST_ASSERT_FALSE(SequenceStore::checkText(badNf, strlen(badNf)).ok());
}

void test_serial_events_preserve_pipe_delimiter_in_command() {
  const char *src =
      "seq=PsiPipe\n"
      "track=1|anim|PSI\n"
      "ev=1|0|20000|serial|4T6|20|Front PSI Leia\n"
      "ev=1|1000|15000|serial|@4T6|256|PSI Indefinite\n"
      "ev=1|2000|800|serial|F001|15|\n";

  config_restore::Report rep = SequenceStore::checkText(src, strlen(src));
  TEST_ASSERT_TRUE(rep.ok());

  std::unique_ptr<SequenceStore> store(new SequenceStore());
  store->loadText(src, strlen(src));
  TEST_ASSERT_EQUAL_UINT8(1, store->count());
  const Sequence &s = store->at(0);
  TEST_ASSERT_EQUAL_UINT8(3, s.eventCount);
  TEST_ASSERT_EQUAL_STRING("4T6|20", s.events[0].text);
  TEST_ASSERT_EQUAL_STRING("Front PSI Leia", s.events[0].label);
  TEST_ASSERT_EQUAL_STRING("@4T6|256", s.events[1].text);
  TEST_ASSERT_EQUAL_STRING("PSI Indefinite", s.events[1].label);
  TEST_ASSERT_EQUAL_STRING("F001|15", s.events[2].text);
  TEST_ASSERT_EQUAL_STRING("F00115", s.events[2].label);  // fallback label strips pipe

  String ser = store->serialize();
  TEST_ASSERT_NOT_NULL(strstr(ser.c_str(), "ev=1|0|20000|serial|4T6|20|Front PSI Leia\n"));
  TEST_ASSERT_NOT_NULL(strstr(ser.c_str(), "ev=1|1000|15000|serial|@4T6|256|PSI Indefinite\n"));

  // Forbidden command with pipe is still rejected.
  const char *bad = "seq=Bad\nev=1|0|500|serial|AM,DRIVE|1|Nope\n";
  TEST_ASSERT_FALSE(SequenceStore::checkText(bad, strlen(bad)).ok());
}

void test_bridge_events_round_trip_json_and_validation() {
  const char *src =
      "seq=Bridges\n"
      "track=1|anim|PSI\n"
      "ev=1|0|800|bridge|dome-front-psi|auto|4T6|20|Front PSI Leia\n"
      "ev=1|1000|500|bridge|Body HCR|none|<SH1>|\n"
      "ev=1|2000|500|bridge|a-label-that-is-32-chars-long-xx|crlf|hello|Hi\n";
  config_restore::Report rep = SequenceStore::checkText(src, strlen(src));
  TEST_ASSERT_TRUE(rep.ok());
  std::unique_ptr<SequenceStore> store(new SequenceStore());
  store->loadText(src, strlen(src));
  const Sequence &s = store->at(0);
  TEST_ASSERT_EQUAL_UINT8(3, s.eventCount);
  TEST_ASSERT_TRUE(EventType::kBridge == s.events[0].type);
  TEST_ASSERT_EQUAL_STRING("dome-front-psi", s.events[0].board);
  TEST_ASSERT_TRUE(BridgeEol::kAuto == (BridgeEol)s.events[0].subKind);
  TEST_ASSERT_EQUAL_STRING("4T6|20", s.events[0].text);  // '|' kept in the text
  TEST_ASSERT_EQUAL_STRING("Front PSI Leia", s.events[0].label);
  TEST_ASSERT_TRUE(BridgeEol::kNone == (BridgeEol)s.events[1].subKind);
  TEST_ASSERT_EQUAL_STRING("<SH1>", s.events[1].label);  // blank label: the text
  TEST_ASSERT_EQUAL_STRING("a-label-that-is-32-chars-long-xx", s.events[2].board);
  TEST_ASSERT_TRUE(BridgeEol::kCrLf == (BridgeEol)s.events[2].subKind);

  String ser = store->serialize();
  TEST_ASSERT_NOT_NULL(strstr(ser.c_str(), "ev=1|0|800|bridge|dome-front-psi|auto|4T6|20|Front PSI Leia\n"));
  TEST_ASSERT_NOT_NULL(strstr(ser.c_str(), "ev=1|1000|500|bridge|Body HCR|none|<SH1>|<SH1>\n"));
  std::unique_ptr<SequenceStore> again(new SequenceStore());
  again->loadText(ser.c_str(), ser.length());
  TEST_ASSERT_EQUAL_STRING(ser.c_str(), again->serialize().c_str());

  String json = SequenceStore::buildOneJson(store->at(0));
  TEST_ASSERT_NOT_NULL(strstr(json.c_str(),
      "\"type\":\"bridge\",\"label\":\"Front PSI Leia\",\"bridge\":\"dome-front-psi\",\"eol\":\"auto\",\"cmd\":\"4T6|20\""));

  // A blank label with '|' in the text drops the '|' (a label can't hold it).
  const char *pipe = "seq=P\nev=1|0|500|bridge|x|cr|4T6|20|\n";
  std::unique_ptr<SequenceStore> ps(new SequenceStore());
  ps->loadText(pipe, strlen(pipe));
  TEST_ASSERT_EQUAL_STRING("4T620", ps->at(0).events[0].label);

  const char *bad[] = {
      "seq=B\nev=1|0|500|bridge||auto|x|L\n",                                   // no bridge label
      "seq=B\nev=1|0|500|bridge|a-label-that-is-33-chars-long-xxx|auto|x|L\n", // label too long
      "seq=B\nev=1|0|500|bridge|psi|sideways|x|L\n",                            // unknown line ending
      "seq=B\nev=1|0|500|bridge|psi|auto||L\n",                                 // no text
      "seq=B\nev=1|0|500|bridge|psi|auto|L\n",                                  // too few fields
      "seq=B\nev=0|0|500|bridge|psi|auto|x|L\n",                                // on the audio track
  };
  for (const char *b : bad) TEST_ASSERT_FALSE_MESSAGE(SequenceStore::checkText(b, strlen(b)).ok(), b);
}

void test_bridge_line_ending_names() {
  BridgeEol e;
  const char *names[] = {"auto", "none", "cr", "lf", "crlf"};
  for (const char *n : names) {
    TEST_ASSERT_TRUE(bridgeEolFromName(n, e));
    TEST_ASSERT_EQUAL_STRING(n, bridgeEolName(e));
  }
  TEST_ASSERT_FALSE(bridgeEolFromName("CR", e));
  TEST_ASSERT_FALSE(bridgeEolFromName(nullptr, e));
}

void test_axis_events_round_trip_json_and_validation() {
  const char *src =
      "seq=Periscope\n"
      "track=0|audio|Audio\n"
      "track=1|anim|Lift\n"
      "ev=1|0|1200|axis|PERI|0|move|100|60|Raise Lift\n"
      "ev=1|1500|1000|axis|PERI|1|rel|-45|-1|Turn Left\n"
      "ev=1|2600|800|axis|PERI|1|vel|50|-1|Spin\n"
      "ev=1|3500|300|axis|PERI|*|stop|0|-1|\n";
  TEST_ASSERT_TRUE(SequenceStore::checkText(src, strlen(src)).ok());

  std::unique_ptr<SequenceStore> store(new SequenceStore());
  store->loadText(src, strlen(src));
  const Sequence &s = store->at(0);
  TEST_ASSERT_EQUAL_UINT8(4, s.eventCount);
  TEST_ASSERT_EQUAL(EventType::kAxis, s.events[0].type);
  TEST_ASSERT_EQUAL(AxisOp::kMove, (AxisOp)s.events[0].subKind);
  TEST_ASSERT_EQUAL_INT16(0, s.events[0].intArg);
  TEST_ASSERT_EQUAL_INT32(100, s.events[0].axisValue);
  TEST_ASSERT_EQUAL_INT8(60, s.events[0].axisSpeed);
  TEST_ASSERT_EQUAL_INT32(-45, s.events[1].axisValue);
  TEST_ASSERT_EQUAL_INT8(-1, s.events[1].axisSpeed);
  TEST_ASSERT_EQUAL_INT16(255, s.events[3].intArg);

  String ser = store->serialize();
  TEST_ASSERT_NOT_NULL(strstr(ser.c_str(), "ev=1|0|1200|axis|PERI|0|move|100|60|Raise Lift\n"));
  TEST_ASSERT_NOT_NULL(strstr(ser.c_str(), "ev=1|3500|300|axis|PERI|*|stop|0|-1|PERI axis stop\n"));

  String j = SequenceStore::buildOneJson(s);
  TEST_ASSERT_NOT_NULL(strstr(j.c_str(), "\"type\":\"axis\""));
  TEST_ASSERT_NOT_NULL(strstr(j.c_str(), "\"index\":\"*\""));

  // Reject wildcard on move and out-of-range vel.
  const char *badWild = "seq=Bad\nev=1|0|500|axis|PERI|*|move|50|-1|Nope\n";
  TEST_ASSERT_FALSE(SequenceStore::checkText(badWild, strlen(badWild)).ok());
  const char *badVel = "seq=Bad\nev=1|0|500|axis|PERI|1|vel|120|-1|Nope\n";
  TEST_ASSERT_FALSE(SequenceStore::checkText(badVel, strlen(badVel)).ok());
}

void test_light_events_round_trip_json_and_validation() {
  const char *src =
      "seq=Lights\n"
      "track=0|audio|Audio\n"
      "track=1|anim|Lights\n"
      "ev=1|0|300|light|PERI|*|power|1|All On\n"
      "ev=1|400|400|light|PERI|0|bright|75|Dim Ring\n"
      "ev=1|900|400|light|PERI|0|color|0A84FF|Blue Ring\n"
      "ev=1|1400|500|light|PERI|0|mode|R|Random\n"
      "ev=1|2000|500|light|PERI|0|mode|2|\n";

  std::unique_ptr<SequenceStore> store(new SequenceStore());
  store->loadText(src, strlen(src));
  const Sequence &s = store->at(0);
  TEST_ASSERT_EQUAL_UINT8(5, s.eventCount);
  TEST_ASSERT_EQUAL(EventType::kLight, s.events[0].type);
  TEST_ASSERT_EQUAL(LightOp::kPower, (LightOp)s.events[0].subKind);
  TEST_ASSERT_EQUAL_INT16(255, s.events[0].intArg);
  TEST_ASSERT_EQUAL_INT32(1, s.events[0].lightValue);
  TEST_ASSERT_EQUAL_INT32(75, s.events[1].lightValue);
  TEST_ASSERT_EQUAL_INT32(0x0A84FF, s.events[2].lightValue);
  TEST_ASSERT_EQUAL_INT32(-1, s.events[3].lightValue);
  TEST_ASSERT_EQUAL_INT32(2, s.events[4].lightValue);

  String ser = store->serialize();
  TEST_ASSERT_NOT_NULL(strstr(ser.c_str(), "ev=1|0|300|light|PERI|*|power|1|All On\n"));
  TEST_ASSERT_NOT_NULL(strstr(ser.c_str(), "ev=1|900|400|light|PERI|0|color|0A84FF|Blue Ring\n"));
  TEST_ASSERT_NOT_NULL(strstr(ser.c_str(), "ev=1|1400|500|light|PERI|0|mode|R|Random\n"));

  String j = SequenceStore::buildOneJson(s);
  TEST_ASSERT_NOT_NULL(strstr(j.c_str(), "\"type\":\"light\""));
  TEST_ASSERT_NOT_NULL(strstr(j.c_str(), "\"value\":\"0A84FF\""));
  TEST_ASSERT_NOT_NULL(strstr(j.c_str(), "\"value\":\"R\""));

  const char *badWild = "seq=Bad\nev=1|0|300|light|PERI|*|mode|1|Nope\n";
  TEST_ASSERT_FALSE(SequenceStore::checkText(badWild, strlen(badWild)).ok());
  const char *badColor = "seq=Bad\nev=1|0|300|light|PERI|0|color|GGGGGG|Nope\n";
  TEST_ASSERT_FALSE(SequenceStore::checkText(badColor, strlen(badColor)).ok());
}

int main(int argc, char **argv) {
  (void)argc; (void)argv;
  UNITY_BEGIN();
  RUN_TEST(test_round_trip_all_event_types_and_parallel_tracks);
  RUN_TEST(test_rejects_foot_drive_and_recursive_seq_commands);
  RUN_TEST(test_rejects_malformed_lines_and_track_mismatches);
  RUN_TEST(test_parse_single_sequence_and_build_json);
  RUN_TEST(test_parse_single_sequence_clears_out_on_failure);
  RUN_TEST(test_opts_servo_op_and_streaming_io);
  RUN_TEST(test_upsert_rename_delete_and_high_limits);
  RUN_TEST(test_loop_regions_round_trip_validation_and_durations);
  RUN_TEST(test_servo_group_event_round_trip_validation_and_json);
  RUN_TEST(test_servo_group_randomization_round_trip_json_and_validation);
  RUN_TEST(test_serial_events_preserve_pipe_delimiter_in_command);
  RUN_TEST(test_bridge_events_round_trip_json_and_validation);
  RUN_TEST(test_bridge_line_ending_names);
  RUN_TEST(test_axis_events_round_trip_json_and_validation);
  RUN_TEST(test_light_events_round_trip_json_and_validation);
  return UNITY_END();
}
