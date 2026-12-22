// audio.cpp -- see include/audio.h. The HCR logic is in hcr_audio.h; this
// file adapts HCRVocalizer to it and routes AmidalaAudio's calls.
#include "console/debug.h"
#include "core/controller.h"
#include "audio/native_player.h"
#include "buttons/button_sound.h"

#ifdef USE_VOLUME_WHEEL_DEBUG
#define VOLUME_DEBUG_PRINT(wheel, vol) \
    do { \
        DEBUG_PRINT("vol wheel="); DEBUG_PRINT(wheel); \
        DEBUG_PRINT(" vol="); DEBUG_PRINTLN(vol); \
    } while (0)
#else
#define VOLUME_DEBUG_PRINT(wheel, vol) do {} while (0)
#endif

static_assert(HcrAudio::kChannelV == CH_V && HcrAudio::kChannelA == CH_A && HcrAudio::kChannelB == CH_B,
              "HcrAudio's channel numbers must match hcr.h");
static_assert(HcrAudio::kOverload == OVERLOAD, "HcrAudio's overload emotion must match hcr.h");

// amidala is the global AmidalaController instance defined in AmidalaFirmware.ino (entry point).
extern AmidalaController amidala;

namespace {

// HCRVocalizer behind HcrAudio's HcrPort.
class VocalizerPort : public HcrPort {
public:
  void start() override {
    HCRVocalizer &hcr = amidala.fHCR;
    // begin(0) instead of the no-arg begin() (which defaults to a 125ms
    // refresh) -- HCRVocalizer::update() unconditionally sends a <QD> self-
    // query and logs the raw response whenever refreshSpeed elapses, which
    // at 125ms floods the monitor with a state dump every cycle. Passing 0
    // disables that (HCRVocalizer::update() gates it on refreshSpeed > 0)
    // without needing to stop calling update() every cycle -- see update()
    // below for why that still matters.
    //
    // begin() also opens the main serial port at the HCR's baud, so the
    // transport calls it only for a link that can use that port: never for
    // an HCR on a DroidCANBridge (hcr_link_transport.h).
    amidala.fHcrLink.setOpener([](void *ctx) { static_cast<HCRVocalizer *>(ctx)->begin(0); }, &hcr);
    // Every outbound HCR command is offered to this first: it applies
    // params.hcrlink (bare, ";H,RAW," wrapped, or to a bridge) and
    // params.outboundserial (mesh vs UART0), re-read per command so both
    // change live.
    hcr.setExternalTransport(&amidala.fHcrLink);
    amidala.fHcrLink.openIfWired();
  }
  // No HCRVocalizer::update(): it reads one byte per call from the main
  // serial port, taking bytes from the Serial Monitor tap and AM,...
  // commands that share it. Replies reach HcrAudio::onByte() from that
  // shared reader instead (AmidalaController::feedMainPort()).
  void setVolume(uint8_t channel, uint8_t volume) override { amidala.fHCR.SetVolume(channel, volume); }
  void trigger(uint8_t emotion, uint8_t level) override { amidala.fHCR.Trigger(emotion, level); }
  void overload() override { amidala.fHCR.Overload(); }
  void museRange(uint32_t minS, uint32_t maxS) override { amidala.fHCR.Muse((int)minS, (int)maxS); }
  void setMuse(bool on) override { amidala.fHCR.SetMuse(on ? 1 : 0); }
  void requestWavInfo(long index) override { amidala.fHCR.RequestWAVInfo(index); }
  void playWav(uint8_t channel, int file) override { amidala.fHCR.PlayWAV(channel, file); }
  void stopWav(uint8_t channel) override { amidala.fHCR.StopWAV(channel); }
  void stopEmote() override { amidala.fHCR.StopEmote(); }
  uint32_t nowMs() override { return millis(); }
  void waitMs(uint32_t ms) override { delay(ms); }
  uint32_t randomVal() override { return (uint32_t)random(); }
};

VocalizerPort sVocalizerPort;
HcrAudio sHcr(sVocalizerPort);

}  // namespace

HcrAudio *AmidalaAudio::hcr() { return fActive == &sHcr ? &sHcr : nullptr; }

#if AMIDALA_HAS_NATIVE_AUDIO
namespace {
// Made the first time native audio is chosen, once the player has started.
NativeAudio *sNative = nullptr;
}  // namespace

NativeAudio *AmidalaAudio::native() { return sNative && fActive == sNative ? sNative : nullptr; }
#endif

void AmidalaAudio::init(AmidalaController *controller) {
  fController = controller;
  select(fController->params.audiohw);
}

