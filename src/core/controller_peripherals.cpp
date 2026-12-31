#include "config/serial_labels.h"
#include "controller_internal.h"

void AmidalaController::animatePower() {
  uint32_t now = millis();
  fRecorder.tick(now, params.powerlog, params.powerloginterval, (uint32_t)params.powerlogmaxkb * 1024);
  dps::PolicyActions a = fPower.tick(now, params.dps1powers, params.dps2powers, domeParkStatus());
  if (!a.any()) return;
  const dps::PowerSafetyPolicy &policy = fPower.policy();
  fConsole.print(F("POWER STOP: circuit "));
  fConsole.print(policy.lastCircuit());
  fConsole.println(policy.lastTrigger() == dps::PolicyTrigger::kCutoff ? F(" cutoff") : F(" battery critical"));
  if (a.stopDrive) {
    fMotorLock.setPowerStopDrive(true);
    stopSequence(sequence_runner::StopReason::kEstop);
    emergencyStop();
    fConsole.println(F("POWER STOP: drive stopped"));
  }
  if (a.parkDome) {
#if DOME_DRIVE == DOME_DRIVE_ROBOCLAW
    fDomeDrive->goToAngle(0);
#endif
    fConsole.println(F("POWER STOP: parking dome"));
  }
  if (a.stopDome) {
    fMotorLock.setPowerStopDome(true);
    stopSequence(sequence_runner::StopReason::kEstop);
    domeEmergencyStop();
    fConsole.println(F("POWER STOP: dome stopped"));
  }
}

// ---- DroidPowerSense power boards on serial ---------------------------------

// Never blocks the loop: a command that doesn't fit in the TX buffer isn't
// sent (the operation then fails with "couldn't send", or discovery tries
// again).
bool AmidalaController::UartTx::write(const char *line) {
  size_t n = strlen(line);
  if (!port || (size_t)port->availableForWrite() < n) return false;
  return port->write((const uint8_t *)line, n) == n;
}

bool AmidalaController::UartTx::setBaud(uint32_t baud) {
  if (!port || !ctrl) return false;
  port->updateBaudRate(baud);
  // Kept open at the new rate: applyDpsSerialPorts() sees nothing to change.
  ctrl->params.dpsBaud[slot] = baud;
  ctrl->fDpsOpenBaud[slot] = baud;
  char key[] = "dpsbaud1";
  key[7] = (char)('1' + slot);
  updateConfigFile(key, String(baud).c_str());
  ctrl->fConsole.print(F("Power board "));
  ctrl->fConsole.print(slot + 1);
  ctrl->fConsole.print(F(" changed baud: now "));
  ctrl->fConsole.println(baud);
  return true;
}

// ---- Power recording -----------------------------------------------------------

bool AmidalaController::Motion::driving() const {
  if (!fCtrl.fTankDrive) return false;
  JoystickController *stick = fCtrl.fTankDrive->getActiveStick();
  if (!stick) return false;
  const auto &s = stick->state.analog.stick;
  return fCtrl.fTankDrive->useLeftStick() ? dps::stickDeflected(s.lx, s.ly) : dps::stickDeflected(s.rx, s.ry);
}

bool AmidalaController::Motion::domeMoving() const {
#if DOME_DRIVE == DOME_DRIVE_ROBOCLAW
  if (fCtrl.fDomeDrive && fCtrl.fDomeDrive->isMoving()) return true;
#endif
  const DomeController &dome = fCtrl.fDomeStick;
  if (!const_cast<DomeController &>(dome).isConnected()) return false;
  const auto &s = dome.state.analog.stick;
  return dps::stickDeflected(s.lx, 0) || dps::stickDeflected(s.rx, 0);
}

static String powerLogPath(const char *name) { return String(POWER_LOG_DIR "/") + name; }

bool AmidalaController::SdLogStore::append(const char *name, const char *data, size_t len) {
  SD.mkdir(POWER_LOG_DIR);
  File f = SD.open(powerLogPath(name), FILE_APPEND);
  if (!f) return false;
  size_t n = f.write((const uint8_t *)data, len);
  f.close();
  return n == len;
}

bool AmidalaController::SdLogStore::remove(const char *name) { return SD.remove(powerLogPath(name)); }

uint8_t AmidalaController::SdLogStore::list(dps::LogFileInfo *out, uint8_t max) {
  File dir = SD.open(POWER_LOG_DIR);
  if (!dir) return 0;
  uint8_t n = 0;
  for (File e = dir.openNextFile(); e && n < max; e = dir.openNextFile()) {
    if (!e.isDirectory()) {
      // Some cores give the full path.
      const char *name = e.name();
      const char *slash = strrchr(name, '/');
      snprintf(out[n].name, sizeof(out[n].name), "%s", slash ? slash + 1 : name);
      out[n].size = (uint32_t)e.size();
      n++;
    }
    e.close();
  }
  dir.close();
  return n;
}

// One whole command line to the WCB on Serial 0, already wrapped for it
// (";S3,SAVE"). Like UartTx, never blocks the loop.
bool AmidalaController::WcbTx::write(const char *line) {
  size_t n = strlen(line);
  if ((size_t)SERIAL.availableForWrite() < n) return false;
  return SERIAL.write((const uint8_t *)line, n) == n;
}

bool AmidalaController::WcbMesh::live() const { return ctrl && ctrl->fWCB.isRunning(); }

bool AmidalaController::WcbMesh::send(uint8_t wcb, const char *command) {
  return ctrl && ctrl->fWCB.sendTo(wcb, command);
}

