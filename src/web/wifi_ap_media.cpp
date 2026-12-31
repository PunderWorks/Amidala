#include "wifi_ap_internal.h"

#ifndef UNIT_TEST

// ---- Servos page (#359) ----------------------------------------------------

static bool parseU16Arg(const String &s, uint16_t maxVal, uint16_t &out) {
    if (!s.length()) return false;
    uint32_t v = 0;
    if (capabilities::parseDecimal(capabilities::Span::of(s.c_str()), maxVal, v) != capabilities::NumberStatus::kOk)
        return false;
    out = (uint16_t)v;
    return true;
}

static void sendServoSeqJson(uint32_t seq, const char *errMsg) {
    if (seq == 0) {
        sServer.send(409, "text/plain", errMsg);
        return;
    }
    sServer.send(200, "application/json", "{\"ok\":true,\"seq\":" + String((unsigned long)seq) + "}");
}

static void handleApiServos() {
    if (!sCtrl) { sServer.send(500, "application/json", "{}"); return; }
#if AMIDALA_HAS_CAN
    // The online bridges' labels, once each (ignoring case), whether each
    // takes a Maestro, and whether two bridges share it (nothing's sent then).
    const CanBridges &bridges = sCtrl->canBridges();
    String list = "[";
    bool any = false;
    for (uint8_t i = 0; i < CanBridges::kMaxBridges; i++) {
        const CanBridges::Bridge &b = bridges.at(i);
        if (!b.label[0] || !bridges.online(b)) continue;
        bool seen = false;
        for (uint8_t j = 0; j < i && !seen; j++) {
            const CanBridges::Bridge &o = bridges.at(j);
            seen = o.label[0] && bridges.online(o) && strcasecmp(o.label, b.label) == 0;
        }
        if (seen) continue;
        if (any) list += ',';
        any = true;
        list += "{\"label\":";
        json_text::appendString(list, b.label);
        list += CanBridgeSender::takesMaestro(b.profile) ? ",\"maestro\":true" : ",\"maestro\":false";
        list += ",\"channels\":";  // a MaestroCAN's Maestro's; 0: not known
        list += String((unsigned)b.channels);
        list += bridges.sharesLabel(b) ? ",\"shared\":true}" : ",\"shared\":false}";
    }
    list += ']';
    bool canReady = sCtrl->params.can && sCtrl->canNode().state() == punder_can::Node::State::kOnline;
#else
    String list = "[]";
    bool canReady = false;
#endif
    sServer.send(200, "application/json",
                 servos_json::build(sCtrl->params, sCtrl->capi(), servo_channels::build(),
                                    sCtrl->motorLock(), sCtrl->servoStore(), AMIDALA_HAS_CAN != 0, canReady,
                                    list.c_str()));
}

