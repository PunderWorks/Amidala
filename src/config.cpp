#include "controller.h"
#include <esp_heap_caps.h>
#include <new>
#include "debug_file_logger.h"
#include "xbee_link_key.h"
#include "button_sound.h"
#include "button_capi.h"
#include "native_muse.h"

void AmidalaConfig::init(AmidalaController *controller) {
  fController = controller;
  fOutput = &controller->fConsole;
}

// ---------------------------------------------------------------------------
// Reassignable GPIO pin roles (issue #133) -- see include/pin_assignment.h
// ---------------------------------------------------------------------------

void AmidalaConfig::validatePinAssignments() {
  AmidalaParameters &params = fController->params;
  PinRoleType before[kAssignablePinCount];
  memcpy(before, params.pinRole, sizeof(before));

#if DOME_DRIVE == DOME_DRIVE_ROBOCLAW
  bool requireHall = true;
#else
  bool requireHall = false;
#endif
  sanitizePinRoles(params.pinRole, requireHall);

  if (fOutput) {
    for (uint8_t i = 0; i < kAssignablePinCount; i++) {
      if (before[i] == params.pinRole[i]) continue;
      fOutput->print(F("WARNING: pin config for GPIO"));
      fOutput->print(kAssignablePins[i]);
      fOutput->print(F(" was invalid or left the board without a required "
                       "role -- reset to "));
      fOutput->println(pinRoleToString(params.pinRole[i]));
    }
  }
}

// Parses "<match><type>" (e.g. "pin1role=analog"), validates the requested
// role (ADC1 narrowing; plus hardware ceilings against the current pinRole[]
// array for live edits -- see applyPinRoleChange() for why config.txt loading
// defers those to validatePinAssignments()), and only writes
// params.pinRole[pinIndexOf(pin)] on success. A live "hall" assignment moves
// the sensor off whichever pin held it.
static bool applyPinRoleParam(AmidalaParameters &params, const char *cmd,
                              const char *match, uint8_t pin, Print *out,
                              bool loadingConfigFile) {
  if (!startswith(cmd, match)) return false;
  PinRoleType newRole;
  if (!pinRoleFromString(cmd, &newRole)) {
    if (out) out->println(F("pin role rejected: unrecognized role"));
    return false;
  }
  uint8_t demotedPin = kNoPin;
  PinRoleValidationResult r =
      applyPinRoleChange(params.pinRole, pin, newRole, loadingConfigFile, &demotedPin);
  if (!r.ok) {
    if (out) {
      out->print(F("pin role rejected: "));
      out->println(r.reason);
    }
    return false;
  }
  if (out && demotedPin != kNoPin)
    out->println(F("hall sensor moved -- its previous pin is now a digital output"));
  return true;
}

// ---------------------------------------------------------------------------
// Reassignable dome/drive serial ports (issue #147) -- see
// include/serial_assignment.h
// ---------------------------------------------------------------------------

// Whether the compiled-in dome/drive subsystem consumes a serial port at
// all in this build. Shared by applySerialPortParam() and
// AmidalaConfig::validateSerialPortAssignments() below so the two "does this
// consumer even exist" checks can't drift apart.
static constexpr bool domeNeedsSerialPort() {
#if DOME_DRIVE == DOME_DRIVE_ROBOCLAW || DOME_DRIVE == DOME_DRIVE_SABER
  return true;
#else
  return false;
#endif
}

static constexpr bool driveNeedsSerialPort() {
#if DRIVE_SYSTEM == DRIVE_SYSTEM_SABER || \
    DRIVE_SYSTEM == DRIVE_SYSTEM_ROBOTEQ_SERIAL || \
    DRIVE_SYSTEM == DRIVE_SYSTEM_ROBOTEQ_PWM_SERIAL
  return true;
#else
  return false;
#endif
}

// Parses "<match><port>" (e.g. "domeserialport=serial2") and applies it via
// applySerialPortChange(): a live change to the port the OTHER active
// subsystem holds swaps the two, and config.txt loading assigns without any
// conflict check (file order isn't dependency order -- see that function),
// leaving conflicts to validateSerialPortAssignments() below.
// Parsed unconditionally regardless of whether THIS consumer is active in
// the compiled build -- same reasoning as the RoboClaw-specific params
// above: keeps config.txt portable across builds. Whether the stored value
// means anything is decided at the construction site in controller.cpp's
// setup() (only consumed if this build's DOME_DRIVE/DRIVE_SYSTEM actually
// needs a serial port) and in the web UI's visibility rules.
SerialPortHolders AmidalaConfig::serialPortHolders(const AmidalaParameters &params) {
  SerialPortHolders h = {domeNeedsSerialPort(), params.domeSerialPort,
                         driveNeedsSerialPort(), params.driveSerialPort, {}};
  for (uint8_t i = 0; i < kDpsSerialSlots; i++) h.dps[i] = params.dpsPort[i];
  h.maestro = params.maestroPort;
  h.hcrAudio = params.audiohw == AUDIO_HW_HCR;
  return h;
}

static bool applySerialPortParam(AmidalaParameters &params, const char *cmd,
                                  const char *match, SerialConsumer consumer,
                                  Print *out, bool loadingConfigFile) {
  if (!startswith(cmd, match)) return false;
  SerialPortId newPort;
  if (!serialPortFromString(cmd, &newPort)) {
    if (out) out->println(F("serial port rejected: unrecognized port"));
    return false;
  }
  // A power board's port isn't available to a motor link (and isn't
  // swapped: that would silently unplug the power board). While loading,
  // validateSerialPortAssignments() sorts it out instead.
  if (!loadingConfigFile) {
    SerialPortValidationResult r =
        validateMotorPortAgainstDps(AmidalaConfig::serialPortHolders(params), newPort);
    if (!r.ok) {
      if (out) { out->print(F("serial port rejected: ")); out->println(r.reason); }
      return false;
    }
  }
  bool swapped = applySerialPortChange(params.domeSerialPort, params.driveSerialPort,
                                       domeNeedsSerialPort(), driveNeedsSerialPort(),
                                       consumer, newPort, loadingConfigFile);
  if (out && swapped)
    out->println(F("serial ports swapped -- the other subsystem took this one's previous port"));
  return true;
}

void AmidalaConfig::validateSerialPortAssignments() {
  AmidalaParameters &params = fController->params;
  if (domeNeedsSerialPort() && driveNeedsSerialPort() &&
      params.domeSerialPort == params.driveSerialPort) {
    // Serial port lines assign unconditionally while config.txt loads (see
    // applySerialPortChange()), so a hand-edited file can leave both
    // subsystems on one port. Reset dome back to its default and keep
    // drive's value, same "reset the invalid one, log it" pattern as
    // sanitizePinRoles().
    SerialPortId defDome, defDrive;
    defaultSerialPorts(defDome, defDrive);
    if (fOutput)
      fOutput->println(F("WARNING: dome/drive serial port conflict -- dome reset to default"));
    params.domeSerialPort = defDome;
  }
  // Then power boards: any left on a motor link's port, or sharing one,
  // is turned off (the motor link always wins).
  SerialPortHolders h = serialPortHolders(params);
  uint8_t reset = sanitizeDpsPorts(h);
  for (uint8_t i = 0; i < kDpsSerialSlots; i++) {
    params.dpsPort[i] = h.dps[i];
    if ((reset & (1u << i)) && fOutput) {
      fOutput->print(F("WARNING: power board "));
      fOutput->print(i + 1);
      fOutput->println(F(" serial port conflicts with another link -- set to none"));
    }
  }
  // Then the Maestro, which gives way to both.
  if (sanitizeMaestroPort(h)) {
    params.maestroPort = h.maestro;
    if (fOutput) fOutput->println(F("WARNING: Maestro serial port conflicts with another link -- set to none"));
  }
}

void AmidalaConfig::applyDomePositionParams() {
  if (!applying()) return;
#ifdef DOME_DRIVE
  AmidalaParameters &params = fController->params;
#if DOME_DRIVE == DOME_DRIVE_ROBOCLAW
  // fDomeDrive isn't constructed yet when config.txt is parsed at boot
  // (AmidalaController::setup() loads config before constructing it) --
  // params is already updated by the intparam()/boolparam() match above, and
  // setup() re-applies it to the drive once constructed, so skipping the
  // live-apply here is safe. Only a live (post-boot) config change needs it.
  if (fController->fDomeDrive)
    fController->fDomeDrive->applyDomePositionParams(
        params.domeseekmin, params.domeseekmax,
        params.domeseekl,   params.domeseekr,
        params.domefudge,
        DEFAULT_DOME_SPEED_TARGET, params.domespeedmin,
        params.domedecelzone, params.domespeedseek);
#endif
#endif
}

void AmidalaConfig::showLoadEEPROM(bool load) {
  AmidalaParameters &params = fController->params;
  if (load) {
    fOutput->println(F("Loading config from EEPROM"));
    fController->params.init(true);
  } else {
    fOutput->println(F("EEPROM content"));
  }
  fOutput->print(F("J1="));
  fOutput->println(params.xbr, HEX);
  fOutput->print(F("J2="));
  fOutput->println(params.xbl, HEX);
  fOutput->print(F("J1VREF:"));
  fOutput->print(params.rvrmin);
  fOutput->print('-');
  fOutput->print(params.rvrmax);
  fOutput->print(F(" J2VREF:"));
  fOutput->print(params.rvlmin);
  fOutput->print('-');
  fOutput->println(params.rvlmax);
  for (unsigned i = 0; i < params.getServoCount(); i++) {
    fOutput->print('S');
    fOutput->print(i + 1);
    fOutput->print(F(": min="));
    fOutput->print(params.S[i].min);
    fOutput->print(F(", max="));
    fOutput->print(params.S[i].max);
    fOutput->print(F(", n="));
    fOutput->print(params.S[i].n);
    fOutput->print(F(", d="));
    fOutput->print(params.S[i].d);
    fOutput->print(F(", t="));
    fOutput->print(params.S[i].t);
    fOutput->print(F(", s="));
    fOutput->print(params.S[i].s);
    fOutput->print(F(", minpulse="));
    fOutput->print(params.S[i].minpulse);
    fOutput->print(F(", maxpulse="));
    fOutput->print(params.S[i].maxpulse);
    if (params.S[i].r)
      fOutput->print(F(" rev"));
    fOutput->println();
  }
  fOutput->print(F("Failsafe:"));
  fOutput->println(params.fst);
}

