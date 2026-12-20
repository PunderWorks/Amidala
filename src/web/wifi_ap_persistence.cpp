#include "wifi_ap_internal.h"

#ifndef UNIT_TEST

GadgetCfg sGadgets[GADGET_COUNT];

static void parseGadgetLine(const String& val) {
    int c = val.indexOf(',');
    if (c < 0) return;
    int idx = val.substring(0, c).toInt();
    if (idx < 0 || idx >= GADGET_COUNT) return;
    String rest = val.substring(c + 1);
    c = rest.indexOf(',');
    uint8_t type;
    String sstrPart;
    if (c < 0) { type = (uint8_t)rest.toInt(); sstrPart = ""; }
    else        { type = (uint8_t)rest.substring(0, c).toInt(); sstrPart = rest.substring(c + 1); }
    sGadgets[idx].type    = type;
    sGadgets[idx].sstrCnt = 0;
    int pos = 0;
    while (pos <= (int)sstrPart.length() && sGadgets[idx].sstrCnt < 16) {
        int next = sstrPart.indexOf(',', pos);
        String part = (next < 0) ? sstrPart.substring(pos) : sstrPart.substring(pos, next);
        part.trim();
        if (part.length() > 0) {
            uint8_t si = (uint8_t)part.toInt();
            if (si > 0) sGadgets[idx].sstr[sGadgets[idx].sstrCnt++] = si;
        }
        if (next < 0) break;
        pos = next + 1;
    }
}

void loadGadgetConfig() {
    memset(sGadgets, 0, sizeof(sGadgets));
    File f = SD.open("/config.txt", "r");
    if (!f) return;
    while (f.available()) {
        String line = f.readStringUntil('\n');
        line.trim();
        if (line.startsWith("gadget="))
            parseGadgetLine(line.substring(7));
    }
    f.close();
}

bool rewriteGadgetConfig() {
    String block;
    for (uint8_t i = 0; i < GADGET_COUNT; i++) {
        if (sGadgets[i].type == GADGET_DISABLED) continue;
        block += "gadget=";
        block += String(i); block += ","; block += String(sGadgets[i].type);
        // Periscope Uppity Spinner sstr is auto-injected at startup — don't persist
        bool skipSstr = (i == 0 && sGadgets[i].type == GADGET_UPPITY);
        if (!skipSstr) {
            for (uint8_t j = 0; j < sGadgets[i].sstrCnt; j++) {
                block += ","; block += String(sGadgets[i].sstr[j]);
            }
        }
        block += "\n";
    }
    const char* kPrefix = "gadget=";
    return rewriteConfigSection(&kPrefix, 1, block, /*createIfMissing=*/false);
}

// ---- Capabilities API boards (#361) ----------------------------------------
// The registered boards live in config.txt as "capiboard=" lines (the
// registry line capi_hub.h writes), so backup and restore carry them.

void loadCapiRegistry() {
    if (!sCtrl) return;
    File f = SD.open("/config.txt", "r");
    if (!f) return;
    while (f.available()) {
        String line = f.readStringUntil('\n');
        line.trim();
        if (line.startsWith("capiboard=") && !sCtrl->capi().loadRegistryLine(line.c_str() + 10)) {
            monAppend((String("CAPI: skipped a stored board: ") + line).c_str(), 'i');
        }
    }
    f.close();
}

void rewriteCapiRegistry() {
    if (!sCtrl || !SD.exists("/config.txt")) return;
    String block;
    capi_hub::Hub &hub = sCtrl->capi();
    char entry[capi_hub::kRegistryLineSize];
    for (uint8_t i = 0; hub.registryLine(i, entry, sizeof(entry)); i++) {
        block += "capiboard=";
        block += entry;
        block += "\n";
    }
    const char* kPrefix = "capiboard=";
    if (!rewriteConfigSection(&kPrefix, 1, block, /*createIfMissing=*/false)) {
        monAppend("CAPI: couldn't save the registered boards", 'i');
    }
}

