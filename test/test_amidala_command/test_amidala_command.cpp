// Tests for include/amidala_command.h: Amidala's own AM,... commands (P3.7).
#include <unity.h>
#include <cstring>
#include <string>
#include <vector>

#include "console/amidala_command.h"

using amcmd::Command;
using amcmd::Op;
using amcmd::Outcome;
using amcmd::Result;

void setUp() {}
void tearDown() {}

static Outcome parsed(const char *line, Command *c) {
  TEST_ASSERT_TRUE_MESSAGE(amcmd::isMine(line), line);
  return amcmd::parse(line, c);
}

static void expectOk(const char *line, Op op, int32_t arg) {
  Command c;
  Outcome o = parsed(line, &c);
  TEST_ASSERT_EQUAL_MESSAGE((int)Result::kOk, (int)o.result, line);
  TEST_ASSERT_EQUAL_STRING("", o.why);
  TEST_ASSERT_EQUAL_MESSAGE((int)op, (int)c.op, line);
  TEST_ASSERT_EQUAL_MESSAGE(arg, c.arg, line);
}

static void expectBad(const char *line, Result r, const char *why) {
  Command c;
  Outcome o = parsed(line, &c);
  TEST_ASSERT_EQUAL_MESSAGE((int)r, (int)o.result, line);
  TEST_ASSERT_EQUAL_STRING_MESSAGE(why, o.why, line);
}

void test_is_mine_only_for_the_am_prefix() {
  TEST_ASSERT_TRUE(amcmd::isMine("AM,DOME,90"));
  TEST_ASSERT_TRUE(amcmd::isMine("am,dome,90"));
  TEST_ASSERT_TRUE(amcmd::isMine("AM,"));
  TEST_ASSERT_FALSE(amcmd::isMine("AM:DOME,90"));
  TEST_ASSERT_FALSE(amcmd::isMine("AMDOME"));
  TEST_ASSERT_FALSE(amcmd::isMine("MA,goHome"));
  TEST_ASSERT_FALSE(amcmd::isMine(":OP00"));
  TEST_ASSERT_FALSE(amcmd::isMine("A"));
  TEST_ASSERT_FALSE(amcmd::isMine(""));
  TEST_ASSERT_FALSE(amcmd::isMine(nullptr));
}

void test_parse_angles_and_turns() {
  expectOk("AM,DOME,0", Op::kDomeGoTo, 0);
  expectOk("AM,DOME,90", Op::kDomeGoTo, 90);
  expectOk("AM,DOME,359", Op::kDomeGoTo, 359);
  expectOk("AM,DOME,+1", Op::kDomeTurn, 1);
  expectOk("AM,DOME,+45", Op::kDomeTurn, 45);
  expectOk("AM,DOME,-359", Op::kDomeTurn, -359);
  expectBad("AM,DOME,360", Result::kInvalid, "angle 0 to 359");
  expectBad("AM,DOME,99999", Result::kInvalid, "angle 0 to 359");
  expectBad("AM,DOME,9x", Result::kInvalid, "angle 0 to 359");
  expectBad("AM,DOME,+0", Result::kInvalid, "turn by 1 to 359 degrees");
  expectBad("AM,DOME,-360", Result::kInvalid, "turn by 1 to 359 degrees");
  expectBad("AM,DOME,+", Result::kInvalid, "turn by 1 to 359 degrees");
  expectBad("AM,DOME,--5", Result::kInvalid, "turn by 1 to 359 degrees");
}

void test_parse_actions_any_case() {
  expectOk("AM,DOME,FRONT", Op::kDomeFront, 0);
  expectOk("am,dome,front", Op::kDomeFront, 0);
  expectOk("AM,DOME,HOME", Op::kDomeHome, 0);
  expectOk("AM,DOME,STOP", Op::kDomeStop, 0);
  expectOk("AM,DOME,RESUME", Op::kDomeResume, 0);
  expectOk("AM,DOME,RANDOM,ON", Op::kDomeRandomOn, 0);
  expectOk("AM,Dome,Random,Off", Op::kDomeRandomOff, 0);
  expectOk("AM,DOME,PAUSE", Op::kDomePause, 30000);
  expectOk("AM,DOME,PAUSE,1", Op::kDomePause, 1000);
  expectOk("AM,DOME,PAUSE,300", Op::kDomePause, 300000);
}

