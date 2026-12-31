#include "config/serial_labels.h"
#include "wifi_ap_internal.h"
#include "can/wcan_key_store.h"
#include "esp_random.h"

#ifndef UNIT_TEST

// ---- DroidPowerSense boards (Power page) -------------------------------------

#if AMIDALA_HAS_CAN
static const char *wcanRoleName(const wireless_can::PeerInfo &p) {
    if (!p.hasRole) return "";
    switch (p.role) {
        case wireless_can::Role::Gateway: return "gateway";
        case wireless_can::Role::AirNode: return "node";
        case wireless_can::Role::Monitor: return "monitor";
    }
    return "";
}

// The air as it is now (wireless_can_plan.h, WirelessCan), for the page.
static void fillWirelessLive(NetworkInfo::Wireless &w) {
    const wcan::Plan &plan = sCtrl->wcanPlan();
    const wireless_can::WirelessCan &air = sCtrl->wcan();
    w.hold = plan.air || !sCtrl->params.wcanenable ? "" : wcan::holdText(plan.hold);
    switch (air.state()) {
        case wireless_can::WirelessCan::State::kRunning: w.state = "running"; break;
        case wireless_can::WirelessCan::State::kRecovering: w.state = "recovering"; break;
        case wireless_can::WirelessCan::State::kFailed: w.state = "failed"; break;
        default: w.state = "off"; break;
    }
    w.error = sCtrl->wcanErrorText();
    if (air.state() != wireless_can::WirelessCan::State::kRunning &&
        air.state() != wireless_can::WirelessCan::State::kRecovering) return;
    air.macInUse(w.mac);
    wireless_can::Stats st;
    if (!air.stats(st)) return;
    w.haveStats = true;
    w.toAir = st.link.air.framesToAir;
    w.fromAir = st.link.air.framesFromAir;
    w.txFailed = st.link.air.airTxFailed;
    w.rejected = st.link.air.packetsRejected;
    w.dropped = st.link.air.airQueueDropped + st.link.air.framesNoPeer + st.link.wireTxDropped +
                st.packetQueueDropped + st.nodeRxDropped;
    w.refused = st.nodeTxRefused;
    w.loopSuspect = st.link.loopSuspect;
    w.stackFree = st.taskStackFreeMin;
    w.peerCount = 0;
    for (uint8_t i = 0; i < st.link.peerCount && i < NetworkInfo::Wireless::kMaxPeers; i++) {
        const wireless_can::PeerInfo &p = st.link.peers[i];
        NetworkInfo::Wireless::Peer &o = w.peers[w.peerCount++];
        memcpy(o.mac, p.mac.b, 6);
        o.role = wcanRoleName(p);
        o.node = p.nodeId;
        o.rssi = p.rssiDbm;
        o.online = p.online;
        o.heardMs = p.lastHeardMs;
        o.lost = p.stats.packetsLost;
    }
}
#endif

// GET /api/network: CAN settings, the bus and the nodes on it
// (network_json.h). The settings are saved through /api/config.
static void handleApiNetwork() {
    if (!sCtrl) { sServer.send(500, "application/json", "{}"); return; }
#if AMIDALA_HAS_CAN
    NetworkInfo info;
    info.enabled = sCtrl->params.can;
    info.nodeId = sCtrl->params.cannode;
    info.busState = sCtrl->canStateName();
    const punder_can::BusStats bus = sCtrl->canBusStats();
    info.bus = &bus;
    info.update = &sCtrl->canUpdate();
    info.safety = &sCtrl->canSafety();
    info.routes = sCtrl->params.canRoutes;
    info.bridges = &sCtrl->canBridges();
    info.bridgeSender = &sCtrl->canBridgeSender();
    info.wireless.enabled = sCtrl->params.wcanenable;
    info.wireless.mode = sCtrl->params.wcanmode;
    info.wireless.net = sCtrl->params.wcannet;
    info.wireless.keySet = sCtrl->params.wcankeyset;
    info.wireless.wcb = sCtrl->params.wcbenable;
    info.wireless.wcbRunning = sCtrl->fWCB.isRunning();
    fillWirelessLive(info.wireless);
    sServer.send(200, "application/json", buildNetworkJson(sCtrl->canNode(), info));
#else
    sServer.send(200, "application/json", "{\"available\":false}");
#endif
}

// GET /api/capi: the daughter boards the Capabilities API knows
// (capi_hub.h): found by a roll call, or registered.
static void handleApiCapi() {
    if (!sCtrl) { sServer.send(500, "application/json", "{}"); return; }
    String json;
    json.reserve(1024);
    sCtrl->capi().appendJson(json);
    sServer.send(200, "application/json", json);
}

// GET /api/capi/commands: commands declared by registered CAPI boards (#368).
static void handleApiCapiCommands() {
    if (!sCtrl) { sServer.send(500, "application/json", "{\"boards\":[]}"); return; }
    String json;
    json.reserve(4096);
    json += "{\"boards\":";
    sCtrl->capi().appendCommandsBoardsJson(json);
    json += '}';
    sServer.send(200, "application/json", json);
}

// POST /api/capi/find: starts a roll call on the main port and the mesh.
static void handleApiCapiFind() {
    if (!sCtrl) { sServer.send(500, "text/plain", "not ready"); return; }
    if (!sCtrl->capi().startRollCall(millis())) {
        sServer.send(409, "text/plain", "already looking");
        return;
    }
    monAppend("CAPI: looking for boards", 'i');
    sServer.send(200, "text/plain", "OK");
}

// POST /api/capi/register|forget|reread|ping?id=ID
enum class CapiOp { kRegister, kForget, kReread, kPing };
static void handleApiCapiBoard(CapiOp op) {
    if (!sCtrl) { sServer.send(500, "text/plain", "not ready"); return; }
    String id = sServer.arg("id");
    capi_hub::Hub &hub = sCtrl->capi();
    bool ok = op == CapiOp::kRegister ? hub.registerBoard(id.c_str(), millis())
            : op == CapiOp::kForget   ? hub.forgetBoard(id.c_str())
            : op == CapiOp::kPing     ? hub.pingBoard(id.c_str(), millis())
                                      : hub.reread(id.c_str(), millis());
    if (!ok) {
        const char *msg = op == CapiOp::kRegister ? "no board with that id"
                        : op == CapiOp::kPing     ? "board isn't registered or has a duplicate ID"
                                                  : "that board isn't registered";
        sServer.send(404, "text/plain", msg);
        return;
    }
    sServer.send(200, "text/plain", "OK");
}

// POST /api/capi/wifiap?id=ID&on=1|0 (or true|false)
static void handleApiCapiWifiAp() {
    if (!sCtrl) { sServer.send(500, "text/plain", "not ready"); return; }
    String id = sServer.arg("id");
    String onStr = sServer.arg("on");
    bool on = false;
    if (onStr == "1" || onStr == "true") on = true;
    else if (onStr == "0" || onStr == "false") on = false;
    else {
        sServer.send(400, "text/plain", "on must be 1 or 0");
        return;
    }
    if (!sCtrl->capi().setWifiAp(id.c_str(), on, millis())) {
        sServer.send(409, "text/plain", "board doesn't support Wi-Fi AP control or isn't ready");
        return;
    }
    sServer.send(200, "text/plain", "OK");
}