void AmidalaConfig::showCurrentConfiguration() {
  char gesture[MAX_GESTURE_LENGTH + 1];
  AmidalaParameters &params = fController->params;
  if (fController->fConsole.isMinimal())
    fOutput->println(F("Config (Minimal EEPROM Mode)"));
  else
    fOutput->println(F("Config"));
  fOutput->println();
  fOutput->print(F("J1:"));
  fOutput->print(params.xbr, HEX);
  fOutput->print(F(" J2:"));
  fOutput->println(params.xbl, HEX);
  fOutput->print(F("J1VREF:"));
  fOutput->print(params.rvrmin);
  fOutput->print('-');
  fOutput->print(params.rvrmax);
  fOutput->print(F(" J2VREF:"));
  fOutput->print(params.rvlmin);
  fOutput->print('-');
  fOutput->println(params.rvlmax);
  fOutput->print(F("J1 V/H Adjust:")); // NOT SUPPORTED
  fOutput->print(45);
  fOutput->print(',');
  fOutput->println(45);
  if (!fController->fConsole.isMinimal()) {
    AmidalaParameters::SoundBank *sb = &params.SB[0];

    fOutput->print(F("Vol: "));
    fOutput->println(params.volume);
    fOutput->print(F("Rnd Sound: "));
    fOutput->println(params.rndon ? F("On") : F("Off"));
    fOutput->print(F("Random Sound Delay: "));
    fOutput->print(params.mindelay);
    fOutput->print(F(" - "));
    fOutput->println(params.maxdelay);
    fOutput->print(F("Ack Sound: "));
    fOutput->println(params.ackon ? F("On") : F("Off"));
    fOutput->print(F("Ack Types: "));
    fOutput->println("AutoDome,Disable,Slow-Mode");
    fOutput->println();
    fOutput->print(F("Sound Banks: "));
    fOutput->print(params.sbcount);
    fOutput->print(F(" ("));
    fOutput->print(params.getSoundBankCount());
    fOutput->println(F(" Max)"));
    for (unsigned i = 0; i < params.sbcount; i++, sb++) {
      fOutput->print(i + 1);
      fOutput->print(F(": "));
      fOutput->print(sb->dir);
      fOutput->print(F(" ("));
      fOutput->print(sb->numfiles);
      fOutput->print(F(")"));
      if (sb->numfiles > 1 && sb->random)
        fOutput->print(F(" (rand)"));
      fOutput->println();
    }
    fOutput->println();
    fOutput->print(F("My i2c Address: "));
    fOutput->println(params.myi2c);
    fOutput->print(F("Configured i2c devices: "));
    fOutput->print(1);
    fOutput->println(F(" (99)"));
    fOutput->println();
    fOutput->println(F("Buttons:"));
    for (unsigned i = 0; i < params.getButtonCount() - 1; i++) {
      if (params.B[i].action != 0) {
        fOutput->print(i + 1);
        fOutput->print(F(": "));
        params.B[i].printDescription(fOutput);
      }
    }
    fOutput->println();
    fOutput->println(F("Long Buttons:"));
    for (unsigned i = 0; i < params.getButtonCount() - 1; i++) {
      if (params.LB[i].action != 0) {
        fOutput->print(i + 1);
        fOutput->print(F(": "));
        params.LB[i].printDescription(fOutput);
      }
    }
    fOutput->println();
    fOutput->print(F("altbtn: "));
    fOutput->println(params.altbtn);
    fOutput->print(F("altdomestick: "));
    fOutput->println(params.altdomestick);
    fOutput->print(F("flicktop: "));
    fOutput->println(params.flicktop);
    fOutput->print(F("flickfriction: "));
    fOutput->println(params.flickfriction);
    if (params.altbtn != 0) {
      fOutput->println(F("Alt Buttons:"));
      for (unsigned i = 0; i < params.getButtonCount() - 1; i++) {
        if (params.AB[i].action != 0) {
          fOutput->print(i + 1);
          fOutput->print(F(": "));
          params.AB[i].printDescription(fOutput);
        }
      }
    }
    switch (params.b9) {
    case 'y':
    case 'b':
      fOutput->print(9);
      fOutput->print(F(": "));
      params.B[8].printDescription(fOutput);
      break;
    case 'n':
    case 'k':
      fOutput->println(F("Enable/Disable Remotes"));
      break;
    case 's':
      fOutput->println(F("Slow/Fast Mode"));
      break;
    case 'd':
      fOutput->println(F("Enable/Disable Drives"));
      break;
    }
    fOutput->println();
    fOutput->println(F("Gestures:"));
    if (!params.slowgest.isEmpty()) {
      fOutput->print(params.slowgest.getGestureString(gesture));
      fOutput->println(F(" Go Slow On/Off"));
    }
    if (!params.ackgest.isEmpty()) {
      fOutput->print(params.ackgest.getGestureString(gesture));
      fOutput->println(F(" Ack On/Off"));
    }
    if (!params.rnd.isEmpty()) {
      fOutput->print(params.rnd.getGestureString(gesture));
      fOutput->println(F(" Rnd Sound On/Off"));
    }
    for (unsigned i = 0; i < params.getGestureCount(); i++) {
      params.G[i].printDescription(fOutput);
    }

    fOutput->println();
    if (params.autocorrect)
      fOutput->println(F("Auto Correct Gestures Enabled"));

    fOutput->print(F("Serial Baud: "));
    fOutput->println(params.serialbaud);
    fOutput->print(F("Serial Delimiter: "));
    fOutput->println((char)params.serialdelim);
    fOutput->print(F("Serial EOL: "));
    fOutput->println(params.serialeol);
    fOutput->print(F("Serial Init: "));
    fOutput->println();
    fOutput->println(F("Serial String Commands:"));
    fOutput->println();
    fOutput->print(F("Bluetooth Controller: "));
    fOutput->println(params.btcontrolleron ? F("On") : F("Off"));
    fOutput->print(F("WCB Client: "));
    fOutput->println(params.wcbenable ? F("On") : F("Off"));
    fOutput->print(F("WCB Outbound: "));
    fOutput->println(params.outboundserial == 1 ? F("WCB Mesh") : F("UART0"));
    fOutput->print(F("HCR Link: "));
    fOutput->println(params.hcrlink == 1 ? F("WCB Native") : F("Serial"));
    fOutput->print(F("Power circuit 1 powers: "));
    fOutput->println(params.dps1powers);
    fOutput->print(F("Power circuit 2 powers: "));
    fOutput->println(params.dps2powers);
    fOutput->print(F("Power log: "));
    if (params.powerlog) {
      fOutput->print(F("On, every "));
      fOutput->print(params.powerloginterval);
      fOutput->print(F(" s, up to "));
      fOutput->print(params.powerlogmaxkb);
      fOutput->println(F(" KB"));
    } else {
      fOutput->println(F("Off"));
    }
#if AMIDALA_HAS_CAN
    fOutput->print(F("CAN: "));
    if (params.can) {
      fOutput->print(F("On, node "));
      fOutput->println(params.cannode);
    } else {
      fOutput->println(F("Off"));
    }
    fOutput->print(F("Power boards on CAN: "));
    fOutput->println(params.dpscan ? F("On") : F("Off"));
    for (uint8_t i = 0; i < can_routes::kMaxRoutes; i++) {
      if (!params.canRoutes[i].node) continue;
      fOutput->print(F("CAN commands: node "));
      fOutput->print(params.canRoutes[i].node);
      fOutput->print(F(" gets "));
      fOutput->print(params.canRoutes[i].prefix);
      fOutput->println(F("..."));
    }
#endif
    for (uint8_t i = 0; i < kDpsSerialSlots; i++) {
      fOutput->print(F("Power board "));
      fOutput->print(i + 1);
      fOutput->print(F(" serial: "));
      fOutput->print(optionalSerialPortToString(params.dpsPort[i]));
      if (params.dpsPort[i] == OptionalSerialPort::kWcb) {
        fOutput->print(F(" "));
        fOutput->println(params.dpsWcb[i][0] ? params.dpsWcb[i] : "(no WCB port set)");
      } else {
        fOutput->print(F(" @ "));
        fOutput->println(params.dpsBaud[i]);
      }
    }
    fOutput->print(F("Maestro serial: "));
    fOutput->print(optionalSerialPortToString(params.maestroPort));
    fOutput->print(F(" @ "));
    fOutput->print(params.maestroBaud);
    fOutput->print(F(", device "));
    fOutput->println(params.maestroDev);
    fOutput->print(F("WiFi AP: "));
    fOutput->println(params.wifion ? F("On") : F("Off"));
    fOutput->print(F("WiFi SSID: "));
    fOutput->println(params.wifiSSID);
    fOutput->print(F("WiFi Password: "));
    fOutput->println(params.wifiPassword);
    for (unsigned i = 0; i < params.serialcount; i++) {
      fOutput->print(i + 1);
      fOutput->print(F(": "));
      fOutput->print(params.Str[i].name);
      fOutput->print(F(" | "));
      fOutput->println(params.Str[i].str);
    }
    fOutput->println();
    fOutput->print(F("domemode: "));
    fOutput->println(params.domemode);
    fOutput->print(F("domehome: "));
    fOutput->println(params.domehome);
    fOutput->print(F("domeflip: "));
    fOutput->println(params.domeflip ? F("true") : F("false"));
    fOutput->print(F("domegest: "));
    fOutput->println(params.domegest.getGestureString(gesture));
    fOutput->print(F("domeseekmin: "));
    fOutput->println(params.domeseekmin);
    fOutput->print(F("domeseekmax: "));
    fOutput->println(params.domeseekmax);
    fOutput->print(F("domefudge: "));
    fOutput->println(params.domefudge);
    fOutput->print(F("domeseekl: "));
    fOutput->println(params.domeseekl);
    fOutput->print(F("domeseekr: "));
    fOutput->println(params.domeseekr);
    fOutput->print(F("domespeed: "));
    fOutput->println(params.domespeed);
    fOutput->print(F("domespeedhome: "));
    fOutput->println(params.domespeedhome);
    fOutput->print(F("domespeedseek: "));
    fOutput->println(params.domespeedseek);
    fOutput->print(F("domespeedmin: "));
    fOutput->println(params.domespeedmin);
    fOutput->print(F("domedecelzone: "));
    fOutput->println(params.domedecelzone);
    fOutput->print(F("domech6: "));
    fOutput->println(params.domech6 ? F("true") : F("false"));
    fOutput->println();
  }
  fOutput->println();
  fOutput->println(F("Channel/Servos:"));
  for (unsigned i = 0; i < params.getServoCount(); i++) {
    fOutput->print('S');
    fOutput->print(i + 1);
    fOutput->print(F(": min="));
    fOutput->print(params.S[i].min);
    fOutput->print(F(", max="));
    fOutput->print(params.S[i].max);
    fOutput->print(F(", n="));
    fOutput->print(params.S[i].n);
    fOutput->print(F(", d="));
    fOutput->print(params.S[i].d);
    fOutput->print(F(", t="));
    fOutput->print(params.S[i].t);
    fOutput->print(F(", s="));
    fOutput->print(params.S[i].s);
    fOutput->print(F(", minpulse="));
    fOutput->print(params.S[i].minpulse);
    fOutput->print(F(", maxpulse="));
    fOutput->print(params.S[i].maxpulse);
    if (params.S[i].r)
      fOutput->print(F(" rev"));
    fOutput->println();
  }
  fOutput->print(F("Failsafe:"));
  fOutput->println(params.fst);
  // Not supported
  fOutput->println(F("Remote Console Cmd On"));
}

