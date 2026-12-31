#include "controller_internal.h"

// ---- Capabilities API (capi_hub.h, #361) ----

#include "esp_random.h"
#include "servos/servo_group_dispatch.h"
#include "servos/servos_json.h"
#if AMIDALA_HAS_CAN
#include <capabilities/pundercan/exchange.h>
#endif

namespace {
// CAPI lines out: the main serial port (not while the Maestro has it), and
// the WCB Client mesh.
struct CapiTransport : capi_hub::Transport {
  AmidalaController *ctrl = nullptr;
  bool motionStopped() override { return *servos_json::stopReason(ctrl->motorLock()) != '\0'; }
  bool mainReady() override { return !ctrl->maestroOnMainPort(); }
  void writeMain(const char *line) override {
    SERIAL.print(line);
    writeEolTo(SERIAL, ctrl->params.serialeol);
    if (ctrl->fSerialTxLog) ctrl->fSerialTxLog(line, false);
  }
  bool meshReady() override { return ctrl->fWCB.isRunning(); }
  bool meshBroadcast(const char *line) override {
    bool ok = ctrl->fWCB.broadcast(line);
    if (ok && ctrl->fSerialTxLog) ctrl->fSerialTxLog(line, true);
    return ok;
  }
  bool meshSend(uint8_t node, const char *line) override {
    bool ok = ctrl->fWCB.sendTo(node, line);
    if (ok && ctrl->fSerialTxLog) ctrl->fSerialTxLog(line, true);
    return ok;
  }
#if AMIDALA_HAS_CAN
  // CAN (#363): the library's client port makes one Exchange call per node.
  capabilities::PunderCanClientPort *can = nullptr;
  bool canReady() override {
    return can && ctrl->params.can && ctrl->canNode().state() == punder_can::Node::State::kOnline;
  }
  bool canSend(const char *line, size_t size) override { return can && can->send(line, size); }
  uint8_t canNodeFor(const char *id) override {
    return can ? can->port().nodeFor(capabilities::Span::of(id)) : 0;
  }
#endif
};
uint32_t capiClock() { return millis(); }
CapiTransport sCapiTransport;
}  // namespace

capi_hub::Hub &AmidalaController::capi() {
  static capi_hub::Hub *hub = nullptr;
  if (!hub) {
    sCapiTransport.ctrl = this;
    void *mem = heap_caps_malloc(sizeof(capi_hub::Hub), MALLOC_CAP_SPIRAM);
    if (!mem) mem = malloc(sizeof(capi_hub::Hub));
    hub = new (mem) capi_hub::Hub(sCapiTransport, esp_random());
#if AMIDALA_HAS_CAN
    // Answers arrive while the CAN node runs (pollCan()), straight to the
    // hub's client on its CAN port.
    sCapiTransport.can = new capabilities::PunderCanClientPort(fCanNode, hub->clientForCan(),
                                                               capi_hub::kCanPort, &capiClock);
#endif
  }
  return *hub;
}

bool AmidalaController::moveLocalServo(uint8_t index, uint8_t pct) {
  if (pct > 100 || index >= params.getServoCount()) return false;
  if (isEstopActive() || isPowerStopActive()) return false;
  if (!servo_channels::isFree(servo_channels::build(), index)) return false;
  servoDispatch.moveTo(index, (float)pct / 100.0f);
  return true;
}

bool AmidalaController::relaxLocalServo(uint8_t index) {
  if (index >= params.getServoCount()) return false;
  if (isEstopActive() || isPowerStopActive()) return false;
  if (!servo_channels::isFree(servo_channels::build(), index)) return false;
  servoDispatch.disable(index);
  return true;
}

servo_store::ServoStore &AmidalaController::servoStore() {
  static servo_store::ServoStore *store = nullptr;
  if (!store) {
    void *mem = heap_caps_malloc(sizeof(servo_store::ServoStore), MALLOC_CAP_SPIRAM);
    if (!mem) mem = malloc(sizeof(servo_store::ServoStore));
    store = new (mem) servo_store::ServoStore();
  }
  return *store;
}

