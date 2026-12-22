#include "controller_internal.h"
#include "can/wcan_key_store.h"

// reset_reason.h mirrors esp_reset_reason_t so it can be tested natively.
static_assert(reset_reason::kPowerOn == ESP_RST_POWERON, "reset_reason.h out of step with ESP-IDF");
static_assert(reset_reason::kSoftware == ESP_RST_SW, "reset_reason.h out of step with ESP-IDF");
static_assert(reset_reason::kPanic == ESP_RST_PANIC, "reset_reason.h out of step with ESP-IDF");
static_assert(reset_reason::kTaskWatchdog == ESP_RST_TASK_WDT, "reset_reason.h out of step with ESP-IDF");
static_assert(reset_reason::kBrownout == ESP_RST_BROWNOUT, "reset_reason.h out of step with ESP-IDF");
static_assert(reset_reason::kCpuLockup == ESP_RST_CPU_LOCKUP, "reset_reason.h out of step with ESP-IDF");

// AmidalaParameters is dominated by Str[MAX_SERIAL_STRINGS] (~67KB, see
// params.h) -- as a plain member it would sit in internal SRAM for the
// life of the process. Heap-allocate it from PSRAM instead: both supported
// boards have PSRAM to spare and internal SRAM does not (issue #172).
// heap_caps_malloc doesn't zero the block the way static BSS storage would,
// so memset before placement-new runs (AmidalaParameters::init(), called
// via getRadioChannelCount() below, also memsets on first use -- this just
// covers the window before that first call).
template <typename T, typename... Args>
static T& allocInPSRAM(bool zeroInit, Args&&... args) {
  void* mem = heap_caps_malloc(sizeof(T), MALLOC_CAP_SPIRAM);
  if (!mem) mem = malloc(sizeof(T));
  if (zeroInit && mem) memset(mem, 0, sizeof(T));
  return *new (mem) T(static_cast<Args&&>(args)...);
}

#if AMIDALA_HAS_CAN
// A staged firmware image for another board (up to 4 MB) lives in PSRAM.
static void* psramRealloc(void* ptr, size_t size) {
  return heap_caps_realloc(ptr, size, MALLOC_CAP_SPIRAM);
}
#endif

#if AMIDALA_HAS_CAN
// WirelessCan holds 64-bit counters, so it's allocated with its own
// alignment rather than whatever the heap's default is.
static wireless_can::WirelessCan& allocWirelessCan() {
  constexpr size_t align = alignof(wireless_can::WirelessCan) < 4 ? 4 : alignof(wireless_can::WirelessCan);
  void* mem = heap_caps_aligned_alloc(align, sizeof(wireless_can::WirelessCan), MALLOC_CAP_SPIRAM);
  if (!mem) mem = heap_caps_aligned_alloc(align, sizeof(wireless_can::WirelessCan), MALLOC_CAP_8BIT);
  return *new (mem) wireless_can::WirelessCan();
}
#endif

AmidalaController::AmidalaController()
    : fConsole(),
      fHCR(&SERIAL, HCR_BAUD_RATE),
      fDriveStick(this), fDomeStick(this),
      fSnipsRight(this, SnipsRemote::kRight), fSnipsLeft(this, SnipsRemote::kLeft),
      params(allocInPSRAM<AmidalaParameters>(true)),
#ifdef RDH_SERIAL
      fAutoDome(RDH_SERIAL),
#endif
      fPPMDecoder(PPMIN_PIN, params.getRadioChannelCount()),
      fPower(allocInPSRAM<dps::PowerSystem>(false)),
      fDpsSerial(allocInPSRAM<dps::DpsSerialLinks>(false, fPower)),
#if AMIDALA_HAS_CAN
      fCanNode(allocInPSRAM<punder_can::AmidalaNode>(false)),
      fDpsCan(allocInPSRAM<dps::DpsCanLink>(false, fPower)),
      fCanUpdate(allocInPSRAM<CanUpdate>(false, psramRealloc, heap_caps_free)),
      fCanCommands(allocInPSRAM<CanCommands>(false)),
      fCanBridges(allocInPSRAM<CanBridges>(false)),
      fCanBridgeSender(allocInPSRAM<CanBridgeSender>(false)),
      fBridgeReplies(allocInPSRAM<BridgeReplyMonitor>(false)),
      fWcan(allocWirelessCan()),
#endif
#if AMIDALA_HAS_NATIVE_AUDIO
      fSounds(allocInPSRAM<SoundLibrary>(false)),
#endif
      fRecorder(allocInPSRAM<dps::PowerRecorder>(false, fPowerLogStore, fCommands, fMotion)),
      fBindingEval(allocInPSRAM<SnipsBindings::Evaluator>(false)) {
  // fTankDrive/fDomeDrive are NOT constructed here (issue #147) -- see their
  // declaration in controller.h and the "new" calls in setup() below. This
  // constructor runs at C++ global static-init time (AmidalaController is a
  // global -- see AmidalaFirmware.ino), before params is loaded from flash,
  // so nothing here can depend on a config-driven serial port choice yet.
}