void AmidalaConfig::writeCurrentConfiguration() {
  AmidalaParameters &params = fController->params;
  size_t offs = 0xea;
  for (unsigned i = 0; i < sizeof(params.S) / sizeof(params.S[0]); i++) {
    /*EEPROM.put(offs, S[i].min);*/ offs += sizeof(params.S[i].min);
    /*EEPROM.put(offs, S[i].max);*/ offs += sizeof(params.S[i].max);
    /*EEPROM.put(offs, S[i].n);*/ offs += sizeof(params.S[i].n);
    /*EEPROM.put(offs, S[i].d);*/ offs += sizeof(params.S[i].d);
    /*EEPROM.put(offs, S[i].t);*/ offs += sizeof(params.S[i].t);
    /*EEPROM.put(offs, S[i].r);*/ offs += sizeof(params.S[i].r);
    // S[i].s = (uint8_t)ceil((float)EEPROM.read(offs++) / 255.0f * 10) * 10;
    offs += sizeof(params.S[i].s);
    EEPROM.put(offs, params.S[i].minpulse);
    offs += sizeof(params.S[i].minpulse);
    EEPROM.put(offs, params.S[i].maxpulse);
    offs += sizeof(params.S[i].maxpulse);
  }
  EEPROM.commit();  // required on ESP32 — flushes RAM buffer to NVS flash
  fOutput->println(F("Updated"));
}

// Parse one button action line (cmd already past the "b="/"lb="/"ab="/"db=" prefix).
// Format: ButtonNum,ActionType[,Arg1[,Arg2[,SerialID]]]
// SerialID is the stable numeric ID of a serial string.  For kSerialStr it is the
// primary reference (position 3); for kI2CStr it is position 4; for all other
// actions it is an optional side-effect appended as the last numeric field.
static bool parseButtonLine(const char *cmd, AmidalaParameters &params,
                            ButtonAction *arr) {
  uint16_t args[6] = {};
  uint8_t argcount = parseUintArgs(cmd, args, 6);
  if (argcount < 2 || args[0] < 1 || args[0] > params.getButtonCount())
    return false;
  ButtonAction *b = &arr[args[0] - 1];
  memset(b, '\0', sizeof(*b));
  if (args[1] == ButtonAction::kPlaySound) {
    // A sound's name may hold commas and isn't a number: its own parser,
    // on what follows "N,17,". Refused, the button is left with nothing.
    const char *rest = strchr(cmd, ',');
    rest = rest ? strchr(rest + 1, ',') : nullptr;
    button_sound::parse(params, *b, rest ? rest + 1 : "");
    return true;
  }
  if (args[1] == ButtonAction::kCapiCmd) {
    const char *rest = strchr(cmd, ',');
    rest = rest ? strchr(rest + 1, ',') : nullptr;
    button_capi::parse(params, *b, rest ? rest + 1 : "");
    return true;
  }
  b->action = (uint8_t)args[1];
  switch (args[1]) {
  case ButtonAction::kSound:
    b->sound.soundbank = (uint8_t)max(1, (int)min((int)args[2], (int)params.sbcount));
    b->sound.sound = (argcount >= 4) ? (uint8_t)args[3] : 0;
    if (b->sound.soundbank > 0)
      b->sound.sound = (uint8_t)min((int)b->sound.sound, (int)params.SB[b->sound.soundbank - 1].numfiles);
    b->serialid = (argcount >= 5) ? args[4] : 0;
    break;
  case ButtonAction::kServo:
    b->servo.num = (uint8_t)max(1, min((int)args[2], 8));
    b->servo.pos = (argcount >= 4) ? (uint8_t)min(max((int)args[3], 0), 180) : 0;
    b->serialid = (argcount >= 5) ? args[4] : 0;
    break;
  case ButtonAction::kDigitalOut:
    b->dout.num   = (uint8_t)max(1, min((int)args[2], 8));
    b->dout.state = (argcount >= 4) ? (uint8_t)min(2, (int)args[3]) : 0;
    b->serialid = (argcount >= 5) ? args[4] : 0;
    break;
  case ButtonAction::kI2CCmd:
    b->i2ccmd.target = (uint8_t)min((int)args[2], 100);
    b->i2ccmd.cmd    = (argcount >= 4) ? (uint8_t)args[3] : 0;
    b->serialid = (argcount >= 5) ? args[4] : 0;
    break;
  case ButtonAction::kSerialStr:
    b->serialid = args[2];
    DEBUG_PRINT("BUTTON SERIAL ID: ");
    DEBUG_PRINTLN(b->serialid);
    break;
  case ButtonAction::kI2CStr:
    b->i2cstr.target = (uint8_t)min((int)args[2], 100);
    b->serialid = args[3];
    break;
  case ButtonAction::kHCREmote:
    b->emote.emotion = (uint8_t)min((int)args[2], 4);
    b->emote.level   = (argcount >= 4) ? (uint8_t)min((int)args[3], 1) : 0;
    b->serialid = (argcount >= 5) ? args[4] : 0;
    break;
  case ButtonAction::kHCRMuse:
  case ButtonAction::kEstop:
  case ButtonAction::kMotorsToggle:
  case ButtonAction::kDriveMotorsToggle:
  case ButtonAction::kDomeMotorToggle:
    b->serialid = (argcount >= 3) ? args[2] : 0;
    break;
  case ButtonAction::kDomeCmd:
    b->dome.subcmd = (uint8_t)args[2];
    b->dome.arg    = (argcount >= 4) ? (uint8_t)args[3] : 0;
    b->serialid = (argcount >= 5) ? args[4] : 0;
    break;
  case ButtonAction::kVolumeStep:
    b->volstep.dir    = (uint8_t)args[2];
    b->volstep.target = (argcount >= 4) ? (uint8_t)args[3] : 0;
    b->serialid = (argcount >= 5) ? args[4] : 0;
    break;
  case ButtonAction::kThrottleStep:
    b->throttlestep.dir = (uint8_t)args[2];
    b->serialid = (argcount >= 4) ? args[3] : 0;
    break;
  case ButtonAction::kDriveMode:
    b->drivemode.choice = (argcount >= 3) ? (uint8_t)args[2] : 0;
    b->serialid = (argcount >= 4) ? args[3] : 0;
    break;
  default:
    b->action = 0;
    break;
  }
  return true;
}

// ---------------------------------------------------------------------------
// config.txt key dispatch (issue #171)
//
// processConfig() used to be one large if/else-if chain matching every key,
// which grew large enough on the ESP32-S3/Xtensa toolchain to trip a
// link-time "dangerous relocation: windowed longcall crosses 1GB boundary"
// error -- a hard limit on a single function's compiled body size, not a
// logic bug (compiler-flag workarounds were tried and ruled out; only the
// function's own size matters). #170 bought headroom by splitting
// dome/RoboClaw keys into a separate processDomeConfig() sub-dispatch, but
// that was always a stopgap -- nothing stopped the same error from
// resurfacing once either function grew again.
//
// The real fix: one handler function per key (or per key-variant, e.g.
// domepos='s two comma-count overloads), referenced from kConfigHandlers
// below. processConfig() itself is now a fixed-size loop over that table --
// its compiled size no longer grows with the number of config keys, so this
// class of link error can't recur no matter how many settings get added
// later. processDomeConfig() as a separate concept is retired: its keys are
// just more entries in the same table now.
//
// Each handler is a mechanical extraction of what used to be one branch (or
// one `||`-chained arm) of the old chain -- same key string, same helper
// call, same bounds, same side effects. Every handler returns true for a
// line it accepted and false for one it doesn't own or rejects, so a whole
// file can be checked line by line (checkConfigText()).
//
// Handlers write through P() and gate every side effect on applying():
// normally P() is the live params and applying() is true; while
// checkConfigText() runs, P() is a scratch copy and nothing else is
// touched (config_restore.h).
// ---------------------------------------------------------------------------

// ---- Sound banks / servos / buttons ----------------------------------------

bool AmidalaConfig::cfg_sb(const char *cmd) {
  if (!startswith(cmd, "sb="))
    return false;
  AmidalaParameters &params = P();
  if (params.sbcount < params.getSoundBankCount()) {
    AmidalaParameters::SoundBank *sb = &params.SB[params.sbcount];
    char *dirname = sb->dir;
    memset(sb, '\0', sizeof(*sb));
    for (unsigned i = 0;
         *cmd != '\0' && *cmd != ',' && i < sizeof(sb->dir) - 1; i++) {
      dirname[i] = *cmd++;
      dirname[i + 1] = '\0';
    }
    if (*cmd == ',') {
      sb->numfiles = strtolu(++cmd, &cmd);
      if (*cmd == ',') {
        if (cmd[1] == 's')
          sb->random = false;
        else if (cmd[1] == 'r')
          sb->random = true;
        else
          return false;
      } else {
        sb->random = true;
      }
      if (*cmd == '\0') {
        params.sbcount++;
        return true;
      }
    }
  }
  // Falls through to false on a full table or malformed input -- matches
  // the original chain's shared trailing `return false;`.
  return false;
}

bool AmidalaConfig::cfg_s(const char *cmd) {
  if (!startswith(cmd, "s="))
    return false;
  AmidalaParameters &params = P();
  uint8_t argcount;
  int args[10];
  memset(args, '\0', sizeof(args));
  AmidalaParameters::Channel *s = params.S;
  if (numberparams(cmd, argcount, args, sizeof(args)) && argcount >= 3 &&
      args[0] >= 1 && args[0] <= int(params.getServoCount())) {
    unsigned num = args[0] - 1;
    s += num;
    s->min = min(max(args[1], 0), 180);
    s->max = max(min(args[2], 180), 0);
    s->n = (argcount >= 4) ? max(min(args[3], 180), 0)
                           : (s->min + (s->max - s->min) / 2);
    s->d = (argcount >= 5) ? max(min(args[4], 180), 0) : 0;
    s->t = (argcount >= 6) ? args[5] : 0;
    s->s = (argcount >= 7) ? max(min(args[6], 100), 0) : 100;
    s->r = (argcount >= 8) ? max(min(args[7], 1), 0) : 0;
    s->minpulse =
        (argcount >= 9) ? min(max(args[8], 800), 2400) : params.minpulse;
    s->maxpulse =
        (argcount >= 10) ? min(max(args[9], 800), 2400) : params.maxpulse;

    float neutral = float(s->n) / float(s->max);
    uint16_t minpulse = s->minpulse;
    uint16_t maxpulse = s->maxpulse;
    if (s->r) {
      maxpulse = s->minpulse;
      minpulse = s->maxpulse;
    }
    if (applying()) applyServoConfig(num, minpulse, maxpulse, neutral);
    return true;
  }
  // Falls through to false on malformed input -- matches the original
  // chain's shared trailing `return false;`.
  return false;
}

bool AmidalaConfig::cfg_b(const char *cmd) {
  if (!startswith(cmd, "b="))
    return false;
  return parseButtonLine(cmd, P(), P().B);
}

