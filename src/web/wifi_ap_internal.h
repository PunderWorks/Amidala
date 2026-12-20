// wifi_ap_internal.h — private shared declarations across src/web/wifi_ap*.cpp
#pragma once

#ifndef UNIT_TEST
#include <EEPROM.h>     // must precede params.h (via web_api.h / controller.h)
#include <WiFi.h>
#include <WebServer.h>
#include <ESPmDNS.h>
#include <Update.h>
#include "SD.h"
#include "core/controller.h"
#include "console/monitor_buf.h"
#include "console/monitor_drain.h"
#include "console/debug_file_logger.h"
#include "web/web_api.h"
#include "core/reset_reason.h"
#include "core/loop_watchdog.h"
#include "dome/dome_position_math.h"
#include "power/power_api.h"
#include "power/power_json.h"
#include "audio/hcr_wavs_json.h"
#include "audio/sound_json.h"
#include "audio/sound_upload.h"
#include "audio/sound_organize.h"
#include "servos/servos_json.h"
#include "config/config_file.h"
#include "config/config_restore_json.h"
#include "buttons/button_capi.h"
#include "buttons/button_config_parse.h"
#include "buttons/button_seq_toggle.h"
#include "buttons/button_sequence.h"
#include "buttons/button_axis.h"
#include "buttons/button_light.h"
#include "buttons/button_servo_toggle.h"
#include "controllers/xbee_at_command.h"
#include "controllers/xbee_link_key.h"
#include "controllers/bt_gamepad.h"
#include "core/whats_new_store.h"
#include "core/app_identity.h"
#include "core/ota_guard.h"
#include "drive/drive_config.h"
#if AMIDALA_HAS_CAN
#include "web/network_json.h"
#endif
#include <BLEDevice.h>
#include <esp_log.h>
#include <esp_mac.h>
#include <esp_wifi.h>
#include <memory>
#include <new>

extern WebServer          sServer;
extern AmidalaController* sCtrl;
extern uint8_t            sUserSerialCount;
extern const char* const  kMdnsHostname;

static const uint8_t GADGET_COUNT    = 7;
static const uint8_t GADGET_DISABLED = 0;
static const uint8_t GADGET_ENABLED  = 1;
static const uint8_t GADGET_UPPITY   = 2;  // Uppity Spinner (periscope)

struct GadgetCfg {
    uint8_t type;
    uint8_t sstr[16];   // 1-based serial string indices (0 = empty slot)
    uint8_t sstrCnt;
};
extern GadgetCfg sGadgets[GADGET_COUNT];

// Persistence & SD config write-back (wifi_ap_persistence.cpp)
void loadGadgetConfig();
bool rewriteGadgetConfig();
String buildGadgetsCfgJson();
void injectBuiltinSerialCmds();
void loadCapiRegistry();
void rewriteCapiRegistry();
void loadCapiCache();
void saveCapiCache();
bool readLimitedFile(const char *path, String &text);
void loadServoStore();
void loadSequenceStore();
bool saveServoStore();
bool saveSequenceStore();
bool removeConfigKey(const char* key);
bool rewriteSerialStrings();
bool rewriteSstrMeta();
bool rewriteSnipsBindings();
bool rewriteSafetyCmds();
bool rewriteServos();
bool rewriteSoundBanks();
String buttonActionStr(const ButtonAction& b);
void parseButtonAction(ButtonAction& b, const String& value);
bool setButtonAction(ButtonAction& b, const String& value, const char*& why);
bool rewriteButtons();
bool rewriteGestures();
void streamFileFed(File &f, const char *contentType);

// Helpers shared with core/system/config
bool portCarriesBinaryProtocol(SerialPortId port);

// config_restore::ConfigFs on the SD card (shared by system backup & sequences POST).
class SdConfigFs : public config_restore::ConfigFs {
public:
    bool exists(const char *path) override { return SD.exists(path); }
    bool remove(const char *path) override { return SD.remove(path); }
    bool rename(const char *from, const char *to) override { return SD.rename(from, to); }
    bool write(const char *path, const char *data, size_t len) override {
        File f = SD.open(path, "w");
        if (!f) return false;
        size_t wrote = f.write((const uint8_t *)data, len);
        f.close();
        return wrote == len;
    }
};

// Route registrars called from AmidalaWiFiAP::begin()
void registerWebConfigRoutes();
void registerWebMediaRoutes();
void registerWebHardwareRoutes();
void registerWebSystemRoutes();

#endif  // !UNIT_TEST