// POST /api/capi/sys?id=ID&op=save|reset|reboot|stop
static void handleApiCapiSys() {
    if (!sCtrl) { sServer.send(500, "text/plain", "not ready"); return; }
    String id = sServer.arg("id");
    String op = sServer.arg("op");
    capabilities::Verb verb;
    if (op == "save") verb = capabilities::Verb::kSave;
    else if (op == "reset") verb = capabilities::Verb::kReset;
    else if (op == "reboot") verb = capabilities::Verb::kReboot;
    else if (op == "stop") verb = capabilities::Verb::kStop;
    else {
        sServer.send(400, "text/plain", "unknown system command");
        return;
    }
    if (!sCtrl->capi().queueSysOp(id.c_str(), verb, millis())) {
        sServer.send(409, "text/plain", "board doesn't support system commands or isn't ready");
        return;
    }
    sServer.send(200, "text/plain", "OK");
}

// ---- CAPI Axes (AXIS v1) ----

static bool parseU16ArgAxis(const String &s, uint16_t maxVal, uint16_t &out) {
    if (!s.length()) return false;
    uint32_t v = 0;
    for (size_t i = 0; i < s.length(); i++) {
        char c = s[i];
        if (c < '0' || c > '9') return false;
        v = v * 10u + (uint32_t)(c - '0');
        if (v > maxVal) return false;
    }
    out = (uint16_t)v;
    return true;
}

static bool parseI32ArgAxis(const String &s, int32_t minVal, int32_t maxVal, int32_t &out) {
    if (!s.length()) return false;
    size_t i = 0;
    bool neg = false;
    if (s[0] == '-') { neg = true; i = 1; }
    else if (s[0] == '+') { i = 1; }
    if (i >= s.length()) return false;
    uint64_t mag = 0;
    uint64_t limit = neg ? 2147483648ULL : 2147483647ULL;
    for (; i < s.length(); i++) {
        char c = s[i];
        if (c < '0' || c > '9') return false;
        mag = mag * 10ULL + (uint64_t)(c - '0');
        if (mag > limit) return false;
    }
    int32_t val = neg ? (mag == 2147483648ULL ? INT32_MIN : -(int32_t)mag) : (int32_t)mag;
    if (val < minVal || val > maxVal) return false;
    out = val;
    return true;
}

static void sendAxisSeqJson(uint32_t seq, const char *errMsg) {
    if (seq == 0) {
        sServer.send(409, "text/plain", errMsg);
        return;
    }
    String j = "{\"ok\":true,\"seq\":";
    j += String((unsigned long)seq);
    j += '}';
    sServer.send(200, "application/json", j);
}

static void handleApiAxes() {
    if (!sCtrl) { sServer.send(500, "application/json", "{\"boards\":[]}"); return; }
    const char *why = servos_json::stopReason(sCtrl->motorLock());
    String json;
    json.reserve(2048);
    json += "{\"stopped\":";
    json += (*why != '\0') ? "true" : "false";
    json += ",\"stop_reason\":";
    json_text::appendString(json, why);
    json += ",\"boards\":";
    sCtrl->capi().appendAxesBoardsJson(json);
    json += '}';
    sServer.send(200, "application/json", json);
}

static void handleApiAxesMove(bool relative) {
    if (!sCtrl) { sServer.send(500, "text/plain", "not ready"); return; }
    const char *why = servos_json::stopReason(sCtrl->motorLock());
    if (*why) { sServer.send(409, "text/plain", why); return; }
    String board = sServer.arg("board");
    uint16_t idx = 0;
    if (!parseU16ArgAxis(sServer.arg("index"), capabilities::kMaxIndex, idx)) {
        sServer.send(400, "text/plain", "invalid axis index"); return;
    }
    int32_t val = 0;
    String valArg = relative ? sServer.arg("delta") : sServer.arg("target");
    if (!parseI32ArgAxis(valArg, INT32_MIN, INT32_MAX, val)) {
        sServer.send(400, "text/plain", relative ? "invalid delta" : "invalid target"); return;
    }
    bool hasSpeed = sServer.hasArg("speed") && sServer.arg("speed").length() > 0;
    uint16_t speed = 0;
    if (hasSpeed && !parseU16ArgAxis(sServer.arg("speed"), 100, speed)) {
        sServer.send(400, "text/plain", "speed must be 0 to 100"); return;
    }
    uint32_t seq = relative
        ? sCtrl->capi().queueAxisRel(board.c_str(), (uint8_t)idx, val, hasSpeed, (uint8_t)speed, millis())
        : sCtrl->capi().queueAxisMove(board.c_str(), (uint8_t)idx, val, hasSpeed, (uint8_t)speed, millis());
    sendAxisSeqJson(seq, "board isn't ready or queue is full");
}

static void handleApiAxesVel() {
    if (!sCtrl) { sServer.send(500, "text/plain", "not ready"); return; }
    String board = sServer.arg("board");
    uint16_t idx = 0;
    if (!parseU16ArgAxis(sServer.arg("index"), capabilities::kMaxIndex, idx)) {
        sServer.send(400, "text/plain", "invalid axis index"); return;
    }
    int32_t speed = 0;
    if (!parseI32ArgAxis(sServer.arg("speed"), -100, 100, speed)) {
        sServer.send(400, "text/plain", "speed must be -100 to 100"); return;
    }
    if (speed != 0) {
        const char *why = servos_json::stopReason(sCtrl->motorLock());
        if (*why) { sServer.send(409, "text/plain", why); return; }
    }
    uint32_t seq = sCtrl->capi().queueAxisVel(board.c_str(), (uint8_t)idx, (int8_t)speed, millis());
    sendAxisSeqJson(seq, "board isn't ready or queue is full");
}

static void handleApiAxesHomeOrStop(bool isHome) {
    if (!sCtrl) { sServer.send(500, "text/plain", "not ready"); return; }
    if (isHome) {
        const char *why = servos_json::stopReason(sCtrl->motorLock());
        if (*why) { sServer.send(409, "text/plain", why); return; }
    }
    String board = sServer.arg("board");
    uint8_t idx = capabilities::kAllItems;
    String idxStr = sServer.arg("index");
    if (idxStr.length() > 0 && idxStr != "*") {
        uint16_t v = 0;
        if (!parseU16ArgAxis(idxStr, capabilities::kMaxIndex, v)) {
            sServer.send(400, "text/plain", "invalid axis index"); return;
        }
        idx = (uint8_t)v;
    }
    uint32_t seq = isHome
        ? sCtrl->capi().queueAxisHome(board.c_str(), idx, millis())
        : sCtrl->capi().queueAxisStop(board.c_str(), idx, millis());
    sendAxisSeqJson(seq, "board isn't ready or queue is full");
}

static void handleApiAxesRefresh() {
    if (!sCtrl) { sServer.send(500, "text/plain", "not ready"); return; }
    if (!sCtrl->capi().requestAxisList(sServer.arg("board").c_str(), millis())) {
        sServer.send(409, "text/plain", "board isn't ready"); return;
    }
    sServer.send(200, "application/json", "{\"ok\":true}");
}

// ---- CAPI Lights (LIGHT v1) ----

static bool parseLightIndexArg(const String &s, bool allowWildcard, uint8_t &out) {
    if (allowWildcard && (s.length() == 0 || s == "*")) {
        out = capabilities::kAllItems;
        return true;
    }
    uint16_t v = 0;
    if (!parseU16ArgAxis(s, capabilities::kMaxIndex, v)) return false;
    out = (uint8_t)v;
    return true;
}

static bool parseHexColorArg(const String &s, uint32_t &out) {
    const char *p = s.c_str();
    if (!p) return false;
    if (*p == '#') p++;
    if (strlen(p) != 6) return false;
    uint32_t val = 0;
    for (int i = 0; i < 6; i++) {
        char c = p[i];
        int d = -1;
        if (c >= '0' && c <= '9') d = c - '0';
        else if (c >= 'A' && c <= 'F') d = c - 'A' + 10;
        else if (c >= 'a' && c <= 'f') d = c - 'a' + 10;
        if (d < 0) return false;
        val = (val << 4) | (uint32_t)d;
    }
    out = val;
    return true;
}

