// web_api.h
// Pure JSON-building functions for the Amidala web API.
//
// Header-only so they compile in both the firmware (Arduino String from the
// ESP32 framework) and native unit tests (String from arduino_mock.h).
//
// Nothing here depends on WiFi, WebServer, or SD — those live in wifi_ap.cpp.

#pragma once

#include "config/params.h"
#include "buttons/button_sound.h"
#include "buttons/button_capi.h"
#include "buttons/button_seq_toggle.h"
#include "buttons/button_sequence.h"
#include "buttons/button_axis.h"
#include "buttons/button_light.h"
#include "buttons/button_servo_toggle.h"
#include "core/json_text.h"
#include "version.h"
#include "config/pin_assignment.h"
#include "servos/servo_channels.h"

// ---------------------------------------------------------------------------
// Hex string helper (8 uppercase hex digits, no prefix)
// ---------------------------------------------------------------------------
inline String hexStr(uint32_t v) {
    char buf[9];
    snprintf(buf, sizeof(buf), "%08X", (unsigned int)v);
    return String(buf);
}

inline String hexStr(uint8_t v) {
    char buf[3];
    snprintf(buf, sizeof(buf), "%02X", (unsigned int)v);
    return String(buf);
}

// ---------------------------------------------------------------------------
// GET /api/info
// drive / dome / audio: compile-time strings; pass nullptr to emit JSON null.
// ssid / ip: runtime strings from params / WiFi.softAPIP().
// ---------------------------------------------------------------------------

inline String buildInfoJson(const char* drive, const char* dome,
                             const char* audio, const char* ssid,
                             const char* ip,
                             uint8_t sstrUsed = 0, uint32_t freeHeap = 0,
                             bool xbeeDrive = false, bool xbeeDome = false,
                             bool btConnected = false,
                             bool domeHomed = false, int domeDegrees = 0,
                             const char* serial1Role = nullptr,
                             const char* serial2Role = nullptr,
                             bool debugMode = false,
                             bool powerSeen = false, bool powerStop = false,
                             const char* powerAlertJson = nullptr,
                             const char* resetReason = nullptr,
                             bool resetUnexpected = false,
                             bool mainSerialMaestro = false,
                             bool estop = false,
                             const char* domeState = nullptr,
                             bool domeHallActive = false,
                             bool domeHomingFailed = false,
                             const char* domeError = nullptr,
                             int snipsRightBatt = -1,
                             int snipsLeftBatt = -1,
                             bool snipsRightCharging = false,
                             bool snipsLeftCharging = false,
                             uint32_t domeHallCount = 0) {
    auto appendOptStr = [](String& out, const char* key, const char* val) {
        out += "\"";
        out += key;
        out += "\":";
        if (val) { out += "\""; out += val; out += "\""; }
        else out += "null";
        out += ",";
    };

    String json;
    json.reserve(1200);
    json = "{";
    json += "\"version\":\""   FIRMWARE_VERSION "\",";
    json += "\"board\":\""     BOARD_NAME       "\",";
    json += "\"can_available\":";
    json += AMIDALA_HAS_CAN ? "true," : "false,";
    json += "\"board_rev\":\"" BOARD_REV        "\",";
    // The main serial port's name and the tag its Serial Monitor lines carry.
    json += "\"main_serial_label\":\"" MAIN_SERIAL_LABEL "\",";
    json += "\"main_serial_tag\":\"" MAIN_SERIAL_TAG "\",";
    // The same for the two reassignable ports.
    json += "\"serial1_label\":\"" UART1_SERIAL_LABEL "\",\"serial1_tag\":\"" UART1_SERIAL_TAG "\",";
    json += "\"serial2_label\":\"" UART2_SERIAL_LABEL "\",\"serial2_tag\":\"" UART2_SERIAL_TAG "\",";
    // What's on it: "wcb" (the WCB or body controller, the default) or
    // "maestro" (maestroport=main), when the Serial Monitor can't send there.
    json += "\"main_serial_role\":\"";
    json += mainSerialMaestro ? "maestro" : "wcb";
    json += "\",";
    json += "\"mcu\":\""       MCU_VARIANT      "\",";
    json += "\"date\":\"" __DATE__ "\",";
    appendOptStr(json, "drive", drive);
    appendOptStr(json, "dome",  dome);
    json += "\"audio\":\"";    json += (audio ? audio : ""); json += "\",";
    json += "\"wifi_ssid\":\""; json += (ssid ? ssid : ""); json += "\",";
    json += "\"wifi_ip\":\"";   json += (ip ? ip : ""); json += "\",";
    json += "\"sstr_used\":";   json += sstrUsed; json += ",";
    json += "\"free_heap\":";   json += freeHeap; json += ",";
    json += "\"xbee_drive\":";  json += xbeeDrive ? "true," : "false,";
    json += "\"xbee_dome\":";   json += xbeeDome ? "true," : "false,";
    json += "\"bt_connected\":"; json += btConnected ? "true," : "false,";
    json += "\"dome_homed\":";  json += domeHomed ? "true," : "false,";
    json += "\"dome_degrees\":"; json += domeDegrees; json += ",";
    // Which role (issue #147) is actually resolved onto each reassignable
    // physical port in the CURRENT config -- one of "roboclaw"/"roboteq"/
    // "sabertooth"/"aux"/"unused". Lets the Serial Monitor page (and any
    // other UI) adapt to reassignment instead of assuming a fixed
    // port-to-role mapping from the compiled drive/dome type alone.
    appendOptStr(json, "serial1_role", serial1Role);
    appendOptStr(json, "serial2_role", serial2Role);
    // Polled by the shared debug-mode overlay banner (embed_web.py-injected
    // into every page) so it's visible everywhere, not just on pages that
    // otherwise fetch /api/config -- issue #199.
    json += "\"debugmode\":";  json += debugMode ? "true," : "false,";
    // DroidPowerSense boards, for the power banner on every page (also
    // embed_web.py-injected): whether any board has ever been seen (pages
    // keep polling only then), whether a power stop holds the motors, and
    // the most serious alert (power_json.h's buildPowerAlertJson()) or null.
    json += "\"power_seen\":"; json += powerSeen ? "true," : "false,";
    json += "\"powerstop\":";  json += powerStop ? "true," : "false,";
    json += "\"poweralert\":"; json += (powerAlertJson ? powerAlertJson : "null"); json += ",";
    json += "\"estop\":";      json += estop ? "true," : "false,";
    json += "\"dome_state\":";
    if (domeState && domeState[0]) json_text::appendString(json, domeState);
    else json += "null";
    json += ",";
    json += "\"dome_hall_active\":"; json += domeHallActive ? "true," : "false,";
    json += "\"dome_hall_count\":"; json += String(domeHallCount); json += ",";
    json += "\"dome_homing_failed\":"; json += domeHomingFailed ? "true," : "false,";
    json += "\"dome_error\":";
    if (domeError && domeError[0]) json_text::appendString(json, domeError);
    else json += "null";
    json += ",";
    auto appendBatt = [&](const char* key, int pct) {
        json += "\"";
        json += key;
        json += "\":";
        if (pct >= 0 && pct <= 100) json += pct;
        else json += "null";
        json += ",";
    };
    appendBatt("snips_right_batt", snipsRightBatt);
    appendBatt("snips_left_batt",  snipsLeftBatt);
    json += "\"snips_right_charging\":"; json += snipsRightCharging ? "true," : "false,";
    json += "\"snips_left_charging\":";  json += snipsLeftCharging  ? "true," : "false,";
    // Why the board last started (reset_reason.h), and whether that was a
    // hang, crash or power problem rather than a power-on or a restart.
    json += "\"reset_reason\":\""; json += (resetReason ? resetReason : "unknown"); json += "\",";
    json += "\"reset_unexpected\":"; json += resetUnexpected ? "true" : "false";
    json += "}";
    return json;
}