// Serial 2 as a general text port, whenever nothing else has it. Never over a
// motor link: that is already open at its own baud by now.
void AmidalaController::openAuxSerial() {
  if (portClaimed(AmidalaConfig::serialPortHolders(params), SerialPortId::kSerial2)) return;
  AUX_SERIAL.begin(params.serialbaud, SERIAL_8N1, AUX_SERIAL_RX_PIN, AUX_SERIAL_TX_PIN);
  fAuxSerialOpen = true;
}

void AmidalaController::applyDpsSerialPorts() {
  for (uint8_t i = 0; i < kDpsSerialSlots; i++) {
    OptionalSerialPort want = params.dpsPort[i];
    uint32_t baud = params.dpsBaud[i];
    if (want == fDpsOpenPort[i]) {
      if (want == OptionalSerialPort::kNone) continue;
      if (want == OptionalSerialPort::kWcb ? strcmp(params.dpsWcb[i], fDpsOpenWcb[i]) == 0
                                           : baud == fDpsOpenBaud[i])
        continue;
    }
    // Release the old port, unless the other slot or the Maestro has just
    // moved onto it. Behind a WCB there's no port of the board's own to
    // release.
    OptionalSerialPort old = fDpsOpenPort[i];
    if (old != OptionalSerialPort::kNone && old != OptionalSerialPort::kWcb &&
        params.dpsPort[1 - i] != old && params.maestroPort != old) {
      SerialPortId id = (old == OptionalSerialPort::kSerial2) ? SerialPortId::kSerial2 : SerialPortId::kSerial1;
      resolveSerialPort(id).end();
      // Serial2 goes back to being the aux port.
      if (id == SerialPortId::kSerial2) openAuxSerial();
    }
    fDpsTx[i].port = nullptr;
    fDpsSerial.attach(i + 1, nullptr);
    fDpsOpenPort[i] = want;
    fDpsOpenBaud[i] = baud;
    memcpy(fDpsOpenWcb[i], params.dpsWcb[i], sizeof(fDpsOpenWcb[i]));
    if (want == OptionalSerialPort::kNone) continue;
    if (want == OptionalSerialPort::kWcb) {
      dps::WcbRoute route;
      fConsole.print(F("Power board "));
      fConsole.print(i + 1);
      if (!dps::parseWcbRoute(params.dpsWcb[i], &route)) {
        fConsole.println(F(" is behind a WCB, but no WCB port is set (dpswcb)"));
        continue;
      }
      fDpsSerial.attachWcb(i + 1, &fDpsWcbTx, route);
      fConsole.print(F(" behind a WCB at "));
      fConsole.println(params.dpsWcb[i]);
      continue;
    }
    SerialPortId id = (want == OptionalSerialPort::kSerial2) ? SerialPortId::kSerial2 : SerialPortId::kSerial1;
    HardwareSerial &port = resolveSerialPort(id);
    // Buffer sizes can only be set while the port is closed. The board
    // sends a burst of lines (its catalog, its parameters) at once.
    port.end();
    port.setRxBufferSize(1024);
    port.setTxBufferSize(256);
    beginSerialPort(id, baud);
    fDpsTx[i].port = &port;
    fDpsTx[i].ctrl = this;
    fDpsTx[i].slot = i;
    fDpsSerial.attach(i + 1, &fDpsTx[i], baud);
    fConsole.print(F("Power board "));
    fConsole.print(i + 1);
    fConsole.print(F(" on "));
    fConsole.println(optionalSerialPortLabel(want));
  }
}

// ---- Pololu Maestro on Amidala's own serial port (issue #275) ----------------

void AmidalaController::applyMaestroPort() {
  OptionalSerialPort want = params.maestroPort;
  uint32_t baud = params.maestroBaud;
  if (want == fMaestroOpenPort && (want == OptionalSerialPort::kNone || baud == fMaestroOpenBaud)) return;
  // Release the old port, unless a power board has just moved onto it. The
  // main port goes back to its own baud for the WCB or body controller.
  OptionalSerialPort old = fMaestroOpenPort;
  if (old == OptionalSerialPort::kMain && want != OptionalSerialPort::kMain)
    SERIAL.updateBaudRate(params.serialbaud);
  if (old == OptionalSerialPort::kSerial1 || old == OptionalSerialPort::kSerial2) {
    bool taken = false;
    for (uint8_t i = 0; i < kDpsSerialSlots; i++) taken = taken || params.dpsPort[i] == old;
    if (!taken) {
      SerialPortId id = (old == OptionalSerialPort::kSerial2) ? SerialPortId::kSerial2 : SerialPortId::kSerial1;
      resolveSerialPort(id).end();
      // Serial2 goes back to being the aux port.
      if (id == SerialPortId::kSerial2) openAuxSerial();
    }
  }
  fMaestroSerial = nullptr;
  fMaestroOpenPort = want;
  fMaestroOpenBaud = baud;
  if (want == OptionalSerialPort::kMain) {
    SERIAL.updateBaudRate(baud);
    fMaestroSerial = &SERIAL;
    fConsole.print(F("Maestro on the main serial port (" MAIN_SERIAL_LABEL ") @ "));
    fConsole.println(baud);
    return;
  }
  if (want != OptionalSerialPort::kSerial1 && want != OptionalSerialPort::kSerial2) return;
  SerialPortId id = (want == OptionalSerialPort::kSerial2) ? SerialPortId::kSerial2 : SerialPortId::kSerial1;
  HardwareSerial &port = resolveSerialPort(id);
  port.end();
  beginSerialPort(id, baud);
  fMaestroSerial = &port;
  fConsole.print(F("Maestro on "));
  fConsole.print(optionalSerialPortLabel(want));
  fConsole.print(F(" @ "));
  fConsole.println(baud);
}