bool AmidalaConfig::cfg_lb(const char *cmd) {
  if (!startswith(cmd, "lb="))
    return false;
  return parseButtonLine(cmd, P(), P().LB);
}

bool AmidalaConfig::cfg_ab(const char *cmd) {
  if (!startswith(cmd, "ab="))
    return false;
  return parseButtonLine(cmd, P(), P().AB);
}

bool AmidalaConfig::cfg_db(const char *cmd) {
  if (!startswith(cmd, "db="))
    return false;
  return parseButtonLine(cmd, P(), P().DB);
}

// ---- Serial strings / favorites / categories / safety commands ------------

bool AmidalaConfig::cfg_sstr(const char *cmd) {
  if (!startswith(cmd, "sstr="))
    return false;
  AmidalaParameters &params = P();
  if (params.serialcount >= params.getSerialStringCount())
    return true; // silently ignore when full
  SerialString *a = &params.Str[params.serialcount];
  const char* val = cmd; // startswith already advanced past "sstr="
  // Format: ID|Name|command
  // Parse the leading numeric ID
  const char *end;
  uint16_t id = (uint16_t)strtolu(val, &end);
  if (end > val && *end == '|') {
    // New format: ID|Name|command
    a->id = id;
    val = end + 1; // skip past first '|'
  } else {
    a->id = 0; // will be assigned below after all strings are loaded
  }
  const char* pipe = strchr(val, '|');
  if (pipe) {
    size_t nlen = (size_t)(pipe - val);
    if (nlen >= sizeof(a->name)) nlen = sizeof(a->name) - 1;
    memcpy(a->name, val, nlen);
    a->name[nlen] = '\0';
    strncpy(a->str, pipe + 1, sizeof(a->str) - 1);
    a->str[sizeof(a->str) - 1] = '\0';
  } else {
    a->name[0] = '\0';
    strncpy(a->str, val, sizeof(a->str) - 1);
    a->str[sizeof(a->str) - 1] = '\0';
  }
  params.serialcount++;
  // Track the highest ID seen so nextSstrId stays above it
  if (a->id >= params.nextSstrId)
    params.nextSstrId = a->id + 1;
  return true;
}

bool AmidalaConfig::cfg_fav(const char *cmd) {
  if (!startswith(cmd, "f="))
    return false;
  AmidalaParameters &params = P();
  // Favorites: f=1,3,5 (comma-separated 1-based sstr indices)
  params.sstr_fav_cnt = parseSstrIndexList(cmd, params.sstr_favs, MAX_SSTR_FAVS);
  return true;
}

bool AmidalaConfig::cfg_hidden(const char *cmd) {
  if (!startswith(cmd, "hidden="))
    return false;
  AmidalaParameters &params = P();
  // Hidden: hidden=2,4 (comma-separated 1-based sstr indices hidden from Droid Control)
  params.sstr_hidden_cnt = parseSstrIndexList(cmd, params.sstr_hidden, MAX_SSTR_HIDDEN);
  return true;
}

bool AmidalaConfig::cfg_sbind(const char *cmd) {
  if (!startswith(cmd, "sbind="))
    return false;
  // Snips analog binding: sbind=N,side,source,target,arg,inMin,inMax,invert
  // (N 1-based, see snips_bindings.h).
  char *end = nullptr;
  long n = strtol(cmd, &end, 10);
  if (end == cmd || *end != ',' || n < 1 || n > SnipsBindings::kMaxBindings)
    return true;
  SnipsBindings::Binding b;
  if (SnipsBindings::parseBinding(end + 1, &b))
    P().sbind[n - 1] = b;
  return true;
}

bool AmidalaConfig::cfg_utility(const char *cmd) {
  if (!startswith(cmd, "utility="))
    return false;
  // Utility: utility=1,4 (comma-separated 1-based sstr indices never shown on
  // Snips controllers as the running sequence)
  AmidalaParameters &params = P();
  params.sstr_util_cnt = parseSstrIndexList(cmd, params.sstr_util, MAX_SSTR_UTIL);
  return true;
}

bool AmidalaConfig::cfg_cat(const char *cmd) {
  if (!startswith(cmd, "cat="))
    return false;
  AmidalaParameters &params = P();
  // Category: cat=Name|1,3,5
  if (params.sstr_cat_count >= MAX_SSTR_CATS) return true;
  const char* val = cmd; // past "cat="
  const char* pipe = strchr(val, '|');
  if (!pipe) return true;
  AmidalaParameters::SstrCat* cat = &params.sstr_cats[params.sstr_cat_count];
  size_t nlen = (size_t)(pipe - val);
  if (nlen >= sizeof(cat->name)) nlen = sizeof(cat->name) - 1;
  memcpy(cat->name, val, nlen);
  cat->name[nlen] = '\0';
  cat->cnt = parseSstrIndexList(pipe + 1, cat->idx, MAX_SSTR_CAT_ENTRIES);
  params.sstr_cat_count++;
  return true;
}

bool AmidalaConfig::cfg_estopstr(const char *cmd) {
  if (!startswith(cmd, "estopstr="))
    return false;
  AmidalaParameters &params = P();
  if (params.estopCmdCount < MAX_SAFETY_CMDS && *cmd) {
    strncpy(params.EstopCmds[params.estopCmdCount].str, cmd, sizeof(AmidalaParameters::SafetyCmd::str) - 1);
    params.EstopCmds[params.estopCmdCount].str[sizeof(AmidalaParameters::SafetyCmd::str) - 1] = '\0';
    params.estopCmdCount++;
  }
  return true;
}

bool AmidalaConfig::cfg_resumestr(const char *cmd) {
  if (!startswith(cmd, "resumestr="))
    return false;
  AmidalaParameters &params = P();
  if (params.resumeCmdCount < MAX_SAFETY_CMDS && *cmd) {
    strncpy(params.ResumeCmds[params.resumeCmdCount].str, cmd, sizeof(AmidalaParameters::SafetyCmd::str) - 1);
    params.ResumeCmds[params.resumeCmdCount].str[sizeof(AmidalaParameters::SafetyCmd::str) - 1] = '\0';
    params.resumeCmdCount++;
  }
  return true;
}

// ---- Gestures ---------------------------------------------------------------

bool AmidalaConfig::cfg_gesture(const char *cmd) {
  if (!startswith(cmd, "g="))
    return false;
  AmidalaParameters &params = P();
  char gesture[MAX_GESTURE_LENGTH + 1];
  char *gesture_end = &gesture[sizeof(gesture) - 1];
  char *gest = gesture;
  while (*cmd != ',' && *cmd != '\0') {
    if (gest <= gesture_end) {
      *gest++ = *cmd;
      *gest = '\0';
    }
    cmd++;
  }
  if (*cmd == ',')
    cmd++;
  GestureAction *g =
      &params.G[min((unsigned)params.gcount, params.getGestureCount() - 1)];
  ButtonAction *b = &g->action;
  g->gesture.setGesture(gesture);
  if (!g->gesture.isEmpty()) {
    uint16_t args[5] = {};
    uint8_t argcount = parseUintArgs(cmd, args, 5);
    if (argcount >= 1 && args[0] == ButtonAction::kPlaySound) {
      // What follows "SEQ,17," (see parseButtonLine()).
      const char *rest = strchr(cmd, ',');
      button_sound::parse(params, *b, rest ? rest + 1 : "");
      if (params.gcount < params.getGestureCount())
        params.gcount++;
      return true;
    }
    if (argcount >= 1 && args[0] == ButtonAction::kCapiCmd) {
      const char *rest = strchr(cmd, ',');
      button_capi::parse(params, *b, rest ? rest + 1 : "");
      if (params.gcount < params.getGestureCount())
        params.gcount++;
      return true;
    }
    if (argcount >= 1) {
      memset(b, '\0', sizeof(*b));
      b->action = (uint8_t)args[0];
      switch (args[0]) {
      case ButtonAction::kSound:
        b->sound.soundbank = (uint8_t)max(1, (int)min((int)args[1], (int)params.sbcount));
        b->sound.sound = (argcount >= 3) ? (uint8_t)args[2] : 0;
        b->serialid = (argcount >= 4) ? args[3] : 0;
        break;
      case ButtonAction::kServo:
        b->servo.num = (uint8_t)max(1, min((int)args[1], 8));
        b->servo.pos = (argcount >= 3) ? (uint8_t)min(max((int)args[2], 0), 180) : 0;
        b->serialid = (argcount >= 4) ? args[3] : 0;
        break;
      case ButtonAction::kDigitalOut:
        b->dout.num   = (uint8_t)max(1, min((int)args[1], 8));
        b->dout.state = (argcount >= 3) ? (uint8_t)min(2, (int)args[2]) : 0;
        b->serialid = (argcount >= 4) ? args[3] : 0;
        break;
      case ButtonAction::kI2CCmd:
        b->i2ccmd.target = (uint8_t)min((int)args[1], 100);
        b->i2ccmd.cmd    = (argcount >= 3) ? (uint8_t)args[2] : 0;
        b->serialid = (argcount >= 4) ? args[3] : 0;
        break;
      case ButtonAction::kSerialStr:
        b->serialid = args[1];
        DEBUG_PRINT("GESTURE SERIAL ID: ");
        DEBUG_PRINTLN(b->serialid);
        break;
      case ButtonAction::kI2CStr:
        b->i2cstr.target = (uint8_t)min((int)args[1], 100);
        b->serialid = args[2];
        break;
      case ButtonAction::kHCREmote:
        b->emote.emotion = (uint8_t)min((int)args[1], 4);
        b->emote.level   = (argcount >= 3) ? (uint8_t)min((int)args[2], 1) : 0;
        b->serialid = (argcount >= 4) ? args[3] : 0;
        break;
      case ButtonAction::kHCRMuse:
      case ButtonAction::kEstop:
      case ButtonAction::kMotorsToggle:
      case ButtonAction::kDriveMotorsToggle:
      case ButtonAction::kDomeMotorToggle:
        b->serialid = (argcount >= 2) ? args[1] : 0;
        break;
      case ButtonAction::kDomeCmd:
        b->dome.subcmd = (uint8_t)args[1];
        b->dome.arg    = (argcount >= 3) ? (uint8_t)args[2] : 0;
        b->serialid = (argcount >= 4) ? args[3] : 0;
        break;
      case ButtonAction::kVolumeStep:
        b->volstep.dir    = (uint8_t)args[1];
        b->volstep.target = (argcount >= 3) ? (uint8_t)args[2] : 0;
        b->serialid = (argcount >= 4) ? args[3] : 0;
        break;
      case ButtonAction::kThrottleStep:
        b->throttlestep.dir = (uint8_t)args[1];
        b->serialid = (argcount >= 3) ? args[2] : 0;
        break;
      case ButtonAction::kDriveMode:
        b->drivemode.choice = (argcount >= 2) ? (uint8_t)args[1] : 0;
        b->serialid = (argcount >= 3) ? args[2] : 0;
        break;
      default:
        b->action = 0;
        break;
      }
      if (params.gcount < params.getGestureCount())
        params.gcount++;
      return true;
    }
  }
  return false;
}