void loadCapiCache() {
    if (!sCtrl) return;
    capi_hub::Hub &hub = sCtrl->capi();
    hub.beginCacheLoad();
    File f = SD.open(config_restore::kCapiCachePaths.live, "r");
    if (!f) {
        hub.finishCacheLoad();
        return;
    }
    char buf[capabilities::kMaxReplyLength + 16];
    size_t pos = 0;
    bool overflow = false;
    while (f.available()) {
        int ch = f.read();
        if (ch < 0) break;
        if (ch == '\r' || ch == '\n') {
            if (!overflow && pos > 0) {
                buf[pos] = '\0';
                hub.loadCacheLine(buf);
            }
            pos = 0;
            overflow = false;
            continue;
        }
        if (pos < sizeof(buf) - 1) {
            buf[pos++] = (char)ch;
        } else {
            overflow = true;
        }
    }
    if (!overflow && pos > 0) {
        buf[pos] = '\0';
        hub.loadCacheLine(buf);
    }
    f.close();
    hub.finishCacheLoad();
}

void saveCapiCache() {
    if (!sCtrl) return;
    const capi_hub::Hub &hub = sCtrl->capi();
    const char *path = config_restore::kCapiCachePaths.live;
    if (!hub.hasCachedData()) {
        if (SD.exists(path)) SD.remove(path);
        return;
    }
    const char *staged = config_restore::kCapiCachePaths.staged;
    if (SD.exists(staged)) SD.remove(staged);
    File wf = SD.open(staged, "w");
    if (!wf) {
        monAppend("CAPI: couldn't write /capi_cache.new", 'i');
        return;
    }
    bool ok = hub.writeCacheTo([&](const char *data, size_t len) -> bool {
        return wf.write((const uint8_t *)data, len) == len;
    });
    wf.close();
    if (!ok) {
        SD.remove(staged);
        monAppend("CAPI: couldn't save /capi_cache.txt", 'i');
        return;
    }
    const char *backup = config_restore::kCapiCachePaths.backup;
    if (SD.exists(path)) {
        if (SD.exists(backup)) SD.remove(backup);
        if (!SD.rename(path, backup)) {
            SD.remove(staged);
            monAppend("CAPI: couldn't back up /capi_cache.txt", 'i');
            return;
        }
    }
    if (!SD.rename(staged, path)) {
        if (SD.exists(backup) && !SD.exists(path)) SD.rename(backup, path);
        SD.remove(staged);
        monAppend("CAPI: couldn't replace /capi_cache.txt", 'i');
    }
}

// ---- Servos & sequences SD loaders -----------------------------------------

bool readLimitedFile(const char *path, String &text) {
    File f = SD.open(path, "r");
    if (!f) return false;
    size_t sz = f.size();
    if (sz > config_restore::kMaxBytes) sz = config_restore::kMaxBytes;
    text.reserve(sz + 1);
    while (f.available() && text.length() < config_restore::kMaxBytes) {
        int c = f.read();
        if (c < 0) break;
        text += (char)c;
    }
    f.close();
    return true;
}

void loadServoStore() {
    if (!sCtrl) return;
    String text;
    if (!readLimitedFile(config_restore::kServosPaths.live, text)) {
        sCtrl->servoStore().clear();
        return;
    }
    sCtrl->servoStore().loadText(text.c_str(), text.length());
}

void loadSequenceStore() {
    if (!sCtrl) return;
    sequence_store::SequenceStore &store = sCtrl->sequenceStore();
    store.beginLoad();
    File f = SD.open(config_restore::kSequencesPaths.live, "r");
    if (!f) return;
    char buf[sequence_store::kMaxLineLen + 1];
    size_t pos = 0;
    bool overflow = false;
    while (f.available()) {
        int ch = f.read();
        if (ch < 0) break;
        if (ch == '\r' || ch == '\n') {
            if (!overflow && pos > 0) {
                buf[pos] = '\0';
                store.loadLine(buf);
            }
            pos = 0;
            overflow = false;
            continue;
        }
        if (pos < sequence_store::kMaxLineLen) {
            buf[pos++] = (char)ch;
        } else {
            overflow = true;
        }
    }
    if (!overflow && pos > 0) {
        buf[pos] = '\0';
        store.loadLine(buf);
    }
    f.close();
    store.finishLoad();
}

bool saveSequenceStore() {
    if (!sCtrl) return false;
    const sequence_store::SequenceStore &store = sCtrl->sequenceStore();
    const char *path = config_restore::kSequencesPaths.live;
    if (store.empty()) {
        if (SD.exists(path)) return SD.remove(path);
        return true;
    }
    const char *staged = config_restore::kSequencesPaths.staged;
    if (SD.exists(staged)) SD.remove(staged);
    File wf = SD.open(staged, "w");
    if (!wf) return false;
    bool ok = store.writeTo([&](const char *data, size_t len) -> bool {
        return wf.write((const uint8_t *)data, len) == len;
    });
    wf.close();
    if (!ok) {
        SD.remove(staged);
        return false;
    }
    const char *backup = config_restore::kSequencesPaths.backup;
    if (SD.exists(path)) {
        if (SD.exists(backup)) SD.remove(backup);
        if (!SD.rename(path, backup)) {
            SD.remove(staged);
            return false;
        }
    }
    if (!SD.rename(staged, path)) {
        if (SD.exists(backup) && !SD.exists(path)) SD.rename(backup, path);
        SD.remove(staged);
        return false;
    }
    return true;
}

