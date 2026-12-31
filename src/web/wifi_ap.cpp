#include "web/wifi_ap.h"
#include "web_pages.h"

// Must come before any other include that might transitively pull in
// monitor_buf.h itself (e.g. controller.h -> debug_monitor_tee.h) --
// MONITOR_BUF_OWNER only takes effect on monitor_buf.h's FIRST inclusion in
// this translation unit, since it's guarded by #pragma once. If a non-owner
// include reached it first, this owner-branch (the actual sMonBuf/etc.
// storage definitions) would be silently skipped and every other TU's
// `extern` declarations would fail to link.
#define MONITOR_BUF_OWNER
#include "console/monitor_buf.h"

#include "wifi_ap_internal.h"

#ifndef UNIT_TEST

WebServer          sServer(80);
AmidalaController* sCtrl = nullptr;
// Count of user-defined serial strings, excluding built-in injected commands.
// Saved before injectBuiltinSerialCmds() runs; used to bound rewriteSerialStrings().
uint8_t            sUserSerialCount = 0;

// mDNS hostname -- deliberately independent of params.wifiSSID.
extern const char* const kMdnsHostname = "amidala";

// ---------------------------------------------------------------------------
// Page handlers
// ---------------------------------------------------------------------------

static void sendGzip(const char* contentType, const uint8_t* data, size_t len,
                     const char* cacheControl) {
    sServer.sendHeader("Content-Encoding", "gzip");
    sServer.sendHeader("Cache-Control", cacheControl);
    sServer.send_P(200, contentType, reinterpret_cast<const char*>(data), len);
}

static void sendPage(const uint8_t* data, size_t len) {
    sendGzip("text/html; charset=utf-8", data, len, "no-cache");
}

static void handleHome() {
    sendPage(WEB_PAGE_HOME_GZ, WEB_PAGE_HOME_GZ_LEN);
}