// ---- Audio hardware selection ------------------------------------------------

bool AmidalaConfig::cfg_audiohw(const char *cmd) {
  if (!startswith(cmd, "audiohw="))
    return false;
  uint8_t hw;
  if (!parseAudioHw(cmd, hw, AMIDALA_HAS_NATIVE_AUDIO)) return false;
  // An HCR board needs the main serial port, so not while a Maestro has it.
  // While loading, validateSerialPortAssignments() turns the Maestro off
  // instead.
  if (hw == AUDIO_HW_HCR && !fLoadingConfigFile) {
    SerialPortValidationResult r = validateHcrAudio(serialPortHolders(P()));
    if (!r.ok) {
      if (fOutput) { fOutput->print(F("audiohw rejected: ")); fOutput->println(r.reason); }
      return false;
    }
  }
  P().audiohw = hw;
  return true;
}

// ---- Simple scalar settings (single key -> single params field) ------------

bool AmidalaConfig::cfg_acktype(const char *cmd) {
  return charparam(cmd, "acktype=", "gadsr", P().acktype);
}
bool AmidalaConfig::cfg_b9(const char *cmd) {
  return charparam(cmd, "b9=", "ynksdb", P().b9);
}
bool AmidalaConfig::cfg_volume(const char *cmd) {
  return intparam(cmd, "volume=", P().volume, 0, 100);
}
bool AmidalaConfig::cfg_volumeChA(const char *cmd) {
  return intparam(cmd, "volumeChA=", P().volumeChA, 0, 100);
}
bool AmidalaConfig::cfg_volumeChB(const char *cmd) {
  return intparam(cmd, "volumeChB=", P().volumeChB, 0, 100);
}
bool AmidalaConfig::cfg_volumewheel(const char *cmd) {
  return intparam(cmd, "volumewheel=", P().volumewheel, 0, 4);
}
bool AmidalaConfig::cfg_altvolumewheel(const char *cmd) {
  return intparam(cmd, "altvolumewheel=", P().altvolumewheel, 0, 4);
}
bool AmidalaConfig::cfg_snipsvolumestep(const char *cmd) {
  return intparam(cmd, "snipsvolumestep=", P().snipsVolumeStep, 1, 100);
}
bool AmidalaConfig::cfg_snipsthrottlestep(const char *cmd) {
  return intparam(cmd, "snipsthrottlestep=", P().snipsThrottleStep, 1, 100);
}
bool AmidalaConfig::cfg_drivespeedpct(const char *cmd) {
  // The boot value only: setup() starts the current cap from it. Changing it
  // doesn't move the speed the droid is running at now -- the speed buttons
  // do that (AmidalaController::stepDriveSpeed()).
  return intparam(cmd, "drivespeedpct=", P().driveSpeedPct, 0, 100);
}
// drivemode1-drivemode3=name,max%,speedup,slowdown (drive_modes.h). Applies
// live when it's the mode the droid is in.
bool AmidalaConfig::cfg_drivemode(const char *cmd) {
  // startswith() moves cmd past "drivemode".
  if (!startswith(cmd, "drivemode") || cmd[0] < '1' || cmd[0] > '0' + drive_modes::kCount || cmd[1] != '=')
    return false;
  uint8_t index = (uint8_t)(cmd[0] - '1');
  if (!drive_modes::parse(cmd + 2, P().driveModes[index])) {
    if (fOutput)
      fOutput->println(F("Drive mode rejected: use drivemode1-drivemode3=name,max%,speedup,slowdown, e.g. drivemode1=Crowd,35,60,30"));
    return false;
  }
  if (applying() && index == fController->currentDriveMode()) fController->applyDriveMode();
  return true;
}
bool AmidalaConfig::cfg_drivemodeboot(const char *cmd) {
  // The boot mode only, like drivespeedpct: the mode buttons move the
  // current one.
  return intparam(cmd, "drivemodeboot=", P().driveModeBoot, 1, drive_modes::kCount);
}
bool AmidalaConfig::cfg_startupem(const char *cmd) {
  return intparam(cmd, "startupem=", P().startupem, 0, 4);
}
bool AmidalaConfig::cfg_startuplvl(const char *cmd) {
  return intparam(cmd, "startuplvl=", P().startuplvl, 0, 1);
}
bool AmidalaConfig::cfg_ackem(const char *cmd) {
  return intparam(cmd, "ackem=", P().ackem, 0, 4);
}
bool AmidalaConfig::cfg_acklvl(const char *cmd) {
  return intparam(cmd, "acklvl=", P().acklvl, 0, 1);
}
bool AmidalaConfig::cfg_mindelay(const char *cmd) {
  return intparam(cmd, "mindelay=", P().mindelay, 0, 1000);
}
bool AmidalaConfig::cfg_maxdelay(const char *cmd) {
  return intparam(cmd, "maxdelay=", P().maxdelay, 0, 1000);
}
bool AmidalaConfig::cfg_rvrmin(const char *cmd) {
  return intparam(cmd, "rvrmin=", P().rvrmin, 0, 100);
}
bool AmidalaConfig::cfg_rvrmax(const char *cmd) {
  return intparam(cmd, "rvrmax=", P().rvrmax, 900, 1023);
}
bool AmidalaConfig::cfg_rvlmin(const char *cmd) {
  return intparam(cmd, "rvlmin=", P().rvlmin, 0, 100);
}
bool AmidalaConfig::cfg_rvlmax(const char *cmd) {
  return intparam(cmd, "rvlmax=", P().rvlmax, 900, 1023);
}
bool AmidalaConfig::cfg_minpulse(const char *cmd) {
  return intparam(cmd, "minpulse=", P().minpulse, 0, 2500);
}
bool AmidalaConfig::cfg_maxpulse(const char *cmd) {
  return intparam(cmd, "maxpulse=", P().maxpulse, 0, 2500);
}
bool AmidalaConfig::cfg_rcchn(const char *cmd) {
  return intparam(cmd, "rcchn=", P().rcchn, 6, 8);
}
bool AmidalaConfig::cfg_rcd(const char *cmd) {
  return intparam(cmd, "rcd=", P().rcd, 1, 50);
}
bool AmidalaConfig::cfg_rcj(const char *cmd) {
  return intparam(cmd, "rcj=", P().rcj, 1, 40);
}
bool AmidalaConfig::cfg_myi2c(const char *cmd) {
  return intparam(cmd, "myi2c=", P().myi2c, 0, 100);
}
bool AmidalaConfig::cfg_serialbaud(const char *cmd) {
  return intparam(cmd, "serialbaud=", P().serialbaud, 300, 115200);
}
bool AmidalaConfig::cfg_serialdelim(const char *cmd) {
  return intparam(cmd, "serialdelim=", P().serialdelim, 0, 255);
}
bool AmidalaConfig::cfg_serialeol(const char *cmd) {
  return intparam(cmd, "serialeol=", P().serialeol, 0, 255);
}
bool AmidalaConfig::cfg_fst(const char *cmd) {
  return intparam(cmd, "fst=", P().fst, 1000, 3000);
}
bool AmidalaConfig::cfg_j1adjv(const char *cmd) {
  return intparam(cmd, "j1adjv=", P().j1adjv, 0, 80);
}
bool AmidalaConfig::cfg_j1adjh(const char *cmd) {
  return intparam(cmd, "j1adjh=", P().j1adjh, 0, 80);
}
bool AmidalaConfig::cfg_rnd(const char *cmd) {
  return gestureparam(cmd, "rnd=", P().rnd);
}
bool AmidalaConfig::cfg_ackgest(const char *cmd) {
  return gestureparam(cmd, "ackgest=", P().ackgest);
}
bool AmidalaConfig::cfg_slowgest(const char *cmd) {
  return gestureparam(cmd, "slowgest=", P().slowgest);
}
bool AmidalaConfig::cfg_domegest(const char *cmd) {
  return gestureparam(cmd, "domegest=", P().domegest);
}
bool AmidalaConfig::cfg_startup(const char *cmd) {
  return boolparam(cmd, "startup=", P().startup);
}
// The sound library folder native muse plays from ("" = all of it).
bool AmidalaConfig::cfg_musefolder(const char *cmd) {
  if (!startswith(cmd, "musefolder="))
    return false;
  if (!validMuseFolder(cmd)) return false;
  strcpy(P().musefolder, cmd);
  return true;
}
static_assert(sizeof(AmidalaParameters::musefolder) == NativeMuse::kFolderLen, "musefolder holds a folder name");

bool AmidalaConfig::cfg_rndon(const char *cmd) {
  return boolparam(cmd, "rndon=", P().rndon);
}
bool AmidalaConfig::cfg_ackon(const char *cmd) {
  return boolparam(cmd, "ackon=", P().ackon);
}
bool AmidalaConfig::cfg_mix12(const char *cmd) {
  return boolparam(cmd, "mix12=", P().mix12);
}
bool AmidalaConfig::cfg_autocorrect(const char *cmd) {
  return boolparam(cmd, "auto=", P().autocorrect);
}
bool AmidalaConfig::cfg_goslow(const char *cmd) {
  return boolparam(cmd, "goslow=", P().goslow);
}
bool AmidalaConfig::cfg_domech6(const char *cmd) {
  return boolparam(cmd, "domech6=", P().domech6);
}

// ---- XBee addresses -----------------------------------------------------

bool AmidalaConfig::cfg_xbr(const char *cmd) {
  if (!startswith(cmd, "xbr="))
    return false;
  P().xbr = strtoul(cmd, NULL, 16);
  return true;
}

bool AmidalaConfig::cfg_xbl(const char *cmd) {
  if (!startswith(cmd, "xbl="))
    return false;
  P().xbl = strtoul(cmd, NULL, 16);
  return true;
}

// xbeekey: the droid's copy of the XBee link key (hex), recorded by the web
// UI when it sets KY. Only used for display -- the radio keeps the real key.
// A value that isn't a valid key (non-hex, too long, all zero) is ignored
// rather than shown as if the radio held it.
bool AmidalaConfig::cfg_xbeekey(const char *cmd) {
  if (!startswith(cmd, "xbeekey="))
    return false;
  char hex[XBeeLinkKey::kHexLength + 1];
  if (XBeeLinkKey::storedHex(cmd, hex)) {
    strncpy(P().xbeekey, hex, sizeof(P().xbeekey) - 1);
    P().xbeekey[sizeof(P().xbeekey) - 1] = '\0';
  } else {
    P().xbeekey[0] = '\0';
  }
  return true;
}

