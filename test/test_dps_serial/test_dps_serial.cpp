// test_dps_serial.cpp
// Tests for include/dps_serial.h -- the DroidPowerSense serial protocol.
// Fixture lines follow the formats in DroidPowerSense docs/firmware-design.md
// ("Serial"); their checksums were computed separately (in Python), not by
// the code under test.

#include "power/dps_serial.h"
#include <unity.h>

using namespace dps;
using namespace dps::serial;

void setUp(void) {}
void tearDown(void) {}

static ParsedLine parse(const char *line) {
  ParsedLine p;
  parseLine(line, &p);
  return p;
}

// ---- Checksum and framing ------------------------------------------------------

void test_checksum_is_xor_between_dollar_and_star() {
  const char *body = "DPS,OK,SAVE";
  TEST_ASSERT_EQUAL_HEX8(0x42, checksum(body, body + strlen(body)));
  TEST_ASSERT_EQUAL_HEX8(0x00, checksum(body, body));
  TEST_ASSERT_EQUAL(10, hexDigit('A'));
  TEST_ASSERT_EQUAL(15, hexDigit('f'));
  TEST_ASSERT_EQUAL(-1, hexDigit('g'));
}

void test_bad_checksum_is_rejected() {
  ParsedLine p = parse("$DPS,OK,SAVE*43");
  TEST_ASSERT_EQUAL((int)LineType::kInvalid, (int)p.type);
  TEST_ASSERT_EQUAL((int)ParseError::kChecksum, (int)p.error);
  // A changed field with the original checksum.
  p = parse("$DPS,S,1,123456,24100,23950,-850,65,0001*3B");
  TEST_ASSERT_EQUAL((int)ParseError::kChecksum, (int)p.error);
}

void test_lowercase_checksum_digits_are_accepted() {
  TEST_ASSERT_EQUAL((int)LineType::kOk, (int)parse("$DPS,OK,CUTOFF,PENDING_REGEN*39").type);
  TEST_ASSERT_EQUAL((int)LineType::kStatus, (int)parse("$DPS,S,1,123456,24100,23950,-850,64,0001*3b").type);
}

void test_garbage_and_truncated_lines_are_rejected() {
  const char *bad[] = {
    "",
    "hello world",
    "$GPS,OK,SAVE*42",               // not DPS
    "$DPS,OK,SAVE",                  // no checksum
    "$DPS,OK,SAVE*4",                // one digit
    "$DPS,OK,SAVE*4G",               // not hex
    "$DPS,OK,SAVE*42X",              // trailing junk
    "$DPS,S,1,123456,24100,23950",   // truncated mid-line
    "DPS,OK,SAVE*42",                // no '$'
    "\x01\x02\x03\xff$DPS*00",
  };
  for (const char *line : bad) {
    ParsedLine p = parse(line);
    TEST_ASSERT_EQUAL_MESSAGE((int)LineType::kInvalid, (int)p.type, line);
    TEST_ASSERT_EQUAL_MESSAGE((int)ParseError::kFormat, (int)p.error, line);
  }
  ParsedLine p;
  TEST_ASSERT_FALSE(parseLine(nullptr, &p));
}

void test_unknown_line_type() {
  ParsedLine p = parse("$DPS,X,1,2*30");
  TEST_ASSERT_EQUAL((int)ParseError::kType, (int)p.error);
}

void test_known_type_with_wrong_fields() {
  ParsedLine p = parse("$DPS,S,1,2,3*24");
  TEST_ASSERT_EQUAL((int)ParseError::kFields, (int)p.error);
  TEST_ASSERT_EQUAL(0, p.reading.circuit);  // nothing half-filled
}

// ---- Each line type -------------------------------------------------------------

void test_status_line() {
  ParsedLine p = parse("$DPS,S,1,123456,24100,23950,-850,64,0001*3B");
  TEST_ASSERT_EQUAL((int)LineType::kStatus, (int)p.type);
  TEST_ASSERT_EQUAL(1, p.reading.circuit);
  TEST_ASSERT_EQUAL(123456, p.uptimeMs);
  TEST_ASSERT_EQUAL(24100, p.reading.vbatMv);
  TEST_ASSERT_EQUAL(23950, p.reading.voutMv);
  TEST_ASSERT_EQUAL(-850, p.reading.currentMa);  // regen
  TEST_ASSERT_EQUAL(64, p.reading.socPct);
  TEST_ASSERT_EQUAL(0x0001, p.reading.flags);
  TEST_ASSERT_EQUAL(kAbsent, p.reading.presetId);
}