void AmidalaController::emergencyStop() {
  fDriveCenter.cancel();  // turning back on waits for a centered stick again
#ifdef DRIVE_SYSTEM
  fTankDrive->stop();
  fTankDrive->setEnable(false);
  // Force neutral on the drive's PWM motor channels as a safety backup. A
  // serial drive owns none, so a servo on those outputs is left alone (a
  // serial Roboteq's script has its own RWD 100 watchdog).
  const servo_channels::Channels ch = servo_channels::build();
  if (ch.driveLeft != servo_channels::kNone) servoDispatch.moveTo(ch.driveLeft, 0.5);
  if (ch.driveRight != servo_channels::kNone) servoDispatch.moveTo(ch.driveRight, 0.5);
#endif
}

void AmidalaController::domeEmergencyStop() {
#ifdef DOME_DRIVE
  fDomeDrive->stop();
  fDomeDrive->setEnable(false);
  // Force neutral on a PWM dome's channel as a safety backup. A Sabertooth
  // or RoboClaw dome is on a serial port and owns no servo channel.
  const servo_channels::Channels ch = servo_channels::build();
  if (ch.dome != servo_channels::kNone) servoDispatch.moveTo(ch.dome, 0.5);
#endif
}

#ifdef HALL_SENSOR_TEST
// Boot-time wiring check for the dome hall sensor (see include/debug.h).
// Never returns. Runs from setup() once config.txt is loaded and validated so
// it watches the pin the user actually assigned Hall to on the Pins page, not
// the compiled-in default (DOME_HALL_PIN), which would look dead -- with a
// perfectly good sensor -- after the sensor has been moved to another header.
static void runHallSensorTest(const PinRoleType roles[kAssignablePinCount]) {
  bool assigned = nthPinWithRole(roles, PinRoleType::kHall, 0) != kNoPin;
  uint8_t pin = hallPinOrFallback(roles, DOME_HALL_PIN);
  pinMode(pin, INPUT_PULLUP);
  CONSOLE_SERIAL.print("Hall sensor test — ");
  if (assigned) {
    CONSOLE_SERIAL.print("GPIO ");
    CONSOLE_SERIAL.print(pin);
    CONSOLE_SERIAL.println(" (the pin assigned Hall Sensor; move magnet past sensor)");
  } else {
    CONSOLE_SERIAL.print("no pin is assigned Hall Sensor, watching the default GPIO ");
    CONSOLE_SERIAL.print(pin);
    CONSOLE_SERIAL.println(" (move magnet past sensor)");
  }
  for (int lastState = -1;;) {
    int state = digitalRead(pin);
    if (state != lastState) {
      CONSOLE_SERIAL.println(state == LOW ? "LOW  <- triggered" : "HIGH <- idle");
      lastState = state;
    }
  }
}
#endif