bool saveServoStore() {
    if (!sCtrl) return false;
    const servo_store::ServoStore &store = sCtrl->servoStore();
    const char *path = config_restore::kServosPaths.live;
    if (store.empty()) {
        if (SD.exists(path)) return SD.remove(path);
        return true;
    }
    String out = store.serialize();
    const char *staged = config_restore::kServosPaths.staged;
    if (SD.exists(staged)) SD.remove(staged);
    File wf = SD.open(staged, "w");
    if (!wf) return false;
    size_t wrote = wf.write((const uint8_t *)out.c_str(), out.length());
    wf.close();
    if (wrote != out.length()) {
        SD.remove(staged);
        return false;
    }
    if (SD.exists(path) && !SD.remove(path)) {
        SD.remove(staged);
        return false;
    }
    if (!SD.rename(staged, path)) {
        SD.remove(staged);
        return false;
    }
    return true;
}

String buildGadgetsCfgJson() {
    String j = "[";
    for (uint8_t i = 0; i < GADGET_COUNT; i++) {
        if (i > 0) j += ",";
        j += "{\"type\":"; j += String(sGadgets[i].type);
        j += ",\"sstr\":[";
        for (uint8_t k = 0; k < sGadgets[i].sstrCnt; k++) {
            if (k > 0) j += ",";
            j += String(sGadgets[i].sstr[k]);
        }
        j += "]}";
    }
    j += "]";
    return j;
}

// ---------------------------------------------------------------------------
// Built-in gadget commands injected into params.Str[] at startup
// ---------------------------------------------------------------------------

struct BuiltinCmd { const char name[32]; const char str[16]; };

// Operational commands — injected into params.Str[] so they appear in button
// assignments and on the Droid Control → Gadgets tab.
static const BuiltinCmd UPPITY_CMDS[] = {
    {"Periscope: Home",           ":PH"},
    {"Periscope: Raise Full",     ":PP100"},
    {"Periscope: Raise Half",     ":PP50"},
    {"Periscope: Random Gentle",  ":PMG"},
    {"Periscope: Random Medium",  ":PMM"},
    {"Periscope: Random Strong",  ":PMA"},
    {"Periscope: Stop",           ":PX"},
    {"Periscope: Face Forward",   ":PA0"},
    {"Periscope: Spin CCW",       ":PR30"},
    {"Periscope: Spin CW",        ":PR-30"},
    {"Periscope: Stop Spin",      ":PR0"},
};
// Config/calibration commands are web-only (sent via /api/gadget-cmd) — see gadgets.html.
static constexpr uint8_t UPPITY_CMD_COUNT = sizeof(UPPITY_CMDS) / sizeof(UPPITY_CMDS[0]);

void injectBuiltinSerialCmds() {
    if (!sCtrl || sGadgets[0].type != GADGET_UPPITY) return;
    AmidalaParameters& p = sCtrl->params;
    uint8_t base = p.serialcount;
    uint8_t added = 0;
    for (uint8_t i = 0; i < UPPITY_CMD_COUNT; i++) {
        if ((uint16_t)base + i >= 255) break;   // uint8_t serialstr index limit
        strlcpy(p.Str[base + i].name, UPPITY_CMDS[i].name, sizeof(p.Str[0].name));
        strlcpy(p.Str[base + i].str,  UPPITY_CMDS[i].str,  sizeof(p.Str[0].str));
        added++;
    }
    p.serialcount = base + added;
    sGadgets[0].sstrCnt = added;
    for (uint8_t i = 0; i < added; i++)
        sGadgets[0].sstr[i] = base + 1 + i; // 1-based indices
}

// Remove all lines starting with the given key prefix from config.txt.
bool removeConfigKey(const char* key) {
    return rewriteConfigSection(&key, 1, "", /*createIfMissing=*/false);
}

// ---------------------------------------------------------------------------
// Serial-string config file helpers
// ---------------------------------------------------------------------------