// Never blocks the loop: a packet that doesn't fit in the transmit buffer
// isn't sent (and is reported as not sent).
bool AmidalaController::sendMaestroPacket(void *ctx, const maestro::Packet &packet) {
  AmidalaController *self = static_cast<AmidalaController *>(ctx);
  HardwareSerial *port = self->fMaestroSerial;
  if (!port || (size_t)port->availableForWrite() < packet.len) return false;
  return port->write(packet.bytes, packet.len) == packet.len;
}

// Serial 0's input in the Serial Monitor while the boards behind a WCB read
// it (wifi_ap.cpp's own tap stands down then; see dpsReadsSerial0()).
static MonDrainState sSerial0Mon;
static bool sSerial0MonReady = false;


void AmidalaController::pollDpsWcb(uint32_t nowMs) {
  if (!dpsReadsSerial0()) return;
  if (!sSerial0MonReady) {
    monDrainInit(sSerial0Mon, MAIN_SERIAL_TAG ": ");
    sSerial0MonReady = true;
  }
  monDrainSeedLabel(sSerial0Mon);
  bool flushed = false;
  drainBoundedSerial(SERIAL, [&](const char *buf, size_t n) {
    fDpsSerial.feedWcb(buf, n, nowMs);
    for (size_t i = 0; i < n; i++) {
      feedMainPort((uint8_t)buf[i]);
      monDrainSeedLabel(sSerial0Mon);
      if (monDrainByte(sSerial0Mon, (uint8_t)buf[i], nowMs)) flushed = true;
    }
  });
  if (!flushed) monDrainSilenceCheck(sSerial0Mon, nowMs);
}

void AmidalaController::pollDpsSerial(uint32_t nowMs) {
  pollDpsWcb(nowMs);
  for (uint8_t i = 0; i < kDpsSerialSlots; i++) {
    HardwareSerial *port = fDpsTx[i].port;
    if (!port) continue;
    drainBoundedSerial(*port, [&](const char *buf, size_t n) {
      fDpsSerial.feed(i + 1, buf, n, nowMs);
    });
  }
  fDpsSerial.tick(nowMs);
}

#if AMIDALA_HAS_NATIVE_AUDIO
void AmidalaController::rescanSounds() {
  scanSoundLibrary(fSounds);
  fConsole.print(F("Sounds: "));
  fConsole.print(fSounds.count());
  if (fSounds.skipped()) {
    fConsole.print(F(" ("));
    fConsole.print(fSounds.skipped());
    fConsole.print(F(" skipped)"));
  }
  fConsole.println();
}
#endif

#if AMIDALA_HAS_CAN
static wireless_can::Mode toLibMode(wcan::Mode m) {
  switch (m) {
    case wcan::Mode::kMonitor: return wireless_can::Mode::Monitor;
    case wcan::Mode::kNode: return wireless_can::Mode::Node;
    case wcan::Mode::kGateway: return wireless_can::Mode::Gateway;
  }
  return wireless_can::Mode::Off;
}

const char *AmidalaController::wcanErrorText() const {
  switch (fWcanError) {
    case wireless_can::Error::None: return "";
    case wireless_can::Error::BadConfig: return "its settings were refused";
    case wireless_can::Error::NoWiFi: return "Wi-Fi isn't started";
    case wireless_can::Error::EspNow: return "ESP-NOW wouldn't start";
    case wireless_can::Error::Twai: return "the CAN driver wouldn't start";
    case wireless_can::Error::Task: return "out of memory for its task";
  }
  return "";
}

// Frames for Amidala's node waiting in WirelessCan, read once a loop (the node
// reads at most 32 a loop, so ~4 loops of slack).
static constexpr size_t kWcanNodeRxFrames = 128;
// Frames heard in monitor mode, waiting for the Serial Monitor; at most 32 a
// loop are read and 20 a second shown, so the rest overwrite (and count).
static constexpr size_t kWcanMonitorFrames = 64;