void test_parse_cuts_line_ends_and_trailing_spaces() {
  expectOk("AM,DOME,90\r\n", Op::kDomeGoTo, 90);
  expectOk("AM,DOME,STOP  ", Op::kDomeStop, 0);
}

void test_parse_rejects_bad_commands_with_a_reason() {
  expectBad("AM,", Result::kUnknown, "unknown command");
  expectBad("AM,DRIVE,90", Result::kUnknown, "unknown command");
  expectBad("AM,DOMEX,90", Result::kUnknown, "unknown command");
  expectBad("AM,DOME,SPIN", Result::kUnknown, "unknown DOME action");
  expectBad("AM,DOME", Result::kInvalid, "DOME needs an angle or an action");
  expectBad("AM,DOME,", Result::kInvalid, "DOME needs an angle or an action");
  expectBad("AM,DOME,90,1", Result::kInvalid, "too many values");
  expectBad("AM,DOME,90,", Result::kInvalid, "too many values");
  expectBad("AM,DOME,STOP,NOW", Result::kInvalid, "too many values");
  expectBad("AM,DOME,RANDOM", Result::kInvalid, "RANDOM needs ON or OFF");
  expectBad("AM,DOME,RANDOM,MAYBE", Result::kInvalid, "RANDOM needs ON or OFF");
  expectBad("AM,DOME,RANDOM,ON,1", Result::kInvalid, "too many values");
  expectBad("AM,DOME,PAUSE,0", Result::kInvalid, "pause for 1 to 300 seconds");
  expectBad("AM,DOME,PAUSE,301", Result::kInvalid, "pause for 1 to 300 seconds");
  expectBad("AM,DOME,PAUSE,1,2", Result::kInvalid, "too many values");
  expectBad("AM,DOME,PAUSE,1,2,3", Result::kInvalid, "too many values");
}

static amcmd::DomeState ready() {
  amcmd::DomeState s;
  s.canPosition = true;
  s.homed = true;
  s.calibrated = true;
  return s;
}

static Outcome checked(const char *line, const amcmd::DomeState &s) {
  Command c;
  TEST_ASSERT_EQUAL((int)Result::kOk, (int)amcmd::parse(line, &c).result);
  return amcmd::check(c, s);
}

void test_check_allows_everything_on_a_ready_roboclaw_dome() {
  const char *all[] = {"AM,DOME,90", "AM,DOME,+10", "AM,DOME,FRONT", "AM,DOME,HOME", "AM,DOME,STOP",
                       "AM,DOME,RANDOM,ON", "AM,DOME,RANDOM,OFF", "AM,DOME,PAUSE", "AM,DOME,RESUME"};
  for (const char *l : all) TEST_ASSERT_EQUAL_MESSAGE((int)Result::kOk, (int)checked(l, ready()).result, l);
}

void test_check_refuses_every_command_without_position_sensing() {
  amcmd::DomeState s;  // a Sabertooth or PWM dome
  Outcome o = checked("AM,DOME,STOP", s);
  TEST_ASSERT_EQUAL((int)Result::kRefused, (int)o.result);
  TEST_ASSERT_EQUAL_STRING("only a RoboClaw dome can take dome commands", o.why);
  TEST_ASSERT_EQUAL((int)Result::kRefused, (int)checked("AM,DOME,90", s).result);
}

// Nothing moves under an e-stop, a power stop or switched-off dome motors;
// what only takes movement away still runs.
void test_check_refuses_movement_while_motor_lock_stops_the_dome() {
  MotorLock lock;
  lock.setEstop(true);
  amcmd::DomeState s = ready();
  s.stopped = amcmd::domeStoppedReason(lock);
  const char *moves[] = {"AM,DOME,90", "AM,DOME,-10", "AM,DOME,FRONT", "AM,DOME,HOME", "AM,DOME,RANDOM,ON"};
  for (const char *l : moves) {
    Outcome o = checked(l, s);
    TEST_ASSERT_EQUAL_MESSAGE((int)Result::kRefused, (int)o.result, l);
    TEST_ASSERT_EQUAL_STRING("the e-stop is on", o.why);
  }
  const char *safe[] = {"AM,DOME,STOP", "AM,DOME,RANDOM,OFF", "AM,DOME,PAUSE,5", "AM,DOME,RESUME"};
  for (const char *l : safe) TEST_ASSERT_EQUAL_MESSAGE((int)Result::kOk, (int)checked(l, s).result, l);
}