static void handleApiServosMove() {
    if (!sCtrl) { sServer.send(500, "text/plain", "not ready"); return; }
    const char *why = servos_json::stopReason(sCtrl->motorLock());
    if (*why) { sServer.send(409, "text/plain", why); return; }

    String src = sServer.arg("source");
    if (src == "group") {
        String name = sServer.arg("name");
        name.trim();
        uint16_t pct = 0;
        if (!name.length()) {
            sServer.send(400, "text/plain", "group name required"); return;
        }
        if (!parseU16Arg(sServer.arg("pct"), 100, pct)) {
            sServer.send(400, "text/plain", "pct must be 0 to 100"); return;
        }
        uint16_t ms = 0;
        if (sServer.hasArg("ms") && sServer.arg("ms").length() > 0 &&
            !parseU16Arg(sServer.arg("ms"), 65535, ms)) {
            sServer.send(400, "text/plain", "invalid speed ms"); return;
        }
        if (!sCtrl->moveServoGroup(name.c_str(), (uint8_t)pct, ms)) {
            sServer.send(404, "text/plain", "servo group not found or stopped"); return;
        }
        sServer.send(200, "application/json", "{\"ok\":true}");
        return;
    }
    if (src == "manual") {
        uint16_t id = 0, pct = 0;
        if (!parseU16Arg(sServer.arg("id"), 65535, id) || id == 0) {
            sServer.send(400, "text/plain", "invalid manual servo id"); return;
        }
        if (!parseU16Arg(sServer.arg("pct"), 100, pct)) {
            sServer.send(400, "text/plain", "pct must be 0 to 100"); return;
        }
        const servo_store::ManualServo *m = sCtrl->servoStore().findManual(id);
        if (!m) {
            sServer.send(404, "text/plain", "manual servo not found"); return;
        }
        uint16_t targetQ = servo_store::pctToMaestroTarget(m->closedUs, m->openUs, (uint8_t)pct);
        uint16_t spd = servo_store::speedMsToMaestro(m->closedUs, m->openUs, m->speedMs);
        const char *moveWhy = nullptr;
        if (!sCtrl->moveManualServo(*m, targetQ, spd, &moveWhy)) {
            sServer.send(409, "text/plain", moveWhy ? moveWhy : "not moved"); return;
        }
        sServer.send(200, "application/json", "{\"ok\":true}");
        return;
    }

    uint16_t idx = 0;
    if (!parseU16Arg(sServer.arg("index"), capabilities::kMaxIndex, idx)) {
        sServer.send(400, "text/plain", "invalid servo index"); return;
    }
    if (src == "amidala") {
        uint16_t pct = 0;
        if (!parseU16Arg(sServer.arg("pct"), 100, pct)) {
            sServer.send(400, "text/plain", "pct must be 0 to 100"); return;
        }
        if (idx >= sCtrl->params.getServoCount()) {
            sServer.send(404, "text/plain", "unknown servo channel"); return;
        }
        if (!servo_channels::isFree(servo_channels::build(), (int)idx)) {
            sServer.send(409, "text/plain", "channel is reserved by drive or dome"); return;
        }
        if (!sCtrl->moveLocalServo((uint8_t)idx, (uint8_t)pct)) {
            sServer.send(409, "text/plain", "couldn't move servo"); return;
        }
        sServer.send(200, "application/json", "{\"ok\":true}");
        return;
    }

    String board = sServer.arg("board");
    capi_hub::Hub &hub = sCtrl->capi();
    int bi = hub.find(board.c_str());
    if (bi >= 0) {
        const capi_servos::ServoItem *item = hub.servos((uint8_t)bi).findByIndex((uint8_t)idx);
        if (item && item->isManaged) {
            sServer.send(409, "text/plain", "managed servos can't be moved from here"); return;
        }
    }
    bool percent = sServer.hasArg("pct");
    uint16_t val = 0;
    if (percent) {
        if (!parseU16Arg(sServer.arg("pct"), 100, val)) {
            sServer.send(400, "text/plain", "pct must be 0 to 100"); return;
        }
    } else if (!parseU16Arg(sServer.arg("us"), 65535, val)) {
        sServer.send(400, "text/plain", "need pct or us"); return;
    }
    bool hasMs = sServer.hasArg("ms") && sServer.arg("ms").length() > 0;
    uint16_t ms = 0;
    if (hasMs && !parseU16Arg(sServer.arg("ms"), 65535, ms)) {
        sServer.send(400, "text/plain", "invalid speed ms"); return;
    }
    uint32_t seq = hub.queueServoMove(board.c_str(), (uint8_t)idx, percent, val, hasMs, ms, millis());
    sendServoSeqJson(seq, "board isn't ready or queue is full");
}

static void handleApiServosSet() {
    if (!sCtrl) { sServer.send(500, "text/plain", "not ready"); return; }
    uint16_t idx = 0;
    if (!parseU16Arg(sServer.arg("index"), capabilities::kMaxIndex, idx)) {
        sServer.send(400, "text/plain", "invalid servo index"); return;
    }
    capabilities::ServoField field;
    String fieldStr = sServer.arg("field");
    if (!capabilities::servoFieldFromName(capabilities::Span::of(fieldStr.c_str()), field)) {
        sServer.send(400, "text/plain", "unknown field"); return;
    }
    String valStr = sServer.arg("value");
    bool hasVal = false;
    uint16_t val = 0;
    if (field != capabilities::ServoField::kLabel && field != capabilities::ServoField::kGroup) {
        if (field == capabilities::ServoField::kAccel && valStr.length() == 0) {
            hasVal = false;
        } else {
            uint16_t maxV = (field == capabilities::ServoField::kAccel) ? 255 : 65535;
            if (!parseU16Arg(valStr, maxV, val)) {
                sServer.send(400, "text/plain", "invalid field value"); return;
            }
            hasVal = true;
        }
    }
    uint32_t seq = sCtrl->capi().queueServoSet(sServer.arg("board").c_str(), (uint8_t)idx, field,
                                               hasVal, val, valStr.c_str(), millis());
    sendServoSeqJson(seq, "invalid value or board isn't ready");
}

static void handleApiServosBoardOp(capabilities::Verb verb) {
    if (!sCtrl) { sServer.send(500, "text/plain", "not ready"); return; }
    if (verb == capabilities::Verb::kHome) {
        const char *why = servos_json::stopReason(sCtrl->motorLock());
        if (*why) { sServer.send(409, "text/plain", why); return; }
    }
    String board = sServer.arg("board");
    capi_hub::Hub &hub = sCtrl->capi();
    uint32_t now = millis();
    uint32_t seq = 0;
    if (verb == capabilities::Verb::kSave) {
        seq = hub.queueServoSave(board.c_str(), now);
    } else if (verb == capabilities::Verb::kHome) {
        seq = hub.queueServoHome(board.c_str(), now);
    } else if (verb == capabilities::Verb::kReset || verb == capabilities::Verb::kRelax) {
        uint8_t idx = capabilities::kAllItems;
        String idxStr = sServer.arg("index");
        if (idxStr.length() > 0 && idxStr != "*") {
            uint16_t v = 0;
            if (!parseU16Arg(idxStr, capabilities::kMaxIndex, v)) {
                sServer.send(400, "text/plain", "invalid servo index"); return;
            }
            idx = (uint8_t)v;
        }
        seq = verb == capabilities::Verb::kReset
            ? hub.queueServoReset(board.c_str(), idx, now)
            : hub.queueServoRelax(board.c_str(), idx, now);
    }
    sendServoSeqJson(seq, "board isn't ready or queue is full");
}