bool AmidalaController::moveMaestroServo(bool hasDevice, uint8_t device, uint8_t channel,
                                         uint16_t targetQuarterUs, uint16_t maestroSpeed) {
  if (isEstopActive() || isPowerStopActive()) return false;
  if (!fMaestroSerial || channel > maestro::kMaxChannel) return false;
  if (hasDevice && device > maestro::kMaxDevice) return false;
  uint8_t dev = hasDevice ? device : params.maestroDev;
  if (targetQuarterUs > maestro::kMax14Bit) targetQuarterUs = maestro::kMax14Bit;
  if (maestroSpeed > maestro::kMax14Bit) maestroSpeed = maestro::kMax14Bit;
  if (!sendMaestroPacket(this, maestro::setSpeed(dev, channel, maestroSpeed))) return false;
  return sendMaestroPacket(this, maestro::setTarget(dev, channel, targetQuarterUs));
}

bool AmidalaController::moveWcbMaestroServo(uint8_t maestroNum, uint8_t channel,
                                            uint16_t targetQuarterUs, uint16_t maestroSpeed) {
  if (isEstopActive() || isPowerStopActive()) return false;
  if (!params.wcbenable || maestroNum < 1 || maestroNum > 9 || channel > maestro::kMaxChannel) {
    return false;
  }
  char spdCmd[48], tgtCmd[48];
  if (!servo_store::formatWcbMaestroSpeed(maestroNum, channel, maestroSpeed, spdCmd, sizeof(spdCmd))) {
    return false;
  }
  if (!servo_store::formatWcbMaestroTarget(maestroNum, channel, targetQuarterUs, tgtCmd, sizeof(tgtCmd))) {
    return false;
  }
  if (!fWCB.broadcast(spdCmd) || !fWCB.broadcast(tgtCmd)) return false;
  if (fSerialTxLog) {
    fSerialTxLog(spdCmd, true);
    fSerialTxLog(tgtCmd, true);
  }
  return true;
}

bool AmidalaController::moveManualServo(const servo_store::ManualServo &m, uint16_t targetQuarterUs,
                                        uint16_t maestroSpeed, const char **why) {
  const char *ignored = nullptr;
  if (!why) why = &ignored;
  *why = nullptr;
  switch (m.kind) {
  case servo_store::ManualKind::kMaestro:
    if (moveMaestroServo(m.hasDevice, m.device, m.channelNum, targetQuarterUs, maestroSpeed)) return true;
    *why = "Maestro serial port is not configured or ready";
    return false;
  case servo_store::ManualKind::kWcbMaestro:
    if (moveWcbMaestroServo(m.device, m.channelNum, targetQuarterUs, maestroSpeed)) return true;
    *why = "WCB mesh is not enabled or ready";
    return false;
  case servo_store::ManualKind::kBridgeMaestro:
#if AMIDALA_HAS_CAN
    return moveBridgeMaestroServo(m, targetQuarterUs, maestroSpeed, why);
#else
    *why = "a Maestro behind a bridge needs CAN (V2)";
    return false;
#endif
  default:
    *why = "no live link for this manual servo";
    return false;
  }
}