void test_dome_stopped_reason_names_each_lock() {
  MotorLock lock;
  TEST_ASSERT_NULL(amcmd::domeStoppedReason(lock));
  lock.setDomeMotorOff(true);
  TEST_ASSERT_EQUAL_STRING("the dome motors are switched off", amcmd::domeStoppedReason(lock));
  lock.setPowerStopDome(true);
  TEST_ASSERT_EQUAL_STRING("a power stop is on", amcmd::domeStoppedReason(lock));
  lock.setEstop(true);
  TEST_ASSERT_EQUAL_STRING("the e-stop is on", amcmd::domeStoppedReason(lock));
  // A drive-only power stop or drive motors off leave the dome alone.
  MotorLock drive;
  drive.setPowerStopDrive(true);
  drive.setDriveMotorsOff(true);
  TEST_ASSERT_NULL(amcmd::domeStoppedReason(drive));
}

void test_check_needs_calibration_and_home_to_position() {
  amcmd::DomeState s = ready();
  s.calibrated = false;
  TEST_ASSERT_EQUAL_STRING("the dome isn't calibrated (dome=calibrate)", checked("AM,DOME,90", s).why);
  TEST_ASSERT_EQUAL((int)Result::kOk, (int)checked("AM,DOME,HOME", s).result);
  s = ready();
  s.homed = false;
  TEST_ASSERT_EQUAL_STRING("the dome hasn't found home yet", checked("AM,DOME,FRONT", s).why);
  TEST_ASSERT_EQUAL_STRING("the dome hasn't found home yet", checked("AM,DOME,RANDOM,ON", s).why);
  TEST_ASSERT_EQUAL((int)Result::kOk, (int)checked("AM,DOME,HOME", s).result);
}

static std::vector<std::string> sRan;
static void record(void *, const char *piece) { sRan.push_back(piece); }

static std::string playRef(const char *line) {
  Command c;
  Outcome o = parsed(line, &c);
  TEST_ASSERT_EQUAL_MESSAGE((int)Result::kOk, (int)o.result, line);
  TEST_ASSERT_EQUAL_MESSAGE((int)Op::kAudioPlay, (int)c.op, line);
  return c.ref;
}

void test_parse_audio_play_takes_the_rest_of_the_line() {
  TEST_ASSERT_EQUAL_STRING("beep", playRef("AM,AUDIO,PLAY,beep").c_str());
  TEST_ASSERT_EQUAL_STRING("happy/chirp", playRef("am,audio,play,happy/chirp\r\n").c_str());
  TEST_ASSERT_EQUAL_STRING("happy", playRef("AM,AUDIO,PLAY,happy").c_str());          // a folder: random
  TEST_ASSERT_EQUAL_STRING("hello, world", playRef("AM,AUDIO,PLAY,hello, world").c_str());
  TEST_ASSERT_EQUAL_STRING("a,b,c,d,e", playRef("AM,AUDIO,PLAY,a,b,c,d,e").c_str());  // past Fields::kMax
  TEST_ASSERT_EQUAL_STRING("STOP", playRef("AM,AUDIO,PLAY,STOP").c_str());            // a sound called stop
  TEST_ASSERT_EQUAL_STRING("beep", playRef("AM,AUDIO,PLAY,  beep  ").c_str());
  std::string longest = "AM,AUDIO,PLAY," + std::string(amcmd::kMaxRef - 1, 'x');
  TEST_ASSERT_EQUAL(amcmd::kMaxRef - 1, playRef(longest.c_str()).size());
}

void test_parse_audio_play_refusals() {
  expectBad("AM,AUDIO,PLAY", Result::kInvalid, "PLAY needs a sound");
  expectBad("AM,AUDIO,PLAY,", Result::kInvalid, "PLAY needs a sound");
  expectBad("AM,AUDIO,PLAY,   ", Result::kInvalid, "PLAY needs a sound");
  std::string tooLong = "AM,AUDIO,PLAY," + std::string(amcmd::kMaxRef, 'x');
  expectBad(tooLong.c_str(), Result::kInvalid, "that sound's name is too long");
  expectBad("AM,AUDIO,PLAY,a\tb", Result::kInvalid, "a sound's name can't hold control characters");
}