// controllertype: CONTROLLER_TYPE_XBEE (default), _SNIPS, _BLUETOOTH, or _RC.
// A UI-facing declaration of what hardware is in use -- does not gate
// dispatch, which stays capability-driven (see params.h).
bool AmidalaConfig::cfg_controllertype(const char *cmd) {
  if (!intparam(cmd, "controllertype=", P().controllertype,
                CONTROLLER_TYPE_XBEE, CONTROLLER_TYPE_RC))
    return false;
  // Picks what the Roboteq throttle pin carries (see applyDriveSpeedPct());
  // a no-op before setup() constructs fTankDrive.
  if (applying()) fController->applyDriveSpeedPct();
  return true;
}

// ---- Alt/mute buttons, double-press, BT, WCB, WiFi --------------------------

bool AmidalaConfig::cfg_altbtn(const char *cmd) {
  return intparam(cmd, "altbtn=", P().altbtn, 0, MAX_BUTTONS);
}
bool AmidalaConfig::cfg_altdomestick(const char *cmd) {
  return intparam(cmd, "altdomestick=", P().altdomestick, 0, 1);
}
bool AmidalaConfig::cfg_mutebutton(const char *cmd) {
  return intparam(cmd, "mutebutton=", P().mutebutton, 0, MAX_BUTTONS);
}
bool AmidalaConfig::cfg_flicktop(const char *cmd) {
  return intparam(cmd, "flicktop=", P().flicktop, DomeFlick::kMinTopPct, 100);
}
bool AmidalaConfig::cfg_flickfriction(const char *cmd) {
  return intparam(cmd, "flickfriction=", P().flickfriction,
                  DomeFlick::kMinFrictionPct, 100);
}
bool AmidalaConfig::cfg_dbtimeout(const char *cmd) {
  return intparam(cmd, "dbtimeout=", P().dbtimeout, 0, 5000);
}
bool AmidalaConfig::cfg_gesturetimeout(const char *cmd) {
  return intparam(cmd, "gesturetimeout=", P().gesturetimeout, 200, 5000);
}
bool AmidalaConfig::cfg_auxserial3(const char *cmd) {
  return boolparam(cmd, "auxserial3=", P().auxserial3);
}
bool AmidalaConfig::cfg_btcontrolleron(const char *cmd) {
  return boolparam(cmd, "btcontrolleron=", P().btcontrolleron);
}
bool AmidalaConfig::cfg_btpct(const char *cmd) {
  // btl2pct= / btr2pct=: a trigger's percent-command prefix, empty for a
  // button; btl2altpct= / btr2altpct=: the one with Alt held, empty for the
  // same. An invalid prefix is ignored (the web API refuses it first).
  AmidalaParameters &params = P();
  char *dest;
  if (startswith(cmd, "btl2pct=")) dest = params.btpct[0];
  else if (startswith(cmd, "btr2pct=")) dest = params.btpct[1];
  else if (startswith(cmd, "btl2altpct=")) dest = params.btaltpct[0];
  else if (startswith(cmd, "btr2altpct=")) dest = params.btaltpct[1];
  else return false;
  AnalogPercent::setPrefix(dest, cmd);
  return true;
}
bool AmidalaConfig::cfg_btaddr(const char *cmd) {
  if (!startswith(cmd, "btaddr="))
    return false;
  AmidalaParameters &params = P();
  strncpy(params.btaddr, cmd, sizeof(params.btaddr) - 1);
  params.btaddr[sizeof(params.btaddr) - 1] = '\0';
  return true;
}
bool AmidalaConfig::cfg_wcbenable(const char *cmd) {
  return boolparam(cmd, "wcbenable=", P().wcbenable);
}
bool AmidalaConfig::cfg_wcboct2(const char *cmd) {
  if (!startswith(cmd, "wcboct2="))
    return false;
  P().wcboct2 = (uint8_t)strtoul(cmd, NULL, 16);
  return true;
}
bool AmidalaConfig::cfg_wcboct3(const char *cmd) {
  if (!startswith(cmd, "wcboct3="))
    return false;
  P().wcboct3 = (uint8_t)strtoul(cmd, NULL, 16);
  return true;
}
bool AmidalaConfig::cfg_wcbpassword(const char *cmd) {
  if (!startswith(cmd, "wcbpassword="))
    return false;
  AmidalaParameters &params = P();
  strncpy(params.wcbpassword, cmd, sizeof(params.wcbpassword) - 1);
  params.wcbpassword[sizeof(params.wcbpassword) - 1] = '\0';
  return true;
}
bool AmidalaConfig::cfg_wcbquantity(const char *cmd) {
  return intparam(cmd, "wcbquantity=", P().wcbquantity, 0, 19);
}
bool AmidalaConfig::cfg_wcbid(const char *cmd) {
  return intparam(cmd, "wcbid=", P().wcbid, 0, 20);
}
bool AmidalaConfig::cfg_outboundserial(const char *cmd) {
  return intparam(cmd, "outboundserial=", P().outboundserial, 0, 1);
}
bool AmidalaConfig::cfg_hcrlink(const char *cmd) {
  return intparam(cmd, "hcrlink=", P().hcrlink, 0, 1);
}
// Read live by AmidalaController::animatePower() every tick, so no setter.
bool AmidalaConfig::cfg_dps1powers(const char *cmd) {
  return intparam(cmd, "dps1powers=", P().dps1powers, 0, 15);
}
bool AmidalaConfig::cfg_dps2powers(const char *cmd) {
  return intparam(cmd, "dps2powers=", P().dps2powers, 0, 15);
}
// The power log settings are read every tick by animatePower(), so no setter.
bool AmidalaConfig::cfg_powerlog(const char *cmd) {
  return boolparam(cmd, "powerlog=", P().powerlog);
}
bool AmidalaConfig::cfg_powerloginterval(const char *cmd) {
  return intparam(cmd, "powerloginterval=", P().powerloginterval, 5, 60);
}
bool AmidalaConfig::cfg_powerlogmaxkb(const char *cmd) {
  return intparam(cmd, "powerlogmaxkb=", P().powerlogmaxkb, 256, 65535);
}
// Read every loop by AmidalaController::pollCan(), so no setters.
bool AmidalaConfig::cfg_can(const char *cmd) {
  return boolparam(cmd, "can=", P().can);
}
bool AmidalaConfig::cfg_cannode(const char *cmd) {
  return parseCanNode(cmd, P().cannode);
}
// canroute1-canroute8: "node,prefix", or empty (can_routes.h).
bool AmidalaConfig::cfg_canroute(const char *cmd) {
  can_routes::Setting s = can_routes::applySetting(cmd, P().canRoutes);
  if (s == can_routes::Setting::kBad && fOutput)
    fOutput->println(F("CAN route rejected: use canroute1-canroute8=node,prefix, e.g. canroute1=30,BD:"));
  return s == can_routes::Setting::kOk;
}

bool AmidalaConfig::cfg_dpscan(const char *cmd) {
  return boolparam(cmd, "dpscan=", P().dpscan);
}
bool AmidalaConfig::cfg_wifion(const char *cmd) {
  return boolparam(cmd, "wifion=", P().wifion);
}
bool AmidalaConfig::cfg_wifissid(const char *cmd) {
  if (!startswith(cmd, "wifissid="))
    return false;
  AmidalaParameters &params = P();
  strncpy(params.wifiSSID, cmd, sizeof(params.wifiSSID) - 1);
  params.wifiSSID[sizeof(params.wifiSSID) - 1] = '\0';
  return true;
}
static_assert(CONSOLE_BUFFER_SIZE > sizeof("wifipassword=") - 1 + sizeof(AmidalaParameters::wifiPassword) - 1,
              "CONSOLE_BUFFER_SIZE must hold a full wifipassword= line from config.txt");
static_assert(CONSOLE_BUFFER_SIZE > sizeof("sbind=N,") - 1 + SnipsBindings::kLineLen,
              "CONSOLE_BUFFER_SIZE must hold a full sbind= line from config.txt");
static_assert(CONSOLE_BUFFER_SIZE > sizeof("estopstr=") - 1 + sizeof(AmidalaParameters::SafetyCmd::str) - 1,
              "CONSOLE_BUFFER_SIZE must hold a full estopstr= line from config.txt");

bool AmidalaConfig::cfg_wifipassword(const char *cmd) {
  if (!startswith(cmd, "wifipassword="))
    return false;
  AmidalaParameters &params = P();
  strncpy(params.wifiPassword, cmd, sizeof(params.wifiPassword) - 1);
  params.wifiPassword[sizeof(params.wifiPassword) - 1] = '\0';
  return true;
}
bool AmidalaConfig::cfg_wifichannel(const char *cmd) {
  return intparam(cmd, "wifichannel=", P().wifichannel, 1, 13);
}

// debugmode applies live -- no restart needed, see debug_file_logger.h.
// AmidalaController::setup() makes the matching setEnabled() call at boot
// (once config.txt/SD are both available) for whatever value was loaded
// from config.txt; this handles every change after that (web UI or the
// Monitor page's command line).
bool AmidalaConfig::cfg_debugmode(const char *cmd) {
  AmidalaParameters &params = P();
  if (!boolparam(cmd, "debugmode=", params.debugmode))
    return false;
  if (applying()) debugFileLogger().setEnabled(params.debugmode);
  return true;
}

// ---- Reassignable GPIO pin roles (issue #133) -------------------------------

// "pin<N>role=<role>" for each pin in this board's pool (kAssignablePins).
// A line for a pin outside the pool (e.g. a V1 config.txt on a V2 board)
// isn't claimed here, so it's reported like any other unknown setting.
bool AmidalaConfig::cfg_pinrole(const char *cmd) {
  if (strncmp(cmd, "pin", 3) != 0) return false;
  for (uint8_t pin : kAssignablePins) {
    char match[16];
    snprintf(match, sizeof(match), "pin%urole=", (unsigned)pin);
    if (strncmp(cmd, match, strlen(match)) == 0)
      return applyPinRoleParam(P(), cmd, match, pin, fOutput, fLoadingConfigFile);
  }
  return false;
}

// ---- Reassignable dome/drive serial ports (issue #147) ----------------------

bool AmidalaConfig::cfg_domeserialport(const char *cmd) {
  return applySerialPortParam(P(), cmd, "domeserialport=", SerialConsumer::kDome, fOutput, fLoadingConfigFile);
}
bool AmidalaConfig::cfg_driveserialport(const char *cmd) {
  return applySerialPortParam(P(), cmd, "driveserialport=", SerialConsumer::kDrive, fOutput, fLoadingConfigFile);
}

// ---- DroidPowerSense power boards on serial ----------------------------------
// Both apply live: the controller reopens (or releases) the port at once.

bool AmidalaConfig::cfg_dpsport(const char *cmd) {
  static const char *const kKeys[kDpsSerialSlots] = {"dpsport1=", "dpsport2="};
  for (uint8_t i = 0; i < kDpsSerialSlots; i++) {
    if (!startswith(cmd, kKeys[i])) continue;
    AmidalaParameters &params = P();
    OptionalSerialPort port;
    if (!optionalSerialPortFromString(cmd, &port)) {
      if (fOutput) fOutput->println(F("power board port rejected: unrecognized port"));
      return false;
    }
    SerialPortHolders h = serialPortHolders(params);
    SerialPortValidationResult r = applyDpsPortChange(h, i + 1, port, fLoadingConfigFile, &params.dpsPort[i]);
    if (!r.ok) {
      if (fOutput) { fOutput->print(F("power board port rejected: ")); fOutput->println(r.reason); }
      return false;
    }
    if (applying() && !fLoadingConfigFile) fController->applyDpsSerialPorts();
    return true;
  }
  return false;
}