static void handleApiServosRefresh() {
    if (!sCtrl) { sServer.send(500, "text/plain", "not ready"); return; }
    if (!sCtrl->capi().requestServoList(sServer.arg("board").c_str(), millis())) {
        sServer.send(409, "text/plain", "board isn't reporting or has no SERVO capability");
        return;
    }
    sServer.send(200, "application/json", "{\"ok\":true}");
}

static void handleApiServosOverride() {
    if (!sCtrl) { sServer.send(500, "text/plain", "not ready"); return; }
    String board = sServer.arg("board");
    board.trim();
    uint16_t idx = 0;
    if (!board.length() || !parseU16Arg(sServer.arg("index"), 254, idx)) {
        sServer.send(400, "text/plain", "invalid board or servo index"); return;
    }
    servo_store::ServoStore &store = sCtrl->servoStore();
    if (sServer.arg("clear") == "1") {
        store.removeOverride(board.c_str(), (uint8_t)idx);
    } else {
        bool hasLabel = sServer.hasArg("label");
        bool hasGroup = sServer.hasArg("group");
        if (!hasLabel && !hasGroup) {
            sServer.send(400, "text/plain", "provide label, group, or clear=1"); return;
        }
        String labelStr = sServer.arg("label");
        String groupStr = sServer.arg("group");
        labelStr.trim();
        groupStr.trim();
        bool ok = true;
        if (hasLabel && hasGroup) {
            ok = store.setOverride(board.c_str(), (uint8_t)idx, groupStr.c_str(), labelStr.c_str());
        } else if (hasLabel) {
            ok = store.setOverrideField(board.c_str(), (uint8_t)idx, false, labelStr.c_str());
        } else {
            ok = store.setOverrideField(board.c_str(), (uint8_t)idx, true, groupStr.c_str());
        }
        if (!ok) {
            sServer.send(400, "text/plain", "invalid label or group override (or limit reached)"); return;
        }
    }
    if (!saveServoStore()) {
        sServer.send(500, "text/plain", "couldn't save /servos.txt"); return;
    }
    sServer.send(200, "application/json", "{\"ok\":true}");
}