void test_parse_audio_stop_volume_and_mute() {
  expectOk("AM,AUDIO,STOP", Op::kAudioStop, 0);
  expectOk("AM,AUDIO,VOL,0", Op::kAudioVolume, 0);
  expectOk("am,audio,vol,100", Op::kAudioVolume, 100);
  expectOk("AM,AUDIO,VOL,+10", Op::kAudioVolumeStep, 10);
  expectOk("AM,AUDIO,VOL,-5", Op::kAudioVolumeStep, -5);
  expectOk("AM,AUDIO,MUTE,ON", Op::kAudioMuteOn, 0);
  expectOk("AM,AUDIO,MUTE,off", Op::kAudioMuteOff, 0);
  expectOk("AM,AUDIO,MUTE,Toggle", Op::kAudioMuteToggle, 0);
  expectOk("AM,AUDIO,MUSE,ON", Op::kAudioMuseOn, 0);
  expectOk("AM,AUDIO,MUSE,off", Op::kAudioMuseOff, 0);
  expectOk("AM,AUDIO,MUSE,Toggle", Op::kAudioMuseToggle, 0);
}

void test_parse_audio_rejects_bad_commands_with_a_reason() {
  expectBad("AM,AUDIO", Result::kInvalid, "AUDIO needs PLAY, STOP, VOL, MUTE or MUSE");
  expectBad("AM,AUDIO,", Result::kInvalid, "AUDIO needs PLAY, STOP, VOL, MUTE or MUSE");
  expectBad("AM,AUDIO,SING", Result::kUnknown, "unknown AUDIO action");
  expectBad("AM,AUDIO,STOP,NOW", Result::kInvalid, "too many values");
  expectBad("AM,AUDIO,VOL", Result::kInvalid, "VOL needs 0 to 100, or +n / -n");
  expectBad("AM,AUDIO,VOL,", Result::kInvalid, "VOL needs 0 to 100, or +n / -n");
  expectBad("AM,AUDIO,VOL,101", Result::kInvalid, "volume 0 to 100");
  expectBad("AM,AUDIO,VOL,loud", Result::kInvalid, "volume 0 to 100");
  expectBad("AM,AUDIO,VOL,+0", Result::kInvalid, "turn the volume by 1 to 100");
  expectBad("AM,AUDIO,VOL,-101", Result::kInvalid, "turn the volume by 1 to 100");
  expectBad("AM,AUDIO,VOL,50,60", Result::kInvalid, "VOL needs 0 to 100, or +n / -n");
  expectBad("AM,AUDIO,MUTE", Result::kInvalid, "MUTE needs ON, OFF or TOGGLE");
  expectBad("AM,AUDIO,MUTE,MAYBE", Result::kInvalid, "MUTE needs ON, OFF or TOGGLE");
  expectBad("AM,AUDIO,MUTE,ON,1,2", Result::kInvalid, "too many values");
  expectBad("AM,AUDIO,MUSE", Result::kInvalid, "MUSE needs ON, OFF or TOGGLE");
  expectBad("AM,AUDIO,MUSE,MAYBE", Result::kInvalid, "MUSE needs ON, OFF or TOGGLE");
  expectBad("AM,AUDIO,MUSE,ON,1,2", Result::kInvalid, "too many values");
}

void test_audio_commands_are_audio_and_dome_ones_arent() {
  TEST_ASSERT_TRUE(amcmd::isAudio(Op::kAudioPlay));
  TEST_ASSERT_TRUE(amcmd::isAudio(Op::kAudioMuteToggle));
  TEST_ASSERT_TRUE(amcmd::isAudio(Op::kAudioMuseOn));
  TEST_ASSERT_TRUE(amcmd::isAudio(Op::kAudioMuseOff));
  TEST_ASSERT_TRUE(amcmd::isAudio(Op::kAudioMuseToggle));
  TEST_ASSERT_FALSE(amcmd::isAudio(Op::kDomeResume));
  TEST_ASSERT_FALSE(amcmd::isAudio(Op::kDomeGoTo));
}