// The WCB port a power board behind a WCB is on: "S3", "W2S3", or empty.
bool AmidalaConfig::cfg_dpswcb(const char *cmd) {
  static const char *const kKeys[kDpsSerialSlots] = {"dpswcb1=", "dpswcb2="};
  for (uint8_t i = 0; i < kDpsSerialSlots; i++) {
    if (!startswith(cmd, kKeys[i])) continue;
    char route[dps::kWcbRouteLen] = "";
    if (*cmd) {
      dps::WcbRoute r;
      if (!dps::parseWcbRoute(cmd, &r)) {
        if (fOutput) fOutput->println(F("power board WCB port rejected: use S1-S5, or W2S3 for another WCB"));
        return false;
      }
      dps::formatWcbRoute(route, sizeof(route), r);
    }
    memcpy(P().dpsWcb[i], route, sizeof(route));
    if (applying() && !fLoadingConfigFile) fController->applyDpsSerialPorts();
    return true;
  }
  return false;
}

// ---- Pololu Maestro on Amidala's own serial port (issue #275) ----------------
// All apply live: the controller reopens (or releases) the port at once.

bool AmidalaConfig::cfg_maestroport(const char *cmd) {
  if (!startswith(cmd, "maestroport=")) return false;
  AmidalaParameters &params = P();
  OptionalSerialPort port;
  if (!maestroPortFromString(cmd, &port)) {
    if (fOutput) fOutput->println(F("Maestro port rejected: use none, serial1, serial2 or main"));
    return false;
  }
  SerialPortHolders h = serialPortHolders(params);
  SerialPortValidationResult r = applyMaestroPortChange(h, port, fLoadingConfigFile, &params.maestroPort);
  if (!r.ok) {
    if (fOutput) { fOutput->print(F("Maestro port rejected: ")); fOutput->println(r.reason); }
    return false;
  }
  if (applying() && !fLoadingConfigFile) fController->applyMaestroPort();
  return true;
}

bool AmidalaConfig::cfg_maestrobaud(const char *cmd) {
  if (!intparam(cmd, "maestrobaud=", P().maestroBaud, maestro::kMinBaud, maestro::kMaxBaud)) return false;
  if (applying() && !fLoadingConfigFile) fController->applyMaestroPort();
  return true;
}

bool AmidalaConfig::cfg_maestrodev(const char *cmd) {
  return intparam(cmd, "maestrodev=", P().maestroDev, 0, maestro::kMaxDevice);
}

bool AmidalaConfig::cfg_dpsbaud(const char *cmd) {
  static const char *const kKeys[kDpsSerialSlots] = {"dpsbaud1=", "dpsbaud2="};
  for (uint8_t i = 0; i < kDpsSerialSlots; i++) {
    if (!intparam(cmd, kKeys[i], P().dpsBaud[i], kDpsMinBaud, kDpsMaxBaud)) continue;
    if (applying() && !fLoadingConfigFile) fController->applyDpsSerialPorts();
    return true;
  }
  return false;
}

// ---- Reboot -------------------------------------------------------------

bool AmidalaConfig::cfg_reboot(const char *cmd) {
  if (strcmp(cmd, "reboot") != 0)
    return false;
  // Checking a file: a reboot line in config.txt would restart the droid
  // every time it loads, so a file with one isn't restored.
  if (!applying()) return false;
  if (const char *why = fController->restartBlocked()) {
    fOutput->print(F("Not restarting: "));
    fOutput->println(why);
    return true;
  }
  ESP.restart();
  return true; // unreachable -- ESP.restart() never returns
}

// ---- Dome/RoboClaw settings (formerly processDomeConfig()) -----------------

bool AmidalaConfig::cfg_domeimu(const char *cmd) {
  return boolparam(cmd, "domeimu=", P().domeimu);
}

bool AmidalaConfig::cfg_domeflip(const char *cmd) {
  AmidalaParameters &params = P();
  if (!boolparam(cmd, "domeflip=", params.domeflip))
    return false;
  // domeDrive is still null when config.txt is parsed at boot (it's
  // constructed later in AmidalaController::setup(), which re-applies
  // params.domeflip to it once it exists) -- only a live post-boot change
  // needs to apply it here immediately.
  if (applying() && fController->fDomeDrive)
    fController->fDomeDrive->setInverted(params.domeflip);
  return true;
}

bool AmidalaConfig::cfg_domespeed(const char *cmd) {
  AmidalaParameters &params = P();
  if (!intparam(cmd, "domespeed=", params.domespeed, 0, 100))
    return false;
  // setMaxSpeed()/setMaxSpeedPct() expect a 0.0-1.0 fraction, not the raw
  // 0-100 UI value -- matches what boot-time setup() already does
  // (src/controller.cpp). setMaxSpeedPct() is a RoboClaw-only convenience
  // wrapper; other dome-drive variants only have the base setMaxSpeed().
  // domeDrive is null when config.txt is parsed at boot -- setup() applies
  // params.domespeed to the drive once it's constructed, so skip here.
  if (applying() && fController->fDomeDrive) {
#if DOME_DRIVE == DOME_DRIVE_ROBOCLAW
    static_cast<DomeDriveRoboClaw*>(fController->fDomeDrive)->setMaxSpeedPct(float(params.domespeed) / 100.0f);
#else
    fController->fDomeDrive->setMaxSpeed(float(params.domespeed) / 100.0f);
#endif
  }
  return true;
}

bool AmidalaConfig::cfg_domepos(const char *cmd) {
  int32_t sintarg;
  if (!sintparam(cmd, "domepos=", sintarg))
    return false;
#ifdef RDH_SERIAL
  if (applying()) Serial.print("NEWPOS: ");
  if (applying()) Serial.println(sintarg);
  if (applying()) fController->fAutoDome.setAbsolutePosition(sintarg);
  return true;
#else
  return false;
#endif
}

bool AmidalaConfig::cfg_domepos2(const char *cmd) {
  int32_t sintarg, sintarg2;
  if (!sintparam2(cmd, "domepos=", sintarg, sintarg2))
    return false;
#ifdef RDH_SERIAL
  if (applying()) Serial.print("NEWPOS: ");
  if (applying()) Serial.println(sintarg);
  if (applying()) fController->fAutoDome.setAbsolutePosition(sintarg, sintarg2);
  return true;
#else
  return false;
#endif
}

bool AmidalaConfig::cfg_domerpos(const char *cmd) {
  int32_t sintarg;
  if (!sintparam(cmd, "domerpos=", sintarg))
    return false;
#ifdef RDH_SERIAL
  if (applying()) Serial.print("NEWPOS: ");
  if (applying()) Serial.println(sintarg);
  if (applying()) fController->fAutoDome.setRelativePosition(sintarg);
  return true;
#else
  return false;
#endif
}

bool AmidalaConfig::cfg_domerpos2(const char *cmd) {
  int32_t sintarg, sintarg2;
  if (!sintparam2(cmd, "domerpos=", sintarg, sintarg2))
    return false;
#ifdef RDH_SERIAL
  if (applying()) Serial.print("NEWPOS: ");
  if (applying()) Serial.println(sintarg);
  if (applying()) fController->fAutoDome.setRelativePosition(sintarg, sintarg2);
  return true;
#else
  return false;
#endif
}

bool AmidalaConfig::cfg_domehome(const char *cmd) {
  AmidalaParameters &params = P();
  if (!intparam(cmd, "domehome=", params.domehome, 0, 360))
    return false;
#ifdef RDH_SERIAL
  if (applying()) fController->fAutoDome.setDomeHomePosition(params.domehome);
#endif
  return true;
}

bool AmidalaConfig::cfg_domemode(const char *cmd) {
  AmidalaParameters &params = P();
  if (!intparam(cmd, "domemode=", params.domemode, 1, 5))
    return false;
#ifdef RDH_SERIAL
  if (applying()) fController->fAutoDome.setDomeDefaultMode(params.domemode);
#endif
  return true;
}

bool AmidalaConfig::cfg_domeseekr(const char *cmd) {
  if (!intparam(cmd, "domeseekr=", P().domeseekr, 1, 180))
    return false;
  applyDomePositionParams();
  return true;
}
bool AmidalaConfig::cfg_domeseekl(const char *cmd) {
  if (!intparam(cmd, "domeseekl=", P().domeseekl, 1, 180))
    return false;
  applyDomePositionParams();
  return true;
}
bool AmidalaConfig::cfg_domefudge(const char *cmd) {
  if (!intparam(cmd, "domefudge=", P().domefudge, 1, 45))
    return false;
  applyDomePositionParams();
  return true;
}
bool AmidalaConfig::cfg_domespeedhome(const char *cmd) {
  if (!intparam(cmd, "domespeedhome=", P().domespeedhome, 1, 100))
    return false;
  applyDomePositionParams();
  return true;
}
bool AmidalaConfig::cfg_domespeedseek(const char *cmd) {
  if (!intparam(cmd, "domespeedseek=", P().domespeedseek, 1, 100))
    return false;
  applyDomePositionParams();
  return true;
}
bool AmidalaConfig::cfg_domespeedmin(const char *cmd) {
  if (!intparam(cmd, "domespeedmin=", P().domespeedmin, 0, 30))
    return false;
  applyDomePositionParams();
  return true;
}
bool AmidalaConfig::cfg_domedecelzone(const char *cmd) {
  if (!intparam(cmd, "domedecelzone=", P().domedecelzone, 5, 90))
    return false;
  applyDomePositionParams();
  return true;
}

// ---- RoboClaw dome drive parameters (parsed regardless of active dome
//      drive so config.txt is portable between builds) ----------------------
// domeDrive is null when config.txt is parsed at boot (constructed later in
// AmidalaController::setup(), which re-applies each of these params to it
// once it exists) -- only a live post-boot change needs to apply here.

bool AmidalaConfig::cfg_domercaddr(const char *cmd) {
  AmidalaParameters &params = P();
  if (!intparam(cmd, "domercaddr=", params.domercaddr, 128, 135))
    return false;
#if DOME_DRIVE == DOME_DRIVE_ROBOCLAW
  if (applying() && fController->fDomeDrive)
    static_cast<DomeDriveRoboClaw*>(fController->fDomeDrive)->setAddress(params.domercaddr);
#endif
  return true;
}

bool AmidalaConfig::cfg_domercchan(const char *cmd) {
  AmidalaParameters &params = P();
  if (!intparam(cmd, "domercchan=", params.domercchan, 1, 2))
    return false;
#if DOME_DRIVE == DOME_DRIVE_ROBOCLAW
  if (applying() && fController->fDomeDrive)
    static_cast<DomeDriveRoboClaw*>(fController->fDomeDrive)->setChannel(params.domercchan);
#endif
  return true;
}