bool rewriteSerialStrings() {
    String sstrs;
    for (uint8_t i = 0; i < sUserSerialCount; i++) {
        sstrs += "sstr=";
        sstrs += String(sCtrl->params.Str[i].id);
        sstrs += "|";
        sstrs += sCtrl->params.Str[i].name;
        sstrs += "|";
        sstrs += sCtrl->params.Str[i].str;
        sstrs += "\n";
    }
    const char* kPrefix = "sstr=";
    return rewriteConfigSection(&kPrefix, 1, sstrs);
}

static void appendIndexList(String& out, const char* prefix, const uint16_t* idx, uint8_t cnt) {
    out += prefix;
    for (uint8_t i = 0; i < cnt; i++) {
        if (i > 0) out += ",";
        out += String(idx[i]);
    }
    out += "\n";
}

// Rewrite f=, hidden=, utility= and cat= lines in config.txt from current params state.
bool rewriteSstrMeta() {
    if (!sCtrl) return false;
    AmidalaParameters& p = sCtrl->params;
    String meta;

    if (p.sstr_fav_cnt > 0) appendIndexList(meta, "f=", p.sstr_favs, p.sstr_fav_cnt);
    if (p.sstr_hidden_cnt > 0) appendIndexList(meta, "hidden=", p.sstr_hidden, p.sstr_hidden_cnt);
    if (p.sstr_util_cnt > 0) appendIndexList(meta, "utility=", p.sstr_util, p.sstr_util_cnt);
    for (uint8_t i = 0; i < p.sstr_cat_count; i++) {
        meta += "cat=";
        meta += p.sstr_cats[i].name;
        appendIndexList(meta, "|", p.sstr_cats[i].idx, p.sstr_cats[i].cnt);
    }

    static const char* const kPrefixes[] = {"f=", "hidden=", "utility=", "cat="};
    return rewriteConfigSection(kPrefixes, 4, meta);
}

// Rewrite sbind= lines (Snips analog bindings) in config.txt from params.
bool rewriteSnipsBindings() {
    String lines;
    char buf[SnipsBindings::kLineLen];
    for (int i = 0; i < SnipsBindings::kMaxBindings; i++) {
        const SnipsBindings::Binding& b = sCtrl->params.sbind[i];
        if (!b.used) continue;
        SnipsBindings::formatBinding(b, buf, sizeof(buf));
        lines += "sbind=" + String(i + 1) + "," + String(buf) + "\n";
    }
    const char* kPrefix = "sbind=";
    return rewriteConfigSection(&kPrefix, 1, lines);
}

bool rewriteSafetyCmds() {
    String block;
    for (uint8_t i = 0; i < sCtrl->params.estopCmdCount; i++)
        block += "estopstr=" + String(sCtrl->params.EstopCmds[i].str) + "\n";
    for (uint8_t i = 0; i < sCtrl->params.resumeCmdCount; i++)
        block += "resumestr=" + String(sCtrl->params.ResumeCmds[i].str) + "\n";
    static const char* const kPrefixes[] = {"estopstr=", "resumestr="};
    return rewriteConfigSection(kPrefixes, 2, block);
}

// ---------------------------------------------------------------------------
// Servo config file helpers
// ---------------------------------------------------------------------------

bool rewriteServos() {
    String lines;
    uint8_t count = sCtrl->params.getServoCount();
    for (uint8_t i = 0; i < count; i++) {
        const AmidalaParameters::Channel& ch = sCtrl->params.S[i];
        lines += "s=";
        lines += String(i + 1) + "," + String(ch.min) + "," + String(ch.max) + ",";
        lines += String(ch.n)  + "," + String(ch.d)   + "," + String(ch.t)   + ",";
        lines += String(ch.s)  + "," + String(ch.r ? 1 : 0);
        lines += "\n";
    }
    const char* kPrefix = "s=";
    return rewriteConfigSection(&kPrefix, 1, lines);
}

bool rewriteSoundBanks() {
    String lines;
    for (uint8_t i = 0; i < sCtrl->params.sbcount; i++) {
        const AmidalaParameters::SoundBank& sb = sCtrl->params.SB[i];
        lines += "sb=";
        lines += sb.dir;
        lines += ",";
        lines += String(sb.numfiles);
        lines += ",";
        lines += sb.random ? "r" : "s";
        lines += "\n";
    }
    const char* kPrefix = "sb=";
    return rewriteConfigSection(&kPrefix, 1, lines);
}