static void handleApiLights() {
    if (!sCtrl) { sServer.send(500, "application/json", "{\"boards\":[]}"); return; }
    String json;
    json.reserve(2048);
    json += "{\"boards\":";
    sCtrl->capi().appendLightsBoardsJson(json);
    json += '}';
    sServer.send(200, "application/json", json);
}

static void handleApiLightsPower() {
    if (!sCtrl) { sServer.send(500, "text/plain", "not ready"); return; }
    String board = sServer.arg("board");
    uint8_t idx = 0;
    if (!parseLightIndexArg(sServer.arg("index"), true, idx)) {
        sServer.send(400, "text/plain", "invalid zone index"); return;
    }
    uint16_t on = 0;
    if (!parseU16ArgAxis(sServer.arg("on"), 1, on)) {
        sServer.send(400, "text/plain", "on must be 0 or 1"); return;
    }
    uint32_t seq = sCtrl->capi().queueLightPower(board.c_str(), idx, on != 0, millis());
    sendAxisSeqJson(seq, "board isn't ready or queue is full");
}

static void handleApiLightsBright() {
    if (!sCtrl) { sServer.send(500, "text/plain", "not ready"); return; }
    String board = sServer.arg("board");
    uint8_t idx = 0;
    if (!parseLightIndexArg(sServer.arg("index"), true, idx)) {
        sServer.send(400, "text/plain", "invalid zone index"); return;
    }
    uint16_t pct = 0;
    if (!parseU16ArgAxis(sServer.arg("value"), 100, pct)) {
        sServer.send(400, "text/plain", "brightness must be 0 to 100"); return;
    }
    uint32_t seq = sCtrl->capi().queueLightBright(board.c_str(), idx, (uint8_t)pct, millis());
    sendAxisSeqJson(seq, "board isn't ready or queue is full");
}

static void handleApiLightsColor() {
    if (!sCtrl) { sServer.send(500, "text/plain", "not ready"); return; }
    String board = sServer.arg("board");
    uint8_t idx = 0;
    if (!parseLightIndexArg(sServer.arg("index"), true, idx)) {
        sServer.send(400, "text/plain", "invalid zone index"); return;
    }
    uint32_t rgb = 0;
    if (!parseHexColorArg(sServer.arg("color"), rgb)) {
        sServer.send(400, "text/plain", "color must be RRGGBB hex"); return;
    }
    uint32_t seq = sCtrl->capi().queueLightColor(board.c_str(), idx, rgb, millis());
    sendAxisSeqJson(seq, "board isn't ready or queue is full");
}

static void handleApiLightsMode() {
    if (!sCtrl) { sServer.send(500, "text/plain", "not ready"); return; }
    String board = sServer.arg("board");
    uint8_t idx = 0;
    if (!parseLightIndexArg(sServer.arg("index"), false, idx)) {
        sServer.send(400, "text/plain", "invalid zone index"); return;
    }
    String modeStr = sServer.arg("mode");
    bool isRandom = (modeStr == "R" || modeStr == "r");
    uint16_t mode = 0;
    if (!isRandom && !parseU16ArgAxis(modeStr, capabilities::kMaxIndex, mode)) {
        sServer.send(400, "text/plain", "mode must be 0 to 254 or R"); return;
    }
    uint32_t seq = sCtrl->capi().queueLightMode(board.c_str(), idx, (uint8_t)mode, isRandom, millis());
    sendAxisSeqJson(seq, "board isn't ready or queue is full");
}

static void handleApiLightsRefresh() {
    if (!sCtrl) { sServer.send(500, "text/plain", "not ready"); return; }
    if (!sCtrl->capi().requestLightList(sServer.arg("board").c_str(), millis())) {
        sServer.send(409, "text/plain", "board isn't ready"); return;
    }
    sServer.send(200, "application/json", "{\"ok\":true}");
}

// ---- CAPI Telemetry (TELEM v1) & Parameters (PARAM v1) ----

static void handleApiTelem() {
    if (!sCtrl) { sServer.send(500, "application/json", "{\"boards\":[]}"); return; }
    sCtrl->capi().requestTelemPoll(sServer.arg("board").c_str(), millis(), false);
    String json;
    json.reserve(2048);
    json += "{\"boards\":";
    sCtrl->capi().appendTelemBoardsJson(json);
    json += '}';
    sServer.send(200, "application/json", json);
}

static void handleApiTelemPoll() {
    if (!sCtrl) { sServer.send(500, "text/plain", "not ready"); return; }
    sCtrl->capi().requestTelemPoll(sServer.arg("board").c_str(), millis(), true);
    sServer.send(200, "application/json", "{\"ok\":true}");
}

static void handleApiParams() {
    if (!sCtrl) { sServer.send(500, "application/json", "{\"boards\":[]}"); return; }
    String json;
    json.reserve(2048);
    json += "{\"boards\":";
    sCtrl->capi().appendParamsBoardsJson(json);
    json += '}';
    sServer.send(200, "application/json", json);
}

static void handleApiParamsSet() {
    if (!sCtrl) { sServer.send(500, "text/plain", "not ready"); return; }
    String board = sServer.arg("board");
    uint16_t idx = 0;
    if (!parseU16ArgAxis(sServer.arg("index"), capabilities::kMaxIndex, idx)) {
        sServer.send(400, "text/plain", "invalid parameter index"); return;
    }
    String val = sServer.arg("value");
    uint32_t seq = sCtrl->capi().queueParamSet(board.c_str(), (uint8_t)idx, val.c_str(), millis());
    sendAxisSeqJson(seq, "invalid value, board isn't ready, or queue is full");
}

static void handleApiParamsSave() {
    if (!sCtrl) { sServer.send(500, "text/plain", "not ready"); return; }
    uint32_t seq = sCtrl->capi().queueParamSave(sServer.arg("board").c_str(), millis());
    sendAxisSeqJson(seq, "board isn't ready or queue is full");
}

static void handleApiParamsReset() {
    if (!sCtrl) { sServer.send(500, "text/plain", "not ready"); return; }
    uint8_t idx = capabilities::kAllItems;
    String idxStr = sServer.arg("index");
    if (idxStr.length() > 0 && idxStr != "*") {
        uint16_t v = 0;
        if (!parseU16ArgAxis(idxStr, capabilities::kMaxIndex, v)) {
            sServer.send(400, "text/plain", "invalid parameter index"); return;
        }
        idx = (uint8_t)v;
    }
    uint32_t seq = sCtrl->capi().queueParamReset(sServer.arg("board").c_str(), idx, millis());
    sendAxisSeqJson(seq, "board isn't ready or queue is full");
}

static void handleApiParamsRefresh() {
    if (!sCtrl) { sServer.send(500, "text/plain", "not ready"); return; }
    if (!sCtrl->capi().requestParamList(sServer.arg("board").c_str(), millis())) {
        sServer.send(409, "text/plain", "board isn't ready"); return;
    }
    sServer.send(200, "application/json", "{\"ok\":true}");
}

#if AMIDALA_HAS_CAN
// POST /api/network/image (a file upload): stages a firmware image for a
// board on CAN (can_update.h). The upload handler takes the chunks, then
// handleApiNetworkImagePost() answers with why it was refused, if it was.
static bool sCanImageGot = false;
static const char *sCanImageRefusal = nullptr;