void test_status_line_unconfigured_soc() {
  ParsedLine p = parse("$DPS,S,2,99,20100,0,0,-,0083*33");
  TEST_ASSERT_EQUAL((int)LineType::kStatus, (int)p.type);
  TEST_ASSERT_EQUAL(kSocUnknown, p.reading.socPct);
  TEST_ASSERT_EQUAL(0x0083, p.reading.flags);
  TEST_ASSERT_EQUAL(0, p.reading.voutMv);
}

void test_battery_line() {
  ParsedLine p = parse("$DPS,B,1,2,FLEX 24V tool pack,64,23800,5000,1820,42,37*57");
  TEST_ASSERT_EQUAL((int)LineType::kBattery, (int)p.type);
  TEST_ASSERT_EQUAL(1, p.reading.circuit);
  TEST_ASSERT_EQUAL(2, p.reading.presetId);
  TEST_ASSERT_EQUAL_STRING("FLEX 24V tool pack", p.reading.presetName);
  TEST_ASSERT_EQUAL(64, p.reading.socPct);
  TEST_ASSERT_EQUAL(23800, p.reading.restMv);
  TEST_ASSERT_EQUAL(5000, p.reading.capacityMah);
  TEST_ASSERT_EQUAL(1820, p.reading.usedMah);
  TEST_ASSERT_EQUAL(42, p.reading.rMohm);
  TEST_ASSERT_EQUAL(37, p.reading.boardTempC);
  TEST_ASSERT_EQUAL(kAbsent, p.reading.flags);
}

void test_battery_line_unconfigured_with_empty_name_and_negative_temp() {
  ParsedLine p = parse("$DPS,B,2,0,,-,24100,0,0,40,-5*01");
  TEST_ASSERT_EQUAL((int)LineType::kBattery, (int)p.type);
  TEST_ASSERT_EQUAL(0, p.reading.presetId);
  TEST_ASSERT_EQUAL_STRING("", p.reading.presetName);
  TEST_ASSERT_EQUAL(kSocUnknown, p.reading.socPct);
  TEST_ASSERT_EQUAL(-5, p.reading.boardTempC);
}

// Regression: the spec has an unconfigured board send "-" as the preset
// name; it was kept as the name and shown under Charge instead of "no preset".
void test_battery_line_unconfigured_dash_name_means_no_name() {
  ParsedLine p = parse("$DPS,B,1,0,-,-,24100,0,0,40,-5*2F");
  TEST_ASSERT_EQUAL((int)LineType::kBattery, (int)p.type);
  TEST_ASSERT_EQUAL(0, p.reading.presetId);
  TEST_ASSERT_EQUAL_STRING("", p.reading.presetName);
  PowerModel m;
  m.apply(p.reading, {LinkType::kSerial, 1}, 100);
  TEST_ASSERT_EQUAL_STRING("", m.circuit(1)->presetName);
}

void test_event_line() {
  ParsedLine p = parse("$DPS,E,1,600000,LOW_BATT_CRITICAL,30*46");
  TEST_ASSERT_EQUAL((int)LineType::kEvent, (int)p.type);
  TEST_ASSERT_EQUAL(1, p.circuit);
  TEST_ASSERT_EQUAL(600000, p.uptimeMs);
  TEST_ASSERT_EQUAL(kEventLowBattCritical, p.eventCode);
  TEST_ASSERT_EQUAL(30, p.eventArg);
  TEST_ASSERT_EQUAL_STRING("LOW_BATT_CRITICAL", p.name);
}

void test_event_line_with_unknown_name_still_parses() {
  // A newer board's event: valid line, code 0.
  ParsedLine p = parse("$DPS,E,2,10,SOMETHING_NEW,7*61");
  TEST_ASSERT_EQUAL((int)LineType::kEvent, (int)p.type);
  TEST_ASSERT_EQUAL(0, p.eventCode);
  TEST_ASSERT_EQUAL_STRING("SOMETHING_NEW", p.name);
}