#if AMIDALA_HAS_CAN
bool AmidalaController::moveBridgeMaestroServo(const servo_store::ManualServo &m, uint16_t targetQuarterUs,
                                               uint16_t maestroSpeed, const char **why) {
  if (isEstopActive() || isPowerStopActive()) {
    *why = "motors are stopped";
    return false;
  }
  if (m.channelNum > maestro::kMaxChannel || (m.hasDevice && m.device > maestro::kMaxDevice)) {
    *why = "invalid Maestro device or channel";
    return false;
  }
  uint8_t bytes[maestro::kMaxMove];
  uint8_t len = maestro::moveBytes(m.hasDevice ? m.device : maestro::kDefaultDevice, m.channelNum,
                                   targetQuarterUs, maestroSpeed, bytes);
  CanBridgeSender::Outcome o = params.can ? fCanBridgeSender.sendMaestro(m.board, m.channelNum, bytes, len)
                                          : CanBridgeSender::Outcome();
  char what[96];
  snprintf(what, sizeof(what), "%s: Maestro CH%u to %u.%02u us", m.board, (unsigned)m.channelNum,
           (unsigned)(targetQuarterUs / 4), (unsigned)(targetQuarterUs % 4) * 25);
  bool sent = o.result == CanBridgeSender::Result::kQueued;
  if (sent) {
    if (fCanTxLog) fCanTxLog(o.node, what, nullptr);
    fBridgeMaestroLastFail = CanBridgeSender::Result::kQueued;
    return true;
  }
  *why = CanBridgeSender::resultText(o.result);
  // A sequence steps a move ten times a second: say so when the reason
  // changes, then every few seconds, rather than every step.
  uint32_t now = millis();
  if (o.result != fBridgeMaestroLastFail || (uint32_t)(now - fBridgeMaestroLastFailMs) >= 3000) {
    fBridgeMaestroLastFail = o.result;
    fBridgeMaestroLastFailMs = now;
    if (fCanTxLog) fCanTxLog(o.node, what, *why);
    char line[160];
    snprintf(line, sizeof(line), "Servo \"%s\" (Maestro behind bridge \"%s\") %s", m.label, m.board, *why);
    fConsole.println(line);
  }
  return false;
}
#endif

void AmidalaController::tickCapi(uint32_t nowMs) {
  capi_hub::Hub &hub = capi();
  hub.tick(nowMs);
  while (const char *line = hub.takeLog()) {
    fConsole.print(F("CAPI: "));
    fConsole.println(line);
  }
  if (fCapiSave && hub.takeRegistryChanged()) fCapiSave();
  if (fCapiCacheSave && hub.takeCacheChanged()) fCapiCacheSave();
}

namespace {
class ControllerSequenceExecutor : public sequence_runner::Executor {
public:
  explicit ControllerSequenceExecutor(AmidalaController &c) : ctrl(c) {}

  bool isMotionStopped() override {
    return ctrl.isEstopActive() || ctrl.isPowerStopActive();
  }

  bool isDomeStopped() override {
    if (amcmd::domeStoppedReason(ctrl.motorLock()) != nullptr) return true;
#if DOME_DRIVE == DOME_DRIVE_ROBOCLAW
    return !ctrl.fDomeDrive || !ctrl.fDomeDrive->getEnable();
#else
    return true;
#endif
  }

  bool isAmidalaServoFree(uint8_t idx) override {
    return idx < ctrl.params.getServoCount() &&
           servo_channels::isFree(servo_channels::build(), idx);
  }

  bool isCapiServoSlowLink(const char *board) override {
    capi_hub::Hub &hub = ctrl.capi();
    int bi = hub.find(board);
    if (bi < 0) return true;
    const capabilities::KnownBoard &b = hub.client().board((uint8_t)bi);
    return !(b.portKnown && b.port == capi_hub::kCanPort);
  }

  bool supportsCapiEasing(const char *board) override {
    return ctrl.capi().boardSupportsEasing(board);
  }

  bool isCapiServoManaged(const char *board, uint8_t idx) override {
    capi_hub::Hub &hub = ctrl.capi();
    int bi = hub.find(board);
    if (bi < 0) return false;
    const capi_servos::ServoItem *item = hub.servos((uint8_t)bi).findByIndex(idx);
    return item && item->isManaged;
  }

  const servo_store::NamedGroup *findServoGroup(const char *name) override {
    return ctrl.servoStore().findGroup(name);
  }

  static capabilities::MoveEasing toCapEasing(sequence_store::EasingKind e) {
    switch (e) {
      case sequence_store::EasingKind::kEaseIn: return capabilities::MoveEasing::kEaseIn;
      case sequence_store::EasingKind::kEaseOut: return capabilities::MoveEasing::kEaseOut;
      case sequence_store::EasingKind::kEaseInOut: return capabilities::MoveEasing::kEaseInOut;
      case sequence_store::EasingKind::kBounceOut: return capabilities::MoveEasing::kBounceOut;
      default: return capabilities::MoveEasing::kLinear;
    }
  }