static void handleApiNetworkImageUpload() {
    if (!sCtrl) return;
    CanUpdate &update = sCtrl->canUpdate();
    HTTPUpload& upload = sServer.upload();
    loop_watchdog::feed();  // the whole upload is read inside one loop() pass
    if (upload.status == UPLOAD_FILE_START) {
        sCanImageGot = true;
        sCanImageRefusal = update.beginUpload();
        monAppend("CAN: image upload started", 'i');
    } else if (upload.status == UPLOAD_FILE_WRITE) {
        if (!sCanImageRefusal) update.uploadChunk(upload.buf, upload.currentSize);
    } else if (upload.status == UPLOAD_FILE_END) {
        if (!sCanImageRefusal) sCanImageRefusal = update.endUpload();
    } else if (upload.status == UPLOAD_FILE_ABORTED) {
        if (!sCanImageRefusal) update.clearImage();
        sCanImageGot = false;
        sCanImageRefusal = nullptr;
    }
    // The upload blocks the loop for seconds: keep the node on the bus.
    sCtrl->serviceCan();
}

static void handleApiNetworkImagePost() {
    if (!sCanImageGot) {
        sServer.send(400, "text/plain", "no file");
    } else if (sCanImageRefusal) {
        monAppend((String("CAN: image refused: ") + sCanImageRefusal).c_str(), 'i');
        sServer.send(409, "text/plain", sCanImageRefusal);
    } else {
        monAppend("CAN: image staged", 'i');
        sServer.send(200, "text/plain", "OK");
    }
    sCanImageGot = false;
    sCanImageRefusal = nullptr;
}

// POST /api/network/clear: frees the staged image.
static void handleApiNetworkClear() {
    if (!sCtrl) { sServer.send(500, "text/plain", "not ready"); return; }
    if (!sCtrl->canUpdate().clearImage()) {
        sServer.send(409, "text/plain", "an update is running");
        return;
    }
    sServer.send(200, "text/plain", "OK");
}

// POST /api/network/wireless/generate (what=net|key): a random WirelessCAN
// network ID or key from the chip's RNG, saved at once (the ID to config.txt,
// the key to flash), and answered once as {"net":"0x..."} or {"key":"<32 hex>"}
// so it can be copied to the boards. The key is never shown again.
static void handleApiNetworkWirelessGenerate() {
    if (!sCtrl) { sServer.send(500, "text/plain", "no controller"); return; }
    String what = sServer.arg("what");
    if (what == "net") {
        uint32_t id = 0;
        while (id == 0) id = esp_random();
        char net[11];
        wcan::formatNetworkId(id, net);
        sCtrl->params.wcannet = id;
        if (!updateConfigFile("wcannet", net)) {
            sServer.send(500, "text/plain", "SD write failed — change applied in memory only");
            return;
        }
        sServer.send(200, "application/json", String("{\"net\":\"") + net + "\"}");
        return;
    }
    if (what == "key") {
        uint8_t k[wcan::kKeyBytes];
        do { esp_fill_random(k, sizeof(k)); } while (wcan::keyIsZero(k));
        if (!saveWcanKey(sCtrl->params, k)) {
            memset(k, 0, sizeof(k));
            sServer.send(500, "text/plain", "flash write failed");
            return;
        }
        char hex[wcan::kKeyHexLen + 1];
        wcan::formatKey(k, hex);
        memset(k, 0, sizeof(k));
        sServer.sendHeader("Cache-Control", "no-store");
        sServer.send(200, "application/json", String("{\"key\":\"") + hex + "\"}");
        memset(hex, 0, sizeof(hex));
        return;
    }
    sServer.send(400, "text/plain", "what=net or what=key");
}

// POST /api/network/bridge/send (label, text): text to the device behind
// the bridge with that label, with its own line ending, to try a bridge out.
// Refused as a sequence step would be (the e-stop, a missing or shared
// label, a full buffer), with the reason.
static void handleApiNetworkBridgeSend() {
    if (!sCtrl) { sServer.send(500, "text/plain", "not ready"); return; }
    String label = sServer.arg("label");
    String text = sServer.arg("text");
    label.trim();
    if (!label.length() || label.length() > punder_can::serial::kMaxLabel) {
        sServer.send(400, "text/plain", "a bridge's label is 1 to 32 characters");
        return;
    }
    if (!text.length() || text.length() > 79) {
        sServer.send(400, "text/plain", "text is 1 to 79 characters");
        return;
    }
    for (size_t i = 0; i < text.length(); i++) {
        if ((unsigned char)text[i] < 0x20) {
            sServer.send(400, "text/plain", "the text can't hold control characters");
            return;
        }
    }
    CanBridgeSender::Outcome o = sCtrl->bridgeSend(label.c_str(), text.c_str(), sequence_store::BridgeEol::kAuto);
    char line[160];
    snprintf(line, sizeof(line), "Network page: \"%s\" to bridge \"%s\" %s", text.c_str(), label.c_str(),
             CanBridgeSender::resultText(o.result));
    monAppend(line, 'i');
    if (o.result != CanBridgeSender::Result::kQueued) {
        sServer.send(409, "text/plain", CanBridgeSender::resultText(o.result));
        return;
    }
    sServer.send(200, "text/plain", "OK");
}

// POST /api/network/update?node=N: sends the staged image to node N.
static void handleApiNetworkUpdate() {
    if (!sCtrl) { sServer.send(500, "text/plain", "not ready"); return; }
    long node = sServer.arg("node").toInt();
    if (node < 1 || node > 127) {
        sServer.send(400, "text/plain", "bad node ID");
        return;
    }
    punder_can::Updater::Result r = sCtrl->canUpdate().start((uint8_t)node, millis());
    if (r != punder_can::Updater::Result::kNone) {
        sServer.send(409, "text/plain", punder_can::Updater::resultName(r));
        return;
    }
    monAppend((String("CAN: updating node ") + node).c_str(), 'i');
    sServer.send(200, "text/plain", "OK");
}
#endif

static void handleApiPowerGet() {
    if (!sCtrl) { sServer.send(500, "application/json", "{}"); return; }
    dps::PowerLinksInfo links;
#if AMIDALA_HAS_CAN
    links.canAvailable = true;
    links.canEnabled = sCtrl->params.dpscan;
    links.canBusOn = sCtrl->params.can;
    links.canNode = sCtrl->params.cannode;
    links.canState = sCtrl->canStateName();
    links.canBoards = sCtrl->dpsCan().boardCount();
#endif
    static char wcbLabel[kDpsSerialSlots][32];  // "WCB W20S5 over the mesh", or "WCB (port not set)"
    for (uint8_t i = 0; i < kDpsSerialSlots; i++) {
        OptionalSerialPort port = sCtrl->params.dpsPort[i];
        if (port == OptionalSerialPort::kWcb) {
            snprintf(wcbLabel[i], sizeof(wcbLabel[i]), "WCB %s%s",
                     sCtrl->params.dpsWcb[i][0] ? sCtrl->params.dpsWcb[i] : "(port not set)",
                     sCtrl->dpsSerial().viaMesh(i + 1) ? " over the mesh" : "");
            links.serialPorts[i] = wcbLabel[i];
            links.serialWcb[i] = true;
            links.wcbWrongCircuit[i] = sCtrl->dpsSerial().wcbWrongCircuit(i + 1);
        } else if (port != OptionalSerialPort::kNone) {
            links.serialPorts[i] = optionalSerialPortLabel(port);
        }
    }
    // The page sends the browser's clock, so the power log can carry real
    // times (Amidala has no clock of its own).
    uint64_t epochMs;
    if (dps::parseEpochMs(sServer.arg("t").c_str(), &epochMs))
        sCtrl->recorder().log().setClock(epochMs, millis());
    dps::PowerSystem &power = sCtrl->power();
    sServer.send(200, "application/json",
                 dps::buildPowerJson(power.model(), power.policy(), power.manager(), links, millis(),
                                     &sCtrl->recorder().peaks()));
}