// Redirect legacy bookmarks / wiki links after General Settings retired.
static void handleConfigGeneral() {
    sServer.sendHeader("Location", "/");
    sServer.send(302, "text/plain", "");
}
// Redirect legacy /config/wifi bookmarks to Connectivity.
static void handleConfigWifi() {
    sServer.sendHeader("Location", "/config/connectivity");
    sServer.send(302, "text/plain", "");
}
static void handleConfigAudio()         { sendPage(WEB_PAGE_AUDIO_GZ, WEB_PAGE_AUDIO_GZ_LEN);           }
static void handleConfigRcRadio()       { sendPage(WEB_PAGE_RC_RADIO_GZ, WEB_PAGE_RC_RADIO_GZ_LEN);        }
// Redirect legacy /config/dome bookmarks into the combined Drive Systems page.
static void handleConfigDome() {
    sServer.sendHeader("Location", "/config/drive#dome");
    sServer.send(302, "text/plain", "");
}
static void handleConfigDrive()         { sendPage(WEB_PAGE_DRIVE_GZ, WEB_PAGE_DRIVE_GZ_LEN);           }
static void handleConfigSerialStrings() { sendPage(WEB_PAGE_SERIAL_STRINGS_GZ, WEB_PAGE_SERIAL_STRINGS_GZ_LEN);  }
static void handleConfigServos()        { sendPage(WEB_PAGE_SERVOS_GZ, WEB_PAGE_SERVOS_GZ_LEN);           }
static void handleConfigPins()          { sendPage(WEB_PAGE_PINS_GZ, WEB_PAGE_PINS_GZ_LEN);             }
static void handleConfigSerialPorts()   { sendPage(WEB_PAGE_SERIAL_PORTS_GZ, WEB_PAGE_SERIAL_PORTS_GZ_LEN);      }
static void handleConfigControllers()   { sendPage(WEB_PAGE_CONTROLLERS_GZ, WEB_PAGE_CONTROLLERS_GZ_LEN);     }
static void handleMonitor()             { sendPage(WEB_PAGE_MONITOR_GZ, WEB_PAGE_MONITOR_GZ_LEN);         }
static void handleUpdatePage()          { sendPage(WEB_PAGE_UPDATE_GZ, WEB_PAGE_UPDATE_GZ_LEN);          }
static void handleBackupPage()          { sendPage(WEB_PAGE_BACKUP_GZ, WEB_PAGE_BACKUP_GZ_LEN);          }
static void handleDroidControl()        { sendPage(WEB_PAGE_DROID_CONTROL_GZ, WEB_PAGE_DROID_CONTROL_GZ_LEN);   }
static void handleConfigLibrary()       { sendPage(WEB_PAGE_LIBRARY_GZ, WEB_PAGE_LIBRARY_GZ_LEN);         }
static void handleSafety()              { sendPage(WEB_PAGE_SAFETY_GZ, WEB_PAGE_SAFETY_GZ_LEN);           }
static void handlePower()               { sendPage(WEB_PAGE_POWER_GZ, WEB_PAGE_POWER_GZ_LEN);            }
static void handleSounds()              { sendPage(WEB_PAGE_SOUNDS_GZ, WEB_PAGE_SOUNDS_GZ_LEN);           }
static void handleSequences()           { sendPage(WEB_PAGE_SEQUENCES_GZ, WEB_PAGE_SEQUENCES_GZ_LEN);        }
static void handleNetwork()             { sendPage(WEB_PAGE_NETWORK_GZ, WEB_PAGE_NETWORK_GZ_LEN);          }
static void handlePowerCircuit()        { sendPage(WEB_PAGE_POWER_CIRCUIT_GZ, WEB_PAGE_POWER_CIRCUIT_GZ_LEN);    }
static void handleDiagnostics()         { sendPage(WEB_PAGE_DIAGNOSTICS_GZ, WEB_PAGE_DIAGNOSTICS_GZ_LEN);      }
static void handleDebugging()           { sendPage(WEB_PAGE_DEBUGGING_GZ, WEB_PAGE_DEBUGGING_GZ_LEN);        }
static void handleConfigConnectivity()  { sendPage(WEB_PAGE_CONFIG_CONNECTIVITY_GZ, WEB_PAGE_CONFIG_CONNECTIVITY_GZ_LEN); }

// ---------------------------------------------------------------------------
// AmidalaWiFiAP
// ---------------------------------------------------------------------------

// arduino-esp32 mutes the underlying esp_wifi driver's own "wifi" tag logging
// by default, so client join/auth failures are otherwise completely silent on
// the console -- log AP client connect/disconnect (with the raw 802.11
// disconnect reason code) so a failed join can actually be diagnosed.
static const char* wifiDisconnectReasonStr(uint16_t reason) {
    switch (reason) {
        case 2:  return "AUTH_EXPIRE";
        case 6:  return "CLASS2_FRAME_FROM_NONAUTH_STA";
        case 7:  return "CLASS3_FRAME_FROM_NONASSOC_STA";
        case 8:  return "DISASSOC_STA_HAS_LEFT";
        case 14: return "MIC_FAILURE (wrong password)";
        case 15: return "4WAY_HANDSHAKE_TIMEOUT (wrong password or too weak a signal)";
        case 16: return "GROUP_KEY_UPDATE_TIMEOUT";
        case 202:return "AUTH_FAIL";
        default: return "unknown";
    }
}

static void onWiFiApStaEvent(arduino_event_id_t event, arduino_event_info_t info) {
    if (event == ARDUINO_EVENT_WIFI_AP_STACONNECTED) {
        Serial.printf(
            "[WiFi] station " MACSTR " connected (AID %d)\n",
            MAC2STR(info.wifi_ap_staconnected.mac), info.wifi_ap_staconnected.aid
        );
    } else if (event == ARDUINO_EVENT_WIFI_AP_STADISCONNECTED) {
        Serial.printf(
            "[WiFi] station " MACSTR " disconnected, reason=%d (%s)\n",
            MAC2STR(info.wifi_ap_stadisconnected.mac), info.wifi_ap_stadisconnected.reason,
            wifiDisconnectReasonStr(info.wifi_ap_stadisconnected.reason)
        );
    }
}

