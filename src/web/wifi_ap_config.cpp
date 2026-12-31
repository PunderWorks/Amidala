#include "wifi_ap_internal.h"
#include "can/wcan_key_store.h"
#include "can/wireless_can_settings.h"

#ifndef UNIT_TEST

static void handleApiConfigGet() {
    if (!sCtrl) { sServer.send(500, "application/json", "{}"); return; }
    sServer.send(200, "application/json",
        buildFullConfigJson(sCtrl->params, buildGadgetsCfgJson(), sUserSerialCount,
                            sCtrl->currentDriveSpeedPct(), sCtrl->currentDriveMode() + 1));
}

static void setSerialStringFields(SerialString& s, const char* val) {
    const char* pipe = strchr(val, '|');
    if (pipe) {
        size_t nlen = min((size_t)(pipe - val), sizeof(s.name) - 1);
        memcpy(s.name, val, nlen);
        s.name[nlen] = '\0';
        strncpy(s.str, pipe + 1, sizeof(s.str) - 1);
        s.str[sizeof(s.str) - 1] = '\0';
    } else {
        s.name[0] = '\0';
        strncpy(s.str, val, sizeof(s.str) - 1);
        s.str[sizeof(s.str) - 1] = '\0';
    }
}

static void handleApiConfigPost() {
    if (!sCtrl) { sServer.send(500, "text/plain", "no controller"); return; }

    String key   = sServer.arg("key");
    String value = sServer.arg("value");
    if (key.isEmpty()) { sServer.send(400, "text/plain", "missing key"); return; }

    // s=N,min,max,n,d,t,speed,reversed — servo channel config
    if (key == "s") {
        String cmd = "s=" + value;
        if (!sCtrl->fConfig.processConfig(cmd.c_str())) {
            sServer.send(400, "text/plain", "invalid servo config"); return;
        }
        bool ok = rewriteServos();
        sServer.send(ok ? 200 : 500, "text/plain", ok ? "OK" : "SD write failed — change applied in memory only");
        return;
    }

    // Reassignable GPIO pin roles (issue #133) -- validate directly so the
    // client gets the SPECIFIC rejection reason (e.g. "servo channels full
    // (8/8)") instead of the generic fallback's misleading "unknown
    // setting" message for a known key with an invalid value. Key format
    // matches config.txt's pin<N>role= scheme (see config.cpp), e.g.
    // "pin1role"/"pin39role"/"pin40role".
    for (uint8_t i = 0; i < kAssignablePinCount; i++) {
        String pinKey = "pin" + String(kAssignablePins[i]) + "role";
        if (key != pinKey) continue;
        AmidalaParameters &params = sCtrl->params;
        PinRoleType newRole;
        if (!pinRoleFromString(value.c_str(), &newRole)) {
            sServer.send(400, "text/plain", "unrecognized role");
            return;
        }
        // Assigning Hall MOVES the sensor: whichever pin held it is demoted
        // to Digital Out (there's only one hall input), so that pin's line
        // must be persisted too. The client re-fetches /api/config after a
        // Hall save to pick the other row's new value up.
        uint8_t demotedPin = kNoPin;
        PinRoleValidationResult r = applyPinRoleChange(
            params.pinRole, kAssignablePins[i], newRole, false, &demotedPin);
        if (!r.ok) {
            sServer.send(400, "text/plain", r.reason);
            return;
        }
        bool saved = updateConfigFile(pinKey.c_str(), value.c_str());
        if (demotedPin != kNoPin) {
            String demotedKey = "pin" + String(demotedPin) + "role";
            saved = updateConfigFile(demotedKey.c_str(),
                                     pinRoleToString(params.pinRole[pinIndexOf(demotedPin)])) && saved;
        }
        if (!saved) {
            sServer.send(500, "text/plain", "SD write failed — change applied in memory only");
            return;
        }
        sServer.send(200, "text/plain", "OK");
        return;
    }

    // Reassignable dome/drive serial ports (issue #147) -- validate
    // directly so the client gets the SPECIFIC rejection reason ("port
    // already used by the other serial subsystem") instead of the generic
    // fallback's misleading "unknown setting" message. Key format matches
    // config.txt's domeserialport=/driveserialport= scheme (see config.cpp).
    if (key == "domeserialport" || key == "driveserialport") {
        AmidalaParameters &params = sCtrl->params;
        SerialConsumer consumer =
            (key == "domeserialport") ? SerialConsumer::kDome : SerialConsumer::kDrive;
        SerialPortId newPort;
        if (!serialPortFromString(value.c_str(), &newPort)) {
            sServer.send(400, "text/plain", "unrecognized port");
            return;
        }
#if DOME_DRIVE == DOME_DRIVE_ROBOCLAW || DOME_DRIVE == DOME_DRIVE_SABER
        constexpr bool kDomeActive = true;
#else
        constexpr bool kDomeActive = false;
#endif
#if DRIVE_SYSTEM == DRIVE_SYSTEM_SABER || \
    DRIVE_SYSTEM == DRIVE_SYSTEM_ROBOTEQ_SERIAL || \
    DRIVE_SYSTEM == DRIVE_SYSTEM_ROBOTEQ_PWM_SERIAL
        constexpr bool kDriveActive = true;
#else
        constexpr bool kDriveActive = false;
#endif
        // Picking the port the OTHER active subsystem holds swaps the two
        // (rejecting it would make a swap impossible -- see
        // applySerialPortChange()), so persist the other's new port too. The
        // client re-fetches /api/config afterward for the other row's value.
        SerialPortValidationResult dpsCheck =
            validateMotorPortAgainstDps(AmidalaConfig::serialPortHolders(params), newPort);
        if (!dpsCheck.ok) {
            sServer.send(400, "text/plain", dpsCheck.reason);
            return;
        }
        bool swapped = applySerialPortChange(params.domeSerialPort, params.driveSerialPort,
                                             kDomeActive, kDriveActive, consumer, newPort, false);
        bool saved = updateConfigFile(key.c_str(), value.c_str());
        if (swapped) {
            bool domeMoved = (consumer == SerialConsumer::kDrive);
            saved = updateConfigFile(domeMoved ? "domeserialport" : "driveserialport",
                                     serialPortToString(domeMoved ? params.domeSerialPort
                                                                  : params.driveSerialPort)) && saved;
        }
        if (!saved) {
            sServer.send(500, "text/plain", "SD write failed — change applied in memory only");
            return;
        }
        sServer.send(200, "text/plain", "OK");
        return;
    }

    // Power board serial ports: validated here too for the specific reason
    // (processConfig() only says yes or no), then applied by it as usual.
    if (key == "dpsport1" || key == "dpsport2") {
        OptionalSerialPort port;
        if (!optionalSerialPortFromString(value.c_str(), &port)) {
            sServer.send(400, "text/plain", "unrecognized port");
            return;
        }
        SerialPortValidationResult r = validateDpsPortChange(
            AmidalaConfig::serialPortHolders(sCtrl->params), key == "dpsport1" ? 1 : 2, port);
        if (!r.ok) {
            sServer.send(400, "text/plain", r.reason);
            return;
        }
        // Falls through to the generic processConfig() + save below.
    }

    // HCR audio needs the main serial port, so not while a Maestro has it.
    if (key == "audiohw") {
        uint8_t hw;
        if (!AMIDALA_HAS_NATIVE_AUDIO && parseAudioHw(value.c_str(), hw, true) && hw == AUDIO_HW_NATIVE) {
            sServer.send(400, "text/plain", "This board has no audio output of its own: use an HCR.");
            return;
        }
        if (parseAudioHw(value.c_str(), hw, AMIDALA_HAS_NATIVE_AUDIO) && hw == AUDIO_HW_HCR) {
            SerialPortValidationResult r = validateHcrAudio(AmidalaConfig::serialPortHolders(sCtrl->params));
            if (!r.ok) {
                sServer.send(400, "text/plain", r.reason);
                return;
            }
        }
        // Falls through to the generic processConfig() + save below.
    }

    // The Maestro's serial port, the same way.
    if (key == "maestroport") {
        OptionalSerialPort port;
        if (!maestroPortFromString(value.c_str(), &port)) {
            sServer.send(400, "text/plain", "unrecognized port");
            return;
        }
        SerialPortValidationResult r =
            validateMaestroPortChange(AmidalaConfig::serialPortHolders(sCtrl->params), port);
        if (!r.ok) {
            sServer.send(400, "text/plain", r.reason);
            return;
        }
        // Falls through to the generic processConfig() + save below.
    }

    // Amidala's own DroneCAN node ID can't be a power board's, Vocalizer
    // CAN's, or in DroidCANBridge's or MaestroCAN's block.
    if (key == "cannode") {
        if (canNodeIsBridges((uint32_t)value.toInt())) {
            sServer.send(409, "text/plain", "50, 70-99 and 100-119 are for Vocalizer CAN, DroidCANBridge and MaestroCAN boards");
            return;
        }
        uint8_t used = sCtrl->power().model().circuitUsingNode((uint8_t)value.toInt());
        if (used) {
            String why = "power board " + String(used) + " uses that node ID";
            sServer.send(409, "text/plain", why);
            return;
        }
        // Falls through to the generic processConfig() + save below.
    }

    // sstr_del_N — delete serial string at index N, shift remainder down
    if (key.startsWith("sstr_del_")) {
        int idx = key.substring(9).toInt();
        // Only allow deletion of user-defined strings (not builtin injected ones)
        if (idx < 0 || idx >= (int)sUserSerialCount) {
            sServer.send(400, "text/plain", "index out of range"); return;
        }
        uint16_t deletedId = sCtrl->params.Str[idx].id;
        // Shift all strings (including injected) down by one
        for (int j = idx; j < (int)sCtrl->params.serialcount - 1; j++)
            sCtrl->params.Str[j] = sCtrl->params.Str[j + 1];
        memset(&sCtrl->params.Str[sCtrl->params.serialcount - 1], 0, sizeof(SerialString));
        sCtrl->params.serialcount--;
        sUserSerialCount--;
        // Update gadget sstr indices: entries pointing past idx shift down; the
        // deleted entry (idx+1, 1-based) is removed from any gadget assignment.
        bool gadgetsDirty = false;
        for (int g = 0; g < GADGET_COUNT; g++) {
            uint8_t wk = 0;
            for (uint8_t k = 0; k < sGadgets[g].sstrCnt; k++) {
                uint8_t ref = sGadgets[g].sstr[k]; // 1-based
                if (ref == (uint8_t)(idx + 1)) { gadgetsDirty = true; continue; }
                if (ref > (uint8_t)(idx + 1))  { ref--; gadgetsDirty = true; }
                sGadgets[g].sstr[wk++] = ref;
            }
            sGadgets[g].sstrCnt = wk;
        }
        // Clear any button/gesture refs pointing to the deleted string's ID.
        bool buttonsDirty = false;
        if (deletedId != 0) {
            AmidalaParameters& p = sCtrl->params;
            ButtonAction* layers[4] = {p.B, p.LB, p.AB, p.DB};
            for (int l = 0; l < 4; l++) {
                for (int i = 0; i < (int)p.getButtonCount(); i++) {
                    if (layers[l][i].serialid == deletedId) {
                        layers[l][i].serialid = 0;
                        buttonsDirty = true;
                    }
                }
            }
            for (int i = 0; i < (int)p.gcount; i++) {
                if (p.G[i].action.serialid == deletedId) {
                    p.G[i].action.serialid = 0;
                    buttonsDirty = true;
                }
            }
        }
        bool ok = rewriteSerialStrings();
        if (gadgetsDirty) rewriteGadgetConfig();
        if (buttonsDirty) rewriteButtons();
        sServer.send(ok ? 200 : 500, "text/plain", ok ? "OK" : "SD write failed — delete applied in memory only");
        return;
    }

    // sstr_add — append a new serial string; sstr_N — update string at index N.
    // sstr_add must be checked explicitly: "add".toInt() == 0, so without this
    // guard it would silently overwrite Str[0] whenever entries already exist.
    if (key == "sstr_add" || (key.startsWith("sstr_") && key.length() > 5 && isDigit(key.charAt(5)))) {
        int idx = (key == "sstr_add") ? (int)sUserSerialCount : key.substring(5).toInt();
        bool isAppend = (idx == (int)sUserSerialCount);
        bool isEdit   = (idx >= 0 && idx < (int)sUserSerialCount);
        if (!isEdit && !isAppend) {
            sServer.send(400, "text/plain", "index out of range"); return;
        }
        if (isAppend) {
            // Guard against full Str[] array
            if ((int)sCtrl->params.serialcount >= (int)sCtrl->params.getSerialStringCount()) {
                sServer.send(507, "text/plain", "serial string buffer full"); return;
            }
            // Shift injected strings up one slot to insert the new user string
            for (int j = (int)sCtrl->params.serialcount; j > (int)sUserSerialCount; j--)
                sCtrl->params.Str[j] = sCtrl->params.Str[j - 1];
            memset(&sCtrl->params.Str[sUserSerialCount], 0, sizeof(SerialString));
            sCtrl->params.serialcount++;
            // Assign a stable ID that will never shift even if the array is reordered.
            sCtrl->params.Str[sUserSerialCount].id = sCtrl->params.nextSstrId++;
            // Update gadget sstr indices: entries at or above new position shift up
            for (int g = 0; g < GADGET_COUNT; g++)
                for (uint8_t k = 0; k < sGadgets[g].sstrCnt; k++)
                    if (sGadgets[g].sstr[k] > (uint8_t)idx)
                        sGadgets[g].sstr[k]++;
            sUserSerialCount++;
        }
        // Rename is a no-op for button refs — they track by ID, not name.
        setSerialStringFields(sCtrl->params.Str[idx], value.c_str());
        bool ok = rewriteSerialStrings();
        sServer.send(ok ? 200 : 500, "text/plain", ok ? "OK" : "SD write failed — change applied in memory only");
        return;
    }

    // sstr_favs — replace entire favorites list; value: "1,3,5"
    if (key == "sstr_favs") {
        AmidalaParameters& p = sCtrl->params;
        p.sstr_fav_cnt = parseSstrIndexList(value.c_str(), p.sstr_favs, MAX_SSTR_FAVS);
        bool ok = rewriteSstrMeta();
        sServer.send(ok ? 200 : 500, "text/plain", ok ? "OK" : "SD write failed");
        return;
    }

    // sstr_hidden — replace entire hidden list; value: "2,4"
    if (key == "sstr_hidden") {
        AmidalaParameters& p = sCtrl->params;
        p.sstr_hidden_cnt = parseSstrIndexList(value.c_str(), p.sstr_hidden, MAX_SSTR_HIDDEN);
        bool ok = rewriteSstrMeta();
        sServer.send(ok ? 200 : 500, "text/plain", ok ? "OK" : "SD write failed");
        return;
    }

    // btl2pct / btr2pct — a BT trigger's percent-command prefix
    // (analog_percent.h); empty keeps it a button. btl2altpct / btr2altpct —
    // the one with Alt held; empty for the same. Applied live by
    // BTGamepad::animate(), saved by the generic path below.
    if ((key == "btl2pct" || key == "btr2pct" || key == "btl2altpct" || key == "btr2altpct") &&
        !value.isEmpty() &&
        !AnalogPercent::validPrefix(value.c_str())) {
        sServer.send(400, "text/plain", "up to 15 characters, no spaces, commas, quotes or backslashes");
        return;
    }
    // ...and L2 and R2 mustn't send the same command at the same moment.
    if (key == "btl2pct" || key == "btr2pct" || key == "btl2altpct" || key == "btr2altpct") {
        int i = key.startsWith("btl2") ? 0 : 1;
        bool alt = key.indexOf("alt") >= 0;
        const AmidalaParameters &p = sCtrl->params;
        const char *normal = alt ? p.btpct[i] : value.c_str();
        const char *altCmd = alt ? value.c_str() : p.btaltpct[i];
        const char *clash = AnalogPercent::clashingCommand(normal, altCmd, p.btpct[1 - i], p.btaltpct[1 - i], true);
        if (clash) {
            sServer.send(409, "text/plain", String("The other trigger already sends ") + clash);
            return;
        }
    }

    // sbind_N — Snips analog binding N (0-based); value
    // "side,source,target,arg,inMin,inMax,invert[,prefix]", or empty to
    // remove it.
    if (key.startsWith("sbind_")) {
        int idx = key.substring(6).toInt();
        if (idx < 0 || idx >= SnipsBindings::kMaxBindings) {
            sServer.send(400, "text/plain", "binding index out of range"); return;
        }
        SnipsBindings::Binding b;
        if (!value.isEmpty() && !SnipsBindings::parseBinding(value.c_str(), &b)) {
            sServer.send(400, "text/plain", "invalid binding"); return;
        }
        // Two inputs fighting over one output (snips_bindings.h).
        char reason[96];
        if (SnipsBindings::conflictReason(sCtrl->params.sbind, idx, b, reason, sizeof(reason))) {
            sServer.send(409, "text/plain", reason); return;
        }
        sCtrl->snipsBindingChanging(idx);
        sCtrl->params.sbind[idx] = b;  // a default Binding is unused
        sCtrl->clearSnipsBindingScales();
        bool ok = rewriteSnipsBindings();
        sServer.send(ok ? 200 : 500, "text/plain", ok ? "OK" : "SD write failed");
        return;
    }

    // sstr_util — replace entire utility list; value: "1,4"
    if (key == "sstr_util") {
        AmidalaParameters& p = sCtrl->params;
        p.sstr_util_cnt = parseSstrIndexList(value.c_str(), p.sstr_util, MAX_SSTR_UTIL);
        bool ok = rewriteSstrMeta();
        sServer.send(ok ? 200 : 500, "text/plain", ok ? "OK" : "SD write failed");
        return;
    }

    // sstr_cat_del_N — delete category at index N
    if (key.startsWith("sstr_cat_del_")) {
        int idx = key.substring(13).toInt();
        AmidalaParameters& p = sCtrl->params;
        if (idx >= 0 && idx < (int)p.sstr_cat_count) {
            for (int j = idx; j < (int)p.sstr_cat_count - 1; j++)
                p.sstr_cats[j] = p.sstr_cats[j + 1];
            p.sstr_cat_count--;
        }
        bool ok = rewriteSstrMeta();
        sServer.send(ok ? 200 : 500, "text/plain", ok ? "OK" : "SD write failed");
        return;
    }

    // sstr_cat_add — append new category; sstr_cat_N — update category at index N.
    // value format: "Name|1,3,5"
    if (key == "sstr_cat_add" || (key.startsWith("sstr_cat_") && key.length() > 9 && isDigit(key.charAt(9)))) {
        AmidalaParameters& p = sCtrl->params;
        int idx = (key == "sstr_cat_add") ? (int)p.sstr_cat_count : key.substring(9).toInt();
        bool isAppend = (idx == (int)p.sstr_cat_count);
        bool isEdit   = (idx >= 0 && idx < (int)p.sstr_cat_count);
        if (!isEdit && !isAppend) {
            sServer.send(400, "text/plain", "index out of range"); return;
        }
        int pipe = value.indexOf('|');
        if (pipe < 0) { sServer.send(400, "text/plain", "bad format"); return; }
        if (isAppend) {
            if (p.sstr_cat_count >= MAX_SSTR_CATS) {
                sServer.send(507, "text/plain", "category limit reached"); return;
            }
            memset(&p.sstr_cats[p.sstr_cat_count], 0, sizeof(p.sstr_cats[0]));
            p.sstr_cat_count++;
        }
        AmidalaParameters::SstrCat& cat = p.sstr_cats[idx];
        String name = value.substring(0, pipe);
        strncpy(cat.name, name.c_str(), sizeof(cat.name) - 1);
        cat.name[sizeof(cat.name) - 1] = '\0';
        cat.cnt = parseSstrIndexList(value.c_str() + pipe + 1, cat.idx, MAX_SSTR_CAT_ENTRIES);
        bool ok = rewriteSstrMeta();
        sServer.send(ok ? 200 : 500, "text/plain", ok ? "OK" : "SD write failed");
        return;
    }

    // sb_del_N — delete sound bank at index N, shift remainder down
    if (key.startsWith("sb_del_")) {
        int idx = key.substring(7).toInt();
        if (idx < 0 || idx >= (int)sCtrl->params.sbcount) {
            sServer.send(400, "text/plain", "index out of range"); return;
        }
        for (int j = idx; j < (int)sCtrl->params.sbcount - 1; j++)
            sCtrl->params.SB[j] = sCtrl->params.SB[j + 1];
        memset(&sCtrl->params.SB[sCtrl->params.sbcount - 1], 0, sizeof(AmidalaParameters::SoundBank));
        sCtrl->params.sbcount--;
        bool ok = rewriteSoundBanks();
        sServer.send(ok ? 200 : 500, "text/plain", ok ? "OK" : "SD write failed — delete applied in memory only");
        return;
    }

    // sb_N — update (or append when N == sbcount) sound bank at index N
    // value format: DIR,numfiles,[s|r]
    if (key.startsWith("sb_") && key.length() > 3 && isDigit(key[3])) {
        int idx = key.substring(3).toInt();
        if (idx < 0 || idx > (int)sCtrl->params.sbcount ||
            idx >= (int)sCtrl->params.getSoundBankCount()) {
            sServer.send(400, "text/plain", "index out of range"); return;
        }
        // Parse "DIR,numfiles,[s|r]"
        int c1 = value.indexOf(',');
        int c2 = c1 >= 0 ? value.indexOf(',', c1 + 1) : -1;
        if (c1 < 0 || c2 < 0) {
            sServer.send(400, "text/plain", "bad format: DIR,numfiles,[s|r]"); return;
        }
        AmidalaParameters::SoundBank& sb = sCtrl->params.SB[idx];
        memset(&sb, 0, sizeof(sb));
        String dir = value.substring(0, c1);
        dir.toCharArray(sb.dir, sizeof(sb.dir));
        sb.numfiles = (uint8_t)value.substring(c1 + 1, c2).toInt();
        sb.random   = value.charAt(c2 + 1) == 'r';
        if (idx == (int)sCtrl->params.sbcount)
            sCtrl->params.sbcount++;
        bool ok = rewriteSoundBanks();
        sServer.send(ok ? 200 : 500, "text/plain", ok ? "OK" : "SD write failed — change applied in memory only");
        return;
    }

    // btn_N_press / btn_N_long / btn_N_alt — update a single button layer
    if (key.startsWith("btn_")) {
        int us = key.indexOf('_', 4);
        if (us < 0) { sServer.send(400, "text/plain", "bad key format"); return; }
        int    btnNum = key.substring(4, us).toInt();
        String layer  = key.substring(us + 1);  // "press", "long", or "alt"
        int    maxBtn = (int)sCtrl->params.getButtonCount();
        if (btnNum < 1 || btnNum > maxBtn) {
            sServer.send(400, "text/plain", "button 1–" + String(maxBtn) + " only");
            return;
        }
        int idx = btnNum - 1;

        if (value == "altbtn") {
            sCtrl->params.altbtn = (uint8_t)btnNum;
            memset(&sCtrl->params.B[idx], 0, sizeof(ButtonAction));
            bool ok  = updateConfigFile("altbtn", String(btnNum).c_str());
            bool ok2 = rewriteButtons();
            sServer.send((ok && ok2) ? 200 : 500, "text/plain", (ok && ok2) ? "OK" : "SD write failed — change applied in memory only");
            return;
        }
        if (value == "mutebutton") {
            sCtrl->params.mutebutton = (uint8_t)btnNum;
            memset(&sCtrl->params.B[idx], 0, sizeof(ButtonAction));
            bool ok  = updateConfigFile("mutebutton", String(btnNum).c_str());
            bool ok2 = rewriteButtons();
            sServer.send((ok && ok2) ? 200 : 500, "text/plain", (ok && ok2) ? "OK" : "SD write failed — change applied in memory only");
            return;
        }

        ButtonAction* arr = (layer == "long")   ? sCtrl->params.LB
                          : (layer == "alt")    ? sCtrl->params.AB
                          : (layer == "double") ? sCtrl->params.DB
                          :                      sCtrl->params.B;
        const char* why = nullptr;
        if (!setButtonAction(arr[idx], value, why)) { sServer.send(409, "text/plain", why); return; }
        // Regular action: clear alt/mute role if this button previously held it
        if (layer == "press") {
            if (sCtrl->params.altbtn    == (uint8_t)btnNum) { sCtrl->params.altbtn    = 0; updateConfigFile("altbtn",    "0"); }
            if (sCtrl->params.mutebutton == (uint8_t)btnNum) { sCtrl->params.mutebutton = 0; updateConfigFile("mutebutton","0"); }
        }
        bool ok = rewriteButtons();
        sServer.send(ok ? 200 : 500, "text/plain", ok ? "OK" : "SD write failed — change applied in memory only");
        return;
    }

    // gesture_del_N — delete gesture at index N and shift remainder down
    if (key.startsWith("gesture_del_")) {
        int idx = key.substring(12).toInt();
        if (idx < 0 || idx >= (int)sCtrl->params.gcount) {
            sServer.send(400, "text/plain", "index out of range"); return;
        }
        for (int j = idx; j < (int)sCtrl->params.gcount - 1; j++)
            sCtrl->params.G[j] = sCtrl->params.G[j + 1];
        memset(&sCtrl->params.G[sCtrl->params.gcount - 1], 0, sizeof(GestureAction));
        sCtrl->params.gcount--;
        bool ok = rewriteGestures();
        sServer.send(ok ? 200 : 500, "text/plain", ok ? "OK" : "SD write failed — delete applied in memory only");
        return;
    }

    // gesture_add — append a new gesture; value: "SEQ,type[,p1[,p2]]"
    if (key == "gesture_add") {
        if ((int)sCtrl->params.gcount >= (int)sCtrl->params.getGestureCount()) {
            sServer.send(400, "text/plain", "gesture limit reached"); return;
        }
        int    c1  = value.indexOf(',');
        String seq = c1 > 0 ? value.substring(0, c1) : value;
        String act = c1 > 0 ? value.substring(c1 + 1) : "0";
        GestureAction& g = sCtrl->params.G[sCtrl->params.gcount];
        memset(&g, 0, sizeof(g));
        const char* why = nullptr;
        if (!setButtonAction(g.action, act, why)) { sServer.send(409, "text/plain", why); return; }
        g.gesture.setGesture(seq.c_str());
        sCtrl->params.gcount++;
        bool ok = rewriteGestures();
        sServer.send(ok ? 200 : 500, "text/plain", ok ? "OK" : "SD write failed — change applied in memory only");
        return;
    }

    // gesture_N — update gesture at index N; value: "SEQ,type[,p1[,p2]]"
    if (key.startsWith("gesture_") && key.length() > 8 && isDigit(key.charAt(8))) {
        int idx = key.substring(8).toInt();
        if (idx < 0 || idx >= (int)sCtrl->params.gcount) {
            sServer.send(400, "text/plain", "index out of range"); return;
        }
        int    c1  = value.indexOf(',');
        String seq = c1 > 0 ? value.substring(0, c1) : value;
        String act = c1 > 0 ? value.substring(c1 + 1) : "0";
        const char* why = nullptr;
        if (!setButtonAction(sCtrl->params.G[idx].action, act, why)) { sServer.send(409, "text/plain", why); return; }
        sCtrl->params.G[idx].gesture.setGesture(seq.c_str());
        bool ok = rewriteGestures();
        sServer.send(ok ? 200 : 500, "text/plain", ok ? "OK" : "SD write failed — change applied in memory only");
        return;
    }

    // gadget_N_type — set gadget N's hardware type
    if (key.startsWith("gadget_") && key.endsWith("_type")) {
        int idx = key.substring(7, key.length() - 5).toInt();
        if (idx >= 0 && idx < GADGET_COUNT) {
            sGadgets[idx].type = (uint8_t)value.toInt();
            rewriteGadgetConfig();
            sServer.send(200, "text/plain", "OK");
            return;
        }
    }

    // gadget_N_sstr — set gadget N's serial string list (comma-separated 1-based indices)
    if (key.startsWith("gadget_") && key.endsWith("_sstr")) {
        int idx = key.substring(7, key.length() - 5).toInt();
        if (idx >= 0 && idx < GADGET_COUNT) {
            sGadgets[idx].sstrCnt = 0;
            int pos = 0;
            while (pos <= (int)value.length() && sGadgets[idx].sstrCnt < 16) {
                int next = value.indexOf(',', pos);
                String part = (next < 0) ? value.substring(pos) : value.substring(pos, next);
                part.trim();
                if (part.length() > 0) {
                    uint8_t si = (uint8_t)part.toInt();
                    if (si > 0) sGadgets[idx].sstr[sGadgets[idx].sstrCnt++] = si;
                }
                if (next < 0) break;
                pos = next + 1;
            }
            rewriteGadgetConfig();
            sServer.send(200, "text/plain", "OK");
            return;
        }
    }

    // estopstr_del_N / estopstr_N / estopstr_add
    // resumestr_del_N / resumestr_N / resumestr_add
    for (int pass = 0; pass < 2; pass++) {
        const char* prefix   = (pass == 0) ? "estopstr" : "resumestr";
        uint8_t&    cnt      = (pass == 0) ? sCtrl->params.estopCmdCount
                                           : sCtrl->params.resumeCmdCount;
        AmidalaParameters::SafetyCmd* arr =
            (pass == 0) ? sCtrl->params.EstopCmds : sCtrl->params.ResumeCmds;

        String delPfx = String(prefix) + "_del_";
        String setPfx = String(prefix) + "_";

        if (key.startsWith(delPfx)) {
            int idx = key.substring(delPfx.length()).toInt();
            if (idx >= 0 && idx < (int)cnt) {
                memmove(&arr[idx], &arr[idx + 1],
                        (cnt - idx - 1) * sizeof(AmidalaParameters::SafetyCmd));
                cnt--;
                rewriteSafetyCmds();
                sServer.send(200, "text/plain", "OK");
            } else {
                sServer.send(400, "text/plain", "index out of range");
            }
            return;
        }
        if (key == String(prefix) + "_add") {
            if (cnt < MAX_SAFETY_CMDS && value.length() > 0) {
                strncpy(arr[cnt].str, value.c_str(), sizeof(arr[cnt].str) - 1);
                arr[cnt].str[sizeof(arr[cnt].str) - 1] = '\0';
                cnt++;
                rewriteSafetyCmds();
                sServer.send(200, "text/plain", "OK");
            } else {
                sServer.send(cnt >= MAX_SAFETY_CMDS ? 507 : 400,
                             "text/plain",
                             cnt >= MAX_SAFETY_CMDS ? "list full" : "empty string");
            }
            return;
        }
        if (key.startsWith(setPfx) && key.length() > setPfx.length() &&
            isDigit(key.charAt(setPfx.length()))) {
            int idx = key.substring(setPfx.length()).toInt();
            if (idx >= 0 && idx < (int)cnt && value.length() > 0) {
                strncpy(arr[idx].str, value.c_str(), sizeof(arr[idx].str) - 1);
                arr[idx].str[sizeof(arr[idx].str) - 1] = '\0';
                rewriteSafetyCmds();
                sServer.send(200, "text/plain", "OK");
            } else {
                sServer.send(400, "text/plain", "index out of range or empty");
            }
            return;
        }
    }

    // Likewise a drive mode the parser rejects.
    if (key.length() == 10 && key.startsWith("drivemode")) {
        drive_modes::Mode m;
        if (!drive_modes::parse(value.c_str(), m)) {
            sServer.send(400, "text/plain", "use name,top speed %,speed-up smoothing,slow-down smoothing (name up to 12 characters; 1-100 each)");
            return;
        }
    }

    // A CAN route the parser rejects says how to write one, not "unknown
    // setting". Valid ones fall through to processConfig() below.
    if (key.startsWith("canroute")) {
        can_routes::Route r;
        if (!can_routes::parseRoute(value.c_str(), r)) {
            sServer.send(400, "text/plain", "use node,prefix (node 1-127, prefix up to 15 characters, e.g. 30,BD:)");
            return;
        }
    }

    if (key.startsWith("rcaux")) {
        rcaux::SlotConfig rc;
        if (key.length() != 6 || key.charAt(5) < '1' || key.charAt(5) > ('0' + rcaux::kMaxSlots) ||
            !rcaux::parse(value.c_str(), rc)) {
            sServer.send(400, "text/plain", "invalid RC aux switch config (mode 0-3, sw 0-8, inv 0-1, thresholds 0 or 50-950)");
            return;
        }
    }

    // The WirelessCAN key goes to flash, never to config.txt (so it's in no
    // backup), and is never read back: "" forgets it.
    if (key == "wcankey") {
#if AMIDALA_HAS_CAN
        if (value.isEmpty()) {
            bool ok = clearWcanKey(sCtrl->params);
            sServer.send(ok ? 200 : 500, "text/plain", ok ? "OK" : "flash write failed");
            return;
        }
        uint8_t k[wcan::kKeyBytes];
        if (!wcan::parseKey(value.c_str(), k)) {
            sServer.send(400, "text/plain", "the key is exactly 32 hex digits, not all zeros");
            return;
        }
        bool ok = saveWcanKey(sCtrl->params, k);
        memset(k, 0, sizeof(k));
        sServer.send(ok ? 200 : 500, "text/plain", ok ? "OK" : "flash write failed");
#else
        sServer.send(400, "text/plain", "WirelessCAN needs CAN (Amidala V2)");
#endif
        return;
    }
    if (key == "wcannet") {
        uint32_t id;
        if (!wcan::parseNetworkId(value.c_str(), &id)) {
            sServer.send(400, "text/plain", "the network ID is 1-8 hex digits, not 0 (e.g. 0x1A2B3C4D)");
            return;
        }
    }
    if (key == "wcanenable" && value == "y" && !AMIDALA_HAS_CAN) {
        sServer.send(400, "text/plain", "WirelessCAN needs CAN (Amidala V2)");
        return;
    }

    // Keys that are lists in config.txt (one line per entry) have their own
    // keys above (sstr_N, sstr_favs, estopstr_N, ...); the generic path
    // rewrites a single line, so it would drop the rest of the list.
    if (key == "sstr" || key == "f" || key == "hidden" || key == "cat" ||
        key == "estopstr" || key == "resumestr") {
        sServer.send(400, "text/plain", "unknown setting: " + key);
        return;
    }

    // Generic key=value — delegate to processConfig
    String cmd = key + "=" + value;
    if (!sCtrl->fConfig.processConfig(cmd.c_str())) {
        sServer.send(400, "text/plain", "unknown setting: " + key);
        return;
    }
    if (!updateConfigFile(key.c_str(), value.c_str())) {
        sServer.send(500, "text/plain", "SD write failed — change applied in memory only");
        return;
    }
    // WCB and WirelessCAN never run at once: turning one on turns the other
    // off, saved too (wireless_can_settings.h).
    if (const char *off = wcan::turnsOff(key.c_str(), value == "y")) {
        String offCmd = String(off) + "=n";
        sCtrl->fConfig.processConfig(offCmd.c_str());
        updateConfigFile(off, "n");
    }
    // Apply I2C enable/disable immediately — no reboot required.
    if (key == "i2cenable") {
        sCtrl->applyI2CEnabled();
    }
    // Apply BT controller enable/disable immediately — no reboot required.
    if (key == "rcchn") {
        sCtrl->setRcChannelCount(sCtrl->params.getRadioChannelCount());
    } else if (key.startsWith("rcaux") && key.length() == 6 &&
               key.charAt(5) >= '1' && key.charAt(5) <= ('0' + rcaux::kMaxSlots)) {
        sCtrl->resetRcAuxSlot((uint8_t)(key.charAt(5) - '1'));
    }
    if (key == "btcontrolleron") {
        if (sCtrl->params.btcontrolleron) {
            gBTGamepad.setup();
            gBTGamepad.setTargetAddr(sCtrl->params.btaddr);
        } else {
            gBTGamepad.disable();
        }
    }
    // WCB Client: construct+join live on first enable — safe, since
    // construction only ever happens once (WCB_Client has no reconfigure
    // API). Editing an identity field after the client already exists can't
    // be applied live either way, so it's persisted above but flagged for a
    // reboot instead of attempted immediately. outboundserial is NOT an
    // identity field — it's applied live every animate() tick by
    // WCBClientController::poll(), no reboot needed.
    if (key == "wcbenable") {
        if (sCtrl->params.wcbenable && !sCtrl->fWCB.isRunning()) {
            sCtrl->fWCB.begin(sCtrl->params, sCtrl->fConsole);
        }
    } else if ((key == "wcboct2" || key == "wcboct3" || key == "wcbpassword" ||
                key == "wcbquantity" || key == "wcbid") &&
               sCtrl->fWCB.isRunning()) {
        sCtrl->fWCB.flagRebootRequired();
    }
    sServer.send(200, "text/plain", "OK");
}

void registerWebConfigRoutes() {
    sServer.on("/api/config", HTTP_GET,  handleApiConfigGet);
    sServer.on("/api/config", HTTP_POST, handleApiConfigPost);
}

#endif  // !UNIT_TEST