void test_preset_lines() {
  ParsedLine p = parse("$DPS,P,0,5,1,LIION,5,20500,16000,18V/20V Max tool pack*26");
  TEST_ASSERT_EQUAL((int)LineType::kPreset, (int)p.type);
  TEST_ASSERT_EQUAL(0, p.presetIndex);
  TEST_ASSERT_EQUAL(5, p.presetCount);
  TEST_ASSERT_EQUAL(1, p.preset.id);
  TEST_ASSERT_EQUAL((int)Chemistry::kLiIon, (int)p.preset.chemistry);
  TEST_ASSERT_EQUAL(5, p.preset.cells);
  TEST_ASSERT_EQUAL(20500, p.preset.fullMv);
  TEST_ASSERT_EQUAL(16000, p.preset.emptyMv);
  TEST_ASSERT_EQUAL_STRING("18V/20V Max tool pack", p.preset.name);

  p = parse("$DPS,P,4,5,5,LIFEPO4,8,27200,23200,8S LiFePO4 24V*08");
  TEST_ASSERT_EQUAL((int)Chemistry::kLiFePO4, (int)p.preset.chemistry);
  TEST_ASSERT_EQUAL(8, p.preset.cells);

  Chemistry c;
  TEST_ASSERT_TRUE(chemistryFromName("LIPO", &c));
  TEST_ASSERT_EQUAL((int)Chemistry::kLiPo, (int)c);
  TEST_ASSERT_FALSE(chemistryFromName("NIMH", &c));
}

void test_param_lines_real_and_int() {
  ParsedLine p = parse("$DPS,PARAM,OC_LIMIT_A,40.0,40.0,5.0,60.0*23");
  TEST_ASSERT_EQUAL((int)LineType::kParam, (int)p.type);
  TEST_ASSERT_EQUAL_STRING("OC_LIMIT_A", p.param.name);
  TEST_ASSERT_TRUE(p.param.isReal);
  TEST_ASSERT_TRUE(p.param.value == 40.0);
  TEST_ASSERT_TRUE(p.param.min == 5.0);
  TEST_ASSERT_TRUE(p.param.max == 60.0);

  p = parse("$DPS,PARAM,SERIAL_BAUD,115200,115200,9600,1000000*7B");
  TEST_ASSERT_FALSE(p.param.isReal);
  TEST_ASSERT_TRUE(p.param.value == 115200.0);
  TEST_ASSERT_TRUE(p.param.max == 1000000.0);
}

void test_info_line() {
  ParsedLine p = parse("$DPS,INFO,2,62,0.3.1,1.1,F4122E9A3C10*6C");
  TEST_ASSERT_EQUAL((int)LineType::kInfo, (int)p.type);
  TEST_ASSERT_EQUAL(2, p.circuit);
  TEST_ASSERT_EQUAL(62, p.nodeId);
  TEST_ASSERT_EQUAL_STRING("0.3.1", p.fwVersion);
  TEST_ASSERT_EQUAL_STRING("1.1", p.hwVersion);
  TEST_ASSERT_EQUAL_STRING("F4122E9A3C10", p.uniqueId);
}

void test_ok_and_err_lines() {
  ParsedLine p = parse("$DPS,OK,SAVE*42");
  TEST_ASSERT_EQUAL((int)LineType::kOk, (int)p.type);
  TEST_ASSERT_EQUAL_STRING("SAVE", p.cmd);
  TEST_ASSERT_EQUAL_STRING("", p.detail);

  p = parse("$DPS,OK,CUTOFF,PENDING_REGEN*39");
  TEST_ASSERT_EQUAL_STRING("CUTOFF", p.cmd);
  TEST_ASSERT_EQUAL_STRING("PENDING_REGEN", p.detail);

  p = parse("$DPS,ERR,SET,RANGE*33");
  TEST_ASSERT_EQUAL((int)LineType::kErr, (int)p.type);
  TEST_ASSERT_EQUAL_STRING("SET", p.cmd);
  TEST_ASSERT_EQUAL_STRING("RANGE", p.detail);
}

// Lines that are well framed but have a bad field. Each was checksummed so it
// fails on the field, not the checksum.
static void expectFieldError(const char *body) {
  char line[kMaxLine + 8];
  uint8_t cs = checksum(body, body + strlen(body));
  snprintf(line, sizeof(line), "$%s*%02X", body, cs);
  ParsedLine p = parse(line);
  TEST_ASSERT_EQUAL_MESSAGE((int)ParseError::kFields, (int)p.error, body);
}