// The wire (Esp32TwaiBus) and the air (WirelessCan), from the settings
// (wireless_can_plan.h). The order matters: the air stops before the wire
// starts, and the wire stops before the air starts, because both use the one
// TWAI driver in gateway mode.
void AmidalaController::applyWirelessCan(uint32_t nowMs) {
  (void)nowMs;
  wcan::PlanInput in;
  in.can = params.can;
  in.enabled = params.wcanenable;
  in.mode = (wcan::Mode)params.wcanmode;
  in.netSet = params.wcannet != 0;
  in.keySet = params.wcankeyset;
  in.wcbRunning = fWCB.isRunning();
  fWcanPlan = wcan::plan(in);
  wcan::AirSettings want;
  want.mode = fWcanPlan.mode;
  want.net = params.wcannet;
  memcpy(want.key, params.wcankey, sizeof want.key);
  want.nodeId = fWcanPlan.nodeOnAir ? params.cannode : 0;  // a monitor has no node
  const wcan::AirSupervisor::Step step = fWcanSup.next(fWcanPlan.air, want);
  using Step = wcan::AirSupervisor::Step;
  // A failed air falls back to the wire, but not in a loop that retries it:
  // the wire must stay free for a gateway's begin().
  if (step == Step::kNone && fWcanSup.failed()) {
    in.airFailed = true;
    fWcanPlan = wcan::plan(in);
  }

  if (step == Step::kStop || step == Step::kRestart) {
    if (fCanNodeBus == &fWcan) {
      fCanNode.stop();
      fCanNodeBus = nullptr;
    }
    fWcan.end();
    fWcanSup.stopped();
    fWcanMonThrottle.reset();
    fWcanError = wireless_can::Error::None;
    if (step == Step::kStop) fConsole.println(F("WirelessCAN: off"));
  }

  if (!fWcanPlan.wire && fCanBus.state() != punder_can::Esp32TwaiBus::State::kOff) {
    if (fCanNodeBus == &fCanBus) {
      fCanNode.stop();
      fCanNodeBus = nullptr;
    }
    fCanBus.end();
    fConsole.println(params.can ? F("CAN: the wire is WirelessCAN's now") : F("CAN: off"));
  }
  // A driver that failed to start stays failed until CAN is turned off and
  // on again, rather than being retried every loop.
  if (fWcanPlan.wire && fCanBus.state() == punder_can::Esp32TwaiBus::State::kOff) {
    punder_can::Esp32TwaiConfig cfg;  // 1 Mbit/s, 80 % sample point (punderworksTiming)
    cfg.txPin = CAN_TX_PIN;
    cfg.rxPin = CAN_RX_PIN;
    if (fCanBus.begin(cfg)) fConsole.println(F("CAN: on"));
    else fConsole.println(F("CAN: the driver failed to start"));
  }

  if (step == Step::kStart || step == Step::kRestart) {
    wireless_can::Config cfg;
    cfg.mode = toLibMode(want.mode);
    cfg.networkId = want.net;
    memcpy(cfg.key, want.key, sizeof cfg.key);
    cfg.nodeId = want.nodeId;
    cfg.swMajor = FIRMWARE_MAJOR;
    cfg.swMinor = FIRMWARE_MINOR;
    if (fWcanPlan.nodeOnAir) {
      const size_t bytes = wireless_can::NodeRing::bytesFor(kWcanNodeRxFrames);
      if (!fWcanNodeRxStore) fWcanNodeRxStore = heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM);
      cfg.nodeRxStorage = fWcanNodeRxStore;
      cfg.nodeRxBytes = fWcanNodeRxStore ? bytes : 0;
    }
    if (want.mode == wcan::Mode::kMonitor) {
      const size_t bytes = wireless_can::MonitorRing::bytesFor(kWcanMonitorFrames);
      if (!fWcanMonitorStore) fWcanMonitorStore = heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM);
      cfg.monitorStorage = fWcanMonitorStore;
      cfg.monitorBytes = fWcanMonitorStore ? bytes : 0;
    }
    if (want.mode == wcan::Mode::kGateway) {
      cfg.twaiTxPin = CAN_TX_PIN;
      cfg.twaiRxPin = CAN_RX_PIN;
    }
    fWcanError = fWcan.begin(cfg);
    memset(cfg.key, 0, sizeof cfg.key);
    fWcanSup.started(want, fWcanError == wireless_can::Error::None);
    if (fWcanError == wireless_can::Error::None) {
      fConsole.print(F("WirelessCAN: on, "));
      fConsole.println(wcan::modeName(want.mode));
    } else {
      fConsole.print(F("WirelessCAN: didn't start: "));
      fConsole.println(wcanErrorText());
    }
  }
}

const char *AmidalaController::canStateName() const {
  if (fCanBus.state() != punder_can::Esp32TwaiBus::State::kOff || !fWcanPlan.nodeOnAir)
    return punder_can::Esp32TwaiBus::stateName(fCanBus.state());
  switch (fWcan.state()) {
    case wireless_can::WirelessCan::State::kRunning:
      return punder_can::Esp32TwaiBus::stateName(punder_can::Esp32TwaiBus::State::kRunning);
    case wireless_can::WirelessCan::State::kRecovering:
      return punder_can::Esp32TwaiBus::stateName(punder_can::Esp32TwaiBus::State::kRecovering);
    case wireless_can::WirelessCan::State::kFailed:
      return punder_can::Esp32TwaiBus::stateName(punder_can::Esp32TwaiBus::State::kFailed);
    default:
      return punder_can::Esp32TwaiBus::stateName(punder_can::Esp32TwaiBus::State::kOff);
  }
}

punder_can::BusStats AmidalaController::canBusStats() const {
  if (fCanBus.state() != punder_can::Esp32TwaiBus::State::kOff) return fCanBus.stats();
  wireless_can::Stats st;
  if (fWcanPlan.mode == wcan::Mode::kGateway && fWcanSup.active() && fWcan.stats(st)) return st.wire;
  return punder_can::BusStats();
}

void AmidalaController::logWirelessCanHeard(uint32_t nowMs) {
  if (fWcanPlan.mode != wcan::Mode::kMonitor || !fWcanSup.active() || fWcanSup.failed()) return;
  wireless_can::ReceivedFrame heard[8];
  for (int round = 0; round < 4; round++) {  // up to 32 a loop
    size_t n = fWcan.readMonitor(heard, 8);
    for (size_t i = 0; i < n; i++) {
      if (!fWcanMonThrottle.allow(nowMs)) continue;
      const wireless_can::ReceivedFrame &rf = heard[i];
      wcan::HeardFrame f;
      f.id = rf.frame.id;
      f.extended = rf.frame.extended;
      f.remote = rf.frame.remote;
      f.dlc = rf.frame.dlc;
      memcpy(f.data, rf.frame.data, sizeof f.data);
      f.peerNode = rf.peerNodeId;
      f.peerMacTail[0] = rf.peer.b[4];
      f.peerMacTail[1] = rf.peer.b[5];
      f.rssi = rf.rssiDbm;
      char line[MON_LINE_LEN];
      wcan::formatHeard(f, line, sizeof line);
      monAppend(line, 'r');
    }
    if (n < 8) break;
  }
  fWcanMonThrottle.roll(nowMs);
  if (uint32_t notShown = fWcanMonThrottle.takeNotShown()) {
    char line[MON_LINE_LEN];
    snprintf(line, sizeof line, "AIR: %lu more frames not shown", (unsigned long)notShown);
    monAppend(line, 'i');
  }
}

