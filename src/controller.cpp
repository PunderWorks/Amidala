#include "controller.h"
#include "sound_library_sd.h"
#if AMIDALA_HAS_CAN
#include <esp_mac.h>
#include "app_identity.h"
#endif
#include "snips_drive.h"
#include "debug.h"
#include "dome_position_math.h"
#include "xbee_spi.h"
#include "bt_gamepad.h"
#include "config_file.h"
#include "debug_file_logger.h"
#include "monitor_buf.h"
#include "servo_channels.h"
#include "monitor_drain.h"
#include <esp_heap_caps.h>
#include <esp_system.h>
#include <new>
#include "reset_reason.h"

// reset_reason.h mirrors esp_reset_reason_t so it can be tested natively.
static_assert(reset_reason::kPowerOn == ESP_RST_POWERON, "reset_reason.h out of step with ESP-IDF");
static_assert(reset_reason::kSoftware == ESP_RST_SW, "reset_reason.h out of step with ESP-IDF");
static_assert(reset_reason::kPanic == ESP_RST_PANIC, "reset_reason.h out of step with ESP-IDF");
static_assert(reset_reason::kTaskWatchdog == ESP_RST_TASK_WDT, "reset_reason.h out of step with ESP-IDF");
static_assert(reset_reason::kBrownout == ESP_RST_BROWNOUT, "reset_reason.h out of step with ESP-IDF");
static_assert(reset_reason::kCpuLockup == ESP_RST_CPU_LOCKUP, "reset_reason.h out of step with ESP-IDF");

// Hardware globals defined in src/globals.cpp.
// ServoDispatch& avoids including ServoDispatchDirect.h here, which would
// pull in ServoDispatchPrivate.h and duplicate ISR definitions.
extern ServoDispatch& servoDispatch;

// ---------------------------------------------------------------------------
// Reassignable dome/drive serial ports (issue #147) -- see
// include/serial_assignment.h for the port-conflict validation this relies
// on. Only Serial1 and Serial2/AUX_SERIAL are ever reassignable; Serial0
// (WCB/body-controller out) is fixed and handled separately below.
// ---------------------------------------------------------------------------

static HardwareSerial& resolveSerialPort(SerialPortId id) {
  return (id == SerialPortId::kSerial2) ? AUX_SERIAL : Serial1;
}

// Explicit pins required for both ports: ESP32-S3 UART1/UART2 have no
// hardware-fixed default pins and won't route to the right GPIOs without
// them (see pin_config.h's SERIAL1_*_PIN/AUX_SERIAL_*_PIN).
static void beginSerialPort(SerialPortId id, uint32_t baud) {
  if (id == SerialPortId::kSerial2) {
    AUX_SERIAL.begin(baud, SERIAL_8N1, AUX_SERIAL_RX_PIN, AUX_SERIAL_TX_PIN);
  } else {
    Serial1.begin(baud, SERIAL_8N1, SERIAL1_RX_PIN, SERIAL1_TX_PIN);
  }
}

// AmidalaParameters is dominated by Str[MAX_SERIAL_STRINGS] (~67KB, see
// params.h) -- as a plain member it would sit in internal SRAM for the
// life of the process. Heap-allocate it from PSRAM instead: both supported
// boards have PSRAM to spare and internal SRAM does not (issue #172).
// heap_caps_malloc doesn't zero the block the way static BSS storage would,
// so memset before placement-new runs (AmidalaParameters::init(), called
// via getRadioChannelCount() below, also memsets on first use -- this just
// covers the window before that first call).
static AmidalaParameters& allocParamsInPSRAM() {
  void* mem = heap_caps_malloc(sizeof(AmidalaParameters), MALLOC_CAP_SPIRAM);
  memset(mem, 0, sizeof(AmidalaParameters));
  return *new (mem) AmidalaParameters();
}

// The same for the DroidPowerSense state (dps::PowerSystem, ~4 KB): it would
// otherwise add that much to internal SRAM, whose exhaustion has already
// broken WiFi once. Its constructor initializes every field, so no memset.
static dps::PowerSystem& allocPowerInPSRAM() {
  void* mem = heap_caps_malloc(sizeof(dps::PowerSystem), MALLOC_CAP_SPIRAM);
  return *new (mem) dps::PowerSystem();
}