void test_bad_fields_in_each_type() {
  expectFieldError("DPS,S,0,1,2,3,4,5,0001");           // circuit 0
  expectFieldError("DPS,S,1,1,2,3,4,101,0001");         // soc > 100
  expectFieldError("DPS,S,1,1,2,3,4,5,001");            // flags not 4 digits
  expectFieldError("DPS,S,1,1,2,3,4,5,00G1");           // flags not hex
  expectFieldError("DPS,S,1,-1,2,3,4,5,0001");          // negative uptime
  expectFieldError("DPS,S,1,1,2x,3,4,5,0001");          // junk in a number
  expectFieldError("DPS,B,1,2,name,64,1,2,3,4");        // one short
  expectFieldError("DPS,B,1,2,a name far longer than thirty-one chars,64,1,2,3,4,5");
  expectFieldError("DPS,E,1,1,,3");                     // empty event name
  expectFieldError("DPS,E,1,1,BOOT,70000");             // argument > 16 bits
  expectFieldError("DPS,P,0,5,1,NIMH,5,1,2,name");      // unknown chemistry
  expectFieldError("DPS,P,0,5,1,LIION,0,1,2,name");     // zero cells
  expectFieldError("DPS,PARAM,,1,1,0,2");               // empty name
  expectFieldError("DPS,PARAM,X,nan,1,0,2");            // NaN
  expectFieldError("DPS,PARAM,X,1,1,0");                // one short
  expectFieldError("DPS,INFO,1,200,a,b,c");             // node > 127
  expectFieldError("DPS,OK");                           // no command
  expectFieldError("DPS,OK,A,B,C");                     // too many
  expectFieldError("DPS,ERR,SET");                      // no reason
  expectFieldError("DPS,OK,AVERYLONGCOMMAND");          // command too long
  expectFieldError("DPS,S,1,2,3,4,5,6,7,8,9,10,11,12,13"); // too many fields
}

void test_uptime_takes_the_full_32_bits() {
  char line[64];
  const char *body = "DPS,S,1,4294967295,1,1,1,1,0001";
  snprintf(line, sizeof(line), "$%s*%02X", body, checksum(body, body + strlen(body)));
  ParsedLine p = parse(line);
  TEST_ASSERT_EQUAL((int)LineType::kStatus, (int)p.type);
  TEST_ASSERT_EQUAL_UINT32(4294967295u, p.uptimeMs);
}

// ---- Line assembly ----------------------------------------------------------------

static int feedAll(LineBuffer &b, const char *s, const char **lastLine = nullptr) {
  int lines = 0;
  for (const char *p = s; *p; p++) {
    if (b.feed(*p)) {
      lines++;
      if (lastLine) *lastLine = b.line();
    }
  }
  return lines;
}

void test_line_buffer_splits_on_cr_or_newline() {
  LineBuffer b;
  const char *last = nullptr;
  TEST_ASSERT_EQUAL(0, feedAll(b, "$DPS,OK,SA"));
  TEST_ASSERT_EQUAL(1, feedAll(b, "VE*42\r\n", &last));
  TEST_ASSERT_EQUAL_STRING("$DPS,OK,SAVE*42", last);
  TEST_ASSERT_EQUAL(2, feedAll(b, "a\nb\n", &last));
  TEST_ASSERT_EQUAL_STRING("b", last);
  // A WCB forwarding the board's lines (?MAP,SERIAL) ends each with '\r' alone.
  TEST_ASSERT_EQUAL(2, feedAll(b, "$DPS,OK,SAVE*42\r$DPS,OK,PARAMS*1C\r", &last));
  TEST_ASSERT_EQUAL_STRING("$DPS,OK,PARAMS*1C", last);
  TEST_ASSERT_EQUAL(0u, b.dropped());
}

void test_line_buffer_skips_empty_lines() {
  LineBuffer b;
  TEST_ASSERT_EQUAL(0, feedAll(b, "\n\r\n\n"));
  TEST_ASSERT_EQUAL(0u, b.dropped());
}