void AmidalaController::pollCan(uint32_t nowMs) {
  applyWirelessCan(nowMs);
  logWirelessCanHeard(nowMs);
  // The bus Amidala's node uses: the air in node and gateway modes, else the
  // wire; none while the one it needs isn't running.
  punder_can::CanBus *bus = nullptr;
  if (fWcanPlan.nodeOnAir) {
    wireless_can::WirelessCan::State st = fWcan.state();
    if (st == wireless_can::WirelessCan::State::kRunning || st == wireless_can::WirelessCan::State::kRecovering)
      bus = &fWcan;
  } else if (fWcanPlan.wire) {
    punder_can::Esp32TwaiBus::State st = fCanBus.state();
    if (st == punder_can::Esp32TwaiBus::State::kRunning || st == punder_can::Esp32TwaiBus::State::kRecovering)
      bus = &fCanBus;
  }
  if (bus != fCanNodeBus && fCanNodeBus) {
    fCanNode.stop();
    fCanNodeBus = nullptr;
  }
  if (!params.can) {
    fDpsCan.tick(nowMs);  // forgets its boards
    fCanUpdate.tick(nowMs);  // an update running times out
    fCanBridges.tick(nowMs);  // forgets its bridges
    return;
  }
  if (!bus) return;
  if (fCanNodeBus != bus || fCanNode.state() == punder_can::Node::State::kOff ||
      fCanNode.nodeId() != params.cannode) {
    fCanNode.start(params.cannode, bus, nowMs);
    fCanNodeBus = bus;
  }
  CanardCANFrame frame;
  if (bus == &fCanBus) {
    fCanBus.service(nowMs);
    // Bounded per loop, so a busy bus can't starve everything else.
    for (int i = 0; i < 32 && fCanBus.receive(&frame); i++) fCanNode.onFrame(frame, nowMs);
  } else {
    for (int i = 0; i < 32 && fWcan.receive(&frame); i++) fCanNode.onFrame(frame, nowMs);
  }
  fCanNode.tick(nowMs);
  fDpsCan.setEnabled(params.dpscan);
  fDpsCan.tick(nowMs);
  fCanUpdate.tick(nowMs);
  fSerialHost.tick(nowMs);
  fCanBridges.tick(nowMs);
  fCanBridgeSender.setEstop(isEstopActive());
  fCanBridgeSender.tick();
  fBridgeReplies.tick(nowMs);
  // The motion permit: every loop, so any change to fMotorLock goes out
  // within one loop, and at 10 Hz besides.
  updateCanSafety();
  fCanSafety.tick(nowMs);
  // audio.Status, while Amidala's own player is the audio board.
#if AMIDALA_HAS_NATIVE_AUDIO
  if (NativeAudio *native = fAudio.native()) {
    can_audio::Status st = can_audio::statusOf(*native);
    fCanAudio.tick(&st, nowMs);
  } else {
    fCanAudio.tick(nullptr, nowMs);
  }
#else
  fCanAudio.tick(nullptr, nowMs);
#endif
}

// Text to the bridge with this label, in the CAN TX log either way.
CanBridgeSender::Outcome AmidalaController::bridgeSend(const char *bridge, const char *text,
                                                       sequence_store::BridgeEol eol) {
  CanBridgeSender::Outcome o = params.can ? fCanBridgeSender.send(bridge, text, eol) : CanBridgeSender::Outcome();
  char what[96];
  snprintf(what, sizeof(what), "%s: %s", bridge, text);
  if (fCanTxLog) fCanTxLog(o.node, what, o.result == CanBridgeSender::Result::kQueued ? nullptr
                                                                                       : CanBridgeSender::resultText(o.result));
  return o;
}

// A sequence's bridge step: says on the console when it didn't go.
void AmidalaController::sendBridgeText(const char *bridge, const char *text, sequence_store::BridgeEol eol) {
  CanBridgeSender::Outcome o = bridgeSend(bridge, text, eol);
  if (o.result == CanBridgeSender::Result::kQueued) return;
  char line[160];
  if (o.result == CanBridgeSender::Result::kDuplicate) {
    snprintf(line, sizeof(line), "SEQ: \"%s\" to bridge \"%s\" not sent: more than one bridge has that label (node %u and another)",
             text, bridge, (unsigned)o.node);
  } else {
    snprintf(line, sizeof(line), "SEQ: \"%s\" to bridge \"%s\" %s", text, bridge, CanBridgeSender::resultText(o.result));
  }
  fConsole.println(line);
}

void AmidalaController::logCanBridge(const CanBridges::Bridge &b, CanBridges::Event ev) {
  char who[64];
  if (b.label[0]) snprintf(who, sizeof(who), "bridge %s (node %u)", b.label, (unsigned)b.id);
  else snprintf(who, sizeof(who), "bridge on node %u", (unsigned)b.id);
  char line[160], profile[16];
  switch (ev) {
  case CanBridges::Event::kKnown:
    snprintf(line, sizeof(line), "CAN: %s: %s, %lu %s%s", who, CanBridges::profileName(b.profile, profile, sizeof(profile)),
             (unsigned long)b.baud, CanBridges::formatName(b.format), b.label[0] ? "" : ", no label");
    break;
  case CanBridges::Event::kNoAnswer:
    snprintf(line, sizeof(line), "CAN: %s didn't say what's attached (its firmware may predate port info)", who);
    break;
  case CanBridges::Event::kNoPort:
    snprintf(line, sizeof(line), "CAN: %s has no serial port 0", who);
    break;
  case CanBridges::Event::kOffline:
    snprintf(line, sizeof(line), "CAN: %s went offline", who);
    break;
  case CanBridges::Event::kBootloader:
    snprintf(line, sizeof(line), "CAN: %s is in its bootloader, waiting for a firmware update", who);
    break;
  }
  fConsole.println(line);
  if (ev != CanBridges::Event::kKnown) return;
  if (uint8_t other = fCanBridges.sharesLabel(b)) {
    snprintf(line, sizeof(line), "CAN: bridges %u and %u share the label \"%s\"; nothing is sent to it until one is relabelled",
             (unsigned)(other < b.id ? other : b.id), (unsigned)(other < b.id ? b.id : other), b.label);
    fConsole.println(line);
  }
}