void test_check_audio_needs_a_board_and_play_needs_names() {
  Command play, vol;
  play.op = Op::kAudioPlay;
  vol.op = Op::kAudioVolume;
  amcmd::AudioState none, hcr, native;
  hcr.board = true;
  native.board = native.byName = true;
  TEST_ASSERT_EQUAL_STRING("no audio board is set", amcmd::checkAudio(vol, none).why);
  TEST_ASSERT_EQUAL((int)Result::kRefused, (int)amcmd::checkAudio(play, none).result);
  TEST_ASSERT_EQUAL((int)Result::kOk, (int)amcmd::checkAudio(vol, hcr).result);
  TEST_ASSERT_EQUAL_STRING("only Amidala's own player plays sounds by name", amcmd::checkAudio(play, hcr).why);
  TEST_ASSERT_EQUAL((int)Result::kOk, (int)amcmd::checkAudio(play, native).result);
}

void test_stepped_volume_stays_in_range() {
  TEST_ASSERT_EQUAL(60, amcmd::steppedVolume(50, 10));
  TEST_ASSERT_EQUAL(100, amcmd::steppedVolume(95, 10));
  TEST_ASSERT_EQUAL(0, amcmd::steppedVolume(5, -10));
  TEST_ASSERT_EQUAL(0, amcmd::steppedVolume(0, -100));
  TEST_ASSERT_EQUAL(100, amcmd::steppedVolume(100, 100));
}


void test_route_runs_amidala_pieces_and_keeps_the_rest() {
  char rest[64];
  sRan.clear();
  TEST_ASSERT_EQUAL(2, amcmd::route("DM:ALARM|AM,DOME,90|:OP00|am,dome,stop", '|', record, nullptr, rest, sizeof(rest)));
  TEST_ASSERT_EQUAL(2, (int)sRan.size());
  TEST_ASSERT_EQUAL_STRING("AM,DOME,90", sRan[0].c_str());
  TEST_ASSERT_EQUAL_STRING("am,dome,stop", sRan[1].c_str());
  TEST_ASSERT_EQUAL_STRING("DM:ALARM|:OP00", rest);

  sRan.clear();
  TEST_ASSERT_EQUAL(1, amcmd::route("AM,DOME,FRONT", ':', record, nullptr, rest, sizeof(rest)));
  TEST_ASSERT_EQUAL_STRING("", rest);

  sRan.clear();
  TEST_ASSERT_EQUAL(0, amcmd::route(":OP00:CL00", ':', record, nullptr, rest, sizeof(rest)));
  TEST_ASSERT_EQUAL(0, (int)sRan.size());
  TEST_ASSERT_EQUAL_STRING("OP00:CL00", rest);
}

void test_route_cuts_an_overlong_piece_but_still_runs_it() {
  std::string longCmd = "AM,DOME," + std::string(200, '9');
  char rest[16];
  sRan.clear();
  TEST_ASSERT_EQUAL(1, amcmd::route(longCmd.c_str(), '|', record, nullptr, rest, sizeof(rest)));
  TEST_ASSERT_EQUAL((size_t)amcmd::kMaxLine, sRan[0].size());
  Command c;
  TEST_ASSERT_EQUAL((int)Result::kInvalid, (int)amcmd::parse(sRan[0].c_str(), &c).result);
}

static std::vector<std::string> feedAll(amcmd::LineReader &r, const std::string &bytes) {
  std::vector<std::string> lines;
  for (char ch : bytes)
    if (r.feed((uint8_t)ch)) lines.push_back(r.line());
  return lines;
}

void test_line_reader_splits_on_cr_and_lf() {
  amcmd::LineReader r;
  auto lines = feedAll(r, "AM,DOME,90\r\n\nB\rAM,DOME,STOP\n");
  TEST_ASSERT_EQUAL(3, (int)lines.size());
  TEST_ASSERT_EQUAL_STRING("AM,DOME,90", lines[0].c_str());
  TEST_ASSERT_EQUAL_STRING("B", lines[1].c_str());
  TEST_ASSERT_EQUAL_STRING("AM,DOME,STOP", lines[2].c_str());
  // A line without its end yet is held back.
  TEST_ASSERT_EQUAL(0, (int)feedAll(r, "AM,DOME").size());
  lines = feedAll(r, ",FRONT\n");
  TEST_ASSERT_EQUAL_STRING("AM,DOME,FRONT", lines[0].c_str());
}

void test_line_reader_drops_an_overlong_line_whole() {
  amcmd::LineReader r;
  std::string junk(amcmd::kMaxLine, 'x');
  auto lines = feedAll(r, junk + "AM,DOME,90\nAM,DOME,STOP\n");
  TEST_ASSERT_EQUAL(1, (int)lines.size());
  TEST_ASSERT_EQUAL_STRING("AM,DOME,STOP", lines[0].c_str());
  // Exactly kMaxLine characters still fit.
  lines = feedAll(r, junk + "\n");
  TEST_ASSERT_EQUAL(1, (int)lines.size());
  TEST_ASSERT_EQUAL(amcmd::kMaxLine, lines[0].size());
}

