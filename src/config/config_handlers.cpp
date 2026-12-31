#include "config_internal.h"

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
  return button_config::parseGestureLine(cmd, P());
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
  return intparam(cmd, "rcchn=", P().rcchn, 6, 12);
}
bool AmidalaConfig::cfg_rcaux(const char *cmd) {
  if (!startswith(cmd, "rcaux")) return false;
  if (cmd[0] < '1' || cmd[0] > '0' + rcaux::kMaxSlots || cmd[1] != '=') return false;
  uint8_t slot = (uint8_t)(cmd[0] - '1');
  rcaux::SlotConfig cfg;
  if (!rcaux::parse(cmd + 2, cfg)) return false;
  P().rcAux[slot] = cfg;
  return true;
}
bool AmidalaConfig::cfg_rcd(const char *cmd) {
  return intparam(cmd, "rcd=", P().rcd, 1, 50);
}
bool AmidalaConfig::cfg_rcj(const char *cmd) {
  return intparam(cmd, "rcj=", P().rcj, 1, 40);
}
bool AmidalaConfig::cfg_i2cenable(const char *cmd) {
  return boolparam(cmd, "i2cenable=", P().i2cenable);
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

// Disabled Command Library device IDs (comma-separated, "" = all enabled).
bool AmidalaConfig::cfg_liboff(const char *cmd) {
  if (!startswith(cmd, "liboff="))
    return false;
  if (!validLibOff(cmd)) return false;
  strcpy(P().liboff, cmd);
  return true;
}

bool AmidalaConfig::cfg_rndon(const char *cmd) {
  return boolparam(cmd, "rndon=", P().rndon);
}
bool AmidalaConfig::cfg_ackon(const char *cmd) {
  return boolparam(cmd, "ackon=", P().ackon);
}
bool AmidalaConfig::cfg_seqpausemuse(const char *cmd) {
  return boolparam(cmd, "seqpausemuse=", P().seqpausemuse);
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
  // Retired: Serial 2 is always on. Still accepted, and ignored, because every
  // older config.txt and backup has the line.
  return strncmp(cmd, "auxserial3=", 11) == 0;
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
// 2 (a DroidCANBridge) only on a board with CAN.
bool AmidalaConfig::cfg_hcrlink(const char *cmd) {
  return intparam(cmd, "hcrlink=", P().hcrlink, 0, AMIDALA_HAS_CAN ? HCR_LINK_CAN_BRIDGE : HCR_LINK_WCB_NATIVE);
}
bool AmidalaConfig::cfg_hcrbridge(const char *cmd) {
  if (!startswith(cmd, "hcrbridge="))
    return false;
  if (!hcrValidBridgeLabel(cmd)) return false;
  strcpy(P().hcrbridge, cmd);
  return true;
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
  if (parseCanNode(cmd, P().cannode)) return true;
  uint8_t id = 0;
  if (fOutput && (intparam(cmd, "cannode=", id, 1, 125) || intparam(cmd, "dpscannode=", id, 1, 125)))
    fOutput->println(F("CAN node ID rejected: 50, 70-99 and 100-119 are for Vocalizer CAN, DroidCANBridge and MaestroCAN boards"));
  return false;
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
// WirelessCAN (wireless_can_settings.h). On only on a board with CAN; never
// alongside WCB (the web save turns the other off, and a config.txt with
// both keeps WCB: validateWirelessCan()). The key isn't here: it lives in
// flash, never in config.txt.
bool AmidalaConfig::cfg_wcanenable(const char *cmd) {
  bool on = false;
  if (!boolparam(cmd, "wcanenable=", on)) return false;
  if (on && !AMIDALA_HAS_CAN) return false;
  P().wcanenable = on;
  return true;
}
bool AmidalaConfig::cfg_wcanmode(const char *cmd) {
  if (!startswith(cmd, "wcanmode=")) return false;
  wcan::Mode m;
  if (!wcan::parseMode(cmd, &m)) return false;
  P().wcanmode = (uint8_t)m;
  return true;
}
bool AmidalaConfig::cfg_wcannet(const char *cmd) {
  if (!startswith(cmd, "wcannet=")) return false;
  return wcan::parseNetworkId(cmd, &P().wcannet);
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