  bool isManualServoSlowLink(uint16_t id) override {
    const servo_store::ManualServo *m = ctrl.servoStore().findManual(id);
    // Both are slow serial behind a hop: step them less often.
    return m && (m->kind == servo_store::ManualKind::kWcbMaestro ||
                 m->kind == servo_store::ManualKind::kBridgeMaestro);
  }

  void playNativeAudio(const char *ref) override {
#if AMIDALA_HAS_NATIVE_AUDIO
    if (NativeAudio *n = ctrl.fAudio.native()) {
      n->play(ref, true);
    }
#else
    (void)ref;
#endif
  }

  void playHcrWav(uint8_t channel, uint16_t wavNum) override {
    if (HcrAudio *h = ctrl.fAudio.hcr()) {
      h->playWav(channel == 2 ? HcrAudio::kChannelB : HcrAudio::kChannelA, (int)wavNum);
    }
  }

  void playHcrEmote(uint8_t emotion, uint8_t level) override {
    ctrl.fAudio.playEmote(emotion, level);
  }

  void moveAmidalaServo(uint8_t idx, int8_t startPct, uint8_t endPct,
                        uint32_t durationMs, sequence_store::EasingKind easing) override {
    ctrl.moveLocalServoTimed(idx, startPct, endPct, durationMs, easing);
  }

  void moveCapiServo(const char *board, uint8_t idx, uint8_t pct, bool hasMs, uint16_t ms,
                     sequence_store::EasingKind easing = sequence_store::EasingKind::kLinear) override {
    if (isCapiServoManaged(board, idx)) return;
    ctrl.capi().queueServoMove(board, idx, true, pct, hasMs, ms, millis(), toCapEasing(easing));
  }

  void moveCapiServoMask(const char *board, uint32_t mask, uint8_t pct, bool hasMs, uint16_t ms,
                         sequence_store::EasingKind easing = sequence_store::EasingKind::kLinear) override {
    ctrl.capi().queueServoMaskMove(board, mask, true, pct, hasMs, ms, millis(), toCapEasing(easing));
  }

  void moveManualServo(uint16_t id, uint8_t pct, uint16_t durationMs) override {
    const servo_store::ManualServo *m = ctrl.servoStore().findManual(id);
    if (!m) return;
    uint16_t targetQ = servo_store::pctToMaestroTarget(m->closedUs, m->openUs, pct);
    uint16_t spd = servo_store::speedMsToMaestro(m->closedUs, m->openUs,
                                                 durationMs ? (uint16_t)durationMs : m->speedMs);
    ctrl.moveManualServo(*m, targetQ, spd);
  }

  void runDomeOp(sequence_store::DomeOp op, int16_t arg) override {
#if DOME_DRIVE == DOME_DRIVE_ROBOCLAW
    switch (op) {
      case sequence_store::DomeOp::kGoTo:
        ctrl.fDomeDrive->goToAngle(arg);
        break;
      case sequence_store::DomeOp::kTurn:
        ctrl.fDomeDrive->goToRelative(arg);
        break;
      case sequence_store::DomeOp::kFront:
        ctrl.fDomeDrive->goToAngle(0);
        break;
      case sequence_store::DomeOp::kStop:
        ctrl.fDomeDrive->stop();
        break;
      case sequence_store::DomeOp::kPause:
        ctrl.fDomeDrive->startSequencePause((uint32_t)(arg > 0 ? arg : 30) * 1000u);
        break;
      case sequence_store::DomeOp::kResume:
        ctrl.fDomeDrive->endSequencePause();
        break;
    }
#else
    (void)op;
    (void)arg;
#endif
  }

  void sendCapiCmd(const char *board, const char *cmd) override {
    (void)board;
    ctrl.sendSerialString(cmd);
  }

  void sendSerialCmd(const char *cmd) override {
    ctrl.sendSerialString(cmd);
  }

  void sendBridgeText(const char *bridge, const char *text, sequence_store::BridgeEol eol) override {
#if AMIDALA_HAS_CAN
    ctrl.sendBridgeText(bridge, text, eol);
#else
    (void)eol;
    char line[140];
    snprintf(line, sizeof(line), "SEQ: \"%s\" to bridge \"%s\" not sent: bridges need CAN (V2)", text, bridge);
    log(line);
#endif
  }