static void handleApiServosManual() {
    if (!sCtrl) { sServer.send(500, "text/plain", "not ready"); return; }
    uint16_t id = 0;
    if (sServer.hasArg("id") && sServer.arg("id").length() > 0 && sServer.arg("id") != "0") {
        if (!parseU16Arg(sServer.arg("id"), 65535, id) || id == 0) {
            sServer.send(400, "text/plain", "invalid manual servo id"); return;
        }
    }
    servo_store::ManualServo m;
    memset(&m, 0, sizeof(m));
    String kindStr = sServer.arg("kind");
    kindStr.trim();
    if (!servo_store::kindFromName(kindStr.c_str(), m.kind)) {
        sServer.send(400, "text/plain", "kind must be maestro, wcb_maestro, bridge_maestro, or other"); return;
    }
    String board = sServer.arg("board");
    board.trim();
    if (board.length() > servo_store::maxBoardLen(m.kind)) {
        sServer.send(400, "text/plain", m.kind == servo_store::ManualKind::kBridgeMaestro
                                            ? "bridge label too long (32 characters at most)"
                                            : "board name too long"); return;
    }
    if (m.kind == servo_store::ManualKind::kBridgeMaestro && board.length() == 0) {
        sServer.send(400, "text/plain", "a Maestro behind a bridge needs the bridge's label"); return;
    }
    strncpy(m.board, board.c_str(), sizeof(m.board) - 1);

    String devStr = sServer.arg("device");
    devStr.trim();
    String chStr = sServer.arg("channel");
    chStr.trim();
    if (servo_store::isMaestroKind(m.kind)) {
        if (devStr.length() > 0) {
            uint16_t dev = 0;
            uint16_t maxDev = (m.kind == servo_store::ManualKind::kWcbMaestro) ? 9 : maestro::kMaxDevice;
            if (!parseU16Arg(devStr, maxDev, dev) ||
                (m.kind == servo_store::ManualKind::kWcbMaestro && dev < 1)) {
                sServer.send(400, "text/plain", "invalid Maestro device/number"); return;
            }
            m.hasDevice = true;
            m.device = (uint8_t)dev;
        } else if (m.kind == servo_store::ManualKind::kWcbMaestro) {
            sServer.send(400, "text/plain", "WCB Maestro number (1-9) is required"); return;
        }
        uint16_t ch = 0;
        if (!parseU16Arg(chStr, maestro::kMaxChannel, ch)) {
            sServer.send(400, "text/plain", "Maestro channel must be 0 to 23"); return;
        }
#if AMIDALA_HAS_CAN
        // A MaestroCAN on the bus has said how many channels its Maestro has.
        uint8_t channels = m.kind == servo_store::ManualKind::kBridgeMaestro
                               ? sCtrl->canBridges().maestroChannels(m.board) : 0;
        if (channels && ch >= channels) {
            String why = "the Maestro on " + board + " has channels 0 to " + String((unsigned)(channels - 1));
            sServer.send(400, "text/plain", why); return;
        }
#endif
        m.channelNum = (uint8_t)ch;
    } else {
        if (!chStr.length() || chStr.length() > servo_store::kMaxChannelLen) {
            sServer.send(400, "text/plain", "channel name must be 1 to 16 characters"); return;
        }
        strncpy(m.channel, chStr.c_str(), sizeof(m.channel) - 1);
    }

    String grp = sServer.arg("group");
    grp.trim();
    String lbl = sServer.arg("label");
    lbl.trim();
    if (grp.length() > servo_store::kMaxGroupLen || !lbl.length() || lbl.length() > servo_store::kMaxLabelLen) {
        sServer.send(400, "text/plain", "invalid label or group"); return;
    }
    strncpy(m.group, grp.c_str(), sizeof(m.group) - 1);
    strncpy(m.label, lbl.c_str(), sizeof(m.label) - 1);

    if (!parseU16Arg(sServer.arg("closed"), servo_store::kMaxPulseUs, m.closedUs) ||
        !parseU16Arg(sServer.arg("open"), servo_store::kMaxPulseUs, m.openUs) ||
        !parseU16Arg(sServer.arg("speed"), 65535, m.speedMs)) {
        sServer.send(400, "text/plain", "invalid closed, open, or speed value"); return;
    }

    servo_store::ServoStore &store = sCtrl->servoStore();
    if (id == 0) {
        uint16_t newId = store.addManual(m);
        if (newId == 0) {
            sServer.send(409, "text/plain", "couldn't add servo (check fields or limit reached)"); return;
        }
        id = newId;
    } else {
        if (!store.findManual(id)) {
            sServer.send(404, "text/plain", "manual servo not found"); return;
        }
        if (!store.updateManual(id, m)) {
            sServer.send(400, "text/plain", "invalid servo values"); return;
        }
    }
    if (!saveServoStore()) {
        sServer.send(500, "text/plain", "couldn't save /servos.txt"); return;
    }
    sServer.send(200, "application/json", "{\"ok\":true,\"id\":" + String((unsigned)id) + "}");
}

static void handleApiServosManualDelete() {
    if (!sCtrl) { sServer.send(500, "text/plain", "not ready"); return; }
    uint16_t id = 0;
    if (!parseU16Arg(sServer.arg("id"), 65535, id) || id == 0) {
        sServer.send(400, "text/plain", "invalid manual servo id"); return;
    }
    if (!sCtrl->servoStore().removeManual(id)) {
        sServer.send(404, "text/plain", "manual servo not found"); return;
    }
    if (!saveServoStore()) {
        sServer.send(500, "text/plain", "couldn't save /servos.txt"); return;
    }
    sServer.send(200, "application/json", "{\"ok\":true}");
}

static void handleApiServosGroup() {
    if (!sCtrl) { sServer.send(500, "text/plain", "not ready"); return; }
    String name = sServer.arg("name");
    name.trim();
    String members = sServer.arg("members");
    members.trim();
    String replace = sServer.arg("replace");
    replace.trim();
    if (!servo_store::isValidGroupName(name.c_str())) {
        sServer.send(400, "text/plain", "invalid group name (1-28 chars, no | , \" \\)"); return;
    }
    servo_store::NamedGroup g;
    servo_store::detail::copyStr(g.name, sizeof(g.name), name.c_str());
    if (!servo_store::ServoStore::parseMemberList(members.c_str(), g.members,
                                                  servo_store::kMaxGroupMembers, g.memberCount)) {
        sServer.send(400, "text/plain", "invalid member list"); return;
    }
    if (!servo_store::ServoStore::validateGroup(g)) {
        sServer.send(400, "text/plain", "invalid servo group"); return;
    }
    servo_store::ServoStore &store = sCtrl->servoStore();
    bool ok = replace.length() > 0
        ? store.renameAndUpsertGroup(replace.c_str(), g)
        : store.upsertGroup(g);
    if (!ok) {
        sServer.send(409, "text/plain", "couldn't save group (name conflict or limit reached)"); return;
    }
    if (!saveServoStore()) {
        sServer.send(500, "text/plain", "couldn't save /servos.txt"); return;
    }
    sServer.send(200, "application/json", "{\"ok\":true}");
}