// ---------------------------------------------------------------------------
// Button / gesture config file helpers
// ---------------------------------------------------------------------------

// Serialize a ButtonAction as "type[,arg1[,arg2[,name]]]"
String buttonActionStr(const ButtonAction& b) {
    String s = String(b.action);
    switch (b.action) {
    case ButtonAction::kPlaySound: {
        char text[button_sound::kFormatLen];
        if (button_sound::format(sCtrl->params, b, text, sizeof(text))) s += "," + String(text);
        else s = "0";  // an empty slot: nothing to play
        break;
    }
    case ButtonAction::kCapiCmd: {
        char text[button_capi::kFormatLen];
        if (button_capi::format(sCtrl->params, b, text, sizeof(text))) s += "," + String(text);
        else s = "0";  // an empty slot: nothing to send
        break;
    }
    case ButtonAction::kRunSequence: {
        char text[button_sequence::kFormatLen];
        if (button_sequence::format(sCtrl->params, b, text, sizeof(text))) s += "," + String(text);
        else s = "0";  // an empty slot: nothing to run
        break;
    }
    case ButtonAction::kServoToggle: {
        char text[button_servo_toggle::kFormatLen];
        if (button_servo_toggle::format(sCtrl->params, b, text, sizeof(text))) s += "," + String(text);
        else s = "0";
        break;
    }
    case ButtonAction::kSeqToggle: {
        char text[button_seq_toggle::kFormatLen];
        if (button_seq_toggle::format(sCtrl->params, b, text, sizeof(text))) s += "," + String(text);
        else s = "0";
        break;
    }
    case ButtonAction::kAxisCmd: {
        char text[button_axis::kFormatLen];
        if (button_axis::format(sCtrl->params, b, text, sizeof(text))) s += "," + String(text);
        else s = "0";
        break;
    }
    case ButtonAction::kLightCmd: {
        char text[button_light::kFormatLen];
        if (button_light::format(sCtrl->params, b, text, sizeof(text))) s += "," + String(text);
        else s = "0";
        break;
    }
    case ButtonAction::kSerialStr:
        s += "," + String(b.serialid);
        break;
    case ButtonAction::kI2CStr:
        s += "," + String(b.i2cstr.target) + "," + String(b.serialid);
        break;
    case ButtonAction::kHCREmote:
        s += "," + String(b.emote.emotion) + "," + String(b.emote.level);
        if (b.serialid) s += "," + String(b.serialid);
        break;
    case ButtonAction::kDomeCmd:
        s += "," + String(b.dome.subcmd);
        if (b.dome.arg || b.serialid) s += "," + String(b.dome.arg);
        if (b.serialid) s += "," + String(b.serialid);
        break;
    case ButtonAction::kVolumeStep:
        s += "," + String(b.volstep.dir) + "," + String(b.volstep.target);
        if (b.serialid) s += "," + String(b.serialid);
        break;
    case ButtonAction::kThrottleStep:
        s += "," + String(b.throttlestep.dir);
        if (b.serialid) s += "," + String(b.serialid);
        break;
    case ButtonAction::kDriveMode:
        s += "," + String(b.drivemode.choice);
        if (b.serialid) s += "," + String(b.serialid);
        break;
    default:
        if (b.serialid) s += "," + String(b.serialid);
        break;
    }
    return s;
}

// Parse "type[,arg1[,arg2[,serialid]]]" value string into a ButtonAction
// using the shared button_config::parseActionFields() parser.
void parseButtonAction(ButtonAction& b, const String& value) {
    memset(&b, 0, sizeof(b));
    if (value.isEmpty() || value == "0") return;
    uint16_t args[6] = {};
    uint8_t argcount = parseUintArgs(value.c_str(), args, 6);
    if (argcount < 1) return;
    int c1 = value.indexOf(',');
    button_config::parseActionFields(sCtrl->params, &b, args, argcount,
                                     c1 > 0 ? value.c_str() + c1 + 1 : "");
}

template <typename ParseEnum, typename ParseFn, typename RefusalFn>
static bool tryPoolButtonParse(ButtonAction& b, const String& value, const char*& why,
                               ParseEnum okVal, ParseFn parseFn, RefusalFn refusalFn) {
    ButtonAction old = b;
    int c1 = value.indexOf(',');
    ParseEnum r = c1 > 0 ? parseFn(sCtrl->params, b, value.c_str() + c1 + 1)
                         : ParseEnum::kBad;
    if (r == okVal) return true;
    b = old;
    why = refusalFn(r);
    return false;
}