// The recorder's graph history (~20 KB).
static dps::PowerRecorder& allocRecorderInPSRAM(dps::LogStore& store, const RecentCommands& cmds,
                                                const dps::MotionSource& motion) {
  void* mem = heap_caps_malloc(sizeof(dps::PowerRecorder), MALLOC_CAP_SPIRAM);
  return *new (mem) dps::PowerRecorder(store, cmds, motion);
}

// And the serial links' line buffers (~400 bytes).
static dps::DpsSerialLinks& allocDpsSerialInPSRAM(dps::PowerSystem& sys) {
  void* mem = heap_caps_malloc(sizeof(dps::DpsSerialLinks), MALLOC_CAP_SPIRAM);
  return *new (mem) dps::DpsSerialLinks(sys);
}

#if AMIDALA_HAS_CAN
// And the CAN link, with libcanard's 4 KB pool.
// Amidala's DroneCAN node (~9 KB: libcanard's pool, the node table).
static punder_can::AmidalaNode& allocCanNodeInPSRAM() {
  void* mem = heap_caps_malloc(sizeof(punder_can::AmidalaNode), MALLOC_CAP_SPIRAM);
  return *new (mem) punder_can::AmidalaNode();
}

static dps::DpsCanLink& allocDpsCanInPSRAM(dps::PowerSystem& sys) {
  void* mem = heap_caps_malloc(sizeof(dps::DpsCanLink), MALLOC_CAP_SPIRAM);
  return *new (mem) dps::DpsCanLink(sys);
}

// A staged firmware image for another board (up to 4 MB) lives in PSRAM.
static void* psramRealloc(void* ptr, size_t size) {
  return heap_caps_realloc(ptr, size, MALLOC_CAP_SPIRAM);
}

static CanUpdate& allocCanUpdateInPSRAM() {
  void* mem = heap_caps_malloc(sizeof(CanUpdate), MALLOC_CAP_SPIRAM);
  return *new (mem) CanUpdate(psramRealloc, heap_caps_free);
}
#endif

#if AMIDALA_HAS_NATIVE_AUDIO
static SoundLibrary& allocSoundsInPSRAM() {
  void* mem = heap_caps_malloc(sizeof(SoundLibrary), MALLOC_CAP_SPIRAM);
  return *new (mem) SoundLibrary();
}
#endif

AmidalaController::AmidalaController()
    : fConsole(),
      fHCR(&SERIAL, HCR_BAUD_RATE),
      fDriveStick(this), fDomeStick(this),
      fSnipsRight(this, SnipsRemote::kRight), fSnipsLeft(this, SnipsRemote::kLeft),
      params(allocParamsInPSRAM()),
#ifdef RDH_SERIAL
      fAutoDome(RDH_SERIAL),
#endif
      fPPMDecoder(PPMIN_PIN, params.getRadioChannelCount()),
      fPower(allocPowerInPSRAM()),
      fDpsSerial(allocDpsSerialInPSRAM(fPower)),
#if AMIDALA_HAS_CAN
      fCanNode(allocCanNodeInPSRAM()),
      fDpsCan(allocDpsCanInPSRAM(fPower)),
      fCanUpdate(allocCanUpdateInPSRAM()),
#endif
#if AMIDALA_HAS_NATIVE_AUDIO
      fSounds(allocSoundsInPSRAM()),