static void handleApiServosGroupDelete() {
    if (!sCtrl) { sServer.send(500, "text/plain", "not ready"); return; }
    String name = sServer.arg("name");
    name.trim();
    if (!name.length()) {
        sServer.send(400, "text/plain", "group name required"); return;
    }
    if (!sCtrl->servoStore().removeGroup(name.c_str())) {
        sServer.send(404, "text/plain", "servo group not found"); return;
    }
    if (!saveServoStore()) {
        sServer.send(500, "text/plain", "couldn't save /servos.txt"); return;
    }
    sServer.send(200, "application/json", "{\"ok\":true}");
}

// GET /api/sounds: the sound library (sound_json.h). POST rescans the card
// first, after sounds are added or removed.
static void handleApiSounds() {
    if (!sCtrl) { sServer.send(500, "application/json", "{}"); return; }
#if AMIDALA_HAS_NATIVE_AUDIO
    if (sServer.method() == HTTP_POST) sCtrl->rescanSounds();
    sServer.send(200, "application/json", buildSoundsJson(&sCtrl->sounds()));
#else
    sServer.send(200, "application/json", buildSoundsJson(nullptr));
#endif
}

// POST /api/sounds/play?ref=happy/chirp (a name, folder/name or a folder for
// a random one) plays a library sound now, stopping what's playing; POST
// /api/sounds/stop stops it. For trying sounds on the Audio page.
static void handleApiSoundPlay(bool play) {
    if (!sCtrl) { sServer.send(500, "text/plain", "no controller"); return; }
#if AMIDALA_HAS_NATIVE_AUDIO
    NativeAudio *native = sCtrl->fAudio.native();
    if (!native) {
        sServer.send(409, "text/plain", "Choose Amidala's own player as the audio board first.");
        return;
    }
    if (!play) {
        native->stop();
        sServer.send(200, "text/plain", "OK");
        return;
    }
    switch (native->play(sServer.arg("ref").c_str(), true)) {
    case NativeAudio::kPlaying: sServer.send(200, "text/plain", "OK"); return;
    case NativeAudio::kNotFound: sServer.send(404, "text/plain", "No sound by that name: rescan the card?"); return;
    default: sServer.send(500, "text/plain", "The player couldn't play that file."); return;
    }
#else
    (void)play;
    sServer.send(409, "text/plain", "This board has no audio output of its own.");
#endif
}

#if AMIDALA_HAS_NATIVE_AUDIO
// The SD card, as uploading and organizing sounds use it (sound_fs.h).
class SdSoundFs : public SoundFs {
public:
    bool exists(const char *p) override { return SD.exists(p); }
    bool mkdir(const char *p) override { return SD.mkdir(p); }
    bool rmdir(const char *p) override { return SD.rmdir(p); }
    bool openWrite(const char *p) override {
        if (fFile) fFile.close();
        fFile = SD.open(p, FILE_WRITE);
        return (bool)fFile;
    }
    size_t write(const uint8_t *d, size_t n) override { return fFile.write(d, n); }
    void close() override {
        if (fFile) fFile.close();
    }
    bool remove(const char *p) override { return SD.remove(p); }
    bool rename(const char *from, const char *to) override { return SD.rename(from, to); }

private:
    File fFile;
};

// POST /api/sounds/upload?folder=happy[&replace=1] (a file upload): puts an
// MP3 or WAV in /sounds or one of its folders. The upload handler writes the
// chunks; handleApiSoundUploadPost() answers with the new list, or why not.
static SdSoundFs sSoundFs;
static SoundUpload sSoundUpload;
static bool sSoundGot = false;
static const char *sSoundWhy = nullptr;

static void handleApiSoundUploadChunk() {
    if (!sCtrl) return;
    HTTPUpload &upload = sServer.upload();
    loop_watchdog::feed();  // the whole upload is read inside one loop() pass
    if (upload.status == UPLOAD_FILE_START) {
        sSoundGot = true;
        // The upload holds up loop() for as long as it takes, so not while
        // the droid moves (or anything else that stops a restart).
        if ((sSoundWhy = sCtrl->restartBlocked())) return;
        // The sound playing may be the one being replaced.
        if (NativeAudio *native = sCtrl->fAudio.native()) native->stop();
        sSoundWhy = sSoundUpload.begin(sSoundFs, sCtrl->sounds(), sServer.arg("folder").c_str(),
                                       upload.filename.c_str(), sServer.arg("replace") == "1");
    } else if (upload.status == UPLOAD_FILE_WRITE) {
        if (!sSoundWhy) sSoundUpload.write(upload.buf, upload.currentSize);
    } else if (upload.status == UPLOAD_FILE_END) {
        if (!sSoundWhy) sSoundWhy = sSoundUpload.end();
    } else if (upload.status == UPLOAD_FILE_ABORTED) {
        if (!sSoundWhy) sSoundUpload.abort();
        sSoundGot = false;
        sSoundWhy = nullptr;
    }
#if AMIDALA_HAS_CAN
    sCtrl->serviceCan();  // keep the node on the bus through a long upload
#endif
}