void AmidalaWiFiAP::begin(const char* ssid, const char* password, AmidalaController* ctrl) {
    sCtrl = ctrl;
    sCtrl->fSerialTxLog = [](const char* s, bool wentToMesh) {
        char buf[MON_LINE_LEN];
        snprintf(buf, sizeof(buf), "%s %s", wentToMesh ? "MESH:" : MAIN_SERIAL_TAG ":", s);
        monAppend(buf, 't');
    };
    sCtrl->fCanTxLog = [](uint8_t node, const char* text, const char* outcome) {
        char buf[MON_LINE_LEN];
        if (outcome) snprintf(buf, sizeof(buf), "CAN %u: %s: %s", (unsigned)node, text, outcome);
        else snprintf(buf, sizeof(buf), "CAN %u: %s", (unsigned)node, text);
        monAppend(buf, outcome ? 'i' : 't');
    };
    loadGadgetConfig();
    loadCapiRegistry();
    loadCapiCache();
    loadServoStore();
    loadSequenceStore();
    sCtrl->fCapiSave = rewriteCapiRegistry;
    sCtrl->fCapiCacheSave = saveCapiCache;
    sUserSerialCount = sCtrl->params.serialcount; // snapshot before builtin injection
    injectBuiltinSerialCmds();

    esp_log_level_set("wifi", ESP_LOG_INFO);
    WiFi.onEvent(onWiFiApStaEvent, ARDUINO_EVENT_WIFI_AP_STACONNECTED);
    WiFi.onEvent(onWiFiApStaEvent, ARDUINO_EVENT_WIFI_AP_STADISCONNECTED);

    // AP_STA (not plain AP): lets WCB Client's begin() (called later in
    // setup(), after this) detect the already-active SoftAP and ride its
    // radio channel via ESP-NOW instead of forcing pure STA and dropping
    // the AP. Harmless when WCB Client is disabled -- STA just sits idle.
    WiFi.mode(WIFI_AP_STA);
    // Modem power-save timing on the AP interface can miss/mistime the WPA2
    // 4-way handshake, intermittently making a correct password appear to be
    // rejected (a long-standing arduino-esp32 quirk, not password-related --
    // see espressif/arduino-esp32#5806). This robot isn't power-constrained
    // enough for WiFi power-save to be worth that tradeoff.
    esp_wifi_set_ps(WIFI_PS_NONE);
    // WCB_Client has no way to be told which WiFi channel to use yet (that's
    // planned for a future WCBClient release) -- until then, every other
    // board on the mesh with no SoftAP of its own lands on whatever the
    // ESP-NOW/WiFi stack defaults to with no channel specified, which is
    // channel 1. Since ESP-NOW rides whatever channel this AP starts on, it
    // has to match that exactly or this board simply won't hear the rest of
    // the mesh. params.wifichannel defaults to 1 (see AmidalaParameters::init())
    // to match that, and is user-configurable (1-13) for the rare case where
    // WiFi interference matters more than mesh compatibility -- passed
    // explicitly rather than relying on WiFi.softAP()'s own default
    // parameter, which is also 1 today but is exactly the kind of implicit
    // cross-library coincidence that stops matching the moment either
    // library's default changes.
    bool apOk = WiFi.softAP(ssid, password, sCtrl->params.wifichannel);
    IPAddress ip = WiFi.softAPIP();
    Serial.print(F("[WiFi] AP \""));
    Serial.print(ssid);
    Serial.print(F("\" @ "));
    Serial.print(ip);
    Serial.printf(" (softAP()=%s)\n", apOk ? "ok" : "FAILED");
    {
        // This whole block previously only went to the physical serial port
        // -- with no laptop plugged in at a show, there was no way to tell
        // after the fact whether the AP or mDNS actually came up. Mirror it
        // to the web Monitor page too.
        char buf[MON_LINE_LEN];
        snprintf(buf, sizeof(buf), "WiFi AP \"%s\" @ %s (softAP()=%s)",
                 ssid, ip.toString().c_str(), apOk ? "ok" : "FAILED");
        monAppend(buf, 'i');
    }

    wifi_config_t apConf;
    if (esp_wifi_get_config(WIFI_IF_AP, &apConf) == ESP_OK) {
        Serial.printf(
            "[WiFi] applied config: ssid=\"%s\" authmode=%d channel=%d password=\"%s\"\n",
            apConf.ap.ssid, apConf.ap.authmode, apConf.ap.channel, apConf.ap.password
        );
    }

    // mDNS: always advertise http://amidala.local, regardless of the AP's
    // configured SSID (see kMdnsHostname above). ESP32 SoftAP multicast
    // delivery to stations is known to be unreliable (client WiFi power-save
    // can delay multicast frames until the next DTIM beacon, and some OSes
    // just don't attempt <name>.local resolution on a network with no
    // internet route) -- the IP address logged above always works and is
    // the reliable fallback. This just makes sure we can tell, after the
    // fact, whether MDNS.begin() itself ever actually started rather than
    // the resolution simply not reaching the client.
    if (MDNS.begin(kMdnsHostname)) {
        MDNS.addService("http", "tcp", 80);
        Serial.printf("[WiFi] mDNS: http://%s.local\n", kMdnsHostname);
        char buf[MON_LINE_LEN];
        snprintf(buf, sizeof(buf), "mDNS started: http://%s.local (or use http://%s)",
                 kMdnsHostname, ip.toString().c_str());
        monAppend(buf, 'i');
    } else {
        Serial.println(F("[WiFi] mDNS: FAILED to start"));
        char buf[MON_LINE_LEN];
        snprintf(buf, sizeof(buf), "mDNS FAILED to start -- use http://%s instead",
                 ip.toString().c_str());
        monAppend(buf, 'i');
    }


    // Pages
    sServer.on("/",                      HTTP_GET, handleHome);
    sServer.on("/index.html",            HTTP_GET, handleHome);
    sServer.on("/config/general",        HTTP_GET, handleConfigGeneral);
    sServer.on("/config/wifi",           HTTP_GET, handleConfigWifi);
    sServer.on("/config/audio",          HTTP_GET, handleConfigAudio);
    sServer.on("/config/rc-radio",       HTTP_GET, handleConfigRcRadio);
    sServer.on("/config/dome",           HTTP_GET, handleConfigDome);
    sServer.on("/config/drive",          HTTP_GET, handleConfigDrive);
    sServer.on("/config/controllers",    HTTP_GET, handleConfigControllers);
    sServer.on("/config/buttons",        HTTP_GET, handleConfigControllers);  // legacy alias
    sServer.on("/config/servos",         HTTP_GET, handleConfigServos);
    sServer.on("/config/pins",           HTTP_GET, handleConfigPins);
    sServer.on("/config/serial-ports",   HTTP_GET, handleConfigSerialPorts);
    sServer.on("/config/serial-strings", HTTP_GET, handleConfigSerialStrings);
    sServer.on("/config/library",        HTTP_GET, handleConfigLibrary);
    sServer.on("/config/gadgets",        HTTP_GET, handleConfigLibrary);  // legacy alias
    sServer.on("/droid-control",        HTTP_GET, handleDroidControl);
    sServer.on("/safety",               HTTP_GET,  handleSafety);
    sServer.on("/power",                HTTP_GET,  handlePower);
    sServer.on("/sounds",               HTTP_GET,  handleSounds);
    sServer.on("/sequences",            HTTP_GET,  handleSequences);
    sServer.on("/network",              HTTP_GET,  handleNetwork);
    sServer.on("/power/circuit",        HTTP_GET,  handlePowerCircuit);
    sServer.on("/monitor",              HTTP_GET,  handleMonitor);
    sServer.on("/update",               HTTP_GET,  handleUpdatePage);
    sServer.on("/backup",               HTTP_GET,  handleBackupPage);
    sServer.on("/diagnostics",          HTTP_GET,  handleDiagnostics);
    sServer.on("/config/connectivity",  HTTP_GET,  handleConfigConnectivity);
    sServer.on("/debugging",            HTTP_GET,  handleDebugging);

    // Shared static assets (/assets/*.css, /assets/*.js) — gzipped & content-hashed
    for (size_t i = 0; i < kWebAssetCount; i++) {
        const WebAsset& asset = kWebAssets[i];
        sServer.on(asset.uri, HTTP_GET, [asset]() {
            sendGzip(asset.mime, asset.data, asset.len,
                     "public, max-age=31536000, immutable");
        });
    }

    // REST API & upload handlers
    registerWebConfigRoutes();
    registerWebMediaRoutes();
    registerWebHardwareRoutes();
    registerWebSystemRoutes();

    sServer.onNotFound([]() { sServer.send(404, "text/plain", "Not found"); });

    sServer.begin();
    Serial.println(F("[WiFi] HTTP server started"));
}

