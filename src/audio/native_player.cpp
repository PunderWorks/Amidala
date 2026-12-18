// native_player.cpp
// The full V2's audio player: WAV and MP3 files from the SD card, decoded with
// dr_wav and dr_mp3 (src/vendor/dr_libs, public domain / MIT-0) and sent to
// the PCM5102A DAC over I2S (IDF's i2s_std driver). NativeAudio
// (native_audio.h) drives it through NativePlayerPort.
//
// Decoding runs in its own task, so a sound plays smoothly however busy
// loop() is, and loop() never waits on the card or the DAC. The two sides
// share three things: a queue of play/stop requests, the request generation
// (each start() or stop() bumps it, and the task drops a sound as soon as
// the generation moves on), and the volume.
//
// The SD card shares its SPI bus with the XBee; the SPI driver's transaction
// lock keeps their transfers apart.
//
// Firmware only, and only on boards with native audio.

#include "core/board.h"

#if AMIDALA_HAS_NATIVE_AUDIO && !defined(UNIT_TEST)

#include <Arduino.h>
#include <SD.h>
#include <atomic>
#include <strings.h>

#include "driver/i2s_std.h"
#include "esp_heap_caps.h"
#include "esp_random.h"
#include "audio/native_player.h"
#include "config/pin_config.h"

#define DR_WAV_IMPLEMENTATION
#define DR_WAV_NO_STDIO
#define DR_WAV_NO_WCHAR
#include "../vendor/dr_libs/dr_wav.h"
#define DR_MP3_IMPLEMENTATION
#define DR_MP3_NO_STDIO
#include "../vendor/dr_libs/dr_mp3.h"

namespace {

// Frames decoded and written per block: about 6 ms at 44.1 kHz.
constexpr size_t kBlockFrames = 256;
// Silence written after a sound, so the DAC's buffer ends at zero before the
// mute pin goes low (no click).
constexpr size_t kTailBlocks = 4;

struct Request {
  uint32_t gen;
  bool play;
  char path[SoundLibrary::kMaxPathLen];
};

// ---- Decoder I/O over an SD file -------------------------------------------

size_t onRead(void *user, void *out, size_t n) { return static_cast<File *>(user)->read((uint8_t *)out, n); }

template <typename Origin>
uint32_t seekPos(File *f, int offset, Origin origin, Origin set, Origin cur) {
  if (origin == set) return (uint32_t)offset;
  if (origin == cur) return (uint32_t)((int64_t)f->position() + offset);
  return (uint32_t)((int64_t)f->size() + offset);
}

drwav_bool32 onSeekWav(void *user, int offset, drwav_seek_origin origin) {
  File *f = static_cast<File *>(user);
  return f->seek(seekPos(f, offset, origin, DRWAV_SEEK_SET, DRWAV_SEEK_CUR)) ? DRWAV_TRUE : DRWAV_FALSE;
}
drwav_bool32 onTellWav(void *user, drwav_int64 *cursor) {
  *cursor = (drwav_int64) static_cast<File *>(user)->position();
  return DRWAV_TRUE;
}
drmp3_bool32 onSeekMp3(void *user, int offset, drmp3_seek_origin origin) {
  File *f = static_cast<File *>(user);
  return f->seek(seekPos(f, offset, origin, DRMP3_SEEK_SET, DRMP3_SEEK_CUR)) ? DRMP3_TRUE : DRMP3_FALSE;
}
drmp3_bool32 onTellMp3(void *user, drmp3_int64 *cursor) {
  *cursor = (drmp3_int64) static_cast<File *>(user)->position();
  return DRMP3_TRUE;
}

// The decoders' buffers go to PSRAM: internal RAM is scarce.
void *psMalloc(size_t sz, void *) { return heap_caps_malloc(sz, MALLOC_CAP_SPIRAM); }
void *psRealloc(void *p, size_t sz, void *) { return heap_caps_realloc(p, sz, MALLOC_CAP_SPIRAM); }
void psFree(void *p, void *) { heap_caps_free(p); }

bool endsWith(const char *s, const char *ext) {
  size_t n = strlen(s), m = strlen(ext);
  return n >= m && strcasecmp(s + n - m, ext) == 0;
}

class I2sPlayer : public NativePlayerPort {
public:
  bool begin() {
    pinMode(AUDIO_MUTE_N_PIN, OUTPUT);
    digitalWrite(AUDIO_MUTE_N_PIN, LOW);  // muted until a sound plays

    i2s_chan_config_t chan = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_AUTO, I2S_ROLE_MASTER);
    chan.auto_clear = true;  // silence, not a repeated buffer, when starved
    if (i2s_new_channel(&chan, &fTx, nullptr) != ESP_OK) return false;
    i2s_std_config_t std = {
        .clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(44100),
        .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO),
        .gpio_cfg = {.mclk = I2S_GPIO_UNUSED,  // the PCM5102A makes its own clock from BCK
                     .bclk = (gpio_num_t)I2S_BCLK_PIN,
                     .ws = (gpio_num_t)I2S_LRCK_PIN,
                     .dout = (gpio_num_t)I2S_DOUT_PIN,
                     .din = I2S_GPIO_UNUSED,
                     .invert_flags = {.mclk_inv = false, .bclk_inv = false, .ws_inv = false}},
    };
    if (i2s_channel_init_std_mode(fTx, &std) != ESP_OK) return cleanup();
    if (i2s_channel_enable(fTx) != ESP_OK) return cleanup();
    fTxEnabled = true;
    fRate = 44100;