uint8_t AmidalaController::canAudioPlay(uint8_t caller, const char *ref, bool queue, uint8_t token) {
  uint8_t result = can_audio::kResultNoAudio;
#if AMIDALA_HAS_NATIVE_AUDIO
  if (NativeAudio *native = fAudio.native()) {
    NativeAudio::Tag tag;
    tag.node = caller;
    tag.token = token;
    result = can_audio::playResult(native->play(ref, !queue, tag));
  }
#endif
  static const char *const kWhy[] = {"", "no sound by that name", "the player couldn't play it", "the queue is full",
                                     "Amidala's own player isn't the audio board"};
  char msg[amcmd::kMaxRef + 80];
  if (result == can_audio::kResultOk)
    snprintf(msg, sizeof(msg), "CAN %u: play %s%s", caller, ref, queue ? " (queued)" : "");
  else
    snprintf(msg, sizeof(msg), "CAN %u: play %s -- not played: %s", caller, ref, result < 5 ? kWhy[result] : "?");
  monAppend(msg, 'i');
  return result;
}

// audio.Control: the same as AM,AUDIO's STOP, VOL and MUTE.
bool AmidalaController::canAudioControl(uint8_t caller, uint8_t op, uint8_t value) {
  amcmd::Command c;
  switch (can_audio::controlAction(op, value, params.audiohw != AUDIO_HW_NONE)) {
  case can_audio::Action::kStop: c.op = amcmd::Op::kAudioStop; break;
  case can_audio::Action::kSetVolume:
    c.op = amcmd::Op::kAudioVolume;
    c.arg = value;
    break;
  case can_audio::Action::kMute: c.op = amcmd::Op::kAudioMuteOn; break;
  case can_audio::Action::kUnmute: c.op = amcmd::Op::kAudioMuteOff; break;
  case can_audio::Action::kToggleMute: c.op = amcmd::Op::kAudioMuteToggle; break;
  default: {
    char msg[64];
    snprintf(msg, sizeof(msg), "CAN %u: audio control %u,%u refused", caller, op, value);
    monAppend(msg, 'i');
    return false;
  }
  }
  return runAudioCommand(c).result == amcmd::Result::kOk;
}
#endif

// ---------------------------------------------------------------------------
// executeDomeAction()
// Shared dispatcher for both processDomeCommand() and processDomeCmd().
// subcmd must be a ButtonAction::DomeCmdType value.
// ---------------------------------------------------------------------------

void AmidalaController::executeDomeAction(uint8_t subcmd, int arg) {
#if DOME_DRIVE == DOME_DRIVE_ROBOCLAW
  switch (subcmd) {
  case ButtonAction::kDomeRand:
    fDomeDrive->toggleRandomMode();
    break;
  case ButtonAction::kDomeStop:
    fDomeDrive->stop();
    break;
  case ButtonAction::kDomeFront:
    fDomeDrive->goToAngle(0);
    break;
  case ButtonAction::kDomeHome:
    fDomeDrive->startHoming();
    break;
  case ButtonAction::kDomeCalibrate:
    fDomeDrive->startCalibration();
    break;
  case ButtonAction::kDomeGotoAbs:
    fDomeDrive->goToAngle(arg);
    break;
  case ButtonAction::kDomeRelPos:
    fDomeDrive->goToRelative(arg);
    break;
  case ButtonAction::kDomeRelNeg:
    fDomeDrive->goToRelative(-arg);
    break;
  case ButtonAction::kDomeAbsStick:
    fDomeDrive->toggleAbsoluteStickMode();
    break;
  default:
    break;
  }
#else
  (void)subcmd;
  (void)arg;
#endif
}

// ---------------------------------------------------------------------------
// runAmidalaCommand()
// Amidala's own commands (amidala_command.h). Parsed and checked by the pure
// code; only running the checked command and logging it happen here.
// ---------------------------------------------------------------------------

static_assert(amcmd::kPauseDefaultS * 1000 == DEFAULT_DOME_SEQUENCE_PAUSE_MS, "pause default");
static_assert(amcmd::kPauseMaxS * 1000 == DOME_SEQUENCE_PAUSE_MAX_MS, "pause cap");
#if AMIDALA_HAS_CAN
// A CAN text command's answer is runAmidalaCommand()'s result as it stands.
static_assert((uint8_t)amcmd::Result::kOk == punder_can::text::kOk, "CAN result codes");
static_assert((uint8_t)amcmd::Result::kUnknown == punder_can::text::kUnknown, "CAN result codes");
static_assert((uint8_t)amcmd::Result::kRefused == punder_can::text::kRefused, "CAN result codes");
static_assert((uint8_t)amcmd::Result::kInvalid == punder_can::text::kInvalid, "CAN result codes");
#endif