  void runCapiAxis(const char *board, uint8_t index, sequence_store::AxisOp op,
                   int32_t value, bool hasSpeed, uint8_t speed) override {
    uint32_t now = millis();
    switch (op) {
      case sequence_store::AxisOp::kMove:
        ctrl.capi().queueAxisMove(board, index, value, hasSpeed, speed, now);
        break;
      case sequence_store::AxisOp::kRel:
        ctrl.capi().queueAxisRel(board, index, value, hasSpeed, speed, now);
        break;
      case sequence_store::AxisOp::kVel:
        ctrl.capi().queueAxisVel(board, index, (int8_t)value, now);
        break;
      case sequence_store::AxisOp::kHome:
        ctrl.capi().queueAxisHome(board, index, now);
        break;
      case sequence_store::AxisOp::kStop:
        ctrl.capi().queueAxisStop(board, index, now);
        break;
    }
  }

  void runCapiLight(const char *board, uint8_t index, sequence_store::LightOp op,
                    int32_t value) override {
    uint32_t now = millis();
    switch (op) {
      case sequence_store::LightOp::kPower:
        ctrl.capi().queueLightPower(board, index, value != 0, now);
        break;
      case sequence_store::LightOp::kBright:
        ctrl.capi().queueLightBright(board, index, (uint8_t)value, now);
        break;
      case sequence_store::LightOp::kColor:
        ctrl.capi().queueLightColor(board, index, (uint32_t)value & 0xFFFFFFu, now);
        break;
      case sequence_store::LightOp::kMode:
        ctrl.capi().queueLightMode(board, index, value < 0 ? 0 : (uint8_t)value, value < 0, now);
        break;
    }
  }

  void homeCapiServos(const char *board) override {
    capi_hub::Hub &hub = ctrl.capi();
    uint32_t now = millis();
    if (!board || board[0] == '\0' || strcmp(board, "*") == 0) {
      for (uint8_t i = 0; i < hub.client().boardCount(); i++) {
        if (hub.hasCapability(i, "SERVO")) hub.queueServoHome(hub.client().board(i).id, now);
      }
      return;
    }
    hub.queueServoHome(board, now);
  }

  void relaxCapiServos(const char *board) override {
    capi_hub::Hub &hub = ctrl.capi();
    uint32_t now = millis();
    if (!board || board[0] == '\0' || strcmp(board, "*") == 0) {
      for (uint8_t i = 0; i < hub.client().boardCount(); i++) {
        if (hub.hasCapability(i, "SERVO")) hub.queueServoRelax(hub.client().board(i).id, capabilities::kAllItems, now);
      }
      return;
    }
    hub.queueServoRelax(board, capabilities::kAllItems, now);
  }

  void homeAllServos() override {
    homeCapiServos("*");
    for (uint8_t i = 0; i < ctrl.params.getServoCount(); i++) {
      if (isAmidalaServoFree(i)) ctrl.moveLocalServo(i, 0);
    }
    const servo_store::ServoStore &store = ctrl.servoStore();
    for (uint8_t i = 0; i < store.manualCount(); i++) {
      const servo_store::ManualServo &m = store.manualAt(i);
      if (servo_store::isMaestroKind(m.kind)) moveManualServo(m.id, 0, 0);
    }
  }

  void relaxAllServos() override {
    relaxCapiServos("*");
    for (uint8_t i = 0; i < ctrl.params.getServoCount(); i++) {
      if (isAmidalaServoFree(i)) ctrl.relaxLocalServo(i);
    }
    const servo_store::ServoStore &store = ctrl.servoStore();
    for (uint8_t i = 0; i < store.manualCount(); i++) {
      const servo_store::ManualServo &m = store.manualAt(i);
      if (servo_store::isMaestroKind(m.kind)) ctrl.moveManualServo(m, 0, 0);
    }
  }

  void log(const char *msg) override {
    ctrl.fConsole.println(msg);
  }