// GET /api/power/history?c=N&range_s=S -- the graph and session peaks.
static void handleApiPowerHistory() {
    if (!sCtrl) { sServer.send(500, "application/json", "{}"); return; }
    long c = sServer.arg("c").toInt();
    long range = sServer.arg("range_s").toInt();
    if (c < 1 || c > dps::kCircuitCount) { sServer.send(400, "text/plain", "bad circuit"); return; }
    if (range <= 0 || range > 1800) range = 1800;
    sServer.send(200, "application/json",
                 dps::buildHistoryJson(sCtrl->recorder(), (uint8_t)c, (uint32_t)range, millis()));
}


// WebServer::streamFile(), but feeding the loop watchdog (loop_watchdog.h)
// as it goes: a power log can be megabytes, and a phone on the droid's
// access point may take longer than the watchdog allows to read it, all

static void handleApiPowerLogGet() {
    if (!sCtrl) { sServer.send(500, "application/json", "{}"); return; }
    String file = sServer.arg("file");
    if (!file.isEmpty()) {
        // Only our own file names (power_NNNNN.csv): nothing with a path in it.
        if (!dps::powerLogIndex(file.c_str())) { sServer.send(400, "text/plain", "invalid filename"); return; }
        sCtrl->recorder().log().flush(millis());  // include what's not written yet
        File f = SD.open(String(POWER_LOG_DIR "/") + file, "r");
        if (!f) { sServer.send(404, "text/plain", "not found"); return; }
        sServer.sendHeader("Content-Disposition", "attachment; filename=\"" + file + "\"");
        streamFileFed(f, "text/csv");
        f.close();
        return;
    }
    sServer.send(200, "application/json",
                 dps::buildPowerLogJson(sCtrl->recorder().log(), sCtrl->powerLogStore(),
                                        sCtrl->params.powerlog, sCtrl->params.powerloginterval,
                                        (uint32_t)sCtrl->params.powerlogmaxkb * 1024));
}

// POST /api/powerlog op=delete&file=NAME | op=deleteall | op=resetpeaks
static void handleApiPowerLogPost() {
    if (!sCtrl) { sServer.send(500, "text/plain", "no controller"); return; }
    String op = sServer.arg("op");
    dps::PowerLog &log = sCtrl->recorder().log();
    if (op == "resetpeaks") {
        sCtrl->recorder().resetPeaks();
        sServer.send(200, "text/plain", "OK");
        return;
    }
    if (op == "delete") {
        String file = sServer.arg("file");
        if (!dps::powerLogIndex(file.c_str())) { sServer.send(400, "text/plain", "invalid filename"); return; }
        if (!sCtrl->powerLogStore().remove(file.c_str())) { sServer.send(404, "text/plain", "not found"); return; }
        log.removed(file.c_str());
        sServer.send(200, "text/plain", "OK");
        return;
    }
    if (op == "deleteall") {
        dps::LogFileInfo files[dps::PowerLog::kMaxFiles];
        uint8_t n = sCtrl->powerLogStore().list(files, dps::PowerLog::kMaxFiles);
        for (uint8_t i = 0; i < n; i++) {
            if (!dps::powerLogIndex(files[i].name)) continue;
            sCtrl->powerLogStore().remove(files[i].name);
            log.removed(files[i].name);
        }
        sServer.send(200, "text/plain", "OK");
        return;
    }
    sServer.send(400, "text/plain", "unknown op");
}

static void handleApiPowerPost() {
    if (!sCtrl) { sServer.send(500, "text/plain", "no controller"); return; }
    String circuit = sServer.arg("circuit");
    String op = sServer.arg("op");
    dps::PowerApiResult r = dps::handlePowerRequest(
        sCtrl->power(), circuit.c_str(), op.c_str(), sServer.arg("preset").c_str(),
        sServer.arg("capacity").c_str(), sServer.arg("name").c_str(), sServer.arg("value").c_str(),
        millis(),
#if AMIDALA_HAS_CAN
        sCtrl->params.can ? sCtrl->params.cannode : 0
#else
        0
#endif
        );
    if (r.status == 200 && op != "refresh") {
        String log = "power circuit " + circuit + ": " + op;
        monAppend(log.c_str(), 'i');
    }
    sServer.send(r.status, "text/plain", r.text);
}

static void handleApiDome() {
    if (!sCtrl) { sServer.send(500, "text/plain", "no controller"); return; }
    String cmd = sServer.arg("cmd");
    if (cmd.isEmpty()) { sServer.send(400, "text/plain", "missing cmd"); return; }
    String log = "dome=" + cmd;
    monAppend(log.c_str(), 't');
    sCtrl->processDomeCommand(cmd.c_str());
    sServer.send(200, "text/plain", "OK");
}

static void handleApiGadgetCmd() {
    if (!sCtrl) { sServer.send(500, "text/plain", "no controller"); return; }
    String cmd = sServer.arg("cmd");
    if (cmd.length() == 0) { sServer.send(400, "text/plain", "cmd required"); return; }
    sCtrl->sendSerialString(cmd.c_str());
    sCtrl->noteCommandSent(cmd.c_str());
    sServer.send(200, "text/plain", "OK");
}


static void handleApiSerial() {
    if (!sCtrl) { sServer.send(500, "text/plain", "no controller"); return; }
    int idx = sServer.arg("idx").toInt(); // 1-based
    if (idx < 1 || idx > (int)sCtrl->params.serialcount) {
        sServer.send(400, "text/plain", "idx out of range");
        return;
    }
    sCtrl->sendSerialString(sCtrl->params.Str[idx - 1].str);
    sCtrl->noteCommandSent(sCtrl->params.Str[idx - 1].name);
    sServer.send(200, "text/plain", "OK");
}

static void handleApiHCR() {
    if (!sCtrl) { sServer.send(500, "text/plain", "no controller"); return; }
    String cmd = sServer.arg("cmd");
    if (cmd == "muse") {
        sCtrl->fAudio.toggleMuse();
    } else if (cmd == "emote") {
        uint8_t emotion = (uint8_t)sServer.arg("emotion").toInt();
        uint8_t level   = (uint8_t)sServer.arg("level").toInt();
        sCtrl->fAudio.playEmote(emotion, level);
    } else if (cmd == "play" || cmd == "stop") {
        // A WAV from the HCR's SD card (Audio page), on channel A or B.
        HcrAudio *hcr = sCtrl->fAudio.hcr();
        if (!hcr) { sServer.send(409, "text/plain", "The audio board isn't an HCR."); return; }
        String ch = sServer.arg("ch");
        uint8_t channel = ch == "B" ? HcrAudio::kChannelB : ch == "A" ? HcrAudio::kChannelA : HcrAudio::kChannelV;
        bool ok = cmd == "play" ? hcr->playWav(channel, sServer.arg("n").toInt()) : hcr->stopWav(channel);
        if (!ok) { sServer.send(400, "text/plain", "Pick channel A or B and a WAV number 0-9999."); return; }
    } else {
        sServer.send(400, "text/plain", "unknown cmd");
        return;
    }
    sServer.send(200, "text/plain", "OK");
}