void test_parse_and_check_seq_commands() {
  Command c;
  Outcome o = parsed("AM,SEQ,Scream & Panels", &c);
  TEST_ASSERT_EQUAL((int)Result::kOk, (int)o.result);
  TEST_ASSERT_EQUAL((int)Op::kSeqRun, (int)c.op);
  TEST_ASSERT_TRUE(amcmd::isSequence(c.op));
  TEST_ASSERT_FALSE(amcmd::isAudio(c.op));
  TEST_ASSERT_EQUAL_STRING("Scream & Panels", c.ref);

  o = parsed("am,seq,  stop \r\n", &c);
  TEST_ASSERT_EQUAL((int)Result::kOk, (int)o.result);
  TEST_ASSERT_EQUAL((int)Op::kSeqStop, (int)c.op);
  TEST_ASSERT_TRUE(amcmd::isSequence(c.op));

  expectBad("AM,SEQ", Result::kInvalid, "SEQ needs a sequence name or STOP");
  expectBad("AM,SEQ,   ", Result::kInvalid, "SEQ needs a sequence name or STOP");
  expectBad("AM,SEQ,a\tb", Result::kInvalid, "a sequence's name can't hold control characters");
  std::string tooLong = "AM,SEQ," + std::string(amcmd::kMaxRef, 'x');
  expectBad(tooLong.c_str(), Result::kInvalid, "that sequence's name is too long");

  // checkSeq
  parsed("AM,SEQ,Cantina", &c);
  amcmd::SeqState okState{false, true};
  amcmd::SeqState missingState{false, false};
  amcmd::SeqState stoppedState{true, true};
  TEST_ASSERT_EQUAL((int)Result::kOk, (int)amcmd::checkSeq(c, okState).result);
  TEST_ASSERT_EQUAL((int)Result::kInvalid, (int)amcmd::checkSeq(c, missingState).result);
  TEST_ASSERT_EQUAL((int)Result::kRefused, (int)amcmd::checkSeq(c, stoppedState).result);

  parsed("AM,SEQ,STOP", &c);
  TEST_ASSERT_EQUAL((int)Result::kOk, (int)amcmd::checkSeq(c, stoppedState).result);
}