  uint32_t randomUint32() override {
#if defined(ESP32) && !defined(UNIT_TEST)
    return esp_random();
#else
    return (uint32_t)random();
#endif
  }

private:
  AmidalaController &ctrl;
};
}  // namespace

sequence_store::SequenceStore &AmidalaController::sequenceStore() {
  static sequence_store::SequenceStore *store = nullptr;
  if (!store) {
    void *mem = heap_caps_malloc(sizeof(sequence_store::SequenceStore), MALLOC_CAP_SPIRAM);
    if (!mem) mem = malloc(sizeof(sequence_store::SequenceStore));
    store = new (mem) sequence_store::SequenceStore();
  }
  return *store;
}

sequence_runner::Runner &AmidalaController::sequenceRunner() {
  if (!fSeqRunner) {
    void *mem = heap_caps_malloc(sizeof(sequence_runner::Runner), MALLOC_CAP_SPIRAM);
    if (!mem) mem = malloc(sizeof(sequence_runner::Runner));
    fSeqRunner = new (mem) sequence_runner::Runner();
  }
  return *fSeqRunner;
}

bool AmidalaController::moveLocalServoTimed(uint8_t index, int8_t startPct, uint8_t endPct,
                                            uint32_t durationMs, sequence_store::EasingKind easing) {
  if (endPct > 100 || startPct > 100 || index >= params.getServoCount()) return false;
  if (isEstopActive() || isPowerStopActive()) return false;
  if (!servo_channels::isFree(servo_channels::build(), index)) return false;
  float (*fn)(float) = Easing::LinearInterpolation;
  switch (easing) {
    case sequence_store::EasingKind::kLinear: fn = Easing::LinearInterpolation; break;
    case sequence_store::EasingKind::kEaseIn: fn = Easing::QuadraticEaseIn; break;
    case sequence_store::EasingKind::kEaseOut: fn = Easing::QuadraticEaseOut; break;
    case sequence_store::EasingKind::kEaseInOut: fn = Easing::QuadraticEaseInOut; break;
    case sequence_store::EasingKind::kBounceOut: fn = Easing::BounceEaseOut; break;
  }
  servoDispatch.setServoEasingMethod(index, fn);
  if (startPct >= 0) {
    servoDispatch.moveTo(index, 0, durationMs, (float)startPct / 100.0f, (float)endPct / 100.0f);
  } else {
    servoDispatch.moveTo(index, 0, durationMs, (float)endPct / 100.0f);
  }
  return true;
}

bool AmidalaController::moveServoGroup(const char *name, uint8_t pct, uint16_t durationMs,
                                       sequence_store::EasingKind easing) {
  if (pct > 100 || isEstopActive() || isPowerStopActive()) return false;
  const servo_store::NamedGroup *g = servoStore().findGroup(name);
  if (!g || g->memberCount == 0) return false;
  struct LiveGroupSink : public servo_group_dispatch::Sink {
    AmidalaController &ctrl;
    uint32_t nowMs;
    LiveGroupSink(AmidalaController &c, uint32_t t) : ctrl(c), nowMs(t) {}
    bool isCapiManaged(const char *board, uint8_t idx) override {
      capi_hub::Hub &hub = ctrl.capi();
      int bi = hub.find(board);
      if (bi < 0) return false;
      const capi_servos::ServoItem *item = hub.servos((uint8_t)bi).findByIndex(idx);
      return item && item->isManaged;
    }
    void moveCapiSingle(const char *board, uint8_t idx, int8_t startPct, uint8_t endPct,
                        uint16_t durMs, sequence_store::EasingKind e) override {
      (void)startPct;
      ctrl.capi().queueServoMove(board, idx, true, endPct, durMs > 0, durMs, nowMs,
                                 ControllerSequenceExecutor::toCapEasing(e));
    }
    void moveCapiMask(const char *board, uint32_t mask, int8_t startPct, uint8_t endPct,
                      uint16_t durMs, sequence_store::EasingKind e) override {
      (void)startPct;
      ctrl.capi().queueServoMaskMove(board, mask, true, endPct, durMs > 0, durMs, nowMs,
                                     ControllerSequenceExecutor::toCapEasing(e));
    }
    void moveAmidala(uint8_t idx, int8_t startPct, uint8_t endPct,
                     uint16_t durMs, sequence_store::EasingKind e) override {
      if (durMs > 0 || startPct >= 0) {
        ctrl.moveLocalServoTimed(idx, startPct, endPct, durMs, e);
      } else {
        ctrl.moveLocalServo(idx, endPct);
      }
    }
    void moveManual(uint16_t id, int8_t startPct, uint8_t endPct,
                    uint16_t durMs, sequence_store::EasingKind e) override {
      (void)startPct;
      (void)e;
      const servo_store::ManualServo *m = ctrl.servoStore().findManual(id);
      if (!m) return;
      uint16_t targetQ = servo_store::pctToMaestroTarget(m->closedUs, m->openUs, endPct);
      uint16_t spd = servo_store::speedMsToMaestro(m->closedUs, m->openUs, durMs ? durMs : m->speedMs);
      ctrl.moveManualServo(*m, targetQ, spd);
    }
  };
  LiveGroupSink sink(*this, millis());
  servo_group_dispatch::dispatchGroup(*g, -1, pct, durationMs, easing, sink);
  return true;
}