// GET /api/hcr/wavs: the WAVs on the HCR's SD card (hcr_wavs_json.h).
// POST reads the list again.
static void handleApiHcrWavs() {
    if (!sCtrl) { sServer.send(500, "application/json", "{}"); return; }
    HcrAudio *hcr = sCtrl->fAudio.hcr();
    if (hcr && sServer.method() == HTTP_POST) hcr->refreshWavs();
    sServer.send(200, "application/json", buildHcrWavsJson(hcr ? &hcr->wavs() : nullptr));
}

static void handleApiVolume() {
    if (!sCtrl) { sServer.send(500, "text/plain", "no controller"); return; }
    int vol = sServer.arg("vol").toInt();
    int ch  = sServer.arg("ch").toInt();
    if (vol < 0 || vol > 100) { sServer.send(400, "text/plain", "vol out of range"); return; }
    if (ch  < 0 || ch  > 4)  { sServer.send(400, "text/plain", "ch out of range");  return; }
    sCtrl->fAudio.setChannelVolume((uint8_t)ch, (uint8_t)vol);
    sServer.send(200, "text/plain", "OK");
}

static void handleApiPins() {
    if (!sCtrl) { sServer.send(500, "application/json", "{}"); return; }
    AmidalaParameters &params = sCtrl->params;
    // dout/ain are variable-length now (issue #133) -- however many pool
    // pins currently have that role, not a fixed 4/2. Same order as
    // buildFullConfigJson()'s doutPins/analogPins so the client can zip
    // labels from /api/config with live values from here by index.
    String json;
    json.reserve(256);
    json = "{\"dout\":[";
    uint8_t doutCount = countPinsWithRole(params.pinRole, PinRoleType::kDout);
    for (uint8_t i = 0; i < doutCount; i++) {
        if (i > 0) json += ",";
        json += String(digitalRead(nthPinWithRole(params.pinRole, PinRoleType::kDout, i)));
    }
    json += "],\"ain\":[";
    uint8_t analogCount = countPinsWithRole(params.pinRole, PinRoleType::kAnalog);
    for (uint8_t i = 0; i < analogCount; i++) {
        if (i > 0) json += ",";
        json += String(analogRead(nthPinWithRole(params.pinRole, PinRoleType::kAnalog, i)));
    }
    json += "]}";
    sServer.send(200, "application/json", json);
}

// ---------------------------------------------------------------------------
// Debugging: debug-mode SD log files + config.txt viewer (issue #199)
// ---------------------------------------------------------------------------

// GET /api/logs            -> {"active":bool,"current":"NAME","files":[{"name":..,"size":..},...]}
// GET /api/logs?file=NAME  -> raw text/plain content of that one log file
static void handleApiLogsGet() {
    String reqFile = sServer.arg("file");
    if (!reqFile.isEmpty()) {
        // The only source of filenames the UI ever sends back here is the
        // listing this same endpoint just produced -- reject anything with
        // a path separator rather than trust it into a path join below.
        if (reqFile.indexOf('/') != -1) {
            sServer.send(400, "text/plain", "invalid filename");
            return;
        }
        File f = SD.open(String(DEBUG_LOG_DIR) + "/" + reqFile, "r");
        if (!f) { sServer.send(404, "text/plain", "not found"); return; }
        streamFileFed(f, "text/plain");
        f.close();
        return;
    }

    String json;
    json.reserve(512);
    json = "{\"active\":";
    json += debugFileLogger().isEnabled() ? "true" : "false";
    json += ",\"current\":\"" + debugFileLogger().currentFile() + "\",\"files\":[";
    File dir = SD.open(DEBUG_LOG_DIR);
    bool first = true;
    if (dir) {
        for (File entry = dir.openNextFile(); entry; entry = dir.openNextFile()) {
            String name = String(entry.name());
            // Some cores report the full path in name(); the client only
            // ever needs the bare filename to round-trip via ?file= above.
            int slash = name.lastIndexOf('/');
            if (slash != -1) name = name.substring(slash + 1);
            if (!entry.isDirectory() && name != "seq.txt") {
                if (!first) json += ",";
                first = false;
                json += "{\"name\":\"" + name + "\",\"size\":" + String(entry.size()) + "}";
            }
            entry.close();
        }
        dir.close();
    }
    json += "]}";
    sServer.send(200, "application/json", json);
}

// GET /api/configfile -> raw text/plain content of /config.txt (read-only viewer)
static void handleApiRcChannels() {
    bool active = sCtrl && sCtrl->params.controllertype == CONTROLLER_TYPE_RC;
    bool signal = active && sCtrl->rcSignalLive();
    unsigned count = sCtrl ? sCtrl->rcChannelCount() : 6;
    if (count > 12) count = 12;
    String json;
    json.reserve(512);
    json = "{\"active\":"; json += active ? "true" : "false";
    json += ",\"signal\":"; json += signal ? "true" : "false";
    json += ",\"count\":"; json += String(count);
    json += ",\"channels\":[";
    for (unsigned i = 0; i < count; i++) {
        if (i > 0) json += ",";
        json += "{\"ch\":"; json += String(i + 1);
        json += ",\"val\":"; json += String(signal ? sCtrl->rcLiveNorm(i) : 500);
        json += ",\"us\":"; json += String(signal ? sCtrl->rcLiveRaw(i) : 0);
        json += "}";
    }
    json += "]}";
    sServer.send(200, "application/json", json);
}

// ---------------------------------------------------------------------------
// BT API endpoints
// ---------------------------------------------------------------------------

static void handleApiBtStatus() {
    bool enabled = sCtrl && sCtrl->params.btcontrolleron;
    String json;
    json.reserve(256);
    json = "{\"enabled\":";
    json += enabled ? "true" : "false";
    json += ",\"connected\":";
    json += gBTGamepad.isConnected() ? "true" : "false";
    json += ",\"addr\":\"";
    json += gBTGamepad.connectedAddr();
    json += "\",\"scanning\":";
    json += gBTGamepad.isScanRunning() ? "true" : "false";
    json += ",\"local_addr\":\"";
    // BLEDevice may not be initialized yet if the controller is disabled.
    json += (enabled && gBTGamepad.isInitialized()) ? BLEDevice::getAddress().toString().c_str() : "";
    json += "\"}";
    sServer.send(200, "application/json", json);
}

static void handleApiWcbStatus() {
    if (!sCtrl) {
        sServer.send(200, "application/json", buildWCBStatusJson(false, false, false, false, 0, 0, 0, false));
        return;
    }
    sServer.send(200, "application/json", sCtrl->fWCB.statusJson(sCtrl->params));
}

static void handleApiBtScan() {
    if (!sCtrl || !sCtrl->params.btcontrolleron) {
        sServer.send(400, "text/plain", "Bluetooth controller is disabled");
        return;
    }
    gBTGamepad.requestPairing();
    // Immediately return — results are polled via /api/bt/status
    sServer.send(200, "application/json", "{\"ok\":true}");
}

static void handleApiBtResults() {
    const BTScanResult* results = gBTGamepad.getScanResults();
    int count = results ? gBTGamepad.getScanResultCount() : 0;
    String json;
    json.reserve(64 + count * 72);
    json = "[";
    for (int i = 0; i < count; i++) {
        if (i > 0) json += ",";
        const BTScanResult& r = results[i];
        json += "{\"addr\":\"";
        json += r.addr;
        json += "\",\"name\":";
        json_text::appendString(json, r.name);
        json += ",\"rssi\":";
        json += String(r.rssi);
        json += "}";
    }
    json += "]";
    sServer.send(200, "application/json", json);
}