// AM,AUDIO,...: on whichever audio board is set. Volume and mute go through
// the volume wheel, like a volume button's.
amcmd::Outcome AmidalaController::runAudioCommand(const amcmd::Command &c) {
  amcmd::AudioState s;
  s.board = params.audiohw != AUDIO_HW_NONE;
#if AMIDALA_HAS_NATIVE_AUDIO
  NativeAudio *native = fAudio.native();
  s.byName = native != nullptr;
#endif
  amcmd::Outcome o = amcmd::checkAudio(c, s);
  if (o.result != amcmd::Result::kOk) return o;
  switch (c.op) {
  case amcmd::Op::kAudioPlay:
#if AMIDALA_HAS_NATIVE_AUDIO
    switch (native->play(c.ref, true)) {
    case NativeAudio::kPlaying:
    case NativeAudio::kQueued: break;
    case NativeAudio::kNotFound: return {amcmd::Result::kInvalid, "no sound by that name"};
    default: return {amcmd::Result::kRefused, "the player couldn't play it"};
    }
#endif
    break;
  case amcmd::Op::kAudioStop:
#if AMIDALA_HAS_NATIVE_AUDIO
    if (native) native->stop();
#endif
    if (HcrAudio *hcr = fAudio.hcr()) {
      hcr->stopAll();
    }
    break;
  case amcmd::Op::kAudioVolume:
    setVolumeNoResponse((uint8_t)c.arg);
    break;
  case amcmd::Op::kAudioVolumeStep:
    setVolumeNoResponse(amcmd::steppedVolume(fAudio.getEffectiveVolume(params.volumewheel), c.arg));
    break;
  case amcmd::Op::kAudioMuteOn:
    if (!fAudio.isMuted()) fAudio.toggleMute();
    break;
  case amcmd::Op::kAudioMuteOff:
    if (fAudio.isMuted()) fAudio.toggleMute();
    break;
  case amcmd::Op::kAudioMuteToggle:
    fAudio.toggleMute();
    break;
  case amcmd::Op::kAudioMuseOn:
    fAudio.setMuse(true);
    break;
  case amcmd::Op::kAudioMuseOff:
    fAudio.setMuse(false);
    break;
  case amcmd::Op::kAudioMuseToggle:
    fAudio.setMuse(!fAudio.isMusing());
    break;
  default:
    break;
  }
  return o;
}

#if AMIDALA_HAS_NATIVE_AUDIO
static_assert(amcmd::kMaxRef >= SoundEntry::kFolderLen + SoundEntry::kNameLen, "a sound's ref fits");
#endif

void AmidalaController::applyI2CEnabled() {
  if (params.i2cenable && !fI2CBegun) {
    fConsole.println(F("Init i2c Bus"));
    Wire.begin(I2C_SDA_PIN, I2C_SCL_PIN);
    Wire.setClock(100000L);
#if defined(WIRE_HAS_TIMEOUT)
    Wire.setWireTimeout(3000, true);
#endif
    fI2CBegun = true;
  } else if (!params.i2cenable && fI2CBegun) {
    Wire.end();
    fI2CBegun = false;
  }
}

amcmd::Outcome AmidalaController::runAmidalaCommand(const char *line, const char *from) {
  amcmd::Command c;
  amcmd::Outcome o = amcmd::parse(line, &c);
  if (o.result == amcmd::Result::kOk && amcmd::isAudio(c.op)) {
    o = runAudioCommand(c);
  } else if (o.result == amcmd::Result::kOk && amcmd::isSequence(c.op)) {
    amcmd::SeqState ss;
    ss.stopped = isEstopActive() || isPowerStopActive();
    ss.exists = (c.op == amcmd::Op::kSeqRun) && (sequenceStore().findByName(c.ref) != nullptr);
    o = amcmd::checkSeq(c, ss);
    if (o.result == amcmd::Result::kOk) {
      if (c.op == amcmd::Op::kSeqStop) {
        stopSequence(sequence_runner::StopReason::kUser);
      } else if (!startSequence(c.ref)) {
        o = {amcmd::Result::kRefused, "sequence couldn't start"};
      }
    }
  } else if (o.result == amcmd::Result::kOk && amcmd::isI2c(c.op)) {
    o = amcmd::checkI2c(c, amcmd::I2cState{params.i2cenable});
    if (o.result == amcmd::Result::kOk) {
      applyI2CEnabled();
      uint8_t err = (c.op == amcmd::Op::kI2cByte)
          ? sendI2CCmd((uint8_t)c.arg, (uint8_t)c.arg2)
          : sendI2CStr((uint8_t)c.arg, c.ref);
      if (err != 0) o = {amcmd::Result::kRefused, "no device answered at that I2C address"};
    }
  } else if (o.result == amcmd::Result::kOk && amcmd::isBridge(c.op)) {
    amcmd::BridgeState bs;
    bs.hasCan = AMIDALA_HAS_CAN != 0;
    bs.canOn = params.can;
    bs.estop = isEstopActive();
    o = amcmd::checkBridge(c, bs);
#if AMIDALA_HAS_CAN
    if (o.result == amcmd::Result::kOk) {
      CanBridgeSender::Outcome so = bridgeSend(c.label, c.ref, sequence_store::BridgeEol::kAuto);
      if (so.result != CanBridgeSender::Result::kQueued) {
        const char *why = CanBridgeSender::resultText(so.result);
        if (strncmp(why, "not sent: ", 10) == 0) why += 10;  // the log line says "not run: "
        o = {amcmd::Result::kRefused, why};
      }
    }
#endif
  } else if (o.result == amcmd::Result::kOk) {
    amcmd::DomeState s;
#if DOME_DRIVE == DOME_DRIVE_ROBOCLAW
    s.canPosition = true;
    s.homed = fDomeDrive->isHomed();
    s.calibrated = fDomeDrive->isCalibrated();
    s.stopped = amcmd::domeStoppedReason(fMotorLock);
    if (!s.stopped && !fDomeDrive->getEnable()) s.stopped = "the dome motor is stopped";
#endif
    o = amcmd::check(c, s);
#if DOME_DRIVE == DOME_DRIVE_ROBOCLAW
    if (o.result == amcmd::Result::kOk) {
      switch (c.op) {
      case amcmd::Op::kDomeGoTo:      fDomeDrive->goToAngle(c.arg); break;
      case amcmd::Op::kDomeTurn:      fDomeDrive->goToRelative(c.arg); break;
      case amcmd::Op::kDomeFront:     fDomeDrive->goToAngle(0); break;
      case amcmd::Op::kDomeHome:      fDomeDrive->startHoming(); break;
      case amcmd::Op::kDomeStop:      fDomeDrive->stop(); break;
      case amcmd::Op::kDomeRandomOn:  fDomeDrive->enableRandomMode(); break;
      case amcmd::Op::kDomeRandomOff: fDomeDrive->disableRandomMode(); break;
      case amcmd::Op::kDomePause:     fDomeDrive->startSequencePause((uint32_t)c.arg); break;
      case amcmd::Op::kDomeResume:    fDomeDrive->endSequencePause(); break;
      }
    }
#endif
  }
  // One line in the Serial Monitor (and on the console) per command, with
  // why when it didn't run.
  char msg[amcmd::kMaxLine + 96];
  if (o.result == amcmd::Result::kOk)
    snprintf(msg, sizeof(msg), "%s: %s", from, line);
  else
    snprintf(msg, sizeof(msg), "%s: %s -- not run: %s", from, line, o.why);
  monAppend(msg, 'i');
  fConsole.println(msg);
  return o;
}