bool AmidalaController::toggleServoTarget(uint8_t slot, const char *target) {
  if (slot >= kServoToggleSlots || !target || isEstopActive() || isPowerStopActive()) return false;
  char name[kServoToggleTargetLen];
  uint16_t num = 0;
  button_servo_toggle::TargetKind kind =
      button_servo_toggle::parseTarget(target, name, sizeof(name), num);
  if (kind == button_servo_toggle::TargetKind::kInvalid) return false;

  bool open = !fServoToggleState.isOpen(slot);
  uint8_t pct = open ? 100 : 0;

  switch (kind) {
    case button_servo_toggle::TargetKind::kGroup:
      if (!moveServoGroup(name, pct)) return false;
      break;
    case button_servo_toggle::TargetKind::kCapi: {
      capi_hub::Hub &hub = capi();
      int bi = hub.find(name);
      if (bi < 0) return false;
      const capi_servos::ServoItem *item = hub.servos((uint8_t)bi).findByIndex((uint8_t)num);
      if (item && item->isManaged) return false;
      if (hub.queueServoMove(name, (uint8_t)num, true, pct, false, 0, millis()) == 0) return false;
      break;
    }
    case button_servo_toggle::TargetKind::kAmidala:
      if (num >= params.getServoCount() ||
          !servo_channels::isFree(servo_channels::build(), (uint8_t)num)) {
        return false;
      }
      moveLocalServo((uint8_t)num, pct);
      break;
    case button_servo_toggle::TargetKind::kManual: {
      const servo_store::ManualServo *m = servoStore().findManual(num);
      if (!m) return false;
      uint16_t targetQ = servo_store::pctToMaestroTarget(m->closedUs, m->openUs, pct);
      uint16_t spd = servo_store::speedMsToMaestro(m->closedUs, m->openUs, m->speedMs);
      if (!servo_store::isMaestroKind(m->kind)) return false;
      moveManualServo(*m, targetQ, spd);
      break;
    }
    default:
      return false;
  }

  fServoToggleState.set(slot, open);
  return true;
}