// ---------------------------------------------------------------------------
// buttonActionJson — serialize one ButtonAction to a compact JSON object.
// Only emits the fields that are relevant to the action type:
//   {t:TYPE}             for kNone / kHCRMuse / kEstop / kMotorsToggle /
//                        kDriveMotorsToggle / kDomeMotorToggle / kMuteToggle
//   {t:5, x:ID}         for kSerialStr   (stable ID of serial string)
//   {t:7, x:EMO, y:LVL} for kHCREmote
//   {t:9, x:SUBCMD}     for kDomeCmd
//   {t:10,x:DIR,y:TGT}  for kVolumeStep
//   {t:11,x:DIR}        for kThrottleStep
//   {t:16,x:CHOICE}     for kDriveMode (0 next, 1-3 that mode)
//   {t:17,x:SRC,y:N[,r:NAME]} for kPlaySound (playSoundJson())
//   {t:18,x:SLOT[,b:BOARD,c:CMD]} for kCapiCmd (capiCmdJson())
//   {t:19,x:SLOT[,n:NAME]} for kRunSequence (seqActionJson())
//   {t:21,x:SLOT[,tg:TARGET]} for kServoToggle (servoToggleJson())
//   {t:22,x:SLOT[,o:OPEN,cl:CLOSE]} for kSeqToggle (seqToggleJson())
//   {t:23,x:SLOT[,ax:SPEC]} for kAxisCmd (axisCmdJson())
//   {t:24,x:SLOT[,lt:SPEC]} for kLightCmd (lightCmdJson())
// ---------------------------------------------------------------------------
// kPlaySound's fields (button_sound.h): ,"x":SOURCE,"y":NUMBER and, for a
// sound library name, ,"r":"NAME". Names can't hold a quote or backslash.
inline String playSoundJson(const ButtonAction& b, const AmidalaParameters* p) {
    String j = ",\"x\":" + String(button_sound::source(b)) + ",\"y\":" + String(button_sound::number(b));
    const char* name = p ? button_sound::ref(*p, b) : nullptr;
    if (name) { j += ",\"r\":\""; j += name; j += "\""; }
    return j;
}

inline String capiCmdJson(const ButtonAction& b, const AmidalaParameters* p) {
    String j = ",\"x\":" + String(b.capi.slot);
    const CapiCmdRef* r = p ? button_capi::ref(*p, b) : nullptr;
    if (r) { j += ",\"b\":\""; j += r->board; j += "\",\"c\":\""; j += r->cmd; j += "\""; }
    return j;
}

inline String seqActionJson(const ButtonAction& b, const AmidalaParameters* p) {
    String j = ",\"x\":" + String(b.seq.slot);
    const char* name = p ? button_sequence::ref(*p, b) : nullptr;
    if (name) {
        j += ",\"n\":";
        json_text::appendString(j, name);
    }
    return j;
}