void AmidalaController::setup() {
  fResetReason = (int)esp_reset_reason();
  fConsole.print(F("Started after: "));
  fConsole.println(reset_reason::name(fResetReason));
  fConsole.println(F("Loading config from EEPROM"));
  params.init();

  fConsole.init(this);
  fConfig.init(this);

  fConsole.println(F("Reading Config File"));
  bool configLoaded = loadConfig();
  fConsole.setMinimal(!configLoaded);
  // Self-heal config.txt: append defaults for any scalar setting that's
  // missing, so newly-added settings never end up in an undocumented,
  // invisible-to-the-user in-memory-only state.
  if (configLoaded)
    ensureConfigDefaults(params);
#if AMIDALA_HAS_NATIVE_AUDIO
  rescanSounds();
#endif
  // Guarantee the 11 reassignable pins (issue #133) are mutually consistent
  // -- config.txt lines parse in file order, so a line's own conflict check
  // only sees whatever's been parsed so far -- before anything below reads
  // them into a pinMode()/constructor call.
  fConfig.validatePinAssignments();
#ifdef HALL_SENSOR_TEST
  runHallSensorTest(params.pinRole);  // never returns
#endif
  // Guarantee domeSerialPort/driveSerialPort (issue #147) don't both claim
  // the same physical port before either is read below -- same "config.txt
  // parses in file order" reasoning as validatePinAssignments() above.
  fConfig.validateSerialPortAssignments();
  fConfig.validateWirelessCan();
  loadWcanKey(params);  // from flash: never in config.txt
  fConfig.showCurrentConfiguration();

  // Runtime debug-mode SD log capture (issue #199) -- register the sink
  // before restoring the saved on/off state so a config.txt with
  // debugmode=y already starts capturing from here (everything logged
  // before this point in setup(), including config.txt parsing itself, is
  // necessarily missed -- SD/config aren't available any earlier). Also
  // covers a live toggle later via cfg_debugmode() in config.cpp, which
  // calls the same setEnabled().
  monSetAppendSink(&debugFileLoggerSink);
  debugFileLogger().setEnabled(params.debugmode);

  // fTankDrive/fDomeDrive construction is deferred to here (issue #147),
  // rather than living in AmidalaController's own constructor -- see
  // controller.h's member declarations. This is the earliest point after
  // config has loaded, and strictly before the first live use of either
  // (fTankDrive->setGuestStick() below). Each branch also opens its serial
  // port -- resolved from params.driveSerialPort/domeSerialPort -- on the
  // correct pins/baud before constructing. Previously (before this and the
  // reassignment feature both landed) this begin() happened in
  // AmidalaFirmware.ino's setup(), before config was even loaded, always on
  // AUX_SERIAL, and on the WRONG pins there (SERIAL0_RX_PIN/TX_PIN, i.e.
  // GPIO43/44, meant for Serial0/WCB-out) since neither
  // TankDriveRoboteq/TankDriveSabertooth/DomeDriveSabertooth ever begin()
  // their own serial port themselves.
#if DRIVE_SYSTEM == DRIVE_SYSTEM_SABER
  beginSerialPort(params.driveSerialPort, DRIVE_BAUD_RATE);
  fTankDrive = new TankDriveSabertooth(128, resolveSerialPort(params.driveSerialPort), fDriveStick);
#elif DRIVE_SYSTEM == DRIVE_SYSTEM_PWM
  fTankDrive = new TankDrivePWM(servoDispatch, 1, 0, 2, fDriveStick);
#elif DRIVE_SYSTEM == DRIVE_SYSTEM_ROBOTEQ_PWM
  fTankDrive = new TankDriveRoboteq(servoDispatch, 1, 0, 2, fDriveStick);
#elif DRIVE_SYSTEM == DRIVE_SYSTEM_ROBOTEQ_SERIAL
  beginSerialPort(params.driveSerialPort, DRIVE_BAUD_RATE);
  fTankDrive = new TankDriveRoboteq(resolveSerialPort(params.driveSerialPort), fDriveStick);
#elif DRIVE_SYSTEM == DRIVE_SYSTEM_ROBOTEQ_PWM_SERIAL
  beginSerialPort(params.driveSerialPort, DRIVE_BAUD_RATE);
  fTankDrive = new TankDriveRoboteq(resolveSerialPort(params.driveSerialPort), servoDispatch, 1, 0, 4, fDriveStick);
#endif

#if DOME_DRIVE == DOME_DRIVE_SABER
  beginSerialPort(params.domeSerialPort, DRIVE_BAUD_RATE);
  fDomeDrive = new AmidalaDomeSabertooth(129, resolveSerialPort(params.domeSerialPort), fDomeStick);
#elif DOME_DRIVE == DOME_DRIVE_PWM
  fDomeDrive = new DomeDrivePWM(servoDispatch, 3, fDomeStick);
#elif DOME_DRIVE == DOME_DRIVE_ROBOCLAW
  // DomeDriveRoboClaw::setup() re-begin()s this same port later
  // (dome_drive_roboclaw.cpp) without pin args, which is fine -- the ESP32
  // Arduino core keeps a UART's already-attached pins across a re-begin()
  // that doesn't specify new ones.
  beginSerialPort(params.domeSerialPort, ROBOCLAW_BAUD_RATE);
  fDomeDrive = new DomeDriveRoboClaw(resolveSerialPort(params.domeSerialPort),
                                     DEFAULT_DOME_ROBOCLAW_ADDRESS,
                                     DEFAULT_DOME_ROBOCLAW_CHANNEL,
                                     DOME_HALL_PIN,
                                     fDomeStick);
#endif

  // WiFi AP must come up BEFORE WCB Client's begin() -- WCB_Client detects
  // an already-active SoftAP and switches to WIFI_AP_STA instead of forcing
  // WIFI_STA, so the mesh and the AP can coexist on the same radio channel.
  // Calling it in the other order only "also works" per the library's own
  // docs (Arduino's WiFi.mode() ORs in AP without dropping STA) -- AP-first
  // is its clearly-primary documented pattern, so that's what this follows.
  if (params.wifion)
    fWiFiAP.begin(params.wifiSSID, params.wifiPassword, this);

  fWCB.begin(params, fConsole);

  // Buttons: face buttons + L3 dispatch through drive-side slots 1-5
  // regardless of whether btcontrolleron is on yet (harmless no-op until a
  // report actually arrives) -- mirrors setGuestStick()/setAltDomeStick()
  // below being wired unconditionally too.
  gBTGamepad.setDriver(this);

  // BT gamepad left stick drives when the primary XBee stick is absent.
  fTankDrive->setGuestStick(gBTGamepad);
  // BT gamepad right stick steers the dome when the XBee dome stick is absent.
  // setAltDomeStick() only exists on our DomeDriveRoboclaw class — Reeltwo's
  // DomeDrive base (used by DomeDrivePWM/DomeDriveSabertooth) has no
  // alt-stick concept, so this degrades gracefully to unavailable there.
#if DOME_DRIVE == DOME_DRIVE_ROBOCLAW
  fDomeDrive->setAltDomeStick(&gBTGamepad);
#endif
  if (params.btcontrolleron) {
    gBTGamepad.setup();
    gBTGamepad.setTargetAddr(params.btaddr);
  }

  fConsole.println(F("Activating Servos"));
  fConsole.println(F("Activating Digital Outputs"));
  applyI2CEnabled();

  if (params.autocorrect)
    fConsole.println(F("Auto Correct Gestures Enabled"));

#ifdef SERIAL
  SERIAL.begin(params.serialbaud, SERIAL_8N1, SERIAL0_RX_PIN, SERIAL0_TX_PIN);
#endif
  if (params.auxserial3)
    AUX_SERIAL.begin(params.serialbaud, SERIAL_8N1, AUX_SERIAL_RX_PIN, AUX_SERIAL_TX_PIN);
  // Before anything is sent: a Maestro on the main port takes it over (its
  // baud, and no text commands on it), and on Serial 2 it replaces the aux
  // port opened above.
  applyMaestroPort();
#ifdef SERIAL
  fAudio.init(this);
#endif
  // After auxserial3: a power board on Serial2 takes it over.
  fPower.manager().addLink(&fDpsSerial);
#if AMIDALA_HAS_CAN
  {
    // What Amidala's DroneCAN node reports when asked (GetNodeInfo): its
    // image's own app descriptor, so the two can't disagree.
    punder_can::Identity id = punder_can::identityFrom(kAmidalaAppDesc, AMIDALA_HW_MINOR);
    esp_efuse_mac_get_default(id.uniqueId);  // 6 bytes, zero-padded to 16
    fCanNode.setIdentity(id);
  }
  // Every CAN feature registers with the node once, here.
  if (!fDpsCan.attach(fCanNode)) fConsole.println(F("CAN: power boards didn't attach"));
  if (!fCanUpdate.attach(fCanNode)) fConsole.println(F("CAN: firmware updates didn't attach"));
  fCanSafety.attach(fCanNode);
  if (!fSerialHost.attach(fCanNode) || !fCanBridges.attach(fCanNode, fSerialHost))
    fConsole.println(F("CAN: serial bridges didn't attach"));
  fCanBridgeSender.attach(fCanNode, fSerialHost, fCanBridges);
  // What a bridge's device answers goes to the Serial Monitor, under the
  // bridge's label (bridge_reply_monitor.h).
  fCanBridgeSender.setReplySink([](void *ctx, uint8_t bridge, const uint8_t *data, uint8_t len) {
    AmidalaController &c = *static_cast<AmidalaController *>(ctx);
    const CanBridges::Bridge *b = c.fCanBridges.bridge(bridge);
    c.fBridgeReplies.feed(bridge, b ? b->label : "", data, len, millis());
    // The HCR's replies (its WAV list), when it's wired to this bridge.
    if (b && c.params.hcrlink == HCR_LINK_CAN_BRIDGE && strcasecmp(b->label, c.params.hcrbridge) == 0)
      for (uint8_t i = 0; i < len; i++) c.fAudio.onHcrByte(data[i]);
  }, this);
  // An HCR wired to a DroidCANBridge (hcrlink 2): its frames go out through
  // the same sender as sequence steps, so the e-stop and label checks apply.
  fHcrLinkSink.setBridge([](void *ctx, const char *frame) {
    AmidalaController &c = *static_cast<AmidalaController *>(ctx);
    return c.bridgeSend(c.params.hcrbridge, frame, sequence_store::BridgeEol::kNone).result ==
           CanBridgeSender::Result::kQueued;
  }, this);
  fCanBridges.setLogger([](void *ctx, const CanBridges::Bridge &b, CanBridges::Event ev) {
    static_cast<AmidalaController *>(ctx)->logCanBridge(b, ev);
  }, this);
  // Another board's text command: Amidala's own (AM,...) run; anything else
  // is answered "unknown". The result codes are amcmd::Result's.
  if (!fCanText.attach(fCanNode, [](void *ctx, uint8_t caller, const char *text, char *reply,
                                    uint8_t replyCap, uint8_t *replyLen) -> uint8_t {
        if (!amcmd::isMine(text)) return punder_can::text::kUnknown;
        char from[8];
        snprintf(from, sizeof(from), "CAN %u", caller);
        amcmd::Outcome o = static_cast<AmidalaController *>(ctx)->runAmidalaCommand(text, from);
        size_t n = strlen(o.why);
        if (n > replyCap) n = replyCap;
        memcpy(reply, o.why, n);
        *replyLen = (uint8_t)n;
        return (uint8_t)o.result;
      }, this))
    fConsole.println(F("CAN: text commands didn't attach"));
  if (!fCanAudio.attach(
          fCanNode,
          [](void *ctx, uint8_t caller, const char *ref, bool queue, uint8_t token) -> uint8_t {
            return static_cast<AmidalaController *>(ctx)->canAudioPlay(caller, ref, queue, token);
          },
          [](void *ctx, uint8_t caller, uint8_t op, uint8_t value) -> bool {
            return static_cast<AmidalaController *>(ctx)->canAudioControl(caller, op, value);
          },
          this))
    fConsole.println(F("CAN: audio didn't attach"));
  fCanCommands.setLog([](void *ctx, uint8_t node, const char *text, const char *outcome) {
    AmidalaController *self = static_cast<AmidalaController *>(ctx);
    if (self->fCanTxLog) self->fCanTxLog(node, text, outcome);
  }, this);
  fPower.manager().addLink(&fDpsCan);
#endif
  fPower.setObserver(&fRecorder);
  // Power boards behind a WCB on another WCB: commands straight to it over
  // the mesh when Amidala is on it, and their lines from it.
  fDpsWcbMesh.ctrl = this;
  fDpsSerial.setMesh(&fDpsWcbMesh);
  fWCB.setLineSink([](void *ctx, uint8_t sender, const char *command) {
    AmidalaController *self = static_cast<AmidalaController *>(ctx);
    if (strncmp(command, "CAPI,", 5) == 0) {  // a daughter board's CAPI reply
      self->capi().feedMesh(sender, command, millis());
      return;
    }
    if (amcmd::isMine(command)) {
      char from[12];
      snprintf(from, sizeof(from), "MESH W%u", sender);
      self->runAmidalaCommand(command, from);
      return;
    }
    // An HCR behind a WCB may answer over the mesh (its WAV list).
    if (self->params.hcrlink != HCR_LINK_CAN_BRIDGE && strchr(command, '<')) {
      for (const char *c = command; *c; c++) self->fAudio.onHcrByte((uint8_t)*c);
      self->fAudio.onHcrByte('\n');
    }
    self->fDpsSerial.feedWcbMesh(sender, command, millis());
  }, this);
  applyDpsSerialPorts();

  remote[0]->addr = params.xbr;
  remote[1]->addr = params.xbl;
  remote[0]->type = remote[0]->kFailsafe;
  remote[1]->type = remote[1]->kFailsafe;
  // Snips Controllers (issue #204) reuse the same xbr/xbl addresses --
  // xbr/xbl and the Snips receive path are mutually exclusive at runtime
  // (see params.controllertype), so there's no collision in sharing them.
  fSnipsRight.addr = params.xbr;
  fSnipsLeft.addr = params.xbl;

  // XBee PAN ID / coordinator-role read+write over local AT commands
  // (issue #213). Register the shared session before checking coordinator
  // role below, since that check is itself the session's first user.
  xbeeSPISetATSession(&fXBeeAT);

  // One-time boot check: confirm the module is actually configured as a
  // Zigbee coordinator. This has always been a silent, manual XCTU-time
  // assumption -- if it's wrong, remotes simply never connect, with no
  // indication why. A short bounded blocking wait (not the async pattern
  // web requests use) is the right tradeoff for a single one-shot check
  // during setup(), rather than threading this through animate() ticks.
  {
    fXBeeAT.startQuery("CE");
    uint32_t waitStart = millis();
    while (fXBeeAT.state() == XBeeATSession::kAwaitingValue &&
           millis() - waitStart < 1000) {
      xbeeSPIPumpATResponsesOnly();
      fXBeeAT.checkTimeout(millis());
      delay(5);
    }
    if (fXBeeAT.state() == XBeeATSession::kDone && fXBeeAT.valueLength() > 0 &&
        fXBeeAT.value()[fXBeeAT.valueLength() - 1] == 1) {
      fConsole.println(F("XBee coordinator role confirmed"));
    } else if (fXBeeAT.state() == XBeeATSession::kDone) {
      monAppend("XBee is NOT configured as a coordinator -- go to Connectivity settings to fix this", 'i');
    } else {
      monAppend("XBee did not respond to a coordinator-role check at boot -- verify SPI wiring/module power", 'i');
    }
    // This check's own ~1s budget is shorter than XBeeATSession's normal
    // kTimeoutMs (2s) -- if the module never answered, force the session
    // back to idle now rather than leaving it looking busy (and rejecting
    // real web requests with a misleading 409) for however much of that
    // window remains once normal operation starts.
    if (fXBeeAT.isBusy()) fXBeeAT.abort();
  }

  // Pins are derived from params.pinRole (issue #133) -- validatePinAssignments()
  // above already guaranteed these are mutually consistent and within the
  // assignable pool. Counts per role type are however many pool pins
  // currently have that role, not a fixed number.
  uint8_t doutCount = countPinsWithRole(params.pinRole, PinRoleType::kDout);
  for (uint8_t i = 0; i < doutCount; i++) {
    pinMode(nthPinWithRole(params.pinRole, PinRoleType::kDout, i), OUTPUT);
  }

  uint8_t analogCount = countPinsWithRole(params.pinRole, PinRoleType::kAnalog);
  for (uint8_t i = 0; i < analogCount; i++) {
    pinMode(nthPinWithRole(params.pinRole, PinRoleType::kAnalog, i), INPUT);
  }

  uint8_t ppmPin = nthPinWithRole(params.pinRole, PinRoleType::kPpm, 0);
  if (ppmPin != kNoPin) {
    fPPMDecoder.setPin(ppmPin);
    pinMode(ppmPin, INPUT);
  }

  for (uint8_t i = 1; i <= doutCount; i++) {
    setDigitalPin(i, false);
  }

  // The drive speed cap (issue #204 phase 2) starts every boot from the
  // configured boot value, params.driveSpeedPct (config.txt), however far
  // the speed buttons moved it last session. Button steps change only the
  // current cap (fDriveSpeed), never the boot value, and aren't saved.
  fDriveSpeed.reset(params.driveSpeedPct);
  // Likewise the drive mode (drive_modes.h): its top speed and smoothing.
  fDriveMode = (uint8_t)(params.driveModeBoot - 1);
  if (fDriveMode >= drive_modes::kCount) fDriveMode = drive_modes::kDefaultBootMode - 1;
  applyDriveMode();
  fTankDrive->setGuestSpeedModifier(MAXIMUM_GUEST_SPEED);
  fTankDrive->setChannelMixing(CHANNEL_MIXING);

#ifdef DOME_DRIVE
  fDomeDrive->setMaxSpeed(DOME_MAXIMUM_SPEED);
  fDomeDrive->setInverted(params.domeflip);
  fDomeDrive->setScaling(false);
  fDomeDrive->setThrottleAccelerationScale(DEFAULT_DOME_ACCELERATION_SCALE);
  fDomeDrive->setThrottleDecelerationScale(DEFAULT_DOME_DECELERATION_SCALE);
#if DOME_DRIVE == DOME_DRIVE_ROBOCLAW
  // Apply runtime-configurable RoboClaw parameters from the loaded config.
  fDomeDrive->setAddress(params.domercaddr);
  fDomeDrive->setChannel(params.domercchan);
  fDomeDrive->setFrontOffset(params.domefront);
  fDomeDrive->setQPPS(params.domercqpps);
  fDomeDrive->setStallTimeout(params.domestall);
  fDomeDrive->setErrorLogging(params.domeerrlog);
  fDomeDrive->setMaxSpeedPct(float(params.domespeed) / 100.0f);
  fDomeDrive->applyDomePositionParams(
      params.domeseekmin, params.domeseekmax,
      params.domeseekl,   params.domeseekr,
      params.domefudge,
      DEFAULT_DOME_SPEED_TARGET, params.domespeedmin,
      params.domedecelzone, params.domespeedseek);
  // Hall is a selectable role type (issue #133), defaulting to GPIO40 (see
  // pin_assignment.h) but reassignable if the sensor's been physically
  // rewired to a different pool pin. Must be called before setup() -- that's
  // where pinMode()/attachInterrupt() on the hall pin actually happen.
  // fConfig.validatePinAssignments() (called earlier in setup(), above)
  // already guarantees exactly one pin has role Hall whenever RoboClaw dome
  // drive is compiled in, so this is never kNoPin here.
  fDomeDrive->setHallPin(nthPinWithRole(params.pinRole, PinRoleType::kHall, 0));
  // setup() is called explicitly here (after config is applied) rather than
  // via the ReelTwo SetupEvent pool, so homing starts with correct parameters.
  fDomeDrive->setup();
#endif
#endif

  // Pins derived from params.pinRole (issue #133) -- servoSettings[] in
  // globals.cpp seeds compiled-in defaults for all 8 LEDC channels at
  // global-init time (before config loads); this re-applies the
  // config-derived pin for each live channel, and disables (pin=0) any
  // channel at or beyond the current live servo count, same double-init
  // pattern used throughout setup().
  uint8_t servoCount = params.getServoCount();
  for (uint8_t i = 0; i < kMaxServoChannels; i++) {
    if (i >= servoCount) {
      servoDispatch.setServo(i, 0, params.minpulse, params.maxpulse,
                             params.minpulse, 0);
      continue;
    }
    uint8_t pin = nthPinWithRole(params.pinRole, PinRoleType::kServo, i);
    uint16_t minpulse =
        params.S[i].minpulse ? params.S[i].minpulse : params.minpulse;
    uint16_t maxpulse =
        params.S[i].maxpulse ? params.S[i].maxpulse : params.maxpulse;

    float neutral_percent = float(params.S[i].n) / 180.0f;
    bool reversed = params.S[i].r;

    if (reversed) {
      uint16_t temp = maxpulse;
      maxpulse = minpulse;
      minpulse = temp;
    }

    uint16_t neutralpulse =
        (uint16_t)((int32_t)minpulse +
                   (int32_t)(neutral_percent *
                             ((int32_t)maxpulse - (int32_t)minpulse)));

    servoDispatch.setServo(i, pin, minpulse, maxpulse, neutralpulse, 0);
  }
}