void test_parse_and_check_i2c_commands() {
  Command c;
  Outcome o = parsed("AM,I2C,10,HELLO", &c);
  TEST_ASSERT_EQUAL((int)Result::kOk, (int)o.result);
  TEST_ASSERT_EQUAL((int)Op::kI2cSend, (int)c.op);
  TEST_ASSERT_TRUE(amcmd::isI2c(c.op));
  TEST_ASSERT_FALSE(amcmd::isAudio(c.op));
  TEST_ASSERT_FALSE(amcmd::isSequence(c.op));
  TEST_ASSERT_EQUAL(10, c.arg);
  TEST_ASSERT_EQUAL_STRING("HELLO", c.ref);

  // Commas and spaces preserved; CR/LF stripped.
  o = parsed("am,i2c,127,a,b,c,d \r\n", &c);
  TEST_ASSERT_EQUAL((int)Result::kOk, (int)o.result);
  TEST_ASSERT_EQUAL((int)Op::kI2cSend, (int)c.op);
  TEST_ASSERT_EQUAL(127, c.arg);
  TEST_ASSERT_EQUAL_STRING("a,b,c,d ", c.ref);

  // Single-space payload is valid (used by command-library min char test).
  o = parsed("AM,I2C,1, ", &c);
  TEST_ASSERT_EQUAL((int)Result::kOk, (int)o.result);
  TEST_ASSERT_EQUAL(1, c.arg);
  TEST_ASSERT_EQUAL_STRING(" ", c.ref);

  // BYTE form
  o = parsed("AM,I2C,BYTE,42,255\r\n", &c);
  TEST_ASSERT_EQUAL((int)Result::kOk, (int)o.result);
  TEST_ASSERT_EQUAL((int)Op::kI2cByte, (int)c.op);
  TEST_ASSERT_TRUE(amcmd::isI2c(c.op));
  TEST_ASSERT_EQUAL(42, c.arg);
  TEST_ASSERT_EQUAL(255, c.arg2);

  o = parsed("am,i2c,byte,1,0", &c);
  TEST_ASSERT_EQUAL((int)Result::kOk, (int)o.result);
  TEST_ASSERT_EQUAL(1, c.arg);
  TEST_ASSERT_EQUAL(0, c.arg2);

  // Error cases
  expectBad("AM,I2C", Result::kInvalid, "I2C needs an address and text, or BYTE,<addr>,<val>");
  expectBad("AM,I2C,", Result::kInvalid, "I2C needs an address and text, or BYTE,<addr>,<val>");
  expectBad("AM,I2C,0,HI", Result::kInvalid, "I2C address 1 to 127");
  expectBad("AM,I2C,128,HI", Result::kInvalid, "I2C address 1 to 127");
  expectBad("AM,I2C,abc,HI", Result::kInvalid, "I2C address 1 to 127");
  expectBad("AM,I2C,10", Result::kInvalid, "I2C needs text to send");
  expectBad("AM,I2C,10,", Result::kInvalid, "I2C needs text to send");
  expectBad("AM,I2C,10,a\tb", Result::kInvalid, "I2C text must be printable ASCII");
  std::string tooLong = "AM,I2C,10," + std::string(amcmd::kMaxRef, 'x');
  expectBad(tooLong.c_str(), Result::kInvalid, "that I2C payload is too long");

  expectBad("AM,I2C,BYTE,10", Result::kInvalid, "BYTE needs an address (1-127) and a value (0-255)");
  expectBad("AM,I2C,BYTE,0,1", Result::kInvalid, "I2C address 1 to 127");
  expectBad("AM,I2C,BYTE,128,1", Result::kInvalid, "I2C address 1 to 127");
  expectBad("AM,I2C,BYTE,10,256", Result::kInvalid, "byte value 0 to 255");
  expectBad("AM,I2C,BYTE,10,1,2", Result::kInvalid, "too many values");

  // checkI2c
  amcmd::I2cState off{false};
  amcmd::I2cState on{true};
  TEST_ASSERT_EQUAL((int)Result::kRefused, (int)amcmd::checkI2c(c, off).result);
  TEST_ASSERT_EQUAL_STRING("I2C is disabled (enable it in Serial & I2C)", amcmd::checkI2c(c, off).why);
  TEST_ASSERT_EQUAL((int)Result::kOk, (int)amcmd::checkI2c(c, on).result);
}

void test_parse_and_check_bridge_commands() {
  Command c;
  Outcome o = parsed("AM,BRIDGE,dome-psi,4T6|20", &c);
  TEST_ASSERT_EQUAL((int)Result::kOk, (int)o.result);
  TEST_ASSERT_EQUAL((int)Op::kBridgeSend, (int)c.op);
  TEST_ASSERT_TRUE(amcmd::isBridge(c.op));
  TEST_ASSERT_FALSE(amcmd::isI2c(c.op));
  TEST_ASSERT_EQUAL_STRING("dome-psi", c.label);
  TEST_ASSERT_EQUAL_STRING("4T6|20", c.ref);

  // The text keeps its commas and spaces; CR/LF are cut. Any case.
  o = parsed("am,bridge,Body Maestro,a,b, c \r\n", &c);
  TEST_ASSERT_EQUAL((int)Result::kOk, (int)o.result);
  TEST_ASSERT_EQUAL_STRING("Body Maestro", c.label);
  TEST_ASSERT_EQUAL_STRING("a,b, c ", c.ref);

  std::string label32(32, 'L');
  std::string ok = "AM,BRIDGE," + label32 + ",x";
  TEST_ASSERT_EQUAL((int)Result::kOk, (int)parsed(ok.c_str(), &c).result);

  expectBad("AM,BRIDGE", Result::kInvalid, "BRIDGE needs a bridge's label and text");
  expectBad("AM,BRIDGE,,x", Result::kInvalid, "BRIDGE needs a bridge's label and text");
  expectBad("AM,BRIDGE,psi", Result::kInvalid, "BRIDGE needs text to send");
  expectBad("AM,BRIDGE,psi,", Result::kInvalid, "BRIDGE needs text to send");
  expectBad("AM,BRIDGE,psi,a\tb", Result::kInvalid, "the text can't hold control characters");
  std::string label33 = "AM,BRIDGE," + std::string(33, 'L') + ",x";
  expectBad(label33.c_str(), Result::kInvalid, "a bridge's label is 32 characters at most");
  std::string badLabel = "AM,BRIDGE,ps\x01i,x";
  expectBad(badLabel.c_str(), Result::kInvalid, "a bridge's label is printable ASCII");
  std::string tooLong = "AM,BRIDGE,p," + std::string(amcmd::kMaxRef, 'x');
  expectBad(tooLong.c_str(), Result::kInvalid, "that text is too long");

  // checkBridge: no CAN, CAN off, the e-stop, then fine.
  parsed("AM,BRIDGE,psi,x", &c);
  amcmd::BridgeState s;
  TEST_ASSERT_EQUAL_STRING("bridges need CAN (Amidala V2)", amcmd::checkBridge(c, s).why);
  s.hasCan = true;
  TEST_ASSERT_EQUAL_STRING("CAN is off", amcmd::checkBridge(c, s).why);
  s.canOn = true;
  s.estop = true;
  TEST_ASSERT_EQUAL((int)Result::kRefused, (int)amcmd::checkBridge(c, s).result);
  TEST_ASSERT_EQUAL_STRING("the e-stop is on", amcmd::checkBridge(c, s).why);
  s.estop = false;
  TEST_ASSERT_EQUAL((int)Result::kOk, (int)amcmd::checkBridge(c, s).result);
}