inline String servoToggleJson(const ButtonAction& b, const AmidalaParameters* p) {
    String j = ",\"x\":" + String(b.servotoggle.slot);
    const char* target = p ? button_servo_toggle::ref(*p, b) : nullptr;
    if (target) {
        j += ",\"tg\":";
        json_text::appendString(j, target);
    }
    return j;
}

inline String seqToggleJson(const ButtonAction& b, const AmidalaParameters* p) {
    String j = ",\"x\":" + String(b.seqtoggle.slot);
    const SeqToggleRef* r = p ? button_seq_toggle::ref(*p, b) : nullptr;
    if (r) {
        j += ",\"o\":";
        json_text::appendString(j, r->openName);
        j += ",\"cl\":";
        json_text::appendString(j, r->closeName);
    }
    return j;
}

inline String axisCmdJson(const ButtonAction& b, const AmidalaParameters* p) {
    String j = ",\"x\":" + String(b.axiscmd.slot);
    const char* spec = p ? button_axis::ref(*p, b) : nullptr;
    if (spec) {
        j += ",\"ax\":";
        json_text::appendString(j, spec);
    }
    return j;
}

inline String lightCmdJson(const ButtonAction& b, const AmidalaParameters* p) {
    String j = ",\"x\":" + String(b.lightcmd.slot);
    const char* spec = p ? button_light::ref(*p, b) : nullptr;
    if (spec) {
        j += ",\"lt\":";
        json_text::appendString(j, spec);
    }
    return j;
}

inline String buttonActionJson(const ButtonAction& b, const AmidalaParameters* p = nullptr) {
    String j = "{\"t\":";
    j += String(b.action);
    switch (b.action) {
    case ButtonAction::kPlaySound:
        j += playSoundJson(b, p);
        break;
    case ButtonAction::kCapiCmd:
        j += capiCmdJson(b, p);
        break;
    case ButtonAction::kRunSequence:
        j += seqActionJson(b, p);
        break;
    case ButtonAction::kServoToggle:
        j += servoToggleJson(b, p);
        break;
    case ButtonAction::kSeqToggle:
        j += seqToggleJson(b, p);
        break;
    case ButtonAction::kAxisCmd:
        j += axisCmdJson(b, p);
        break;
    case ButtonAction::kLightCmd:
        j += lightCmdJson(b, p);
        break;
    case ButtonAction::kSerialStr:
        j += ",\"x\":"; j += String(b.serialid);
        break;
    case ButtonAction::kHCREmote:
        j += ",\"x\":"; j += String(b.emote.emotion);
        j += ",\"y\":"; j += String(b.emote.level);
        break;
    case ButtonAction::kDomeCmd:
        j += ",\"x\":"; j += String(b.dome.subcmd);
        break;
    case ButtonAction::kVolumeStep:
        j += ",\"x\":"; j += String(b.volstep.dir);
        j += ",\"y\":"; j += String(b.volstep.target);
        break;
    case ButtonAction::kThrottleStep:
        j += ",\"x\":"; j += String(b.throttlestep.dir);
        break;
    case ButtonAction::kDriveMode:
        j += ",\"x\":"; j += String(b.drivemode.choice);
        break;
    default: break;
    }
    j += "}";
    return j;
}