#endif
      fRecorder(allocRecorderInPSRAM(fPowerLogStore, fCommands, fMotion)) {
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

#ifdef EXPERIMENTAL_JEVOIS_STEERING
  fJevois.init(this);
#endif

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
  sendSerialString(params.serialinit);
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
    if (strchr(command, '<')) {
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

#ifdef STATUS_J1_PIN
  pinMode(STATUS_J1_PIN, OUTPUT);
  pinMode(STATUS_J2_PIN, OUTPUT);
  pinMode(STATUS_S1_PIN, OUTPUT);
  pinMode(STATUS_S2_PIN, OUTPUT);
  pinMode(STATUS_S3_PIN, OUTPUT);
  pinMode(STATUS_S4_PIN, OUTPUT);
#endif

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

#ifdef SEL2_PIN
  pinMode(SEL2_PIN, INPUT_PULLUP);
#endif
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
      // Serial2 goes back to being the aux port if that's switched on.
      if (id == SerialPortId::kSerial2 && params.auxserial3)
        AUX_SERIAL.begin(params.serialbaud, SERIAL_8N1, AUX_SERIAL_RX_PIN, AUX_SERIAL_TX_PIN);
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
    fConsole.println(optionalSerialPortToString(want));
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
      // Serial2 goes back to being the aux port if that's switched on.
      if (id == SerialPortId::kSerial2 && params.auxserial3)
        AUX_SERIAL.begin(params.serialbaud, SERIAL_8N1, AUX_SERIAL_RX_PIN, AUX_SERIAL_TX_PIN);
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
  fConsole.print(optionalSerialPortToString(want));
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
  char buf[64];
  // Bounded per loop, so a flood can't starve everything else.
  for (int round = 0; round < 8; round++) {
    int n = SERIAL.available();
    if (n <= 0) break;
    if (n > (int)sizeof(buf)) n = sizeof(buf);
    n = SERIAL.read((uint8_t *)buf, n);
    if (n <= 0) break;
    fDpsSerial.feedWcb(buf, (size_t)n, nowMs);
    for (int i = 0; i < n; i++) {
      feedMainPort((uint8_t)buf[i]);
      monDrainSeedLabel(sSerial0Mon);
      if (monDrainByte(sSerial0Mon, (uint8_t)buf[i], nowMs)) flushed = true;
    }
  }
  if (!flushed) monDrainSilenceCheck(sSerial0Mon, nowMs);
}

void AmidalaController::pollDpsSerial(uint32_t nowMs) {
  pollDpsWcb(nowMs);
  for (uint8_t i = 0; i < kDpsSerialSlots; i++) {
    HardwareSerial *port = fDpsTx[i].port;
    if (!port) continue;
    char buf[64];
    // Bounded per loop, so a flood can't starve everything else.
    for (int round = 0; round < 8; round++) {
      int n = port->available();
      if (n <= 0) break;
      if (n > (int)sizeof(buf)) n = sizeof(buf);
      n = port->read((uint8_t *)buf, n);
      if (n <= 0) break;
      fDpsSerial.feed(i + 1, buf, (size_t)n, nowMs);
    }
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
void AmidalaController::pollCan(uint32_t nowMs) {
  if (!params.can) {
    if (fCanBus.state() != punder_can::Esp32TwaiBus::State::kOff) {
      fCanNode.stop();
      fCanBus.end();
      fConsole.println(F("CAN: off"));
    }
    fDpsCan.tick(nowMs);  // forgets its boards
    fCanUpdate.tick(nowMs);  // an update running times out
    return;
  }
  // A driver that failed to start stays failed until CAN is turned off and
  // on again, rather than being retried every loop.
  if (fCanBus.state() == punder_can::Esp32TwaiBus::State::kFailed) return;
  if (fCanBus.state() == punder_can::Esp32TwaiBus::State::kOff) {
    punder_can::Esp32TwaiConfig cfg;  // 1 Mbit/s, 80 % sample point (punderworksTiming)
    cfg.txPin = CAN_TX_PIN;
    cfg.rxPin = CAN_RX_PIN;
    if (!fCanBus.begin(cfg)) {
      fConsole.println(F("CAN: the driver failed to start"));
      return;
    }
    fConsole.println(F("CAN: on"));
  }
  if (fCanNode.state() == punder_can::Node::State::kOff || fCanNode.nodeId() != params.cannode)
    fCanNode.start(params.cannode, &fCanBus, nowMs);
  fCanBus.service(nowMs);
  CanardCANFrame frame;
  // Bounded per loop, so a busy bus can't starve everything else.
  for (int i = 0; i < 32 && fCanBus.receive(&frame); i++) fCanNode.onFrame(frame, nowMs);
  fCanNode.tick(nowMs);
  fDpsCan.setEnabled(params.dpscan);
  fDpsCan.tick(nowMs);
  fCanUpdate.tick(nowMs);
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

// audio.Play: the own player only, tagged with the caller and its token so
// audio.Status can say when it ends.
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
#ifdef EXPERIMENTAL_JEVOIS_STEERING
  fJevois.process();
#endif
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
        if (r->isPacketTimedOut(millis(), params.fst))
          r->type = r->kFailsafe;
        r->update();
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
  if (index == 0) {
#ifdef STATUS_J1_PIN
    digitalWrite(STATUS_J1_PIN, failsafe ? LOW : HIGH);
#endif
  } else if (index == 1) {
#ifdef STATUS_J2_PIN
    digitalWrite(STATUS_J2_PIN, failsafe ? LOW : HIGH);
#endif
  }
  *notice = failsafe;
}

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
      hcr->stopWav(HcrAudio::kChannelA);
      hcr->stopWav(HcrAudio::kChannelB);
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

// ---- Capabilities API (capi_hub.h, #361) ----

#include "esp_random.h"
#include "servos_json.h"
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

void AmidalaController::tickCapi(uint32_t nowMs) {
  capi_hub::Hub &hub = capi();
  hub.tick(nowMs);
  while (const char *line = hub.takeLog()) {
    fConsole.print(F("CAPI: "));
    fConsole.println(line);
  }
  if (fCapiSave && hub.takeRegistryChanged()) fCapiSave();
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

  bool isManualServoSlowLink(uint16_t id) override {
    const servo_store::ManualServo *m = ctrl.servoStore().findManual(id);
    return m && m->kind == servo_store::ManualKind::kWcbMaestro;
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

  void moveCapiServo(const char *board, uint8_t idx, uint8_t pct, bool hasMs, uint16_t ms) override {
    capi_hub::Hub &hub = ctrl.capi();
    int bi = hub.find(board);
    if (bi >= 0) {
      const capi_servos::ServoItem *item = hub.servos((uint8_t)bi).findByIndex(idx);
      if (item && item->isManaged) return;
    }
    hub.queueServoMove(board, idx, true, pct, hasMs, ms, millis());
  }

  void moveManualServo(uint16_t id, uint8_t pct, uint16_t durationMs) override {
    const servo_store::ManualServo *m = ctrl.servoStore().findManual(id);
    if (!m) return;
    uint16_t targetQ = servo_store::pctToMaestroTarget(m->closedUs, m->openUs, pct);
    uint16_t spd = servo_store::speedMsToMaestro(m->closedUs, m->openUs,
                                                 durationMs ? (uint16_t)durationMs : m->speedMs);
    if (m->kind == servo_store::ManualKind::kMaestro) {
      ctrl.moveMaestroServo(m->hasDevice, m->device, m->channelNum, targetQ, spd);
    } else if (m->kind == servo_store::ManualKind::kWcbMaestro) {
      ctrl.moveWcbMaestroServo(m->device, m->channelNum, targetQ, spd);
    }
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

  void log(const char *msg) override {
    ctrl.fConsole.println(msg);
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

bool AmidalaController::startSequence(const char *name) {
  const sequence_store::Sequence *seq = sequenceStore().findByName(name);
  if (!seq) return false;
  return startPreviewSequence(*seq);
}

bool AmidalaController::startPreviewSequence(const sequence_store::Sequence &seq) {
  ControllerSequenceExecutor exec(*this);
  bool ok = sequenceRunner().start(seq, millis(), exec);
  if (ok) {
    fSequences.start(seq.name, millis());
    noteCommandSent(seq.name);
  }
  return ok;
}

void AmidalaController::stopSequence(sequence_runner::StopReason reason) {
  if (fSeqRunner && fSeqRunner->running()) {
    fSeqRunner->stop(reason);
  }
}

void AmidalaController::tickSequences(uint32_t nowMs) {
  if (!fSeqRunner || !fSeqRunner->running()) return;
  ControllerSequenceExecutor exec(*this);
  fSeqRunner->tick(nowMs, exec);
}
