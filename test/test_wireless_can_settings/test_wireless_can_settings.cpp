// Tests for the WirelessCAN settings' rules (wireless_can_settings.h).
#include <initializer_list>
#include <string.h>

#include "can/wireless_can_settings.h"
#include <unity.h>

void setUp() {}
void tearDown() {}

void test_modes_round_trip_and_nothing_else_parses() {
  wcan::Mode m;
  for (const char *name : {"monitor", "node", "gateway"}) {
    TEST_ASSERT_TRUE(wcan::parseMode(name, &m));
    TEST_ASSERT_EQUAL_STRING(name, wcan::modeName(m));
  }
  TEST_ASSERT_FALSE(wcan::parseMode("Gateway", &m));
  TEST_ASSERT_FALSE(wcan::parseMode("", &m));
  TEST_ASSERT_FALSE(wcan::parseMode(nullptr, &m));
  TEST_ASSERT_EQUAL_STRING("monitor", wcan::modeName((wcan::Mode)9));  // a bad stored value
}

void test_network_id_is_1_to_8_hex_digits_with_or_without_0x() {
  uint32_t id = 0;
  TEST_ASSERT_TRUE(wcan::parseNetworkId("1a2b", &id));
  TEST_ASSERT_EQUAL_HEX32(0x1A2B, id);
  TEST_ASSERT_TRUE(wcan::parseNetworkId("0xDEADBEEF", &id));
  TEST_ASSERT_EQUAL_HEX32(0xDEADBEEF, id);
  TEST_ASSERT_TRUE(wcan::parseNetworkId("0Xbeef", &id));
  TEST_ASSERT_EQUAL_HEX32(0xBEEF, id);
  TEST_ASSERT_TRUE(wcan::parseNetworkId("00000001", &id));
  TEST_ASSERT_EQUAL_HEX32(1, id);
}

void test_network_id_refuses_zero_and_junk_and_leaves_the_old_value() {
  uint32_t id = 0x1234;
  for (const char *bad : {"0", "0x0", "00000000", "", "0x", "123456789", "12g4", "-1", " 1", "0x 1"}) {
    TEST_ASSERT_FALSE_MESSAGE(wcan::parseNetworkId(bad, &id), bad);
  }
  TEST_ASSERT_FALSE(wcan::parseNetworkId(nullptr, &id));
  TEST_ASSERT_EQUAL_HEX32(0x1234, id);
}

void test_network_id_shows_as_0x_and_8_digits_or_nothing_when_unset() {
  char out[11];
  wcan::formatNetworkId(0xBEEF, out);
  TEST_ASSERT_EQUAL_STRING("0x0000BEEF", out);
  wcan::formatNetworkId(0xFFFFFFFFu, out);
  TEST_ASSERT_EQUAL_STRING("0xFFFFFFFF", out);
  wcan::formatNetworkId(0, out);
  TEST_ASSERT_EQUAL_STRING("", out);
  uint32_t back = 0;
  wcan::formatNetworkId(0x00C0FFEE, out);
  TEST_ASSERT_TRUE(wcan::parseNetworkId(out, &back));  // what's shown can be typed back
  TEST_ASSERT_EQUAL_HEX32(0x00C0FFEE, back);
}

void test_key_is_exactly_32_hex_digits_not_all_zeros() {
  uint8_t k[wcan::kKeyBytes] = {};
  TEST_ASSERT_TRUE(wcan::parseKey("000102030405060708090a0b0c0d0E0F", k));
  for (uint8_t i = 0; i < 16; i++) TEST_ASSERT_EQUAL_UINT8(i, k[i]);
  char hex[wcan::kKeyHexLen + 1];
  wcan::formatKey(k, hex);
  TEST_ASSERT_EQUAL_STRING("000102030405060708090A0B0C0D0E0F", hex);

  uint8_t keep[wcan::kKeyBytes];
  memcpy(keep, k, sizeof(k));
  for (const char *bad : {"00000000000000000000000000000000",   // all zeros
                          "000102030405060708090a0b0c0d0e0",    // 31
                          "000102030405060708090a0b0c0d0e0f0",  // 33
                          "0x0102030405060708090a0b0c0d0e0f",   // no 0x
                          "00-01-02-03-04-05-06-07-08-09-0a-0b",
                          "000102030405060708090a0b0c0d0e0g", ""}) {
    TEST_ASSERT_FALSE_MESSAGE(wcan::parseKey(bad, k), bad);
  }
  TEST_ASSERT_FALSE(wcan::parseKey(nullptr, k));
  TEST_ASSERT_EQUAL_MEMORY(keep, k, sizeof(k));  // a refused key changes nothing
  uint8_t zero[wcan::kKeyBytes] = {};
  TEST_ASSERT_TRUE(wcan::keyIsZero(zero));
  TEST_ASSERT_FALSE(wcan::keyIsZero(k));
}

void test_turning_one_link_on_turns_the_other_off() {
  TEST_ASSERT_EQUAL_STRING("wcbenable", wcan::turnsOff("wcanenable", true));
  TEST_ASSERT_EQUAL_STRING("wcanenable", wcan::turnsOff("wcbenable", true));
  TEST_ASSERT_NULL(wcan::turnsOff("wcanenable", false));  // turning off touches nothing
  TEST_ASSERT_NULL(wcan::turnsOff("wcbenable", false));
  TEST_ASSERT_NULL(wcan::turnsOff("can", true));
  TEST_ASSERT_NULL(wcan::turnsOff(nullptr, true));
}

void test_a_config_with_both_on_keeps_wcb() {
  bool wcan = true;
  TEST_ASSERT_TRUE(wcan::sanitizeExclusive(true, wcan));
  TEST_ASSERT_FALSE(wcan);
  wcan = true;
  TEST_ASSERT_FALSE(wcan::sanitizeExclusive(false, wcan));
  TEST_ASSERT_TRUE(wcan);
  wcan = false;
  TEST_ASSERT_FALSE(wcan::sanitizeExclusive(true, wcan));
}

int main() {
  UNITY_BEGIN();
  RUN_TEST(test_modes_round_trip_and_nothing_else_parses);
  RUN_TEST(test_network_id_is_1_to_8_hex_digits_with_or_without_0x);
  RUN_TEST(test_network_id_refuses_zero_and_junk_and_leaves_the_old_value);
  RUN_TEST(test_network_id_shows_as_0x_and_8_digits_or_nothing_when_unset);
  RUN_TEST(test_key_is_exactly_32_hex_digits_not_all_zeros);
  RUN_TEST(test_turning_one_link_on_turns_the_other_off);
  RUN_TEST(test_a_config_with_both_on_keeps_wcb);
  return UNITY_END();
}