    fRequests = xQueueCreate(4, sizeof(Request));
    fWav = (drwav *)allocBuffer(sizeof(drwav));
    fMp3 = (drmp3 *)allocBuffer(sizeof(drmp3));
    fDecoded = (int16_t *)allocBuffer(sizeof(int16_t) * kBlockFrames * 2);
    fOut = (int16_t *)allocBuffer(sizeof(int16_t) * kBlockFrames * 2);
    if (!fRequests || !fWav || !fMp3 || !fDecoded || !fOut) return cleanup();
    // Core 0, away from loop(); above loop()'s priority so the DAC never
    // starves, and it blocks on the DMA buffer most of the time. 10 KB stack
    // leaves comfortable margin under dr_wav's ~4.4 KB frames + SD/FATFS.
    if (xTaskCreatePinnedToCore(taskMain, "audio", 10240, this, 3, nullptr, 0) != pdPASS)
      return cleanup();
    return true;
  }

  bool start(const char *path) override {
    if (!path || !(endsWith(path, ".wav") || endsWith(path, ".mp3")) || !SD.exists(path)) return false;
    Request r;
    r.gen = ++fGen;
    r.play = true;
    strncpy(r.path, path, sizeof(r.path) - 1);
    r.path[sizeof(r.path) - 1] = '\0';
    fPlayingGen = r.gen;
    if (xQueueSend(fRequests, &r, 0) != pdTRUE) {
      fPlayingGen = 0;
      return false;
    }
    return true;
  }

  void stop() override {
    fPlayingGen = 0;
    ++fGen;  // the task drops what it's playing at its next block
  }

  bool playing() override { return fPlayingGen.load() != 0; }

  void setVolume(uint8_t percent) override {
    if (percent > 100) percent = 100;
    // Ears hear loudness roughly logarithmically: squaring spreads the
    // steps more evenly than a straight line. Q15 gain.
    fGain = (int32_t)percent * percent * 32768 / 10000;
  }

  uint32_t random() override { return esp_random(); }