static void handleApiSoundUploadPost() {
    if (!sCtrl) { sServer.send(500, "text/plain", "no controller"); return; }
    if (!sSoundGot) {
        sServer.send(400, "text/plain", "No file came.");
    } else if (sSoundWhy) {
        monAppend((String("Sounds: upload refused: ") + sSoundWhy).c_str(), 'i');
        sServer.send(409, "text/plain", sSoundWhy);
    } else {
        monAppend((String("Sounds: uploaded ") + sSoundUpload.dest()).c_str(), 'i');
        sCtrl->rescanSounds();
        sServer.send(200, "application/json", buildSoundsJson(&sCtrl->sounds()));
    }
    sSoundGot = false;
    sSoundWhy = nullptr;
}

// POST /api/sounds/folder?name=mad makes an empty folder;
// /api/sounds/folder/delete?name=mad takes away an empty one; and
// /api/sounds/move?ref=beep&to=sad moves a sound ("" for the top of
// /sounds). Each answers with the new list, or 409 and why not. Quick (a
// mkdir or rename), so none holds up loop() for long.
enum class SoundOp : uint8_t { kMakeFolder, kRemoveFolder, kMove };

static void handleApiSoundOrganize(SoundOp op) {
    if (!sCtrl) { sServer.send(500, "text/plain", "no controller"); return; }
    // The sound playing may be the file that moves.
    if (op == SoundOp::kMove)
        if (NativeAudio *native = sCtrl->fAudio.native()) native->stop();
    SoundLibrary &lib = sCtrl->editSounds();
    const char *why = nullptr;
    switch (op) {
    case SoundOp::kMakeFolder: why = sound_organize::makeFolder(sSoundFs, lib, sServer.arg("name").c_str()); break;
    case SoundOp::kRemoveFolder: why = sound_organize::removeFolder(sSoundFs, lib, sServer.arg("name").c_str()); break;
    case SoundOp::kMove:
        why = sound_organize::move(sSoundFs, lib, sServer.arg("ref").c_str(), sServer.arg("to").c_str());
        break;
    }
    if (why) {
        sServer.send(409, "text/plain", why);
        return;
    }
    sServer.send(200, "application/json", buildSoundsJson(&lib));
}
#endif

#if AMIDALA_HAS_NATIVE_AUDIO
// GET /api/sounds/file?ref=happy/chirp streams an exact sound library file
// for browser waveform decoding and preview-only playback (#352).
static void handleApiSoundFile() {
    if (!sCtrl) { sServer.send(500, "text/plain", "no controller"); return; }
    String ref = sServer.arg("ref");
    if (ref.isEmpty()) { sServer.send(400, "text/plain", "missing ref"); return; }
    const SoundLibrary &lib = sCtrl->sounds();
    String folder = "", name = ref;
    int slash = ref.indexOf('/');
    if (slash >= 0) {
        if (ref.indexOf('/', slash + 1) >= 0) {
            sServer.send(400, "text/plain", "invalid ref");
            return;
        }
        folder = ref.substring(0, slash);
        name = ref.substring(slash + 1);
    }
    int idx = lib.indexOf(folder.c_str(), name.c_str());
    if (idx < 0) { sServer.send(404, "text/plain", "sound not found"); return; }
    char path[SoundLibrary::kMaxPathLen];
    if (!lib.path((uint16_t)idx, path, sizeof(path))) {
        sServer.send(500, "text/plain", "invalid sound path");
        return;
    }
    File f = SD.open(path, "r");
    if (!f) { sServer.send(404, "text/plain", "file not found"); return; }
    const char *mime = (lib.at((uint16_t)idx).format == SoundFormat::kWav) ? "audio/wav" : "audio/mpeg";
    streamFileFed(f, mime);
    f.close();
}
#endif

// ---- Timeline sequences (/sequences.txt, #351/#353) -------------------------

static void handleApiSequencesGet() {
    if (!sCtrl) { sServer.send(500, "application/json", "{}"); return; }
    const uint32_t now = millis();
    const char *why = servos_json::stopReason(sCtrl->motorLock());
    const bool running = sCtrl->isSequenceRunning();
    const sequence_runner::Runner &r = sCtrl->sequenceRunner();
    sServer.send(200, "application/json",
                 sCtrl->sequenceStore().buildIndexJson(running, running ? r.activeName() : "",
                                                       r.elapsedMs(now), r.totalMs(), why));
}