// Only a homed, calibrated RoboClaw dome that isn't obstructed (or being
// calibrated) can drive to a heading; the others can only stop.
dps::DomeParkStatus AmidalaController::domeParkStatus() const {
#if DOME_DRIVE == DOME_DRIVE_ROBOCLAW
  DomeDriveRoboClaw::State s = fDomeDrive->getState();
  bool canPark = fDomeDrive->isHomed() && fDomeDrive->isCalibrated() &&
                 s != DomeDriveRoboClaw::kStateObstructed &&
                 s != DomeDriveRoboClaw::kStateCalibrating &&
                 fMotorLock.allowsDomeEnable();
  return {canPark, s == DomeDriveRoboClaw::kStateGoToAngle};
#else
  return {false, false};
#endif
}

void AmidalaController::tryEnableDrive() {
#ifdef DRIVE_SYSTEM
  if (!fDriveCenter.pending()) return;
  if (!fMotorLock.allowsDriveEnable()) {
    fDriveCenter.cancel();
    return;
  }
  JoystickController *stick = fTankDrive->getActiveStick();
  const bool connected = stick != nullptr;
  int x = 0, y = 0;
  if (stick) {
    const auto &s = stick->state.analog.stick;
    const bool left = fTankDrive->useLeftStick();
    x = left ? s.lx : s.rx;
    y = left ? s.ly : s.ry;
  }
  if (fDriveCenter.shouldWarn(params.drivecenter, connected, x, y))
    fConsole.println(F("Drive: center the stick to start driving"));
  if (fDriveCenter.ready(params.drivecenter, connected, x, y)) fTankDrive->setEnable(true);
#else
  fDriveCenter.cancel();
#endif
}