static void handleApiBtPair() {
    if (!sCtrl || !sCtrl->params.btcontrolleron) {
        sServer.send(400, "text/plain", "Bluetooth controller is disabled");
        return;
    }
    String addr = sServer.arg("addr");
    if (addr.length() == 0) {
        sServer.send(400, "text/plain", "addr required");
        return;
    }
    // Persist to config file.
    if (sCtrl) {
        strncpy(sCtrl->params.btaddr, addr.c_str(), sizeof(sCtrl->params.btaddr) - 1);
        sCtrl->params.btaddr[sizeof(sCtrl->params.btaddr) - 1] = '\0';
        // Write to SD.
        updateConfigFile("btaddr", addr.c_str());
    }
    gBTGamepad.pairWith(addr.c_str());
    monAppend(("BT: pairing with " + addr).c_str(), 'i');
    sServer.send(200, "application/json", "{\"ok\":true}");
}

static void handleApiBtForget() {
    if (sCtrl) {
        sCtrl->params.btaddr[0] = '\0';
        removeConfigKey("btaddr=");
    }
    gBTGamepad.forget();
    monAppend("BT: cleared pairing", 'i');
    sServer.send(200, "application/json", "{\"ok\":true}");
}

// ---------------------------------------------------------------------------
// Gesture capture API endpoints (issue #138)
//
// Same start/poll shape as the BT scan endpoints above: start kicks off
// collection on the dome stick's existing gesture state machine and returns
// immediately; status is polled from the browser while the user draws the
// gesture, and reflects the in-progress buffer live for a "drawing..."
// preview. stop lets the web UI's "Done" button end collection without
// requiring the physical L3 press (though L3 still works too).
// ---------------------------------------------------------------------------

static void handleApiGestureCaptureStart() {
    if (!sCtrl) { sServer.send(500, "text/plain", "no controller"); return; }
    if (!sCtrl->fDomeStick.beginWebCapture()) {
        sServer.send(409, "text/plain", "capture already in progress");
        return;
    }
    sServer.send(200, "application/json", "{\"ok\":true}");
}

static void handleApiGestureCaptureStatus() {
    if (!sCtrl) { sServer.send(500, "text/plain", "no controller"); return; }
    String json;
    json.reserve(512);
    json = "{\"active\":";
    json += sCtrl->fDomeStick.isWebCapturing() ? "true" : "false";
    json += ",\"done\":";
    json += sCtrl->fDomeStick.isCaptureDone() ? "true" : "false";
    json += ",\"seq\":\"";
    json += String(sCtrl->fDomeStick.captureResult());
    json += "\"}";
    sServer.send(200, "application/json", json);
}

static void handleApiGestureCaptureStop() {
    if (!sCtrl) { sServer.send(500, "text/plain", "no controller"); return; }
    sCtrl->fDomeStick.stopWebCapture();
    sServer.send(200, "application/json", "{\"ok\":true}");
}

// ---------------------------------------------------------------------------
// XBee local AT command API endpoints (issue #213) -- reading/setting the
// module's own PAN ID (ID), coordinator role (CE) and encryption (EE on/off,
// KY link key -- write-only on the module) over its SPI link.
// Same start/poll shape as the gesture-capture endpoints above: a start
// call kicks off an XBeeATSession action and returns immediately (409 if
// one's already in flight); status is polled from the browser until the
// round-trip completes, fails, or times out.
// ---------------------------------------------------------------------------

// Thin String wrapper around the natively-tested (test_xbee_at_command)
// hex<->bytes conversion in xbee_at_command.h -- see that header for why a
// short value like "4133" is the normal, correct display/input form here,
// not something that needs padding to the register's full native width.
static String xbeeATValueToHex(const uint8_t* bytes, uint8_t len) {
    char buf[XBeeATSession::kMaxValueLength * 2 + 1];
    uint8_t n = XBeeATCommand::valueToHexString(bytes, len, buf, sizeof(buf));
    return n > 0 ? String(buf) : String("0");
}

// The KY set in flight, recorded into params.xbeekey / config.txt only once
// the radio has accepted and saved it. Settled on every status poll and
// before any new action starts (so a finished KY is never missed if the
// browser stopped polling), see XBeeLinkKey::PendingLinkKey.
static XBeeLinkKey::PendingLinkKey sPendingLinkKey;

static void settlePendingLinkKey() {
    char hex[XBeeLinkKey::kHexLength + 1];
    if (!sPendingLinkKey.settle(sCtrl->fXBeeAT.state(), hex)) return;
    strncpy(sCtrl->params.xbeekey, hex, sizeof(sCtrl->params.xbeekey) - 1);
    sCtrl->params.xbeekey[sizeof(sCtrl->params.xbeekey) - 1] = '\0';
    updateConfigFile("xbeekey", hex);
}

static void handleApiXbeeQuery() {
    if (!sCtrl) { sServer.send(500, "text/plain", "no controller"); return; }
    settlePendingLinkKey();
    String cmd = sServer.arg("cmd");
    if (cmd.length() != 2) { sServer.send(400, "text/plain", "cmd must be 2 characters"); return; }
    if (!sCtrl->fXBeeAT.startQuery(cmd.c_str())) {
        sServer.send(409, "text/plain", "an XBee AT command is already in progress");
        return;
    }
    sServer.send(200, "application/json", "{\"ok\":true}");
}

static void handleApiXbeeSet() {
    if (!sCtrl) { sServer.send(500, "text/plain", "no controller"); return; }
    String cmd = sServer.arg("cmd");
    if (cmd.length() != 2) { sServer.send(400, "text/plain", "cmd must be 2 characters"); return; }
    settlePendingLinkKey();
    // KY (the encryption link key) is parsed strictly -- see
    // XBeeATCommand::encodeSetValue(). It comes either as typed text
    // (text=, the web UI's form, converted the same way as the Snips
    // controller -- see xbee_link_key.h) or as raw hex (value=). Never echo
    // or log the key itself.
    const bool isKey = cmd == "KY";
    char keyHex[XBeeLinkKey::kHexLength + 1] = {0};
    String value = sServer.arg("value");
    if (isKey && sServer.hasArg("text")) {
        if (!XBeeLinkKey::hexFromText(sServer.arg("text").c_str(), keyHex)) {
            sServer.send(400, "text/plain", "link key must be 1-16 characters: A-Z, 0-9, space or dash");
            return;
        }
        value = keyHex;
    } else if (isKey && !XBeeLinkKey::storedHex(value.c_str(), keyHex)) {
        sServer.send(400, "text/plain", "link key must be 1-32 hex digits, not all zeros");
        return;
    }
    uint8_t bytes[XBeeATSession::kMaxValueLength];
    int len = XBeeATCommand::encodeSetValue(cmd.c_str(), value.c_str(), bytes, sizeof(bytes));
    if (len < 0) {
        sServer.send(400, "text/plain", isKey
            ? "link key must be 1-32 hex digits, not all zeros"
            : "invalid value");
        return;
    }
    if (!sCtrl->fXBeeAT.startSetAndPersist(cmd.c_str(), bytes, (uint8_t)len)) {
        sServer.send(409, "text/plain", "an XBee AT command is already in progress");
        return;
    }
    if (isKey) sPendingLinkKey.start(keyHex);
    sServer.send(200, "application/json", "{\"ok\":true}");
}

static void handleApiXbeeStatus() {
    if (!sCtrl) { sServer.send(500, "text/plain", "no controller"); return; }
    settlePendingLinkKey();
    auto& session = sCtrl->fXBeeAT;
    const char* state = "idle";
    switch (session.state()) {
        case XBeeATSession::kIdle:          state = "idle";    break;
        case XBeeATSession::kAwaitingValue: state = "busy";    break;
        case XBeeATSession::kAwaitingWrite: state = "busy";    break;
        case XBeeATSession::kDone:          state = "done";    break;
        case XBeeATSession::kFailed:        state = "failed";  break;
        case XBeeATSession::kTimedOut:      state = "timeout"; break;
    }
    String json = "{\"state\":\"" + String(state) + "\",\"status\":" + String(session.status()) +
                  ",\"value\":\"" + xbeeATValueToHex(session.value(), session.valueLength()) + "\"}";
    sServer.send(200, "application/json", json);
}