private:
  static void taskMain(void *self) { static_cast<I2sPlayer *>(self)->run(); }

  void run() {
    Request r;
    for (;;) {
      if (xQueueReceive(fRequests, &r, portMAX_DELAY) != pdTRUE) continue;
      if (!r.play || r.gen != fGen.load()) continue;  // already replaced or stopped
      play(r);
      unsigned hwm = (unsigned)uxTaskGetStackHighWaterMark(nullptr);
      if (!fReportedStack || hwm < fMinStackHighWater) {  // log lowest margin seen on bench
        fReportedStack = true;
        fMinStackHighWater = hwm;
        Serial.printf("[Audio] player stack: %u bytes never used\n", hwm);
      }
      // Finished on its own: nothing newer has been asked for.
      uint32_t expected = r.gen;
      fPlayingGen.compare_exchange_strong(expected, 0);
    }
  }

  void play(const Request &r) {
    File f = SD.open(r.path, FILE_READ);
    if (!f) return;
    drwav_allocation_callbacks wavAlloc = {nullptr, psMalloc, psRealloc, psFree};
    drmp3_allocation_callbacks mp3Alloc = {nullptr, psMalloc, psRealloc, psFree};
    bool mp3 = endsWith(r.path, ".mp3");
    bool ok = mp3 ? drmp3_init(fMp3, onRead, onSeekMp3, onTellMp3, nullptr, &f, &mp3Alloc)
                  : drwav_init(fWav, onRead, onSeekWav, onTellWav, &f, &wavAlloc);
    if (!ok) {
      f.close();
      return;
    }
    uint32_t channels = mp3 ? fMp3->channels : fWav->channels;
    uint32_t rate = mp3 ? fMp3->sampleRate : fWav->sampleRate;
    if (channels >= 1 && channels <= 2 && setRate(rate)) {
      digitalWrite(AUDIO_MUTE_N_PIN, HIGH);
      for (;;) {
        if (r.gen != fGen.load()) break;  // stopped, or another sound asked for
        size_t n = mp3 ? (size_t)drmp3_read_pcm_frames_s16(fMp3, kBlockFrames, fDecoded)
                       : (size_t)drwav_read_pcm_frames_s16(fWav, kBlockFrames, fDecoded);
        if (n == 0) break;
        write(n, channels);
      }
      writeSilence();
      if (r.gen == fGen.load() || !nextIsQueued()) digitalWrite(AUDIO_MUTE_N_PIN, LOW);
    }
    if (mp3) drmp3_uninit(fMp3);
    else drwav_uninit(fWav);
    f.close();
  }

  // Leaves the DAC unmuted between back-to-back sounds.
  bool nextIsQueued() { return uxQueueMessagesWaiting(fRequests) > 0; }

  bool setRate(uint32_t rate) {
    if (rate < 8000 || rate > 96000) return false;
    if (rate == fRate) return true;
    i2s_std_clk_config_t clk = I2S_STD_CLK_DEFAULT_CONFIG(rate);
    i2s_channel_disable(fTx);
    bool ok = i2s_channel_reconfig_std_clock(fTx, &clk) == ESP_OK;
    i2s_channel_enable(fTx);
    if (ok) fRate = rate;
    return ok;
  }

  // Applies the volume, makes mono stereo, and blocks until the DMA takes it.
  void write(size_t frames, uint32_t channels) {
    int32_t gain = fGain;
    for (size_t i = 0; i < frames; i++) {
      int16_t left = fDecoded[i * channels];
      int16_t right = channels == 2 ? fDecoded[i * 2 + 1] : left;
      fOut[i * 2] = (int16_t)(((int32_t)left * gain) >> 15);
      fOut[i * 2 + 1] = (int16_t)(((int32_t)right * gain) >> 15);
    }
    size_t written = 0;
    i2s_channel_write(fTx, fOut, frames * 2 * sizeof(int16_t), &written, portMAX_DELAY);
  }

  void writeSilence() {
    constexpr size_t kOutBytes = sizeof(int16_t) * kBlockFrames * 2;
    memset(fOut, 0, kOutBytes);
    for (size_t i = 0; i < kTailBlocks; i++) {
      size_t written = 0;
      i2s_channel_write(fTx, fOut, kOutBytes, &written, portMAX_DELAY);
    }
  }

  static void *allocBuffer(size_t sz) {
    void *p = heap_caps_malloc(sz, MALLOC_CAP_SPIRAM);
    return p ? p : malloc(sz);
  }

  bool cleanup() {
    if (fTx) {
      if (fTxEnabled) {
        i2s_channel_disable(fTx);
        fTxEnabled = false;
      }
      i2s_del_channel(fTx);
      fTx = nullptr;
    }
    if (fRequests) {
      vQueueDelete(fRequests);
      fRequests = nullptr;
    }
    if (fWav) { heap_caps_free(fWav); fWav = nullptr; }
    if (fMp3) { heap_caps_free(fMp3); fMp3 = nullptr; }
    if (fDecoded) { heap_caps_free(fDecoded); fDecoded = nullptr; }
    if (fOut) { heap_caps_free(fOut); fOut = nullptr; }
    return false;
  }

  bool fReportedStack = false;
  unsigned fMinStackHighWater = 0;
  bool fTxEnabled = false;
  i2s_chan_handle_t fTx = nullptr;
  uint32_t fRate = 0;
  QueueHandle_t fRequests = nullptr;
  std::atomic<uint32_t> fGen{0};
  std::atomic<uint32_t> fPlayingGen{0};
  std::atomic<int32_t> fGain{0};
  drwav *fWav = nullptr;
  drmp3 *fMp3 = nullptr;
  int16_t *fDecoded = nullptr;
  int16_t *fOut = nullptr;
};

I2sPlayer sPlayer;
bool sReady = false;

}  // namespace

NativePlayerPort *nativePlayer() {
  static bool tried = false;
  if (!tried) {
    tried = true;
    sReady = sPlayer.begin();
    if (!sReady) Serial.println(F("[Audio] native player didn't start"));
  }
  return sReady ? &sPlayer : nullptr;
}

#endif