void AmidalaController::animate() {
  refreshMotorTimeouts(millis());
  tryEnableDrive();
  fStill.sample(millis(), fMotion.driving(), fMotion.domeMoving());
#if DOME_DRIVE == DOME_DRIVE_ROBOCLAW
  // A BT trigger sending percent commands doesn't boost dome speed too.
  fDomeDrive->setAltTriggerBoost(params.btpct[0][0] == '\0', params.btpct[1][0] == '\0');
  fDomeDrive->animate();
#endif
  pollDpsSerial(millis());
#if AMIDALA_HAS_CAN
  pollCan(millis());
#endif
  animatePower();
  tickSnipsBindings();
  if (params.btcontrolleron) gBTGamepad.animate();
  fXBeeAT.checkTimeout(millis());
  fWCB.poll(params);
  tickCapi(millis());
  tickSequences(millis());
  if (params.wifion)
    fWiFiAP.handle();
  checkDoublePressPending();
  fConsole.process();
#ifdef RDH_SERIAL
  fAutoDome.process();
#endif
  fAudio.process();

  const uint32_t stateNow = millis();
#if DRIVE_SYSTEM == DRIVE_SYSTEM_PWM || DRIVE_SYSTEM == DRIVE_SYSTEM_SABER
  if (servoDispatch.currentPos(0) != 1450 ||
      servoDispatch.currentPos(1) != 1500) {
    if ((uint32_t)(stateNow - fDriveStateMillis) > 1000) {
      fDriveActiveIndicator = true;
      fDriveStateMillis = stateNow;
    }
  } else if (fDriveActiveIndicator && (uint32_t)(stateNow - fDriveStateMillis) > 1000) {
    fDriveActiveIndicator = false;
    fDriveStateMillis = stateNow;
  }
#endif

#if DOME_DRIVE == DOME_DRIVE_ROBOCLAW
  if (fabsf(fDomeDrive->getLastCommandedSpeed()) > 0.01f) {
    if ((uint32_t)(stateNow - fDomeStateMillis) > 1000) {
      fDomeActiveIndicator = true;
      fDomeStateMillis = stateNow;
    }
  } else if (fDomeActiveIndicator) {
    fDomeActiveIndicator = false;
    fDomeStateMillis = stateNow;
  }
#else
  if (fDomeDrive->isMoving()) {
    if ((uint32_t)(stateNow - fDomeStateMillis) > 1000) {
      fDomeActiveIndicator = true;
      fDomeStateMillis = stateNow;
    }
  } else if (fDomeActiveIndicator) {
    fDomeActiveIndicator = false;
    fDomeStateMillis = stateNow;
  }
#endif

  // Snips Controllers (issue #204) speak a different payload format (custom
  // UplinkPacket over Receive Packet/0x90) than the XBee pocket remote's IO
  // Sample frames (0x92/0x82) over the same shared SPI link -- an
  // intentional, narrow exception to the "controllertype doesn't gate
  // dispatch" principle noted in params.h, needed because this is the only
  // way to know which parser to run over that one link. RC and XBee pocket
  // remote input are otherwise mutually exclusive branches below, same as
  // Snips.
  //
  // Logs on every transition INTO RC mode, not just once at boot --
  // controllertype applies live, so a web UI switch into RC without a
  // reboot should be just as visible in the field as selecting it at boot.
  // -1 sentinel (never a real controllertype) guarantees the very first
  // tick counts as a transition too, whether RC was the boot-time default
  // or the current value from an earlier config load.
  static int sLastControllerType = -1;
  if (params.controllertype == CONTROLLER_TYPE_RC && sLastControllerType != CONTROLLER_TYPE_RC) {
    fConsole.println("RC Enabled (" + String(params.getRadioChannelCount()) + " Channels)");
    // Reset decode warm-up/averaging state on every fresh entry, not just at
    // construction -- otherwise switching away from RC and back again live
    // (no reboot) resumes decode() against stale channel history from the
    // earlier session instead of a clean start.
    fPPMDecoder.init();
    fRcAux.reset();
    fRcSignalLive = false;
  }
  sLastControllerType = params.controllertype;

  // Snips analog bindings scale the drive/dome speed; nothing else does, so
  // drop any leftover scaling once another controller type is in charge.
  if (params.controllertype != CONTROLLER_TYPE_SNIPS &&
      (fDriveAccelScale != 1.0f || fDomeAccelScale != 1.0f)) {
    clearSnipsBindingScales();
  }

  if (params.controllertype == CONTROLLER_TYPE_SNIPS) {
    SnipsRemote* snipsRemotes[2] = {&fSnipsRight, &fSnipsLeft};
    fLoopStats.framesRead(xbeeSPIReceiveAllSnips(snipsRemotes, 2));
    // Status downlinks on their own timer, a few a second per connected
    // controller, rather than one per uplink (see DownlinkPacer).
    const uint32_t downlinkNow = millis();
    for (unsigned i = 0; i < 2; i++) {
      if (!snipsRemotes[i]->downlinkDue(downlinkNow)) continue;
      xbeeSPISendSnipsDownlink(*snipsRemotes[i]);
      snipsRemotes[i]->markDownlinkSent(downlinkNow);
      fLoopStats.downlink(i);
    }
    fSnipsRight.checkFailsafe(params.fst);
    fSnipsLeft.checkFailsafe(params.fst);
    // The Snips sticks feed the same drive/dome remotes the XBee pocket
    // remotes use (see snips_drive.h), so they get the same per-tick
    // failsafe check and update().
    const uint32_t now = millis();
    applyDomeFlick();
    SnipsDrive::tick(&fDriveStick, params.fst, now);
    SnipsDrive::tick(&fDomeStick, params.fst, now);
    // Same connect/disconnect notice and status pins as the XBee remotes:
    // J1 is the right (drive) controller, J2 the left (dome) one.
    for (unsigned i = 0; i < 2; i++)
      reportRemoteFailsafe(i, snipsRemotes[i]->failsafe(), &fSnipsFailsafeNotice[i], false);
  } else if (params.controllertype == CONTROLLER_TYPE_RC) {
    // No XBee SPI traffic in this mode -- this board only has a PPM input
    // pin, not a physical RC-select pin, so params.controllertype alone
    // decides whether PPM channels drive the drive/dome remotes.
    //
    // update() must run every tick regardless of decode() success -- it's
    // what drives DriveController/DomeController::notify()'s lastPacket-lag
    // safety-stop (mirrors the XBee branch below, which likewise calls
    // update() every tick and only conditionally marks a remote failsafe).
    // lastPacket itself is only refreshed on an actual fresh decode, so a
    // lost PPM signal grows stale exactly like a lost XBee link would and
    // trips the same existing failsafe logic, instead of freezing update()
    // entirely and never detecting the loss at all.
    remote[0]->type = remote[0]->kRC;
    remote[1]->type = remote[1]->kRC;
    const uint32_t rcNow = millis();
    if (fPPMDecoder.decode()) {
      remote[0]->lastPacket = rcNow;
      remote[0]->x = fPPMDecoder.channel(0, 0, 1024, 512);
      remote[0]->y = fPPMDecoder.channel(1, 0, 1024, 512);
      remote[0]->w1 = fPPMDecoder.channel(4, 0, 1024, 0);

      remote[1]->lastPacket = rcNow;
      remote[1]->x = fPPMDecoder.channel(2, 0, 1024, 512);
      remote[1]->y = fPPMDecoder.channel(3, 0, 1024, 512);
      remote[1]->w1 = fPPMDecoder.channel(5, 0, 1024, 0);

      fRcSignalLive = true;
      unsigned nCh = fPPMDecoder.channelCount();
      if (nCh > 16) nCh = 16;
      for (unsigned c = 0; c < nCh; c++) {
        fRcLiveNorm[c] = fPPMDecoder.channel(c, 0, 1000, 500);
        fRcLiveRaw[c] = fPPMDecoder.rawChannel(c);
      }
      for (uint8_t i = 0; i < rcaux::kMaxSlots; i++) {
        unsigned ch = rcaux::kFirstChannel + i;
        if (ch < nCh) {
          fRcAux.update(i, params.rcAux[i], fRcLiveNorm[ch], rcNow, DEFAULT_LONG_PRESS_MS, *this, params.mutebutton);
        }
      }
    } else if (remote[0]->isPacketTimedOut(rcNow, params.fst)) {
      if (fRcSignalLive) {
        fRcSignalLive = false;
        fRcAux.onFailsafe();
      }
    } else if (fRcSignalLive) {
      fRcAux.tickTimers(rcNow, DEFAULT_LONG_PRESS_MS, *this, params.mutebutton);
    }
    remote[0]->update();
    remote[1]->update();
  } else {
    xbeeSPIReceiveAll(remote, sizeof(remote) / sizeof(remote[0]));

    bool stickActive = false;
    const uint32_t xbeeNow = millis();
    for (unsigned i = 0; i < sizeof(remote) / sizeof(remote[0]); i++) {
      auto r = remote[i];
      if (r->type == r->kXBee) {
        stickActive = true;
#ifdef USE_POCKET_REMOTE_DEBUG
        if (i == 0) {
          DEBUG_PRINT(F("J1 x="));
          DEBUG_PRINT(r->x);
          DEBUG_PRINT(F(" y="));
          DEBUG_PRINTLN(r->y);
        }
#endif
        r->tickFailsafe(xbeeNow, params.fst);
      }
    }
    (void)stickActive;
    for (unsigned i = 0; i < sizeof(remote) / sizeof(remote[0]); i++) {
      auto r = remote[i];
      reportRemoteFailsafe(i, r->failsafe(), &r->failsafeNotice, stickActive);
    }
  }
}

// Prints "J<n> FS ON/OFF" and sets that remote's status pin when its
// failsafe state changes since the last report (`notice`). Index 0 is J1
// (drive / right Snips controller), 1 is J2 (dome / left).
void AmidalaController::reportRemoteFailsafe(unsigned index, bool failsafe, bool *notice,
                                             bool newlineFirst) {
  if (failsafe == *notice) return;
  if (newlineFirst)
    fConsole.println();
  fConsole.print('J');
  fConsole.print(index + 1);
  fConsole.print(F(" FS "));
  fConsole.println(failsafe ? F("ON") : F("OFF"));
  *notice = failsafe;
}