void test_is_dome_console_cmd() {
  TEST_ASSERT_TRUE(amcmd::isDomeConsoleCmd("dome=home"));
  TEST_ASSERT_TRUE(amcmd::isDomeConsoleCmd("dome=status"));
  TEST_ASSERT_TRUE(amcmd::isDomeConsoleCmd("DOME=FRONT"));
  TEST_ASSERT_TRUE(amcmd::isDomeConsoleCmd("DoMe=+45"));
  TEST_ASSERT_FALSE(amcmd::isDomeConsoleCmd("dome="));
  TEST_ASSERT_FALSE(amcmd::isDomeConsoleCmd("dom"));
  TEST_ASSERT_FALSE(amcmd::isDomeConsoleCmd(""));
  TEST_ASSERT_FALSE(amcmd::isDomeConsoleCmd(nullptr));
  TEST_ASSERT_FALSE(amcmd::isDomeConsoleCmd("domespeed=50"));
}

int main(int, char **) {
  UNITY_BEGIN();
  RUN_TEST(test_is_mine_only_for_the_am_prefix);
  RUN_TEST(test_parse_angles_and_turns);
  RUN_TEST(test_parse_actions_any_case);
  RUN_TEST(test_parse_cuts_line_ends_and_trailing_spaces);
  RUN_TEST(test_parse_rejects_bad_commands_with_a_reason);
  RUN_TEST(test_check_allows_everything_on_a_ready_roboclaw_dome);
  RUN_TEST(test_check_refuses_every_command_without_position_sensing);
  RUN_TEST(test_check_refuses_movement_while_motor_lock_stops_the_dome);
  RUN_TEST(test_dome_stopped_reason_names_each_lock);
  RUN_TEST(test_check_needs_calibration_and_home_to_position);
  RUN_TEST(test_parse_audio_play_takes_the_rest_of_the_line);
  RUN_TEST(test_parse_audio_play_refusals);
  RUN_TEST(test_parse_audio_stop_volume_and_mute);
  RUN_TEST(test_parse_audio_rejects_bad_commands_with_a_reason);
  RUN_TEST(test_audio_commands_are_audio_and_dome_ones_arent);
  RUN_TEST(test_check_audio_needs_a_board_and_play_needs_names);
  RUN_TEST(test_stepped_volume_stays_in_range);
  RUN_TEST(test_route_runs_amidala_pieces_and_keeps_the_rest);
  RUN_TEST(test_route_cuts_an_overlong_piece_but_still_runs_it);
  RUN_TEST(test_line_reader_splits_on_cr_and_lf);
  RUN_TEST(test_line_reader_drops_an_overlong_line_whole);
  RUN_TEST(test_parse_and_check_seq_commands);
  RUN_TEST(test_parse_and_check_i2c_commands);
  RUN_TEST(test_parse_and_check_bridge_commands);
  RUN_TEST(test_is_dome_console_cmd);
  return UNITY_END();
}