static void handleApiSequencesOneGet() {
    if (!sCtrl) { sServer.send(500, "application/json", "{}"); return; }
    String name = sServer.arg("name");
    if (name.isEmpty()) { sServer.send(400, "text/plain", "missing name"); return; }
    const sequence_store::Sequence *seq = sCtrl->sequenceStore().findByName(name.c_str());
    if (!seq) { sServer.send(404, "text/plain", "sequence not found"); return; }
    sServer.send(200, "application/json", sequence_store::SequenceStore::buildOneJson(*seq));
}

static void handleApiSequencesOnePost() {
    if (!sCtrl) { sServer.send(500, "text/plain", "no controller"); return; }
    if (!sServer.hasArg("plain")) { sServer.send(400, "text/plain", "no body"); return; }
    String body = sServer.arg("plain");
    sequence_store::Sequence seq;
    if (!sequence_store::SequenceStore::parseSingleSequence(body.c_str(), body.length(), seq)) {
        sServer.send(400, "text/plain", "invalid sequence");
        return;
    }
    String replaceName = sServer.arg("replace");
    if (!sCtrl->sequenceStore().upsert(seq, replaceName.isEmpty() ? nullptr : replaceName.c_str())) {
        sServer.send(409, "text/plain", "couldn't save sequence (limit reached or name exists)");
        return;
    }
    if (!saveSequenceStore()) {
        loadSequenceStore();
        sServer.send(500, "text/plain", "failed to write sequences.txt");
        return;
    }
    monAppend("SEQUENCES: saved sequence", 'i');
    sServer.send(200, "application/json", "{\"ok\":true}");
}

static void handleApiSequencesOneDelete() {
    if (!sCtrl) { sServer.send(500, "text/plain", "no controller"); return; }
    String name = sServer.arg("name");
    if (name.isEmpty()) { sServer.send(400, "text/plain", "missing name"); return; }
    if (!sCtrl->sequenceStore().removeByName(name.c_str())) {
        sServer.send(404, "text/plain", "sequence not found");
        return;
    }
    if (!saveSequenceStore()) {
        loadSequenceStore();
        sServer.send(500, "text/plain", "failed to write sequences.txt");
        return;
    }
    monAppend("SEQUENCES: deleted sequence", 'i');
    sServer.send(200, "application/json", "{\"ok\":true}");
}

static void handleApiSequencesPost() {
    if (!sCtrl) { sServer.send(500, "text/plain", "no controller"); return; }
    if (!sServer.hasArg("plain")) { sServer.send(400, "text/plain", "no body"); return; }
    String body = sServer.arg("plain");
    std::unique_ptr<config_restore::Report> rep(new (std::nothrow) config_restore::Report());
    if (!rep) { sServer.send(503, "text/plain", "out of memory"); return; }
    sequence_store::SequenceStore::checkTextInto(body.c_str(), body.length(), *rep);
    if (rep->tooBig || rep->outOfMemory || rep->problemCount > 0) {
        int code = rep->tooBig ? 413 : rep->outOfMemory ? 503 : 400;
        sServer.send(code, "application/json", config_restore::buildReportJson(*rep));
        return;
    }
    if (rep->settings == 0) {
        if (SD.exists(config_restore::kSequencesPaths.live)) {
            SD.remove(config_restore::kSequencesPaths.live);
        }
        sCtrl->sequenceStore().clear();
        sServer.send(200, "application/json", "{\"ok\":true}");
        return;
    }
    SdConfigFs fs;
    config_restore::Result res = config_restore::install(fs, config_restore::kSequencesPaths,
                                                         body.c_str(), body.length());
    if (res != config_restore::Result::kOk) {
        sServer.send(500, "text/plain", config_restore::resultText(res));
        return;
    }
    loadSequenceStore();
    monAppend("SEQUENCES: saved /sequences.txt", 'i');
    sServer.send(200, "application/json", "{\"ok\":true}");
}

static void handleApiSequencesRun() {
    if (!sCtrl) { sServer.send(500, "text/plain", "no controller"); return; }
    const char *why = servos_json::stopReason(sCtrl->motorLock());
    if (*why) { sServer.send(409, "text/plain", why); return; }
    String name = sServer.arg("name");
    if (name.isEmpty()) { sServer.send(400, "text/plain", "missing name"); return; }
    if (!sCtrl->sequenceStore().findByName(name.c_str())) {
        sServer.send(404, "text/plain", "sequence not found");
        return;
    }
    if (!sCtrl->startSequence(name.c_str())) {
        sServer.send(409, "text/plain", "couldn't start sequence (empty or stopped)");
        return;
    }
    sServer.send(200, "application/json", "{\"ok\":true}");
}