bool AmidalaConfig::cfg_domercqpps(const char *cmd) {
  AmidalaParameters &params = P();
  if (!intparam(cmd, "domercqpps=", params.domercqpps, 1, 65535))
    return false;
#if DOME_DRIVE == DOME_DRIVE_ROBOCLAW
  if (applying() && fController->fDomeDrive)
    static_cast<DomeDriveRoboClaw*>(fController->fDomeDrive)->setQPPS(params.domercqpps);
#endif
  return true;
}

bool AmidalaConfig::cfg_domefront(const char *cmd) {
  AmidalaParameters &params = P();
  if (!intparam(cmd, "domefront=", params.domefront, 0, 359))
    return false;
#if DOME_DRIVE == DOME_DRIVE_ROBOCLAW
  if (applying() && fController->fDomeDrive)
    static_cast<DomeDriveRoboClaw*>(fController->fDomeDrive)->setFrontOffset(params.domefront);
#endif
  return true;
}

bool AmidalaConfig::cfg_domestall(const char *cmd) {
  AmidalaParameters &params = P();
  if (!intparam(cmd, "domestall=", params.domestall, 100, 5000))
    return false;
#if DOME_DRIVE == DOME_DRIVE_ROBOCLAW
  if (applying() && fController->fDomeDrive)
    static_cast<DomeDriveRoboClaw*>(fController->fDomeDrive)->setStallTimeout(params.domestall);
#endif
  return true;
}

bool AmidalaConfig::cfg_drivecenter(const char *cmd) {
  return boolparam(cmd, "drivecenter=", P().drivecenter);
}
bool AmidalaConfig::cfg_domeerrlog(const char *cmd) {
  AmidalaParameters &params = P();
  if (!boolparam(cmd, "domeerrlog=", params.domeerrlog))
    return false;
#if DOME_DRIVE == DOME_DRIVE_ROBOCLAW
  if (applying() && fController->fDomeDrive)
    static_cast<DomeDriveRoboClaw*>(fController->fDomeDrive)->setErrorLogging(params.domeerrlog);
#endif
  return true;
}

// ---- Dispatch table -----------------------------------------------------

const AmidalaConfig::ConfigHandler AmidalaConfig::kConfigHandlers[] = {
    &AmidalaConfig::cfg_sb,
    &AmidalaConfig::cfg_s,
    &AmidalaConfig::cfg_b,
    &AmidalaConfig::cfg_lb,
    &AmidalaConfig::cfg_ab,
    &AmidalaConfig::cfg_db,
    &AmidalaConfig::cfg_sstr,
    &AmidalaConfig::cfg_fav,
    &AmidalaConfig::cfg_hidden,
    &AmidalaConfig::cfg_utility,
    &AmidalaConfig::cfg_sbind,
    &AmidalaConfig::cfg_cat,
    &AmidalaConfig::cfg_estopstr,
    &AmidalaConfig::cfg_resumestr,
    &AmidalaConfig::cfg_gesture,
    &AmidalaConfig::cfg_audiohw,
    &AmidalaConfig::cfg_acktype,
    &AmidalaConfig::cfg_b9,
    &AmidalaConfig::cfg_volume,
    &AmidalaConfig::cfg_volumeChA,
    &AmidalaConfig::cfg_volumeChB,
    &AmidalaConfig::cfg_volumewheel,
    &AmidalaConfig::cfg_altvolumewheel,
    &AmidalaConfig::cfg_snipsvolumestep,
    &AmidalaConfig::cfg_snipsthrottlestep,
    &AmidalaConfig::cfg_drivespeedpct,
    &AmidalaConfig::cfg_drivemode,
    &AmidalaConfig::cfg_drivemodeboot,
    &AmidalaConfig::cfg_startupem,
    &AmidalaConfig::cfg_startuplvl,
    &AmidalaConfig::cfg_ackem,
    &AmidalaConfig::cfg_acklvl,
    &AmidalaConfig::cfg_mindelay,
    &AmidalaConfig::cfg_maxdelay,
    &AmidalaConfig::cfg_rvrmin,
    &AmidalaConfig::cfg_rvrmax,
    &AmidalaConfig::cfg_rvlmin,
    &AmidalaConfig::cfg_rvlmax,
    &AmidalaConfig::cfg_minpulse,
    &AmidalaConfig::cfg_maxpulse,
    &AmidalaConfig::cfg_rcchn,
    &AmidalaConfig::cfg_rcd,
    &AmidalaConfig::cfg_rcj,
    &AmidalaConfig::cfg_myi2c,
    &AmidalaConfig::cfg_serialbaud,
    &AmidalaConfig::cfg_serialdelim,
    &AmidalaConfig::cfg_serialeol,
    &AmidalaConfig::cfg_fst,
    &AmidalaConfig::cfg_j1adjv,
    &AmidalaConfig::cfg_j1adjh,
    &AmidalaConfig::cfg_rnd,
    &AmidalaConfig::cfg_ackgest,
    &AmidalaConfig::cfg_slowgest,
    &AmidalaConfig::cfg_domegest,
    &AmidalaConfig::cfg_startup,
    &AmidalaConfig::cfg_rndon,
    &AmidalaConfig::cfg_musefolder,
    &AmidalaConfig::cfg_ackon,
    &AmidalaConfig::cfg_mix12,
    &AmidalaConfig::cfg_autocorrect,
    &AmidalaConfig::cfg_goslow,
    &AmidalaConfig::cfg_domech6,
    &AmidalaConfig::cfg_xbr,
    &AmidalaConfig::cfg_xbl,
    &AmidalaConfig::cfg_xbeekey,
    &AmidalaConfig::cfg_controllertype,
    &AmidalaConfig::cfg_domeimu,
    &AmidalaConfig::cfg_domeflip,
    &AmidalaConfig::cfg_domespeed,
    &AmidalaConfig::cfg_domepos,
    &AmidalaConfig::cfg_domepos2,
    &AmidalaConfig::cfg_domerpos,
    &AmidalaConfig::cfg_domerpos2,
    &AmidalaConfig::cfg_domehome,
    &AmidalaConfig::cfg_domemode,
    &AmidalaConfig::cfg_domeseekr,
    &AmidalaConfig::cfg_domeseekl,
    &AmidalaConfig::cfg_domefudge,
    &AmidalaConfig::cfg_domespeedhome,
    &AmidalaConfig::cfg_domespeedseek,
    &AmidalaConfig::cfg_domespeedmin,
    &AmidalaConfig::cfg_domedecelzone,
    &AmidalaConfig::cfg_domercaddr,
    &AmidalaConfig::cfg_domercchan,
    &AmidalaConfig::cfg_domercqpps,
    &AmidalaConfig::cfg_domefront,
    &AmidalaConfig::cfg_domestall,
    &AmidalaConfig::cfg_domeerrlog,
    &AmidalaConfig::cfg_drivecenter,
    &AmidalaConfig::cfg_altbtn,
    &AmidalaConfig::cfg_altdomestick,
    &AmidalaConfig::cfg_mutebutton,
    &AmidalaConfig::cfg_flicktop,
    &AmidalaConfig::cfg_flickfriction,
    &AmidalaConfig::cfg_dbtimeout,
    &AmidalaConfig::cfg_gesturetimeout,
    &AmidalaConfig::cfg_auxserial3,
    &AmidalaConfig::cfg_btcontrolleron,
    &AmidalaConfig::cfg_btaddr,
    &AmidalaConfig::cfg_btpct,
    &AmidalaConfig::cfg_wcbenable,
    &AmidalaConfig::cfg_wcboct2,
    &AmidalaConfig::cfg_wcboct3,
    &AmidalaConfig::cfg_wcbpassword,
    &AmidalaConfig::cfg_wcbquantity,
    &AmidalaConfig::cfg_wcbid,
    &AmidalaConfig::cfg_outboundserial,
    &AmidalaConfig::cfg_hcrlink,
    &AmidalaConfig::cfg_dps1powers,
    &AmidalaConfig::cfg_dps2powers,
    &AmidalaConfig::cfg_powerlog,
    &AmidalaConfig::cfg_powerloginterval,
    &AmidalaConfig::cfg_powerlogmaxkb,
    &AmidalaConfig::cfg_can,
    &AmidalaConfig::cfg_cannode,
    &AmidalaConfig::cfg_dpscan,
    &AmidalaConfig::cfg_canroute,
    &AmidalaConfig::cfg_wifion,
    &AmidalaConfig::cfg_wifissid,
    &AmidalaConfig::cfg_wifipassword,
    &AmidalaConfig::cfg_wifichannel,
    &AmidalaConfig::cfg_debugmode,
    &AmidalaConfig::cfg_pinrole,
    &AmidalaConfig::cfg_domeserialport,
    &AmidalaConfig::cfg_driveserialport,
    &AmidalaConfig::cfg_dpsport,
    &AmidalaConfig::cfg_dpsbaud,
    &AmidalaConfig::cfg_dpswcb,
    &AmidalaConfig::cfg_maestroport,
    &AmidalaConfig::cfg_maestrobaud,
    &AmidalaConfig::cfg_maestrodev,
    &AmidalaConfig::cfg_reboot,
};

bool AmidalaConfig::processConfig(const char *cmd) {
  for (auto handler : kConfigHandlers) {
    if ((this->*handler)(cmd))
      return true;
  }
  return false;
}

AmidalaParameters &AmidalaConfig::P() {
  return fScratch ? *fScratch : fController->params;
}

namespace {
// Swallows whatever the handlers print while a file is checked.
class NullPrint : public Print {
public:
  size_t write(uint8_t) override { return 1; }
  size_t write(const uint8_t *, size_t n) override { return n; }
};
}  // namespace

config_restore::Report AmidalaConfig::checkConfigText(const char *text,
                                                      size_t len) {
  // A zeroed scratch copy, in PSRAM like the live one (it's ~70 KB). The
  // handlers only write fields here, so it never needs params.init().
  void *mem = heap_caps_calloc(1, sizeof(AmidalaParameters), MALLOC_CAP_SPIRAM);
  if (mem == nullptr) {
    config_restore::Report r;
    r.outOfMemory = true;
    return r;
  }
  AmidalaParameters *scratch = new (mem) AmidalaParameters();
  NullPrint quiet;
  Print *savedOutput = fOutput;
  const bool savedLoading = fLoadingConfigFile;
  fScratch = scratch;
  fOutput = &quiet;
  // As at boot: file order isn't dependency order, so conflict checks wait
  // for the validate*() sweeps the restart runs.
  fLoadingConfigFile = true;
  config_restore::Report r = config_restore::check(
      text, len, CONSOLE_BUFFER_SIZE - 1,
      [this](const char *line) { return processConfig(line); });
  fLoadingConfigFile = savedLoading;
  fOutput = savedOutput;
  fScratch = nullptr;
  heap_caps_free(mem);
  return r;
}
