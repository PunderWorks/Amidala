// test_wav_duration.cpp
// Unit tests for include/wav_duration.h.

#include <string.h>
#include <vector>
#include <unity.h>

#include "audio/wav_duration.h"

void setUp(void) {}
void tearDown(void) {}

static void pushLe32(std::vector<uint8_t> &v, uint32_t x) {
  v.push_back((uint8_t)(x & 0xFF));
  v.push_back((uint8_t)((x >> 8) & 0xFF));
  v.push_back((uint8_t)((x >> 16) & 0xFF));
  v.push_back((uint8_t)((x >> 24) & 0xFF));
}

static void pushTag(std::vector<uint8_t> &v, const char *tag) {
  v.insert(v.end(), tag, tag + 4);
}

static std::vector<uint8_t> makeWavHeader(uint32_t byteRate, uint32_t dataBytes, bool withJunk = false) {
  std::vector<uint8_t> v;
  pushTag(v, "RIFF");
  pushLe32(v, 36 + dataBytes);
  pushTag(v, "WAVE");
  if (withJunk) {
    // Odd-sized JUNK chunk (3 bytes + 1 pad byte) before fmt to verify padding.
    pushTag(v, "JUNK");
    pushLe32(v, 3);
    v.push_back(1); v.push_back(2); v.push_back(3); v.push_back(0);
  }
  pushTag(v, "fmt ");
  pushLe32(v, 16);
  v.push_back(1); v.push_back(0);  // PCM
  v.push_back(2); v.push_back(0);  // channels
  pushLe32(v, 44100);              // sampleRate
  pushLe32(v, byteRate);           // byteRate
  v.push_back(4); v.push_back(0);  // blockAlign
  v.push_back(16); v.push_back(0); // bitsPerSample
  pushTag(v, "data");
  pushLe32(v, dataBytes);
  return v;
}

void test_pcm_44100_stereo_2_seconds() {
  // 44100 * 2 ch * 2 bytes = 176400 B/s; 352800 bytes = 2000 ms
  auto h = makeWavHeader(176400, 352800);
  TEST_ASSERT_EQUAL_UINT32(2000, wav_duration::parseHeaderMs(h.data(), h.size()));
}

void test_pcm_22050_mono_with_odd_junk_chunk() {
  // 22050 B/s; 55125 bytes = 2500 ms
  auto h = makeWavHeader(22050, 55125, true);
  TEST_ASSERT_EQUAL_UINT32(2500, wav_duration::parseHeaderMs(h.data(), h.size()));
}

void test_rejects_non_wav_and_null() {
  const uint8_t mp3[] = {'I', 'D', '3', 3, 0, 0, 0, 0, 0, 0, 0, 0, 0};
  TEST_ASSERT_EQUAL_UINT32(0, wav_duration::parseHeaderMs(nullptr, 44));
  TEST_ASSERT_EQUAL_UINT32(0, wav_duration::parseHeaderMs(mp3, sizeof(mp3)));
  TEST_ASSERT_EQUAL_UINT32(0, wav_duration::parseHeaderMs(mp3, 8));
}

void test_rejects_zero_byterate_and_truncated_headers() {
  auto zero = makeWavHeader(0, 10000);
  TEST_ASSERT_EQUAL_UINT32(0, wav_duration::parseHeaderMs(zero.data(), zero.size()));

  auto trunc = makeWavHeader(44100, 44100);
  TEST_ASSERT_EQUAL_UINT32(0, wav_duration::parseHeaderMs(trunc.data(), trunc.size() - 4));
}

int main(int argc, char **argv) {
  (void)argc; (void)argv;
  UNITY_BEGIN();
  RUN_TEST(test_pcm_44100_stereo_2_seconds);
  RUN_TEST(test_pcm_22050_mono_with_odd_junk_chunk);
  RUN_TEST(test_rejects_non_wav_and_null);
  RUN_TEST(test_rejects_zero_byterate_and_truncated_headers);
  return UNITY_END();
}