static void handleApiSequencesPreview() {
    if (!sCtrl) { sServer.send(500, "text/plain", "no controller"); return; }
    const char *why = servos_json::stopReason(sCtrl->motorLock());
    if (*why) { sServer.send(409, "text/plain", why); return; }
    if (!sServer.hasArg("plain")) { sServer.send(400, "text/plain", "no body"); return; }
    String body = sServer.arg("plain");
    sequence_store::Sequence *seq = new (std::nothrow) sequence_store::Sequence();
    if (!seq) { sServer.send(503, "text/plain", "out of memory"); return; }
    bool parsed = sequence_store::SequenceStore::parseSingleSequence(body.c_str(), body.length(), *seq);
    if (!parsed || seq->eventCount == 0) {
        delete seq;
        sServer.send(400, "text/plain", "invalid or empty preview sequence");
        return;
    }
    uint32_t seed = 0;
    if (sServer.hasArg("seed")) {
        seed = (uint32_t)strtoul(sServer.arg("seed").c_str(), nullptr, 10);
    }
    bool started = sCtrl->startPreviewSequence(*seq, seed);
    delete seq;
    if (!started) {
        sServer.send(409, "text/plain", "couldn't start preview");
        return;
    }
    sServer.send(200, "application/json", "{\"ok\":true}");
}

static void handleApiSequencesStop() {
    if (!sCtrl) { sServer.send(500, "text/plain", "no controller"); return; }
    sCtrl->stopSequence();
    sServer.send(200, "application/json", "{\"ok\":true}");
}

static void handleApiSequencesStatus() {
    if (!sCtrl) { sServer.send(500, "application/json", "{}"); return; }
    const char *why = servos_json::stopReason(sCtrl->motorLock());
    sServer.send(200, "application/json",
                 sCtrl->sequenceRunner().buildStatusJson(millis(), *why != '\0', why));
}

void registerWebMediaRoutes() {
    sServer.on("/api/servos",         HTTP_GET,  handleApiServos);
    sServer.on("/api/servos/move",    HTTP_POST, handleApiServosMove);
    sServer.on("/api/servos/set",     HTTP_POST, handleApiServosSet);
    sServer.on("/api/servos/save",    HTTP_POST, []() { handleApiServosBoardOp(capabilities::Verb::kSave); });
    sServer.on("/api/servos/reset",   HTTP_POST, []() { handleApiServosBoardOp(capabilities::Verb::kReset); });
    sServer.on("/api/servos/home",    HTTP_POST, []() { handleApiServosBoardOp(capabilities::Verb::kHome); });
    sServer.on("/api/servos/relax",   HTTP_POST, []() { handleApiServosBoardOp(capabilities::Verb::kRelax); });
    sServer.on("/api/servos/refresh", HTTP_POST, handleApiServosRefresh);
    sServer.on("/api/servos/override", HTTP_POST, handleApiServosOverride);
    sServer.on("/api/servos/manual", HTTP_POST, handleApiServosManual);
    sServer.on("/api/servos/manual/delete", HTTP_POST, handleApiServosManualDelete);
    sServer.on("/api/servos/group", HTTP_POST, handleApiServosGroup);
    sServer.on("/api/servos/group/delete", HTTP_POST, handleApiServosGroupDelete);
    sServer.on("/api/sequences",          HTTP_GET,    handleApiSequencesGet);
    sServer.on("/api/sequences",          HTTP_POST,   handleApiSequencesPost);
    sServer.on("/api/sequences/one",      HTTP_GET,    handleApiSequencesOneGet);
    sServer.on("/api/sequences/one",      HTTP_POST,   handleApiSequencesOnePost);
    sServer.on("/api/sequences/one",      HTTP_DELETE, handleApiSequencesOneDelete);
    sServer.on("/api/sequences/delete",   HTTP_POST,   handleApiSequencesOneDelete);
    sServer.on("/api/sequences/run",      HTTP_POST,   handleApiSequencesRun);
    sServer.on("/api/sequences/preview",  HTTP_POST,   handleApiSequencesPreview);
    sServer.on("/api/sequences/stop",     HTTP_POST,   handleApiSequencesStop);
    sServer.on("/api/sequences/status",   HTTP_GET,    handleApiSequencesStatus);
    sServer.on("/api/sounds", HTTP_GET,  handleApiSounds);
    sServer.on("/api/sounds", HTTP_POST, handleApiSounds);
    sServer.on("/api/sounds/play", HTTP_POST, []() { handleApiSoundPlay(true); });
    sServer.on("/api/sounds/stop", HTTP_POST, []() { handleApiSoundPlay(false); });
#if AMIDALA_HAS_NATIVE_AUDIO
    sServer.on("/api/sounds/file", HTTP_GET, handleApiSoundFile);
    sServer.on("/api/sounds/upload", HTTP_POST, handleApiSoundUploadPost, handleApiSoundUploadChunk);
    sServer.on("/api/sounds/folder", HTTP_POST, []() { handleApiSoundOrganize(SoundOp::kMakeFolder); });
    sServer.on("/api/sounds/folder/delete", HTTP_POST, []() { handleApiSoundOrganize(SoundOp::kRemoveFolder); });
    sServer.on("/api/sounds/move", HTTP_POST, []() { handleApiSoundOrganize(SoundOp::kMove); });
#endif
}

#endif  // !UNIT_TEST