// Sets `b` from a web value, routing pool-backed types (kPlaySound/kCapiCmd/
// kRunSequence) through their slot allocators so failures keep `b` and report
// `why`.
bool setButtonAction(ButtonAction& b, const String& value, const char*& why) {
    int type = value.toInt();
    if (type == ButtonAction::kCapiCmd) {
        return tryPoolButtonParse(b, value, why, button_capi::Parse::kOk,
                                  button_capi::parse, button_capi::refusal);
    }
    if (type == ButtonAction::kRunSequence) {
        return tryPoolButtonParse(b, value, why, button_sequence::Parse::kOk,
                                  button_sequence::parse, button_sequence::refusal);
    }
    if (type == ButtonAction::kServoToggle) {
        return tryPoolButtonParse(b, value, why, button_servo_toggle::Parse::kOk,
                                  button_servo_toggle::parse, button_servo_toggle::refusal);
    }
    if (type == ButtonAction::kSeqToggle) {
        return tryPoolButtonParse(b, value, why, button_seq_toggle::Parse::kOk,
                                  button_seq_toggle::parse, button_seq_toggle::refusal);
    }
    if (type == ButtonAction::kAxisCmd) {
        return tryPoolButtonParse(b, value, why, button_axis::Parse::kOk,
                                  button_axis::parse, button_axis::refusal);
    }
    if (type == ButtonAction::kLightCmd) {
        return tryPoolButtonParse(b, value, why, button_light::Parse::kOk,
                                  button_light::parse, button_light::refusal);
    }
    if (type == ButtonAction::kPlaySound) {
        return tryPoolButtonParse(b, value, why, button_sound::Parse::kOk,
                                  button_sound::parse, button_sound::refusal);
    }
    parseButtonAction(b, value);
    return true;
}

// Rewrite all b=, lb=, ab=, db= lines in config.txt from current params
bool rewriteButtons() {
    String lines;
    for (int i = 0; i < (int)sCtrl->params.getButtonCount(); i++) {
        if (sCtrl->params.B[i].action  != ButtonAction::kNone)
            lines += "b="  + String(i + 1) + "," + buttonActionStr(sCtrl->params.B[i])  + "\n";
        if (sCtrl->params.LB[i].action != ButtonAction::kNone)
            lines += "lb=" + String(i + 1) + "," + buttonActionStr(sCtrl->params.LB[i]) + "\n";
        if (sCtrl->params.AB[i].action != ButtonAction::kNone)
            lines += "ab=" + String(i + 1) + "," + buttonActionStr(sCtrl->params.AB[i]) + "\n";
        if (sCtrl->params.DB[i].action != ButtonAction::kNone)
            lines += "db=" + String(i + 1) + "," + buttonActionStr(sCtrl->params.DB[i]) + "\n";
    }
    static const char* const kPrefixes[] = {"b=", "lb=", "ab=", "db="};
    return rewriteConfigSection(kPrefixes, 4, lines);
}

// Rewrite all g= lines in config.txt from current params
bool rewriteGestures() {
    String lines;
    char seqbuf[MAX_GESTURE_LENGTH + 1];
    for (uint8_t i = 0; i < sCtrl->params.gcount; i++) {
        if (sCtrl->params.G[i].gesture.isEmpty()) continue;
        sCtrl->params.G[i].gesture.getGestureString(seqbuf);
        lines += "g=" + String(seqbuf) + "," + buttonActionStr(sCtrl->params.G[i].action) + "\n";
    }
    const char* kPrefix = "g=";
    return rewriteConfigSection(&kPrefix, 1, lines);
}

void streamFileFed(File &f, const char *contentType) {
    constexpr size_t kChunk = 1460;  // one TCP segment; allocated on heap (PSRAM)
    std::unique_ptr<uint8_t[]> buf(new (std::nothrow) uint8_t[kChunk]);
    if (!buf) {
        sServer.send(503, "text/plain", "out of memory");
        return;
    }
    sServer.setContentLength(f.size());
    sServer.send(200, contentType, "");
    WiFiClient client = sServer.client();
    while (f.available() && client.connected()) {
        size_t n = f.read(buf.get(), kChunk);
        if (n == 0) break;
        loop_watchdog::feed();
        if (client.write(buf.get(), n) != n) break;
    }
}

// GET /api/powerlog            -> the log's state and files
// GET /api/powerlog?file=NAME  -> that file (CSV)

#endif  // !UNIT_TEST