// ---------------------------------------------------------------------------
// GET /api/config  (all tuneable settings in one flat object)
// Every config sub-page fetches this single endpoint and reads the keys it
// needs — no per-page endpoints required.
// ---------------------------------------------------------------------------
inline String buildFullConfigJson(const AmidalaParameters& p) {
    const char* hw = audioHwName(p.audiohw);
    String json = "{";
    // String::concat() reserves the buffer at the exact new length on every
    // += that outgrows capacity (no geometric growth -- see WString.cpp) --
    // building this via ~200+ unreserved += (many more with serial strings
    // configured, since Str[] can hold up to MAX_SERIAL_STRINGS entries)
    // means that many reallocs+copies per call, on an endpoint every config
    // page fetches on load. One upfront reserve() turns that into ~1.
    json.reserve(6144 + (size_t)p.serialcount * 170 +
                 (size_t)p.getServoCount() * 64 + (size_t)p.gcount * 64);

    // General
    json += "\"volume\":"        + String(p.volume)                   + ",";
    json += "\"startup\":\""     + String(p.startup     ? "y" : "n")  + "\",";
    json += "\"rndon\":\""       + String(p.rndon       ? "y" : "n")  + "\",";
    json += "\"mindelay\":"      + String(p.mindelay)                  + ",";
    // validMuseFolder(): nothing to escape.
    json += "\"musefolder\":\""  + String(p.musefolder)                + "\",";
    // validLibOff(): [a-z0-9,-] only, nothing to escape.
    json += "\"liboff\":\""      + String(p.liboff)                    + "\",";
    json += "\"maxdelay\":"      + String(p.maxdelay)                  + ",";
    json += "\"ackon\":\""       + String(p.ackon       ? "y" : "n")  + "\",";
    json += "\"seqpausemuse\":\"" + String(p.seqpausemuse ? "y" : "n") + "\",";
    json += "\"goslow\":\""      + String(p.goslow      ? "y" : "n")  + "\",";
    json += "\"mix12\":\""       + String(p.mix12       ? "y" : "n")  + "\",";
    json += "\"auto\":\""        + String(p.autocorrect ? "y" : "n")  + "\",";
    json += "\"serialbaud\":"    + String(p.serialbaud)                + ",";
    json += "\"serialdelim\":"   + String(p.serialdelim)               + ",";
    json += "\"serialeol\":"     + String(p.serialeol)                 + ",";
    json += "\"i2cenable\":\""   + String(p.i2cenable   ? "y" : "n")  + "\",";
    json += "\"myi2c\":"         + String(p.myi2c)                    + ",";

    // WiFi
    json += "\"wifion\":\""       + String(p.wifion ? "y" : "n")      + "\",";
    json += "\"wifissid\":\""     + String(p.wifiSSID)                 + "\",";
    json += "\"wifipassword\":\"" + String(p.wifiPassword)             + "\",";
    json += "\"wifichannel\":"    + String(p.wifichannel)              + ",";

    // Runtime debug-mode log capture (issue #199)
    json += "\"debugmode\":\""   + String(p.debugmode ? "y" : "n")     + "\",";

    // Controller type (issue #203) -- UI-facing declaration only, does not
    // gate dispatch. See CONTROLLER_TYPE_* in params.h.
    json += "\"controllertype\":" + String(p.controllertype) + ",";

    // XBee
    json += "\"xbr\":\"" + hexStr(p.xbr) + "\",";
    json += "\"xbl\":\"" + hexStr(p.xbl) + "\",";

    // Bluetooth
    json += "\"btcontrolleron\":\"" + String(p.btcontrolleron ? "y" : "n") + "\",";
    json += "\"btaddr\":\"" + String(p.btaddr) + "\",";
    // Safe unescaped: AnalogPercent::validPrefix() allows no quote or backslash.
    json += "\"btl2pct\":\"" + String(p.btpct[0]) + "\",";
    json += "\"btr2pct\":\"" + String(p.btpct[1]) + "\",";
    json += "\"btl2altpct\":\"" + String(p.btaltpct[0]) + "\",";
    json += "\"btr2altpct\":\"" + String(p.btaltpct[1]) + "\",";
    // A command L2 and R2 would both send (config.txt edited by hand).
    {
        const char *clash = AnalogPercent::clashingCommand(p.btpct[0], p.btaltpct[0], p.btpct[1], p.btaltpct[1], true);
        json += "\"btpctclash\":\"" + String(clash ? clash : "") + "\",";
    }

    // WCB Client
    json += "\"wcbenable\":\"" + String(p.wcbenable ? "y" : "n") + "\",";
    json += "\"wcboct2\":\"" + hexStr(p.wcboct2) + "\",";
    json += "\"wcboct3\":\"" + hexStr(p.wcboct3) + "\",";
    json += "\"wcbpassword\":\"" + String(p.wcbpassword) + "\",";
    json += "\"wcbquantity\":" + String(p.wcbquantity) + ",";
    json += "\"wcbid\":" + String(p.wcbid) + ",";
    json += "\"outboundserial\":" + String(p.outboundserial) + ",";

    // Audio
    json += "\"audiohw\":\""      + String(hw)                        + "\",";
    json += "\"hcrlink\":"        + String(p.hcrlink)                 + ",";
    // Whether hcrlink 2 (a DroidCANBridge) is offered: boards with CAN.
    json += "\"can_available\":"  + String(AMIDALA_HAS_CAN ? "true" : "false") + ",";
    // hcrValidBridgeLabel(): no '"' or '\\', nothing to escape.
    json += "\"hcrbridge\":\""    + String(p.hcrbridge)               + "\",";
    json += "\"dps1powers\":"     + String(p.dps1powers)              + ",";
    json += "\"powerlog\":\""     + String(p.powerlog ? "y" : "n")   + "\",";
    json += "\"powerloginterval\":" + String(p.powerloginterval)      + ",";
    json += "\"powerlogmaxkb\":"  + String(p.powerlogmaxkb)           + ",";
    json += "\"can\":\""          + String(p.can ? "y" : "n")        + "\",";
    json += "\"cannode\":"        + String(p.cannode)                 + ",";
    json += "\"dpscan\":\""       + String(p.dpscan ? "y" : "n")     + "\",";
    // WirelessCAN. The key itself is never sent: only whether it's set.
    {
      char net[11];
      wcan::formatNetworkId(p.wcannet, net);
      json += "\"wcanenable\":\"" + String(p.wcanenable ? "y" : "n") + "\",";
      json += "\"wcanmode\":\""   + String(wcan::modeName((wcan::Mode)p.wcanmode)) + "\",";
      json += "\"wcannet\":\""    + String(net) + "\",";
      json += "\"wcankeyset\":"    + String(p.wcankeyset ? "true" : "false") + ",";
    }
    // Parsed routes only: a prefix has no quotes or backslashes to escape.
    for (uint8_t i = 0; i < can_routes::kMaxRoutes; i++) {
        char route[24];
        can_routes::formatRoute(p.canRoutes[i], route, sizeof(route));
        json += "\"canroute" + String(i + 1) + "\":\"" + route + "\",";
    }
    json += "\"dps2powers\":"     + String(p.dps2powers)              + ",";
    json += "\"volumeChA\":"      + String(p.volumeChA)               + ",";
    json += "\"volumeChB\":"      + String(p.volumeChB)               + ",";
    json += "\"volumewheel\":"    + String(p.volumewheel)             + ",";
    json += "\"altvolumewheel\":" + String(p.altvolumewheel)          + ",";
    json += "\"snipsvolumestep\":"   + String(p.snipsVolumeStep)      + ",";
    json += "\"snipsthrottlestep\":" + String(p.snipsThrottleStep)    + ",";
    json += "\"drivespeedpct\":"     + String(p.driveSpeedPct)        + ",";
    // drivemode1-drivemode3 as config.txt has them (drive_modes.h). Names
    // can't hold a quote or backslash, so they need no escaping.
    for (uint8_t i = 0; i < drive_modes::kCount; i++) {
        char mode[40];
        drive_modes::format(p.driveModes[i], mode, sizeof(mode));
        json += "\"drivemode" + String(i + 1) + "\":\"" + mode + "\",";
    }
    json += "\"drivemodeboot\":"     + String(p.driveModeBoot)        + ",";
    json += "\"startupem\":"      + String(p.startupem)               + ",";
    json += "\"startuplvl\":"     + String(p.startuplvl)              + ",";
    json += "\"ackem\":"          + String(p.ackem)                   + ",";
    json += "\"acklvl\":"         + String(p.acklvl)                  + ",";

    // RC Radio
    json += "\"rcchn\":"   + String(p.rcchn)  + ",";
    json += "\"rcd\":"     + String(p.rcd)    + ",";
    json += "\"rcj\":"     + String(p.rcj)    + ",";
    json += "\"fst\":"     + String(p.fst)    + ",";
    json += "\"rvrmin\":"  + String(p.rvrmin) + ",";
    json += "\"rvrmax\":"  + String(p.rvrmax) + ",";
    json += "\"rvlmin\":"  + String(p.rvlmin) + ",";
    json += "\"rvlmax\":"  + String(p.rvlmax) + ",";
    json += "\"j1adjv\":"  + String(p.j1adjv) + ",";
    json += "\"j1adjh\":"  + String(p.j1adjh) + ",";
    json += "\"rc_aux\":[";
    for (uint8_t i = 0; i < rcaux::kMaxSlots; i++) {
        const rcaux::SlotConfig &a = p.rcAux[i];
        if (i > 0) json += ",";
        json += "{\"m\":";   json += String(a.mode);
        json += ",\"sw\":";  json += String(a.sw);
        json += ",\"inv\":"; json += a.invert ? "1" : "0";
        json += ",\"t1\":";  json += String(a.thresh1);
        json += ",\"t2\":";  json += String(a.thresh2);
        json += "}";
    }
    json += "],";

    // Dome
    json += "\"domespeed\":"     + String(p.domespeed)     + ",";
    json += "\"domespeedhome\":" + String(p.domespeedhome) + ",";
    json += "\"domespeedseek\":" + String(p.domespeedseek) + ",";
    json += "\"domespeedmin\":"  + String(p.domespeedmin)  + ",";
    json += "\"domedecelzone\":" + String(p.domedecelzone) + ",";
    json += "\"domehome\":"      + String(p.domehome)      + ",";
    json += "\"domeflip\":\""    + String(p.domeflip ? "y" : "n") + "\",";
    json += "\"domeimu\":\""     + String(p.domeimu  ? "y" : "n") + "\",";
    json += "\"domech6\":\""     + String(p.domech6  ? "y" : "n") + "\",";
    json += "\"domeseekl\":"     + String(p.domeseekl)     + ",";
    json += "\"domeseekr\":"     + String(p.domeseekr)     + ",";
    json += "\"domefudge\":"     + String(p.domefudge)     + ",";
    json += "\"domercaddr\":"    + String(p.domercaddr)    + ",";
    json += "\"domercchan\":"    + String(p.domercchan)    + ",";
    json += "\"domercqpps\":"    + String(p.domercqpps)    + ",";
    json += "\"domefront\":"     + String(p.domefront)     + ",";
    json += "\"domestall\":"     + String(p.domestall)     + ",";
    json += "\"domeerrlog\":\""  + String(p.domeerrlog ? "y" : "n") + "\",";
    json += "\"drivecenter\":\"" + String(p.drivecenter ? "y" : "n") + "\",";

    // Servos — abbreviated keys to save flash; "sp" = speed to distinguish
    // from sstr "s" (serial string value)
    json += "\"servos\":[";
    for (uint8_t i = 0; i < p.getServoCount(); i++) {
        if (i > 0) json += ",";
        json += "{\"min\":"; json += String(p.S[i].min);
        json += ",\"max\":"; json += String(p.S[i].max);
        json += ",\"n\":";   json += String(p.S[i].n);
        json += ",\"d\":";   json += String(p.S[i].d);
        json += ",\"t\":";   json += String(p.S[i].t);
        json += ",\"sp\":";  json += String(p.S[i].s);
        json += ",\"r\":";   json += String(p.S[i].r ? 1 : 0);
        // "o": who owns the channel in this build (servo_channels.h), when
        // the drive or dome does.
        const char *owner = servo_channels::label(servo_channels::ownerOf(servo_channels::build(), i));
        if (*owner) { json += ",\"o\":\""; json += owner; json += "\""; }
        json += "}";
    }
    json += "],";

    // Global servo pulse width limits
    json += "\"minpulse\":" + String(p.minpulse) + ",";
    json += "\"maxpulse\":" + String(p.maxpulse) + ",";

    // Dome hardware type (compile-time, exposed for UI gating)
#if DOME_DRIVE == DOME_DRIVE_ROBOCLAW
    json += "\"domehw\":\"roboclaw\",";
#elif DOME_DRIVE == DOME_DRIVE_SABER
    json += "\"domehw\":\"saber\",";
#elif DOME_DRIVE == DOME_DRIVE_PWM
    json += "\"domehw\":\"pwm\",";
#else
    json += "\"domehw\":\"analog\",";
#endif

    // Drive hardware type (compile-time, exposed for UI gating) -- mirrors
    // domehw above. Used by the Serial Ports config page to decide whether
    // the drive system consumes a serial port at all in this build.
#if DRIVE_SYSTEM == DRIVE_SYSTEM_SABER
    json += "\"drivehw\":\"sabertooth\",";
#elif DRIVE_SYSTEM == DRIVE_SYSTEM_PWM
    json += "\"drivehw\":\"pwm\",";
#elif DRIVE_SYSTEM == DRIVE_SYSTEM_ROBOTEQ_PWM
    json += "\"drivehw\":\"roboteq-pwm\",";
#elif DRIVE_SYSTEM == DRIVE_SYSTEM_ROBOTEQ_SERIAL
    json += "\"drivehw\":\"roboteq-serial\",";
#elif DRIVE_SYSTEM == DRIVE_SYSTEM_ROBOTEQ_PWM_SERIAL
    json += "\"drivehw\":\"roboteq-pwm-serial\",";
#endif

    // Sound banks (sb= lines). No backend plays them yet: they will be replaced
    // by named folders on the SD card when native audio arrives.
    json += "\"sbs\":[";
    for (uint8_t i = 0; i < p.sbcount; i++) {
        if (i > 0) json += ",";
        json += "{\"dir\":\"";
        json += String(p.SB[i].dir);
        json += "\",\"n\":";
        json += String(p.SB[i].numfiles);
        json += ",\"r\":";
        json += p.SB[i].random ? "true" : "false";
        json += "}";
    }
    json += "],";

    // Serial strings — abbreviated keys {id, n, s} to save flash
    json += "\"sstr\":[";
    for (uint8_t i = 0; i < p.serialcount && i < MAX_SERIAL_STRINGS; i++) {
        if (i > 0) json += ",";
        json += "{\"id\":";
        json += String(p.Str[i].id);
        json += ",\"n\":\"";
        json += String(p.Str[i].name);
        json += "\",\"s\":\"";
        json += String(p.Str[i].str);
        json += "\"}";
    }
    json += "],";

    auto appendUint16Array = [&](const char* key, const uint16_t* arr, uint8_t cnt) {
        json += "\"";
        json += key;
        json += "\":[";
        for (uint8_t i = 0; i < cnt; i++) {
            if (i > 0) json += ",";
            json += arr[i];
        }
        json += "],";
    };
    // Favorites list — 1-based sstr indices
    appendUint16Array("sstr_favs", p.sstr_favs, p.sstr_fav_cnt);
    // Hidden list — 1-based sstr indices hidden from Droid Control
    appendUint16Array("sstr_hidden", p.sstr_hidden, p.sstr_hidden_cnt);
    // Utility list — 1-based sstr indices never shown on Snips controllers
    appendUint16Array("sstr_util", p.sstr_util, p.sstr_util_cnt);

    // Categories — [{name, idx:[...]}]
    // Snips analog bindings -- [{u, s, src, t, a, min, max, inv, p, ap}],
    // one per slot (see snips_bindings.h). u=0 marks an empty slot. p and
    // ap, the percent commands (normal, Alt held), need no escaping
    // (AnalogPercent::validPrefix).
    json += "\"snips_bindings\":[";
    for (int i = 0; i < SnipsBindings::kMaxBindings; i++) {
        const SnipsBindings::Binding& b = p.sbind[i];
        if (i > 0) json += ",";
        json += "{\"u\":";   json += b.used ? "1" : "0";
        json += ",\"s\":";   json += String(b.side);
        json += ",\"src\":"; json += String((int)b.source);
        json += ",\"t\":";   json += String((int)b.target);
        json += ",\"a\":";   json += String(b.arg);
        json += ",\"min\":"; json += String(b.inMin);
        json += ",\"max\":"; json += String(b.inMax);
        json += ",\"inv\":"; json += b.invert ? "1" : "0";
        json += ",\"p\":";  json_text::appendString(json, b.prefix);
        json += ",\"ap\":"; json_text::appendString(json, b.altPrefix);
        // x: why it conflicts with another binding (one saved before the
        // check existed, or by hand in config.txt), sh: its input drives
        // another binding too.
        char reason[96] = "";
        SnipsBindings::conflictReason(p.sbind, i, b, reason, sizeof(reason));
        json += ",\"x\":"; json_text::appendString(json, reason);
        json += ",\"sh\":"; json += SnipsBindings::sharesInput(p.sbind, i) ? "1" : "0";
        json += "}";
    }
    json += "],";

    json += "\"sstr_cats\":[";
    for (uint8_t i = 0; i < p.sstr_cat_count; i++) {
        if (i > 0) json += ",";
        json += "{\"name\":\"";
        json += String(p.sstr_cats[i].name);
        json += "\",\"idx\":[";
        for (uint8_t j = 0; j < p.sstr_cats[i].cnt; j++) {
            if (j > 0) json += ",";
            json += String(p.sstr_cats[i].idx[j]);
        }
        json += "]}";
    }
    json += "],";

    // Controller settings
    json += "\"altbtn\":"       + String(p.altbtn)       + ",";
    json += "\"mutebutton\":"   + String(p.mutebutton)   + ",";
    json += "\"altdomestick\":" + String(p.altdomestick) + ",";
    json += "\"flicktop\":"     + String(p.flicktop)     + ",";
    json += "\"flickfriction\":" + String(p.flickfriction) + ",";
    json += "\"dbtimeout\":"    + String(p.dbtimeout)    + ",";
    json += "\"gesturetimeout\":" + String(p.gesturetimeout) + ",";

    // Button assignments — MAX_BUTTONS buttons × 4 layers {p=press, l=long, a=alt, d=double}
    json += "\"buttons\":[";
    for (unsigned i = 0; i < sizeof(p.B) / sizeof(p.B[0]); i++) {
        if (i > 0) json += ",";
        json += "{\"p\":"; json += buttonActionJson(p.B[i], &p);
        json += ",\"l\":"; json += buttonActionJson(p.LB[i], &p);
        json += ",\"a\":"; json += buttonActionJson(p.AB[i], &p);
        json += ",\"d\":"; json += buttonActionJson(p.DB[i], &p);
        json += "}";
    }
    json += "],";

    // Safety broadcast commands
    json += "\"estop_cmds\":[";
    for (uint8_t i = 0; i < p.estopCmdCount; i++) {
        if (i > 0) json += ",";
        json += "\"";
        json += String(p.EstopCmds[i].str);
        json += "\"";
    }
    json += "],";
    json += "\"resume_cmds\":[";
    for (uint8_t i = 0; i < p.resumeCmdCount; i++) {
        if (i > 0) json += ",";
        json += "\"";
        json += String(p.ResumeCmds[i].str);
        json += "\"";
    }
    json += "],";

    // Gesture assignments
    json += "\"gestures\":[";
    char gseq[MAX_GESTURE_LENGTH + 1];
    for (uint8_t gi = 0; gi < p.gcount; gi++) {
        if (gi > 0) json += ",";
        p.G[gi].gesture.getGestureString(gseq);
        json += "{\"seq\":\""; json += String(gseq); json += "\"";
        json += ",\"t\":";     json += String(p.G[gi].action.action);
        switch (p.G[gi].action.action) {
        case ButtonAction::kPlaySound:
            json += playSoundJson(p.G[gi].action, &p);
            break;
        case ButtonAction::kCapiCmd:
            json += capiCmdJson(p.G[gi].action, &p);
            break;
        case ButtonAction::kRunSequence:
            json += seqActionJson(p.G[gi].action, &p);
            break;
        case ButtonAction::kServoToggle:
            json += servoToggleJson(p.G[gi].action, &p);
            break;
        case ButtonAction::kSeqToggle:
            json += seqToggleJson(p.G[gi].action, &p);
            break;
        case ButtonAction::kAxisCmd:
            json += axisCmdJson(p.G[gi].action, &p);
            break;
        case ButtonAction::kLightCmd:
            json += lightCmdJson(p.G[gi].action, &p);
            break;
        case ButtonAction::kSerialStr:
            json += ",\"x\":"; json += String(p.G[gi].action.serialid);
            break;
        case ButtonAction::kHCREmote:
            json += ",\"x\":"; json += String(p.G[gi].action.emote.emotion);
            json += ",\"y\":"; json += String(p.G[gi].action.emote.level);
            break;
        case ButtonAction::kDomeCmd:
            json += ",\"x\":"; json += String(p.G[gi].action.dome.subcmd);
            break;
        case ButtonAction::kVolumeStep:
            json += ",\"x\":"; json += String(p.G[gi].action.volstep.dir);
            json += ",\"y\":"; json += String(p.G[gi].action.volstep.target);
            break;
        case ButtonAction::kThrottleStep:
            json += ",\"x\":"; json += String(p.G[gi].action.throttlestep.dir);
            break;
        case ButtonAction::kDriveMode:
            json += ",\"x\":"; json += String(p.G[gi].action.drivemode.choice);
            break;
        default: break;
        }
        json += "}";
    }
    json += "]";

    // Reassignable GPIO pin roles (issue #133). assignablePins is the single
    // source of truth for the pool of physical pins; pinRoles is the
    // current role (string-encoded, see pin_assignment.h's
    // pinRoleToString()) of each, same order/indexing as assignablePins --
    // drives the Pins config page's per-pin dropdowns. doutPins/analogPins
    // are the derived, ordered GPIO lists for however many pins currently
    // have that role -- the Droid Status page's row count tracks live
    // reassignment rather than a fixed 4/2.
    // pinLabels (the board's silkscreen name for each pin) and
    // pinAllowedRoles (the roles each pin's header circuit supports) are in
    // the same order, so the web UI never needs its own per-board table.
    json += ",\"assignablePins\":[";
    for (uint8_t i = 0; i < kAssignablePinCount; i++) {
        if (i > 0) json += ",";
        json += String(kAssignablePins[i]);
    }
    json += "],\"pinLabels\":[";
    for (uint8_t i = 0; i < kAssignablePinCount; i++) {
        if (i > 0) json += ",";
        json += "\""; json += kAssignablePinLabels[i]; json += "\"";
    }
    json += "],\"pinAllowedRoles\":[";
    for (uint8_t i = 0; i < kAssignablePinCount; i++) {
        if (i > 0) json += ",";
        json += "[";
        bool first = true;
        for (uint8_t r = 0; r < (uint8_t)PinRoleType::kCount; r++) {
            PinRoleType role = (PinRoleType)r;
            if (!isRoleValidForPin(kAssignablePins[i], role)) continue;
            if (!first) json += ",";
            json += "\""; json += pinRoleToString(role); json += "\"";
            first = false;
        }
        json += "]";
    }
    json += "],\"pinRoles\":[";
    for (uint8_t i = 0; i < kAssignablePinCount; i++) {
        if (i > 0) json += ",";
        json += "\""; json += String(pinRoleToString(p.pinRole[i])); json += "\"";
    }
    json += "],\"doutPins\":[";
    {
        uint8_t doutCount = countPinsWithRole(p.pinRole, PinRoleType::kDout);
        for (uint8_t i = 0; i < doutCount; i++) {
            if (i > 0) json += ",";
            json += String(nthPinWithRole(p.pinRole, PinRoleType::kDout, i));
        }
    }
    json += "],\"analogPins\":[";
    {
        uint8_t analogCount = countPinsWithRole(p.pinRole, PinRoleType::kAnalog);
        for (uint8_t i = 0; i < analogCount; i++) {
            if (i > 0) json += ",";
            json += String(nthPinWithRole(p.pinRole, PinRoleType::kAnalog, i));
        }
    }
    json += "]";

    // Reassignable dome/drive serial ports (issue #147). Only meaningful
    // when domehw/drivehw (above) indicate this build's dome/drive actually
    // consumes a serial port -- always emitted regardless so config.txt
    // stays portable across builds (same reasoning as pinRoles above).
    json += ",\"domeserialport\":\"";
    json += String(serialPortToString(p.domeSerialPort));
    json += "\",\"driveserialport\":\"";
    json += String(serialPortToString(p.driveSerialPort));
    json += "\"";
    // DroidPowerSense power boards on serial (serial_assignment.h).
    for (uint8_t i = 0; i < kDpsSerialSlots; i++) {
        json += ",\"dpsport" + String(i + 1) + "\":\"";
        json += optionalSerialPortToString(p.dpsPort[i]);
        json += "\",\"dpsbaud" + String(i + 1) + "\":" + String(p.dpsBaud[i]);
        json += ",\"dpswcb" + String(i + 1) + "\":\"";
        json += p.dpsWcb[i];  // only ever a parsed route: nothing to escape
        json += "\"";
    }
    // A Pololu Maestro on Amidala's own serial port (issue #275).
    json += ",\"maestroport\":\"";
    json += optionalSerialPortToString(p.maestroPort);
    json += "\",\"maestrobaud\":" + String(p.maestroBaud);
    json += ",\"maestrodev\":" + String(p.maestroDev);
    // Silkscreen names: the fixed UART0 header (WCB / main serial out), and
    // the ports the settings call serial1 and serial2.
    json += ",\"mainSerialLabel\":\"" MAIN_SERIAL_LABEL "\"";
    json += ",\"serial1Label\":\"" UART1_SERIAL_LABEL "\"";
    json += ",\"serial2Label\":\"" UART2_SERIAL_LABEL "\"";

    json += "}";
    return json;
}