// Drain one serial port into the monitor.  Accumulates printable bytes into a
// line buffer and flushes on newline, when the buffer is full, or after 100 ms
// of silence.  Non-printable bytes (other than \r/\n) are silently skipped.
// The byte-level state machine lives in monitor_drain.h so it can be unit
// tested without a real HardwareSerial.
struct SerialMonPort {
    HardwareSerial* port;
    MonDrainState   state;
    bool            mainPort;  // its lines may be Amidala's own commands (AM,...)
};

static void monDrainSerial(SerialMonPort& p) {
    monDrainSeedLabel(p.state);
    bool flushed = false;
    while (p.port->available()) {
        uint8_t b = (uint8_t)p.port->read();
        if (p.mainPort && sCtrl) sCtrl->feedMainPort(b);
        if (monDrainByte(p.state, b, millis())) flushed = true;
    }
    if (!flushed) monDrainSilenceCheck(p.state, millis());
}

void AmidalaWiFiAP::handle() {
    sServer.handleClient();

    // Serial RX monitoring. Skip a port's binary-protocol traffic (RoboClaw/
    // Sabertooth/Roboteq-serial, issue #147, see portCarriesBinaryProtocol())
    // -- reading its bytes here would race the motor controller's own reads
    // on the same UART FIFO, not just garble the log. Runtime check since
    // which port (if either) that is now depends on domeSerialPort/
    // driveSerialPort, not a fixed compile-time port-to-role mapping.
    static SerialMonPort sPortWCB = { &Serial0, {}, true };
    static SerialMonPort sPortS1  = { &Serial1, {}, false };
    static SerialMonPort sPortAux = { &Serial2, {}, false };
    static bool sMonInit = false;
    if (!sMonInit) {
        monDrainInit(sPortWCB.state, MAIN_SERIAL_TAG ": ");
        monDrainInit(sPortS1.state, UART1_SERIAL_TAG ": ");
        monDrainInit(sPortAux.state, UART2_SERIAL_TAG ": ");
        sMonInit = true;
    }

    // A power board behind a WCB reads Serial 0 itself, and shows it here
    // (AmidalaController::pollDpsWcb()). A Maestro on it sends nothing
    // worth showing.
    if (!sCtrl || (!sCtrl->dpsReadsSerial0() && !sCtrl->maestroOnMainPort())) monDrainSerial(sPortWCB);
    if (!portCarriesBinaryProtocol(SerialPortId::kSerial1)) {
        monDrainSerial(sPortS1);
    }
    if (sCtrl && sCtrl->auxSerialOpen() && !portCarriesBinaryProtocol(SerialPortId::kSerial2)) {
        monDrainSerial(sPortAux);
    }
    if (sCtrl) sCtrl->fConsole.tickMonitor();
}

#else  // UNIT_TEST

void AmidalaWiFiAP::begin(const char*, const char*, AmidalaController*) {}
void AmidalaWiFiAP::handle() {}

#endif