bool AmidalaController::runAxisButton(uint8_t slot, const char *spec) {
  if (slot >= kAxisCmdSlots || !spec) return false;
  button_axis::Spec sp;
  if (!button_axis::parseSpec(spec, sp)) return false;
  bool isStop = (sp.op == button_axis::Op::kStop) ||
                (sp.op == button_axis::Op::kVel && sp.value == 0);
  if (!isStop && (isEstopActive() || isPowerStopActive())) return false;
  uint32_t now = millis();
  capi_hub::Hub &hub = capi();
  switch (sp.op) {
    case button_axis::Op::kToggle: {
      int bi = hub.find(sp.board);
      if (bi < 0) return false;
      const capi_axes::AxisItem *ax = hub.axes((uint8_t)bi).findByIndex(sp.index);
      if (!ax || ax->isManaged) return false;
      bool toMax = !fAxisToggleState.isOpen(slot);
      int32_t target = toMax ? ax->max : ax->min;
      if (hub.queueAxisMove(sp.board, sp.index, target, false, 0, now) == 0) return false;
      fAxisToggleState.set(slot, toMax);
      return true;
    }
    case button_axis::Op::kMove:
      return hub.queueAxisMove(sp.board, sp.index, sp.value, sp.hasSpeed, sp.speed, now) != 0;
    case button_axis::Op::kRel:
      return hub.queueAxisRel(sp.board, sp.index, sp.value, sp.hasSpeed, sp.speed, now) != 0;
    case button_axis::Op::kVel:
      return hub.queueAxisVel(sp.board, sp.index, (int8_t)sp.value, now) != 0;
    case button_axis::Op::kHome:
      return hub.queueAxisHome(sp.board, sp.index, now) != 0;
    case button_axis::Op::kStop:
      return hub.queueAxisStop(sp.board, sp.index, now) != 0;
    default:
      return false;
  }
}

bool AmidalaController::runLightButton(uint8_t slot, const char *spec) {
  if (slot >= kLightCmdSlots || !spec) return false;
  button_light::Spec sp;
  if (!button_light::parseSpec(spec, sp)) return false;
  uint32_t now = millis();
  capi_hub::Hub &hub = capi();
  switch (sp.op) {
    case button_light::Op::kToggle: {
      bool toOn = !fLightToggleState.isOpen(slot);
      int bi = hub.find(sp.board);
      if (bi >= 0 && sp.index != capabilities::kAllItems) {
        const capi_lights::LightItem *z = hub.lights((uint8_t)bi).findByIndex(sp.index);
        if (z) toOn = (z->state == capabilities::LightState::kOff);
      }
      if (hub.queueLightPower(sp.board, sp.index, toOn, now) == 0) return false;
      fLightToggleState.set(slot, toOn);
      return true;
    }
    case button_light::Op::kPower:
      return hub.queueLightPower(sp.board, sp.index, sp.value != 0, now) != 0;
    case button_light::Op::kBright:
      return hub.queueLightBright(sp.board, sp.index, sp.value, now) != 0;
    case button_light::Op::kColor:
      return hub.queueLightColor(sp.board, sp.index, sp.color, now) != 0;
    case button_light::Op::kMode:
      return hub.queueLightMode(sp.board, sp.index, sp.value, sp.randomMode, now) != 0;
    default:
      return false;
  }
}

bool AmidalaController::toggleSequencePair(uint8_t slot, const SeqToggleRef &pair) {
  if (slot >= kSeqToggleSlots || !pair.openName[0] || !pair.closeName[0]) return false;
  bool open = !fSeqToggleState.isOpen(slot);
  const char *name = open ? pair.openName : pair.closeName;
  if (!startSequence(name)) return false;
  fSeqToggleState.set(slot, open);
  return true;
}

bool AmidalaController::startSequence(const char *name) {
  const sequence_store::Sequence *seq = sequenceStore().findByName(name);
  if (!seq) return false;
  return startPreviewSequence(*seq);
}

bool AmidalaController::startPreviewSequence(const sequence_store::Sequence &seq, uint32_t seed) {
  ControllerSequenceExecutor exec(*this);
  bool ok = sequenceRunner().start(seq, millis(), exec, seed);
  if (ok) {
    fSequences.start(seq.name, millis());
    noteCommandSent(seq.name);
  }
  return ok;
}

void AmidalaController::stopSequence(sequence_runner::StopReason reason) {
  if (fSeqRunner && fSeqRunner->running()) {
    ControllerSequenceExecutor exec(*this);
    fSeqRunner->stop(reason, &exec);
  }
}

void AmidalaController::tickSequences(uint32_t nowMs) {
  if (!fSeqRunner || !fSeqRunner->running()) return;
  ControllerSequenceExecutor exec(*this);
  fSeqRunner->tick(nowMs, exec);
}