void test_line_buffer_drops_overlong_line_whole() {
  LineBuffer b;
  for (size_t i = 0; i < kMaxLine + 50; i++) TEST_ASSERT_FALSE(b.feed('x'));
  TEST_ASSERT_FALSE(b.feed('\n'));
  TEST_ASSERT_EQUAL(1u, b.dropped());
  // The next line is unaffected.
  const char *last = nullptr;
  TEST_ASSERT_EQUAL(1, feedAll(b, "$DPS,OK,SAVE*42\n", &last));
  TEST_ASSERT_EQUAL_STRING("$DPS,OK,SAVE*42", last);
  // Ended by "\r\n", an overlong line still counts once.
  for (size_t i = 0; i < kMaxLine + 5; i++) b.feed('x');
  TEST_ASSERT_EQUAL(0, feedAll(b, "\r\n"));
  TEST_ASSERT_EQUAL(2u, b.dropped());
}

void test_line_buffer_accepts_exactly_max_length() {
  LineBuffer b;
  for (size_t i = 0; i < kMaxLine; i++) b.feed('y');
  TEST_ASSERT_TRUE(b.feed('\n'));
  TEST_ASSERT_EQUAL(kMaxLine, strlen(b.line()));
}

// ---- Commands -----------------------------------------------------------------------

void test_format_set() {
  char buf[48];
  TEST_ASSERT_TRUE(formatSet(buf, sizeof(buf), "BATT_PRESET", 3));
  TEST_ASSERT_EQUAL_STRING("SET BATT_PRESET 3\n", buf);
  TEST_ASSERT_TRUE(formatSet(buf, sizeof(buf), "OC_LIMIT_A", 35.5));
  TEST_ASSERT_EQUAL_STRING("SET OC_LIMIT_A 35.5\n", buf);
  TEST_ASSERT_TRUE(formatSet(buf, sizeof(buf), "SERIAL_BAUD", 1000000));
  TEST_ASSERT_EQUAL_STRING("SET SERIAL_BAUD 1000000\n", buf);
  TEST_ASSERT_TRUE(formatSet(buf, sizeof(buf), "X", -2));
  TEST_ASSERT_EQUAL_STRING("SET X -2\n", buf);
}

void test_format_set_rejects_bad_names_and_small_buffers() {
  char buf[48];
  TEST_ASSERT_FALSE(formatSet(buf, sizeof(buf), "", 1));
  TEST_ASSERT_FALSE(formatSet(buf, sizeof(buf), nullptr, 1));
  TEST_ASSERT_FALSE(formatSet(buf, sizeof(buf), "A B", 1));
  TEST_ASSERT_FALSE(formatSet(buf, sizeof(buf), "A\nREBOOT", 1));  // no command injection
  TEST_ASSERT_FALSE(formatSet(buf, sizeof(buf), "A,B", 1));
  char tiny[8];
  TEST_ASSERT_FALSE(formatSet(tiny, sizeof(tiny), "BATT_PRESET", 1));
}

int main(int, char **) {
  UNITY_BEGIN();
  RUN_TEST(test_checksum_is_xor_between_dollar_and_star);
  RUN_TEST(test_bad_checksum_is_rejected);
  RUN_TEST(test_lowercase_checksum_digits_are_accepted);
  RUN_TEST(test_garbage_and_truncated_lines_are_rejected);
  RUN_TEST(test_unknown_line_type);
  RUN_TEST(test_known_type_with_wrong_fields);
  RUN_TEST(test_status_line);
  RUN_TEST(test_status_line_unconfigured_soc);
  RUN_TEST(test_battery_line);
  RUN_TEST(test_battery_line_unconfigured_with_empty_name_and_negative_temp);
  RUN_TEST(test_battery_line_unconfigured_dash_name_means_no_name);
  RUN_TEST(test_event_line);
  RUN_TEST(test_event_line_with_unknown_name_still_parses);
  RUN_TEST(test_preset_lines);
  RUN_TEST(test_param_lines_real_and_int);
  RUN_TEST(test_info_line);
  RUN_TEST(test_ok_and_err_lines);
  RUN_TEST(test_bad_fields_in_each_type);
  RUN_TEST(test_uptime_takes_the_full_32_bits);
  RUN_TEST(test_line_buffer_splits_on_cr_or_newline);
  RUN_TEST(test_line_buffer_skips_empty_lines);
  RUN_TEST(test_line_buffer_drops_overlong_line_whole);
  RUN_TEST(test_line_buffer_accepts_exactly_max_length);
  RUN_TEST(test_format_set);
  RUN_TEST(test_format_set_rejects_bad_names_and_small_buffers);
  return UNITY_END();
}