// ---------------------------------------------------------------------------
// processDomeCommand()
// Handles "dome=<cmd>" from the console. The <cmd> string is everything after
// the "dome=" prefix and the trailing newline has already been stripped.
//
// Supported commands:
//   home          — re-run the homing sweep
//   calibrate     — run the 10-revolution calibration
//   stop          — emergency stop
//   front         — go to 0° (dome front)
//   rand          — toggle random wander mode
//   abstick       — toggle absolute-stick mode
//   status        — print position and state
//   <N>           — go to absolute angle N (degrees, relative to front)
//   +<N>          — relative move +N degrees
//   -<N>          — relative move -N degrees
//   seqon[,<sec>] — suspend auto dome behaviors for <sec> seconds (watchdog)
//   seqoff        — clear any active sequence pause immediately
// ---------------------------------------------------------------------------

void AmidalaController::processDomeCommand(const char* cmd) {
#if DOME_DRIVE == DOME_DRIVE_ROBOCLAW
  if (strcmp(cmd, "home") == 0) {
    executeDomeAction(ButtonAction::kDomeHome, 0);
  } else if (strcmp(cmd, "calibrate") == 0) {
    executeDomeAction(ButtonAction::kDomeCalibrate, 0);
  } else if (strcmp(cmd, "stop") == 0) {
    executeDomeAction(ButtonAction::kDomeStop, 0);
  } else if (strcmp(cmd, "front") == 0) {
    executeDomeAction(ButtonAction::kDomeFront, 0);
  } else if (strcmp(cmd, "rand") == 0) {
    executeDomeAction(ButtonAction::kDomeRand, 0);
  } else if (strcmp(cmd, "abstick") == 0) {
    executeDomeAction(ButtonAction::kDomeAbsStick, 0);
  } else if (strcmp(cmd, "status") == 0) {
    fDomeDrive->printStatus(fConsole);
  } else if (strcmp(cmd, "seqon") == 0 || strncmp(cmd, "seqon,", 6) == 0) {
    // Suspend auto dome behaviors while an external controller runs a sequence.
    // Optional comma-argument gives the pause duration in seconds; omitted or
    // invalid = DEFAULT_DOME_SEQUENCE_PAUSE_MS.  Capped at DOME_SEQUENCE_PAUSE_MAX_MS.
    int argSec = (cmd[5] == ',') ? atoi(cmd + 6) : 0;
    uint32_t durationMs = dome_sequence_pause_duration_ms(
        argSec, DEFAULT_DOME_SEQUENCE_PAUSE_MS, DOME_SEQUENCE_PAUSE_MAX_MS);
    fDomeDrive->startSequencePause(durationMs);
  } else if (strcmp(cmd, "seqoff") == 0) {
    fDomeDrive->endSequencePause();
  } else if (cmd[0] == '+' && cmd[1] != '\0') {
    executeDomeAction(ButtonAction::kDomeRelPos, atoi(cmd + 1));
  } else if (cmd[0] == '-' && cmd[1] != '\0') {
    executeDomeAction(ButtonAction::kDomeRelNeg, atoi(cmd + 1));
  } else if (cmd[0] >= '0' && cmd[0] <= '9') {
    executeDomeAction(ButtonAction::kDomeGotoAbs, atoi(cmd));
  } else {
    fConsole.println(F("Dome: unknown command"));
    fConsole.println(F("  dome=home|calibrate|stop|front|rand|abstick|status|<N>|+<N>|-<N>"));
    fConsole.println(F("       |seqon[,<sec>]|seqoff"));
  }
#else
  (void)cmd;
  fConsole.println(F("Dome: RoboClaw drive not enabled in this build"));
#endif
}

// ---------------------------------------------------------------------------
// processDomeCmd()
// Executes a dome action from a button or gesture mapping.  subcmd is a
// ButtonAction::DomeCmdType value; arg carries the angle or delta in degrees
// for the three positional sub-commands (kDomeGotoAbs, kDomeRelPos,
// kDomeRelNeg) and is unused for the rest.
// ---------------------------------------------------------------------------

void AmidalaController::processDomeCmd(uint8_t subcmd, uint8_t arg) {
  executeDomeAction(subcmd, arg);
}