void AmidalaAudio::select(uint8_t hw) {
  if (fActive) fActive->end();
  fActiveHw = hw;
  if (hw == AUDIO_HW_HCR) {
    const AmidalaParameters &params = fController->params;
    HcrAudio::Settings s;
    s.volumeV = params.volume;
    s.volumeA = params.volumeChA;
    s.volumeB = params.volumeChB;
    s.muse = params.rndon;
    s.museMinS = params.mindelay;
    s.museMaxS = params.maxdelay;
    s.startup = params.startup;
    s.startupEmotion = params.startupem;
    s.startupLevel = params.startuplvl;
    sHcr.configure(s);
    fActive = &sHcr;
#if AMIDALA_HAS_NATIVE_AUDIO
  } else if (hw == AUDIO_HW_NATIVE) {
    if (!sNative) {
      if (NativePlayerPort *player = nativePlayer()) sNative = new NativeAudio(*player);
    }
    if (sNative) {
      sNative->setLibrary(&fController->sounds());
      sNative->setInitialVolume(fController->params.volume);
      fActive = sNative;
    } else {
      fActive = &fNone;
    }
#endif
  } else {
    fActive = &fNone;
  }
  fActive->begin();
}

void AmidalaAudio::process() {
  if (!fController) return;
  if (fController->params.audiohw != fActiveHw) select(fController->params.audiohw);
  active().process();
  const AmidalaParameters &params = fController->params;
  uint32_t now = millis();
  bool seqActive = fController->isSequenceRunning() ||
                   fController->fSequences.nameAt(now)[0] != '\0';
  if (HcrAudio *h = hcr()) {
    h->updateSequenceHold(seqActive, params.seqpausemuse, params.mindelay, params.maxdelay);
  }
#if AMIDALA_HAS_NATIVE_AUDIO
  if (NativeAudio *n = native()) {
    // Muse follows its settings live (unlike the HCR's, sent at start-up).
    n->setMuse(params.rndon);
    n->muse().setRange(params.mindelay, params.maxdelay);
    n->muse().setFolder(params.musefolder);
    // Quiet while e-stopped, or while a sequence is active when enabled.
    bool hold = fController->isEstopActive() || (params.seqpausemuse && seqActive);
    n->museTick(now, hold);
  }
#endif
}

void AmidalaAudio::randomToggle() {
  AmidalaParameters &params = fController->params;
  params.rndon = !params.rndon;
  fController->fConsole.print(F("Random "));
  fController->fConsole.println((params.rndon) ? F("On") : F("Off"));
  active().setMuse(params.rndon);
}

uint8_t AmidalaAudio::getEffectiveVolume(uint8_t wheel) const {
  return active().volume(wheel);
}

void AmidalaAudio::setVolumeNoResponse(uint8_t volume) {
  uint8_t wheel = fController->params.volumewheel;
  VOLUME_DEBUG_PRINT(wheel, volume);
  active().setVolume(wheel, volume);
}

void AmidalaAudio::setAltVolumeNoResponse(uint8_t volume) {
  const AmidalaParameters &params = fController->params;
  uint8_t wheel = altVolumeWheel(params.altvolumewheel, params.volumewheel);
  VOLUME_DEBUG_PRINT(wheel, volume);
  active().setVolume(wheel, volume);
}

void AmidalaAudio::setChannelVolume(uint8_t ch, uint8_t volume) {
  VOLUME_DEBUG_PRINT(ch, volume);
  active().setVolume(ch, volume);
}

void AmidalaAudio::toggleMute() { active().toggleMute(); }

void AmidalaAudio::playSound(int sndbank, int snd) {
  if (!active().playSound(sndbank, snd)) fController->fConsole.println(F("Invalid"));
}

void AmidalaAudio::playButtonSound(const ButtonAction &b) {
  const AmidalaParameters &params = fController->params;
  uint8_t src = button_sound::source(b);
  const char *why = button_sound::whyNot(src, params.audiohw);
  if (!why && src == ButtonAction::kPlayNative) {
#if AMIDALA_HAS_NATIVE_AUDIO
    NativeAudio *n = native();
    const char *ref = button_sound::ref(params, b);
    if (!n || !ref) {
      why = "Nothing to play.";
    } else {
      NativeAudio::Result r = n->play(ref, true);
      if (r == NativeAudio::kNotFound) why = "That sound isn't on the SD card.";
      else if (r == NativeAudio::kFailed) why = "That sound couldn't be played.";
    }
#else
    why = "This board has no audio player of its own.";
#endif
  } else if (!why) {
    HcrAudio *h = hcr();
    if (!h || !h->playWav(src == ButtonAction::kPlayHcrB ? HcrAudio::kChannelB : HcrAudio::kChannelA,
                          button_sound::number(b)))
      why = "The HCR can't play that WAV.";
  }
  if (why) {
    fController->fConsole.print(F("Sound: "));
    fController->fConsole.println(why);
  }
}

void AmidalaAudio::playEmote(uint8_t emotion, uint8_t level) { active().playEmote(emotion, level); }

void AmidalaAudio::toggleMuse() {
#if AMIDALA_HAS_NATIVE_AUDIO
  // Native muse follows params.rndon every loop (process()), so flip that.
  if (native()) {
    fController->params.rndon = !fController->params.rndon;
    return;
  }
#endif
  active().setMuse(!active().musing());
}

void AmidalaAudio::playAck() {
  const AmidalaParameters &params = fController->params;
  if (params.ackon) active().playEmote(params.ackem, params.acklvl);
}