// Overload that appends gadget configuration (JSON array string built by caller).
inline String buildFullConfigJson(const AmidalaParameters& p, const String& gadgetsCfgJson) {
    String j = buildFullConfigJson(p);
    j.reserve(j.length() + gadgetsCfgJson.length() + 20);
    j.remove(j.length() - 1);
    j += ",\"gadgets_cfg\":";
    j += gadgetsCfgJson;
    j += "}";
    return j;
}

// Overload that also includes sstr_user_cnt — the number of user-defined serial
// strings, excluding any builtin strings injected at startup.  The serial-strings
// config page uses this to avoid showing or editing builtin commands.
inline String buildFullConfigJson(const AmidalaParameters& p, const String& gadgetsCfgJson,
                                   uint8_t userSstrCnt) {
    String j = buildFullConfigJson(p);
    j.reserve(j.length() + gadgetsCfgJson.length() + 40);
    j.remove(j.length() - 1);
    j += ",\"gadgets_cfg\":";
    j += gadgetsCfgJson;
    j += ",\"sstr_user_cnt\":";
    j += userSstrCnt;
    j += "}";
    return j;
}

// Overload that also includes drivespeedcur -- the drive speed cap in effect
// right now (AmidalaController::currentDriveSpeedPct()), as opposed to
// drivespeedpct, the configured boot value -- and drivemodecur, the drive
// mode the droid is in now (1-3), as opposed to drivemodeboot. The
// Controllers page shows both.
inline String buildFullConfigJson(const AmidalaParameters& p, const String& gadgetsCfgJson,
                                   uint8_t userSstrCnt, uint8_t driveSpeedCurPct,
                                   uint8_t driveModeCur = 0) {
    String j = buildFullConfigJson(p);
    j.reserve(j.length() + gadgetsCfgJson.length() + 80);
    j.remove(j.length() - 1);
    j += ",\"gadgets_cfg\":";
    j += gadgetsCfgJson;
    j += ",\"sstr_user_cnt\":";
    j += userSstrCnt;
    j += ",\"drivespeedcur\":";
    j += driveSpeedCurPct;
    if (driveModeCur >= 1 && driveModeCur <= drive_modes::kCount) {
        j += ",\"drivemodecur\":";
        j += driveModeCur;
    }
    j += "}";
    return j;
}