// The droid's copy of the link key (KY is write-only on the module): the
// stored hex, and the text it was typed as when it decodes to text a Snips
// controller could type (otherwise "" -- a key entered as raw hex). Both
// empty when no key has been recorded.
static void handleApiXbeeLinkKey() {
    if (!sCtrl) { sServer.send(500, "text/plain", "no controller"); return; }
    settlePendingLinkKey();
    char text[XBeeLinkKey::kMaxTextLength + 1] = {0};
    if (!XBeeLinkKey::textFromHex(sCtrl->params.xbeekey, text)) text[0] = '\0';
    // Both are A-Z/0-9/space or hex only, so no JSON escaping is needed.
    String json = "{\"hex\":\"" + String(sCtrl->params.xbeekey) + "\",\"text\":\"" + String(text) + "\"}";
    sServer.send(200, "application/json", json);
}

// Main-loop and Snips link timing over the last full second (loop_stats.h),
// for measuring controller latency on the droid.
static void handleApiPerf() {
    if (!sCtrl) { sServer.send(500, "text/plain", "no controller"); return; }
    char json[256];
    sCtrl->fLoopStats.last().formatJson(json, sizeof(json));
    sServer.send(200, "application/json", json);
}

void registerWebHardwareRoutes() {
    sServer.on("/api/perf",   HTTP_GET,  handleApiPerf);
    sServer.on("/api/dome",   HTTP_POST, handleApiDome);
    sServer.on("/api/network", HTTP_GET, handleApiNetwork);
    sServer.on("/api/capi", HTTP_GET, handleApiCapi);
    sServer.on("/api/capi/commands", HTTP_GET, handleApiCapiCommands);
    sServer.on("/api/capi/find", HTTP_POST, handleApiCapiFind);
    sServer.on("/api/capi/register", HTTP_POST, []() { handleApiCapiBoard(CapiOp::kRegister); });
    sServer.on("/api/capi/forget", HTTP_POST, []() { handleApiCapiBoard(CapiOp::kForget); });
    sServer.on("/api/capi/reread", HTTP_POST, []() { handleApiCapiBoard(CapiOp::kReread); });
    sServer.on("/api/capi/ping", HTTP_POST, []() { handleApiCapiBoard(CapiOp::kPing); });
    sServer.on("/api/capi/wifiap", HTTP_POST, handleApiCapiWifiAp);
    sServer.on("/api/capi/sys", HTTP_POST, handleApiCapiSys);
    sServer.on("/api/axes", HTTP_GET, handleApiAxes);
    sServer.on("/api/axes/move", HTTP_POST, []() { handleApiAxesMove(false); });
    sServer.on("/api/axes/rel", HTTP_POST, []() { handleApiAxesMove(true); });
    sServer.on("/api/axes/vel", HTTP_POST, handleApiAxesVel);
    sServer.on("/api/axes/home", HTTP_POST, []() { handleApiAxesHomeOrStop(true); });
    sServer.on("/api/axes/stop", HTTP_POST, []() { handleApiAxesHomeOrStop(false); });
    sServer.on("/api/axes/refresh", HTTP_POST, handleApiAxesRefresh);
    sServer.on("/api/lights", HTTP_GET, handleApiLights);
    sServer.on("/api/lights/power", HTTP_POST, handleApiLightsPower);
    sServer.on("/api/lights/bright", HTTP_POST, handleApiLightsBright);
    sServer.on("/api/lights/color", HTTP_POST, handleApiLightsColor);
    sServer.on("/api/lights/mode", HTTP_POST, handleApiLightsMode);
    sServer.on("/api/lights/refresh", HTTP_POST, handleApiLightsRefresh);
    sServer.on("/api/telem", HTTP_GET, handleApiTelem);
    sServer.on("/api/telem/poll", HTTP_POST, handleApiTelemPoll);
    sServer.on("/api/params", HTTP_GET, handleApiParams);
    sServer.on("/api/params/set", HTTP_POST, handleApiParamsSet);
    sServer.on("/api/params/save", HTTP_POST, handleApiParamsSave);
    sServer.on("/api/params/reset", HTTP_POST, handleApiParamsReset);
    sServer.on("/api/params/refresh", HTTP_POST, handleApiParamsRefresh);
#if AMIDALA_HAS_CAN
    sServer.on("/api/network/image", HTTP_POST, handleApiNetworkImagePost, handleApiNetworkImageUpload);
    sServer.on("/api/network/clear", HTTP_POST, handleApiNetworkClear);
    sServer.on("/api/network/update", HTTP_POST, handleApiNetworkUpdate);
    sServer.on("/api/network/bridge/send", HTTP_POST, handleApiNetworkBridgeSend);
    sServer.on("/api/network/wireless/generate", HTTP_POST, handleApiNetworkWirelessGenerate);
#endif
    sServer.on("/api/power",  HTTP_GET,  handleApiPowerGet);
    sServer.on("/api/power",  HTTP_POST, handleApiPowerPost);
    sServer.on("/api/power/history", HTTP_GET, handleApiPowerHistory);
    sServer.on("/api/powerlog",  HTTP_GET,  handleApiPowerLogGet);
    sServer.on("/api/powerlog",  HTTP_POST, handleApiPowerLogPost);
    sServer.on("/api/gadget-cmd", HTTP_POST, handleApiGadgetCmd);
    sServer.on("/api/serial",     HTTP_POST, handleApiSerial);
    sServer.on("/api/hcr",        HTTP_POST, handleApiHCR);
    sServer.on("/api/hcr/wavs",   HTTP_GET,  handleApiHcrWavs);
    sServer.on("/api/hcr/wavs",   HTTP_POST, handleApiHcrWavs);
    sServer.on("/api/volume",     HTTP_POST, handleApiVolume);
    sServer.on("/api/pins",       HTTP_GET,  handleApiPins);
    sServer.on("/api/bt/status",         HTTP_GET,  handleApiBtStatus);
    sServer.on("/api/bt/scan",           HTTP_POST, handleApiBtScan);
    sServer.on("/api/bt/results",        HTTP_GET,  handleApiBtResults);
    sServer.on("/api/bt/pair",           HTTP_POST, handleApiBtPair);
    sServer.on("/api/bt/forget",         HTTP_POST, handleApiBtForget);
    sServer.on("/api/gesture/capture/start",  HTTP_POST, handleApiGestureCaptureStart);
    sServer.on("/api/gesture/capture/status", HTTP_GET,  handleApiGestureCaptureStatus);
    sServer.on("/api/gesture/capture/stop",   HTTP_POST, handleApiGestureCaptureStop);
    sServer.on("/api/xbee/query",             HTTP_POST, handleApiXbeeQuery);
    sServer.on("/api/xbee/set",               HTTP_POST, handleApiXbeeSet);
    sServer.on("/api/xbee/status",            HTTP_GET,  handleApiXbeeStatus);
    sServer.on("/api/xbee/linkkey",           HTTP_GET,  handleApiXbeeLinkKey);
    sServer.on("/api/rc/channels",            HTTP_GET,  handleApiRcChannels);
    sServer.on("/api/wcb/status",        HTTP_GET,  handleApiWcbStatus);
    sServer.on("/api/logs",              HTTP_GET,  handleApiLogsGet);
}

#endif  // !UNIT_TEST
