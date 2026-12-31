#include "config/serial_labels.h"
#include "config_internal.h"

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

SerialPortHolders AmidalaConfig::serialPortHolders(const AmidalaParameters &params) {
  SerialPortHolders h = {domeNeedsSerialPort(), params.domeSerialPort,
                         driveNeedsSerialPort(), params.driveSerialPort, {}};
  for (uint8_t i = 0; i < kDpsSerialSlots; i++) h.dps[i] = params.dpsPort[i];
  h.maestro = params.maestroPort;
  h.hcrAudio = params.audiohw == AUDIO_HW_HCR;
  return h;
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

void AmidalaConfig::validateWirelessCan() {
  AmidalaParameters &params = fController->params;
  if (wcan::sanitizeExclusive(params.wcbenable, params.wcanenable) && fOutput)
    fOutput->println(F("WARNING: WCB and WirelessCAN can't both be on -- WirelessCAN turned off"));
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
    fOutput->print(F("Pause Muse During Sequences: "));
    fOutput->println(params.seqpausemuse ? F("On") : F("Off"));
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
    for (uint8_t i = 0; i < rcaux::kMaxSlots; i++) {
      if (params.rcAux[i].mode == 0) continue;
      char abuf[32];
      rcaux::format(params.rcAux[i], abuf, sizeof(abuf));
      fOutput->print(F("RC Aux "));
      fOutput->print(i + 7);
      fOutput->print(F(": "));
      fOutput->println(abuf);
    }
    fOutput->print(F("I2C Enabled: "));
    fOutput->println(params.i2cenable ? F("On") : F("Off"));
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
    fOutput->println();
    fOutput->println(F("Gestures:"));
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
    fOutput->print(F("WirelessCAN: "));
    if (params.wcanenable) {
      char net[11];
      wcan::formatNetworkId(params.wcannet, net);
      fOutput->print(wcan::modeName((wcan::Mode)params.wcanmode));
      fOutput->print(F(", network "));
      fOutput->print(net[0] ? net : "unset");
      fOutput->println(params.wcankeyset ? F(", key set") : F(", no key"));
    } else {
      fOutput->println(F("Off"));
    }
    fOutput->print(F("WCB Outbound: "));
    fOutput->println(params.outboundserial == 1 ? F("WCB Mesh") : F("UART0"));
    fOutput->print(F("HCR Link: "));
    if (params.hcrlink == HCR_LINK_CAN_BRIDGE) {
      fOutput->print(F("DroidCANBridge "));
      fOutput->println(params.hcrbridge);
    } else {
      fOutput->println(params.hcrlink == 1 ? F("WCB Native") : F("Serial"));
    }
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
      fOutput->print(optionalSerialPortLabel(params.dpsPort[i]));
      if (params.dpsPort[i] == OptionalSerialPort::kWcb) {
        fOutput->print(F(" "));
        fOutput->println(params.dpsWcb[i][0] ? params.dpsWcb[i] : "(no WCB port set)");
      } else {
        fOutput->print(F(" @ "));
        fOutput->println(params.dpsBaud[i]);
      }
    }
    fOutput->print(F("Maestro serial: "));
    fOutput->print(optionalSerialPortLabel(params.maestroPort));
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
    &AmidalaConfig::cfg_rcaux,
    &AmidalaConfig::cfg_rcd,
    &AmidalaConfig::cfg_rcj,
    &AmidalaConfig::cfg_i2cenable,
    &AmidalaConfig::cfg_myi2c,
    &AmidalaConfig::cfg_serialbaud,
    &AmidalaConfig::cfg_serialdelim,
    &AmidalaConfig::cfg_serialeol,
    &AmidalaConfig::cfg_fst,
    &AmidalaConfig::cfg_j1adjv,
    &AmidalaConfig::cfg_j1adjh,
    &AmidalaConfig::cfg_rnd,
    &AmidalaConfig::cfg_startup,
    &AmidalaConfig::cfg_rndon,
    &AmidalaConfig::cfg_musefolder,
    &AmidalaConfig::cfg_liboff,
    &AmidalaConfig::cfg_ackon,
    &AmidalaConfig::cfg_seqpausemuse,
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
    &AmidalaConfig::cfg_hcrbridge,
    &AmidalaConfig::cfg_dps1powers,
    &AmidalaConfig::cfg_dps2powers,
    &AmidalaConfig::cfg_powerlog,
    &AmidalaConfig::cfg_powerloginterval,
    &AmidalaConfig::cfg_powerlogmaxkb,
    &AmidalaConfig::cfg_can,
    &AmidalaConfig::cfg_cannode,
    &AmidalaConfig::cfg_dpscan,
    &AmidalaConfig::cfg_wcanenable,
    &AmidalaConfig::cfg_wcanmode,
    &AmidalaConfig::cfg_wcannet,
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

void AmidalaConfig::checkConfigText(const char *text, size_t len,
                                    config_restore::Report &out) {
  // A zeroed scratch copy, in PSRAM like the live one. The
  // handlers only write fields here, so it never needs params.init().
  void *mem = heap_caps_calloc(1, sizeof(AmidalaParameters), MALLOC_CAP_SPIRAM);
  if (mem == nullptr) {
    out = config_restore::Report();
    out.outOfMemory = true;
    return;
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
  config_restore::checkInto(
      text, len, CONSOLE_BUFFER_SIZE - 1,
      [this](const char *line) { return processConfig(line); }, out);
  fLoadingConfigFile = savedLoading;
  fOutput = savedOutput;
  fScratch = nullptr;
  scratch->~AmidalaParameters();
  heap_caps_free(mem);
}

config_restore::Report AmidalaConfig::checkConfigText(const char *text,
                                                      size_t len) {
  config_restore::Report r;
  checkConfigText(text, len, r);
  return r;
}
