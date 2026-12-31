// test_web_pages.cpp
// Tests for the web UI layer:
//   1. HTML content — verify pages reference /api/config, have back links,
//      and list the correct SCHEMA keys so renames or omissions are caught
//      at test time rather than at runtime in the browser.
//   2. JSON builder (web_api.h) — verify that buildFullConfigJson and
//      buildInfoJson produce well-formed output with the correct keys and
//      values for known AmidalaParameters states.

#include "arduino_mock.h"
#include "config/params.h"
#include "web_pages.h"
#include "web/web_api.h"
#include <unity.h>
#include <string.h>
#include <string>
#include <zlib.h>

void setUp(void)    {}
void tearDown(void) {}

// ---------------------------------------------------------------------------
// Helpers (decompress gzipped flash pages & expand /assets/* for assertions)
// ---------------------------------------------------------------------------

static std::string gunzipBytes(const uint8_t* data, size_t len) {
    if (!data || len < 2) return "";
    z_stream zs = {};
    zs.next_in = const_cast<Bytef*>(reinterpret_cast<const Bytef*>(data));
    zs.avail_in = static_cast<uInt>(len);
    if (inflateInit2(&zs, 16 + MAX_WBITS) != Z_OK) return "";
    std::string out;
    char buf[4096];
    int ret;
    do {
        zs.next_out = reinterpret_cast<Bytef*>(buf);
        zs.avail_out = sizeof(buf);
        ret = inflate(&zs, 0);
        if (out.size() < zs.total_out) {
            out.append(buf, zs.total_out - out.size());
        }
    } while (ret == Z_OK);
    inflateEnd(&zs);
    if (ret != Z_STREAM_END) return "";
    return out;
}

static std::string trimCopy(const std::string& s) {
    size_t a = s.find_first_not_of(" \t\r\n");
    if (a == std::string::npos) return "";
    size_t b = s.find_last_not_of(" \t\r\n");
    return s.substr(a, b - a + 1);
}

static std::string expandAssetRefs(const std::string& rawHtml) {
    std::string out;
    out.reserve(rawHtml.size() * 2);
    size_t pos = 0;
    while (pos < rawHtml.size()) {
        size_t nl = rawHtml.find('\n', pos);
        std::string line = (nl == std::string::npos)
            ? rawHtml.substr(pos)
            : rawHtml.substr(pos, nl - pos);
        std::string t = trimCopy(line);

        const std::string cssPre = "<link rel=\"stylesheet\" href=\"/assets/";
        const std::string jsPre  = "<script src=\"/assets/";
        bool replaced = false;

        if (t.compare(0, cssPre.size(), cssPre) == 0) {
            size_t endQ = t.find('"', cssPre.size());
            if (endQ != std::string::npos && t.substr(endQ) == "\">") {
                std::string ref = t.substr(cssPre.size(), endQ - cssPre.size());
                size_t q = ref.find('?');
                std::string uri = "/assets/" + (q == std::string::npos ? ref : ref.substr(0, q));
                if (const WebAsset* a = findWebAsset(uri.c_str())) {
                    out += "<style>\n";
                    out += trimCopy(gunzipBytes(a->data, a->len));
                    out += "\n</style>\n";
                    replaced = true;
                }
            }
        } else if (t.compare(0, jsPre.size(), jsPre) == 0) {
            size_t endQ = t.find('"', jsPre.size());
            if (endQ != std::string::npos && t.substr(endQ) == "\"></script>") {
                std::string ref = t.substr(jsPre.size(), endQ - jsPre.size());
                size_t q = ref.find('?');
                std::string uri = "/assets/" + (q == std::string::npos ? ref : ref.substr(0, q));
                if (const WebAsset* a = findWebAsset(uri.c_str())) {
                    out += "<script>\n";
                    out += trimCopy(gunzipBytes(a->data, a->len));
                    out += "\n</script>\n";
                    replaced = true;
                }
            }
        }
        if (!replaced) {
            out += line;
            if (nl != std::string::npos) out += '\n';
        }
        if (nl == std::string::npos) break;
        pos = nl + 1;
    }
    return out;
}

static std::string sResolvedPageStorage[kWebPageCount];
static size_t sResolvedPageCount = 0;

static const char* loadResolvedPage(const uint8_t* data, size_t len) {
    if (sResolvedPageCount >= kWebPageCount) return "";
    sResolvedPageStorage[sResolvedPageCount] = expandAssetRefs(gunzipBytes(data, len));
    return sResolvedPageStorage[sResolvedPageCount++].c_str();
}

static const char* WEB_PAGE_HOME = nullptr;
static const char* WEB_PAGE_CONFIG_CONNECTIVITY = nullptr;
static const char* WEB_PAGE_AUDIO = nullptr;
static const char* WEB_PAGE_RC_RADIO = nullptr;
static const char* WEB_PAGE_DRIVE = nullptr;
static const char* WEB_PAGE_SERIAL_STRINGS = nullptr;
static const char* WEB_PAGE_LIBRARY = nullptr;
static const char* WEB_PAGE_SERVOS = nullptr;
static const char* WEB_PAGE_PINS = nullptr;
static const char* WEB_PAGE_SERIAL_PORTS = nullptr;
static const char* WEB_PAGE_CONTROLLERS = nullptr;
static const char* WEB_PAGE_DROID_CONTROL = nullptr;
static const char* WEB_PAGE_SAFETY = nullptr;
static const char* WEB_PAGE_POWER = nullptr;
static const char* WEB_PAGE_SOUNDS = nullptr;
static const char* WEB_PAGE_SEQUENCES = nullptr;
static const char* WEB_PAGE_NETWORK = nullptr;
static const char* WEB_PAGE_POWER_CIRCUIT = nullptr;
static const char* WEB_PAGE_MONITOR = nullptr;
static const char* WEB_PAGE_UPDATE = nullptr;
static const char* WEB_PAGE_BACKUP = nullptr;
static const char* WEB_PAGE_DIAGNOSTICS = nullptr;
static const char* WEB_PAGE_DEBUGGING = nullptr;

static void initWebPages() {
    WEB_PAGE_HOME                = loadResolvedPage(WEB_PAGE_HOME_GZ, WEB_PAGE_HOME_GZ_LEN);
    WEB_PAGE_CONFIG_CONNECTIVITY = loadResolvedPage(WEB_PAGE_CONFIG_CONNECTIVITY_GZ, WEB_PAGE_CONFIG_CONNECTIVITY_GZ_LEN);
    WEB_PAGE_AUDIO               = loadResolvedPage(WEB_PAGE_AUDIO_GZ, WEB_PAGE_AUDIO_GZ_LEN);
    WEB_PAGE_RC_RADIO            = loadResolvedPage(WEB_PAGE_RC_RADIO_GZ, WEB_PAGE_RC_RADIO_GZ_LEN);
    WEB_PAGE_DRIVE               = loadResolvedPage(WEB_PAGE_DRIVE_GZ, WEB_PAGE_DRIVE_GZ_LEN);
    WEB_PAGE_SERIAL_STRINGS      = loadResolvedPage(WEB_PAGE_SERIAL_STRINGS_GZ, WEB_PAGE_SERIAL_STRINGS_GZ_LEN);
    WEB_PAGE_LIBRARY             = loadResolvedPage(WEB_PAGE_LIBRARY_GZ, WEB_PAGE_LIBRARY_GZ_LEN);
    WEB_PAGE_SERVOS              = loadResolvedPage(WEB_PAGE_SERVOS_GZ, WEB_PAGE_SERVOS_GZ_LEN);
    WEB_PAGE_PINS                = loadResolvedPage(WEB_PAGE_PINS_GZ, WEB_PAGE_PINS_GZ_LEN);
    WEB_PAGE_SERIAL_PORTS        = loadResolvedPage(WEB_PAGE_SERIAL_PORTS_GZ, WEB_PAGE_SERIAL_PORTS_GZ_LEN);
    WEB_PAGE_CONTROLLERS         = loadResolvedPage(WEB_PAGE_CONTROLLERS_GZ, WEB_PAGE_CONTROLLERS_GZ_LEN);
    WEB_PAGE_DROID_CONTROL       = loadResolvedPage(WEB_PAGE_DROID_CONTROL_GZ, WEB_PAGE_DROID_CONTROL_GZ_LEN);
    WEB_PAGE_SAFETY              = loadResolvedPage(WEB_PAGE_SAFETY_GZ, WEB_PAGE_SAFETY_GZ_LEN);
    WEB_PAGE_POWER               = loadResolvedPage(WEB_PAGE_POWER_GZ, WEB_PAGE_POWER_GZ_LEN);
    WEB_PAGE_SOUNDS              = loadResolvedPage(WEB_PAGE_SOUNDS_GZ, WEB_PAGE_SOUNDS_GZ_LEN);
    WEB_PAGE_SEQUENCES           = loadResolvedPage(WEB_PAGE_SEQUENCES_GZ, WEB_PAGE_SEQUENCES_GZ_LEN);
    WEB_PAGE_NETWORK             = loadResolvedPage(WEB_PAGE_NETWORK_GZ, WEB_PAGE_NETWORK_GZ_LEN);
    WEB_PAGE_POWER_CIRCUIT       = loadResolvedPage(WEB_PAGE_POWER_CIRCUIT_GZ, WEB_PAGE_POWER_CIRCUIT_GZ_LEN);
    WEB_PAGE_MONITOR             = loadResolvedPage(WEB_PAGE_MONITOR_GZ, WEB_PAGE_MONITOR_GZ_LEN);
    WEB_PAGE_UPDATE              = loadResolvedPage(WEB_PAGE_UPDATE_GZ, WEB_PAGE_UPDATE_GZ_LEN);
    WEB_PAGE_BACKUP              = loadResolvedPage(WEB_PAGE_BACKUP_GZ, WEB_PAGE_BACKUP_GZ_LEN);
    WEB_PAGE_DIAGNOSTICS         = loadResolvedPage(WEB_PAGE_DIAGNOSTICS_GZ, WEB_PAGE_DIAGNOSTICS_GZ_LEN);
    WEB_PAGE_DEBUGGING           = loadResolvedPage(WEB_PAGE_DEBUGGING_GZ, WEB_PAGE_DEBUGGING_GZ_LEN);
}

static bool contains(const char* haystack, const char* needle) {
    return haystack && strstr(haystack, needle) != nullptr;
}

// ---------------------------------------------------------------------------
// Landing page (WEB_PAGE_HOME) — content checks
// ---------------------------------------------------------------------------

void test_home_page_has_info_api_endpoint() {
    TEST_ASSERT_TRUE(contains(WEB_PAGE_HOME, "/api/info"));
}

void test_home_page_has_all_config_nav_links() {
    TEST_ASSERT_FALSE(contains(WEB_PAGE_HOME, "/config/general"));
    TEST_ASSERT_FALSE(contains(WEB_PAGE_HOME, "/config/dome"));
    TEST_ASSERT_FALSE(contains(WEB_PAGE_HOME, "d.mcu"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_HOME, "/config/audio"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_HOME, "/config/drive"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_HOME, "Drive Systems"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_HOME, "/config/controllers"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_HOME, "/config/servos"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_HOME, "/config/serial-ports"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_HOME, "Serial &amp; I&#178;C"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_HOME, "/config/connectivity"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_HOME, "/config/serial-strings"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_HOME, "/config/library"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_HOME, "/config/rc-radio"));
}

void test_home_page_cards_are_alphabetized_in_each_section() {
    const char *cfgOrder[] = {
        ">Audio<", ">Commands<", ">Connectivity<", ">Controllers<",
        ">Drive Systems<", ">Library<", ">Pins<", ">RC Radio<",
        ">Safety<", ">Serial &amp; I&#178;C<", ">Servos<"
    };
    const char *pos = strstr(WEB_PAGE_HOME, ">CONFIGURATION<");
    TEST_ASSERT_NOT_NULL(pos);
    const char *tools = strstr(WEB_PAGE_HOME, ">TOOLS<");
    TEST_ASSERT_NOT_NULL(tools);
    for (const char *name : cfgOrder) {
        const char *next = strstr(pos, name);
        TEST_ASSERT_NOT_NULL_MESSAGE(next, name);
        TEST_ASSERT_TRUE_MESSAGE(next < tools, name);
        pos = next + strlen(name);
    }

    const char *toolsOrder[] = {
        ">Backup &amp; Restore<", ">Debugging<", ">Droid Control<",
        ">Droid Status<", ">Firmware Update<", ">Monitor<",
        ">Network<", ">Power<", ">Sequences<", ">Sounds<"
    };
    pos = tools;
    for (const char *name : toolsOrder) {
        const char *next = strstr(pos, name);
        TEST_ASSERT_NOT_NULL_MESSAGE(next, name);
        pos = next + strlen(name);
    }
}

void test_home_page_has_tools_nav_links() {
    TEST_ASSERT_TRUE(contains(WEB_PAGE_HOME, "/droid-control"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_HOME, "/monitor"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_HOME, "/update"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_HOME, "/safety"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_HOME, "/debugging"));
}

void test_home_page_has_viewport_meta() {
    TEST_ASSERT_TRUE(contains(WEB_PAGE_HOME, "viewport"));
}

void test_home_page_has_clean_cards_and_no_stats_strip() {
    TEST_ASSERT_FALSE(contains(WEB_PAGE_HOME, "bi-dr"));
    TEST_ASSERT_FALSE(contains(WEB_PAGE_HOME, "bi-do"));
    TEST_ASSERT_FALSE(contains(WEB_PAGE_HOME, "bi-au"));
    TEST_ASSERT_FALSE(contains(WEB_PAGE_HOME, "bi-wi"));
    TEST_ASSERT_FALSE(contains(WEB_PAGE_HOME, "bi-hp"));
    const char *safety = strstr(WEB_PAGE_HOME, "href=\"/safety\"");
    const char *tools  = strstr(WEB_PAGE_HOME, ">TOOLS<");
    const char *power  = strstr(WEB_PAGE_HOME, "href=\"/power\"");
    const char *net    = strstr(WEB_PAGE_HOME, "href=\"/network\"");
    TEST_ASSERT_NOT_NULL(safety);
    TEST_ASSERT_NOT_NULL(tools);
    TEST_ASSERT_NOT_NULL(power);
    TEST_ASSERT_NOT_NULL(net);
    TEST_ASSERT_TRUE(safety < tools);
    TEST_ASSERT_TRUE(tools < power);
    TEST_ASSERT_TRUE(tools < net);
}

// ---------------------------------------------------------------------------
// Config pages — shared endpoint + back-link checks
// ---------------------------------------------------------------------------

void test_serial_ports_page_uses_config_endpoint() {
    TEST_ASSERT_TRUE(contains(WEB_PAGE_SERIAL_PORTS, "/api/config"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_SERIAL_PORTS, "href=\"/\""));
}

void test_serial_ports_page_has_viewport_meta() {
    TEST_ASSERT_TRUE(contains(WEB_PAGE_SERIAL_PORTS, "viewport"));
}

void test_connectivity_page_has_all_sections() {
    TEST_ASSERT_TRUE(contains(WEB_PAGE_CONFIG_CONNECTIVITY, "/api/config"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_CONFIG_CONNECTIVITY, "href=\"/\""));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_CONFIG_CONNECTIVITY, "'xbr'"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_CONFIG_CONNECTIVITY, "'xbl'"));
    // xbr/xbl also address Snips Controllers (issue #204), not just the
    // legacy XBee pocket remotes -- this is the only reachable page for that
    // config, so the labels must say so.
    TEST_ASSERT_TRUE(contains(WEB_PAGE_CONFIG_CONNECTIVITY, "Snips Controller"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_CONFIG_CONNECTIVITY, "'wifion'"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_CONFIG_CONNECTIVITY, "'wifissid'"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_CONFIG_CONNECTIVITY, "'wifipassword'"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_CONFIG_CONNECTIVITY, "'wifichannel'"));
    // BT section uses standard section-label class (no custom bt-* styles needed)
    TEST_ASSERT_TRUE(contains(WEB_PAGE_CONFIG_CONNECTIVITY, "Bluetooth Controller"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_CONFIG_CONNECTIVITY, "'btcontrolleron'"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_CONFIG_CONNECTIVITY, "/api/bt/status"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_CONFIG_CONNECTIVITY, "/api/bt/scan"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_CONFIG_CONNECTIVITY, "/api/bt/pair"));
    // WCB Client section
    TEST_ASSERT_TRUE(contains(WEB_PAGE_CONFIG_CONNECTIVITY, "WCB Client"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_CONFIG_CONNECTIVITY, "'wcbenable'"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_CONFIG_CONNECTIVITY, "'wcboct2'"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_CONFIG_CONNECTIVITY, "'wcboct3'"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_CONFIG_CONNECTIVITY, "'wcbpassword'"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_CONFIG_CONNECTIVITY, "'wcbquantity'"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_CONFIG_CONNECTIVITY, "'wcbid'"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_CONFIG_CONNECTIVITY, "'outboundserial'"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_CONFIG_CONNECTIVITY, "/api/wcb/status"));
}

void test_connectivity_page_has_xbee_at_command_panel() {
    // PAN ID / coordinator role read+write over the module's own local AT
    // commands (issue #213) -- lives on the module itself, not params/EEPROM,
    // so this panel talks to its own dedicated endpoints rather than the
    // generic /api/config SCHEMA fields above it.
    TEST_ASSERT_TRUE(contains(WEB_PAGE_CONFIG_CONNECTIVITY, "/api/xbee/query"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_CONFIG_CONNECTIVITY, "/api/xbee/set"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_CONFIG_CONNECTIVITY, "/api/xbee/status"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_CONFIG_CONNECTIVITY, "PAN ID"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_CONFIG_CONNECTIVITY, "Set as Coordinator"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_CONFIG_CONNECTIVITY, "set as the coordinator"));
}

void test_connectivity_page_panid_uses_shared_edit_in_place_row() {
    // The PAN ID row must be built with the same buildRow() every other
    // setting on this page uses (display value + pencil -> input + SAVE/
    // cancel), not a hand-rolled always-editable input -- that's what made
    // it look different from every neighbouring row.
    TEST_ASSERT_TRUE(contains(WEB_PAGE_CONFIG_CONNECTIVITY, "buildRow({key: 'xbee-panid'"));
    // ...with only its SAVE handler swapped out, since this value lives on
    // the XBee module (its own AT command), not in /api/config.
    TEST_ASSERT_TRUE(contains(WEB_PAGE_CONFIG_CONNECTIVITY, "saveXbeePanId(this)"));
    TEST_ASSERT_FALSE(contains(WEB_PAGE_CONFIG_CONNECTIVITY, "xbee-panid-input"));
}

void test_connectivity_page_has_xbee_encryption_controls() {
    // EE is read live with the other module settings; KY (write-only on the
    // module) is set through the same shared edit-in-place row as PAN ID.
    TEST_ASSERT_TRUE(contains(WEB_PAGE_CONFIG_CONNECTIVITY, "cmd=EE"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_CONFIG_CONNECTIVITY, "buildRow({key: 'xbee-linkkey'"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_CONFIG_CONNECTIVITY, "saveXbeeLinkKey(this)"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_CONFIG_CONNECTIVITY, "disableXbeeEncryption()"));
    // Never query KY: the module won't return the key, and showing a
    // bogus "0" would look like a real value. The droid's own copy is shown
    // instead.
    TEST_ASSERT_FALSE(contains(WEB_PAGE_CONFIG_CONNECTIVITY, "query', 'cmd=KY"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_CONFIG_CONNECTIVITY, "/api/xbee/linkkey"));
}

void test_connectivity_page_link_key_is_typed_as_text() {
    // Same rules as a Snips controller (xbee_link_key.h): up to 16
    // characters from A-Z, 0-9, space and dash, lowercase uppercased as typed,
    // sent as text for the firmware to convert -- not as hex.
    TEST_ASSERT_TRUE(contains(WEB_PAGE_CONFIG_CONNECTIVITY,
                              "key: 'xbee-linkkey', label: 'Link Key', type: 'text', maxlength: 16"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_CONFIG_CONNECTIVITY, "/^[A-Z0-9 -]+$/"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_CONFIG_CONNECTIVITY, "keyInp.value.toUpperCase()"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_CONFIG_CONNECTIVITY, "replace(/ +$/, '')"));
    TEST_ASSERT_FALSE(contains(WEB_PAGE_CONFIG_CONNECTIVITY, "'cmd=KY&value='"));
}

void test_connectivity_page_sets_link_key_before_enabling_encryption() {
    // KY must land before EE=1, or the network re-forms encrypted with the
    // module's previous (on a fresh module, the public all-zero) key.
    const char* ky = strstr(WEB_PAGE_CONFIG_CONNECTIVITY, "'cmd=KY&text='");
    const char* ee = strstr(WEB_PAGE_CONFIG_CONNECTIVITY, "'cmd=EE&value=1'");
    TEST_ASSERT_NOT_NULL(ky);
    TEST_ASSERT_NOT_NULL(ee);
    TEST_ASSERT_TRUE(ky < ee);
}

void test_connectivity_page_disables_sleep_before_setting_coordinator() {
    // Digi's CE=1 (form network) requires SM=0 (sleep disabled) -- setting CE
    // first would just get rejected on a module currently configured to
    // sleep. The coordinator flow nests the CE=1 call inside the SM=0 call's
    // success callback, so SM=0 must appear earlier in the page source.
    const char* sm = strstr(WEB_PAGE_CONFIG_CONNECTIVITY, "cmd=SM&value=0");
    const char* ce = strstr(WEB_PAGE_CONFIG_CONNECTIVITY, "cmd=CE&value=1");
    TEST_ASSERT_NOT_NULL(sm);
    TEST_ASSERT_NOT_NULL(ce);
    TEST_ASSERT_TRUE(sm < ce);
}

void test_connectivity_page_keeps_coordinator_joining_open() {
    // Digi's default NJ=FE closes joining 254 s after the coordinator
    // starts. The panel reads NJ, offers Keep Open (NJ=FF), and Set as
    // Coordinator sends NJ=FF too -- after CE=1, since NJ only matters once
    // the module is the coordinator.
    TEST_ASSERT_TRUE(contains(WEB_PAGE_CONFIG_CONNECTIVITY, "'cmd=NJ'"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_CONFIG_CONNECTIVITY, "keepXbeeJoinOpen()"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_CONFIG_CONNECTIVITY, "function xbeeJoinWindowText"));
    const char* ce = strstr(WEB_PAGE_CONFIG_CONNECTIVITY, "cmd=CE&value=1");
    TEST_ASSERT_NOT_NULL(ce);
    TEST_ASSERT_NOT_NULL(strstr(ce, "cmd=NJ&value=FF"));
}

void test_audio_page_uses_config_endpoint() {
    TEST_ASSERT_TRUE(contains(WEB_PAGE_AUDIO, "/api/config"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_AUDIO, "href=\"/\""));
}

void test_rc_radio_page_uses_config_endpoint() {
    TEST_ASSERT_TRUE(contains(WEB_PAGE_RC_RADIO, "/api/config"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_RC_RADIO, "href=\"/\""));
}

void test_dome_page_uses_config_endpoint() {
    TEST_ASSERT_TRUE(contains(WEB_PAGE_DRIVE, "/api/config"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_DRIVE, "href=\"/\""));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_DRIVE, "data-tab=\"foot\""));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_DRIVE, "data-tab=\"dome\""));
}

// ---------------------------------------------------------------------------
// Config pages — SCHEMA key checks
// ---------------------------------------------------------------------------

void test_retired_general_settings_moved_to_new_homes() {
    TEST_ASSERT_TRUE(contains(WEB_PAGE_DRIVE, "id=\"goslow\""));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_DRIVE, "id=\"mix12\""));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_CONTROLLERS, "name=\"auto\""));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_CONTROLLERS, "Autocorrect Gestures"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_SERIAL_PORTS, "'serialbaud'"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_SERIAL_PORTS, "'serialdelim'"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_SERIAL_PORTS, "'serialeol'"));
    TEST_ASSERT_FALSE(contains(WEB_PAGE_SERIAL_PORTS, "auxserial3"));  // always on now
    TEST_ASSERT_TRUE(contains(WEB_PAGE_SERIAL_PORTS, "'i2cenable'"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_SERIAL_PORTS, "'myi2c'"));
}

void test_serial_ports_page_eol_has_lf_cr_crlf_options() {
    TEST_ASSERT_TRUE(contains(WEB_PAGE_SERIAL_PORTS, "'serialeol'"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_SERIAL_PORTS, "LF"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_SERIAL_PORTS, "CR"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_SERIAL_PORTS, "CRLF"));
    // Sentinel value 0 must be present for CRLF
    TEST_ASSERT_TRUE(contains(WEB_PAGE_SERIAL_PORTS, "'0'"));
}

void test_serial_ports_page_delimiter_uses_ascii_char_type() {
    TEST_ASSERT_TRUE(contains(WEB_PAGE_SERIAL_PORTS, "'serialdelim'"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_SERIAL_PORTS, "ascii-char"));
}

void test_estop_present_on_config_pages() {
    TEST_ASSERT_TRUE(contains(WEB_PAGE_SERIAL_PORTS, "/api/estop"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_AUDIO,        "/api/estop"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_SERVOS,       "/api/estop"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_MONITOR,      "/api/estop"));
}

void test_audio_page_schema_keys() {
    TEST_ASSERT_TRUE(contains(WEB_PAGE_AUDIO, "'volume'"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_AUDIO, "'volumeChA'"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_AUDIO, "'volumeChB'"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_AUDIO, "'startupem'"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_AUDIO, "'ackem'"));
    // Sound playback settings moved here from general
    TEST_ASSERT_TRUE(contains(WEB_PAGE_AUDIO, "'startup'"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_AUDIO, "'rndon'"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_AUDIO, "'mindelay'"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_AUDIO, "'maxdelay'"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_AUDIO, "'ackon'"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_AUDIO, "'seqpausemuse'"));
}

void test_info_json_has_free_heap() {
    String json = buildInfoJson("pwm", "pwm", "hcr", "amidala", "192.168.4.1", 27, 290816);
    TEST_ASSERT_TRUE(contains(json.c_str(), "\"sstr_used\":27"));
    TEST_ASSERT_TRUE(contains(json.c_str(), "\"free_heap\":290816"));
    TEST_ASSERT_FALSE(contains(json.c_str(), "sstr_max"));
}

void test_rc_radio_page_schema_keys() {
    TEST_ASSERT_TRUE(contains(WEB_PAGE_RC_RADIO, "'rcchn'"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_RC_RADIO, "'rvrmin'"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_RC_RADIO, "'fst'"));
}

void test_dome_page_schema_keys() {
    TEST_ASSERT_TRUE(contains(WEB_PAGE_DRIVE, "'domehw'"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_DRIVE, "'domespeed'"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_DRIVE, "'domeflip'"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_DRIVE, "'domercaddr'"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_DRIVE, "label:'Calibrate Home'"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_DRIVE, "btnLabel:'Run'"));
    TEST_ASSERT_FALSE(contains(WEB_PAGE_DRIVE, "Dome Commands"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_DRIVE, ".drive-section .row-label"));
}

void test_drive_page_shows_hardware_type() {
    TEST_ASSERT_TRUE(contains(WEB_PAGE_DRIVE, "DRIVE_HW_LABELS"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_DRIVE, "id=\"drive-hw\""));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_DRIVE, "drivehw"));
}

void test_monitor_page_uses_monitor_api() {
    TEST_ASSERT_TRUE(contains(WEB_PAGE_MONITOR, "/api/monitor"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_MONITOR, "href=\"/\""));
}

void test_monitor_page_has_send_and_pause_ui() {
    TEST_ASSERT_TRUE(contains(WEB_PAGE_MONITOR, "sendCmd"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_MONITOR, "togglePause"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_MONITOR, "clearLog"));
}

// Regression: Clear used to reset _seq to -1, which poll() treats as "first
// load, show the server's entire current buffer" -- so the very next poll
// after Clear immediately re-populated everything that had just been wiped.
// clearLog() must leave _seq alone so only genuinely new lines reappear.
void test_monitor_page_clear_does_not_replay_history() {
    TEST_ASSERT_TRUE(contains(WEB_PAGE_MONITOR, "function clearLog() { logEl.innerHTML = ''; _entries = []; }"));
}

// Regression: Resume used to call a plain poll(), which appends every line
// that arrived on the server while paused -- a surprising "catch-up dump"
// for a control most users expect to mean "stop watching". Resume must
// silently resync to the server's current seq instead of replaying it.
void test_monitor_page_resume_does_not_replay_paused_traffic() {
    TEST_ASSERT_TRUE(contains(WEB_PAGE_MONITOR, "poll(_seq !== -1)"));
}

void test_monitor_page_has_wcb_filter_gated_on_status() {
    TEST_ASSERT_TRUE(contains(WEB_PAGE_MONITOR, "id=\"f-WCB\""));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_MONITOR, "/api/wcb/status"));
}

// Regression: the S1 filter button used to be shown unconditionally even
// though wifi_ap.cpp compiles out S1's RX tap entirely when the RoboClaw
// dome drive is active (ROBOCLAW_SERIAL), so the button sat there and never
// showed any traffic. It must start hidden like S2/WCB and only be unhidden
// once /api/info's serial1_role (issue #147 -- the port a binary protocol
// actually occupies is now a runtime fact, not implied by the compiled dome
// variant alone) confirms nothing has claimed it.
void test_monitor_page_s1_filter_gated_on_dome_variant() {
    TEST_ASSERT_TRUE(contains(WEB_PAGE_MONITOR,
        "id=\"f-S1\" onclick=\"toggleFilter('S1')\" title=\"S1 — Serial 1 header\" hidden"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_MONITOR, "d.serial1_role === 'unused'"));
}

// Amidala's own console output (boot banner, config dumps, command replies --
// see console.cpp's teeConsoleToMonitor()) is teed into the monitor labeled
// "LOG: ". It must have its own always-visible filter button (unlike
// S1/S2/WCB, it isn't gated on any runtime-optional feature -- the console
// always exists) and be recognized by portOf() so it gets its own toggle
// instead of falling through to "always show, no filter".
void test_monitor_page_has_log_filter_for_console_output() {
    // No "hidden" attribute -- unlike S1/S2/WCB, LOG isn't gated on any
    // runtime-optional feature, so the tag must close right after title.
    TEST_ASSERT_TRUE(contains(WEB_PAGE_MONITOR,
        "id=\"f-LOG\" onclick=\"toggleFilter('LOG')\" title=\"LOG — Amidala's own console output (boot, config dumps, command replies)\">LOG</button>"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_MONITOR, "S\\d|MESH|LOG"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_MONITOR, "LOG: true"));
}

// Regression coverage for the log-clears-itself bug: poll() used to rebuild
// the entire DOM from scratch every 1.5s (logEl.innerHTML = '' then
// re-render), resetting scroll position on every tick and making the log
// look like it cleared itself while scrolled up to read something. Fixed
// by accumulating a growing client-side history and only appending new
// lines each poll -- assert the page actually ships that fix, not the old
// wholesale-replace behavior. A later cap that trimmed old entries/DOM
// nodes once the client history grew large was removed on request -- nodes
// must persist for the life of the page view, so also assert there's no
// trim/slice of _entries left in appendEntries().
void test_monitor_page_appends_instead_of_rebuilding_on_poll() {
    TEST_ASSERT_TRUE(contains(WEB_PAGE_MONITOR, "appendEntries"));
    TEST_ASSERT_FALSE(contains(WEB_PAGE_MONITOR, "MAX_CLIENT_LINES"));
    TEST_ASSERT_FALSE(contains(WEB_PAGE_MONITOR, "_entries.slice"));
}

void test_servos_page_uses_config_endpoint() {
    TEST_ASSERT_TRUE(contains(WEB_PAGE_SERVOS, "/api/servos"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_SERVOS, "/api/config"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_SERVOS, "href=\"/\""));
}

void test_servos_page_has_edit_ui() {
    TEST_ASSERT_TRUE(contains(WEB_PAGE_SERVOS, "var ServosUI"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_SERVOS, "applyCapiEdit"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_SERVOS, "applyAmidalaEdit"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_SERVOS, "applyManualEdit"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_SERVOS, "/api/servos/override"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_SERVOS, "/api/servos/manual"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_SERVOS, "/api/servos/manual/delete"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_SERVOS, "Maestro Control Center"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_SERVOS, "key: 's'"));
}

void test_serial_strings_page_uses_config_endpoint() {
    TEST_ASSERT_TRUE(contains(WEB_PAGE_SERIAL_STRINGS, "/api/config"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_SERIAL_STRINGS, "href=\"/\""));
}

void test_serial_strings_page_has_add_and_delete_ui() {
    TEST_ASSERT_TRUE(contains(WEB_PAGE_SERIAL_STRINGS, "addStr"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_SERIAL_STRINGS, "delStr"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_SERIAL_STRINGS, "sstr_del_"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_SERIAL_STRINGS, "confirm"));
}

void test_serial_strings_page_has_send_button() {
    TEST_ASSERT_TRUE(contains(WEB_PAGE_SERIAL_STRINGS, "sendStr"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_SERIAL_STRINGS, "sendCurrent"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_SERIAL_STRINGS, "/api/gadget-cmd"));
}

// P3.2: the command library and its picker are inlined into the Commands page
// (and only there: the library is ~21 KB of flash per page that links it).
void test_serial_strings_page_has_library_picker() {
    TEST_ASSERT_TRUE(contains(WEB_PAGE_SERIAL_STRINGS, "var COMMAND_LIBRARY ="));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_SERIAL_STRINGS, "var CommandPicker ="));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_SERIAL_STRINGS, "id=\"pk-host\""));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_SERIAL_STRINGS, "/api/capi/commands"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_SERIAL_STRINGS, "CommandPicker.setCapiBoards"));
    // Editing the text by hand lets the picker follow it or let go of it.
    TEST_ASSERT_TRUE(contains(WEB_PAGE_SERIAL_STRINGS, "CommandPicker.rawEdited(this.value)"));
    // Save and Send refuse a command the picker says is wrong.
    TEST_ASSERT_TRUE(contains(WEB_PAGE_SERIAL_STRINGS, "CommandPicker.problem()"));
    // The delimiter warning needs the droid's delimiter.
    TEST_ASSERT_TRUE(contains(WEB_PAGE_SERIAL_STRINGS, "_cfg.serialdelim"));
    TEST_ASSERT_FALSE(contains(WEB_PAGE_HOME, "var COMMAND_LIBRARY ="));
    TEST_ASSERT_FALSE(contains(WEB_PAGE_CONTROLLERS, "var COMMAND_LIBRARY ="));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_CONTROLLERS, "var CapiAction ="));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_CONTROLLERS, "/api/capi/commands"));
}

void test_serial_strings_page_has_filter_bar() {
    TEST_ASSERT_TRUE(contains(WEB_PAGE_SERIAL_STRINGS, "sstr-filter"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_SERIAL_STRINGS, "Filter commands"));
}

// ---------------------------------------------------------------------------
// buildFullConfigJson — JSON content
// ---------------------------------------------------------------------------

// AmidalaParameters::init() uses internal statics, so calling it on multiple
// instances in one process only fully initialises the first one.  For JSON
// builder tests we set fields explicitly after memset so every test is
// independent regardless of execution order.
static AmidalaParameters makeParams() {
    AmidalaParameters p;
    memset(&p, 0, sizeof(p));
    p.volume      = 50;
    p.startup     = true;
    p.rndon       = true;
    p.ackon        = false;
    p.seqpausemuse = true;
    p.goslow      = false;
    p.mix12       = false;
    p.autocorrect = false;
    p.mindelay    = 60;
    p.maxdelay    = 120;
    p.serialbaud  = 9600;
    p.serialdelim = ':';
    p.serialeol   = 13;
    p.myi2c       = 0;
    return p;
}

void test_full_config_json_has_the_muse_folder() {
    AmidalaParameters p = makeParams();
    strcpy(p.musefolder, "happy");
    String json = buildFullConfigJson(p);
    TEST_ASSERT_NOT_NULL(strstr(json.c_str(), "\"musefolder\":\"happy\""));
}

void test_full_config_json_has_liboff() {
    AmidalaParameters p = makeParams();
    strcpy(p.liboff, "flthyhp,wcb");
    String json = buildFullConfigJson(p);
    TEST_ASSERT_NOT_NULL(strstr(json.c_str(), "\"liboff\":\"flthyhp,wcb\""));
}

void test_full_config_json_wraps_in_braces() {
    AmidalaParameters p = makeParams();
    String json = buildFullConfigJson(p);
    const char* s = json.c_str();
    TEST_ASSERT_EQUAL('{', s[0]);
    TEST_ASSERT_EQUAL('}', s[strlen(s) - 1]);
}

void test_full_config_json_no_trailing_comma() {
    AmidalaParameters p = makeParams();
    String json = buildFullConfigJson(p);
    const char* s = json.c_str();
    TEST_ASSERT_NOT_EQUAL(',', s[strlen(s) - 2]);
}

void test_full_config_json_general_keys() {
    AmidalaParameters p = makeParams();
    String json = buildFullConfigJson(p);
    const char* s = json.c_str();
    TEST_ASSERT_TRUE(contains(s, "\"volume\""));
    TEST_ASSERT_TRUE(contains(s, "\"startup\""));
    TEST_ASSERT_TRUE(contains(s, "\"rndon\""));
    TEST_ASSERT_TRUE(contains(s, "\"mindelay\""));
    TEST_ASSERT_TRUE(contains(s, "\"maxdelay\""));
    TEST_ASSERT_TRUE(contains(s, "\"ackon\""));
    TEST_ASSERT_TRUE(contains(s, "\"goslow\""));
    TEST_ASSERT_TRUE(contains(s, "\"mix12\""));
    TEST_ASSERT_TRUE(contains(s, "\"auto\""));
    TEST_ASSERT_TRUE(contains(s, "\"serialbaud\""));
    TEST_ASSERT_TRUE(contains(s, "\"serialdelim\""));
    TEST_ASSERT_TRUE(contains(s, "\"serialeol\""));
    TEST_ASSERT_TRUE(contains(s, "\"i2cenable\""));
    TEST_ASSERT_TRUE(contains(s, "\"myi2c\""));
}

void test_full_config_json_wifi_keys() {
    AmidalaParameters p = makeParams();
    strncpy(p.wifiSSID, "amidala", sizeof(p.wifiSSID));
    p.wifichannel = 11;
    String json = buildFullConfigJson(p);
    const char* s = json.c_str();
    TEST_ASSERT_TRUE(contains(s, "\"wifion\""));
    TEST_ASSERT_TRUE(contains(s, "\"wifissid\""));
    TEST_ASSERT_TRUE(contains(s, "\"wifipassword\""));
    TEST_ASSERT_TRUE(contains(s, "\"wifissid\":\"amidala\""));
    TEST_ASSERT_TRUE(contains(s, "\"wifichannel\":11"));
}

void test_full_config_json_debugmode_false_by_default() {
    AmidalaParameters p = makeParams();  // debugmode left zeroed = false
    String json = buildFullConfigJson(p);
    TEST_ASSERT_TRUE(contains(json.c_str(), "\"debugmode\":\"n\""));
}

void test_full_config_json_debugmode_true() {
    AmidalaParameters p = makeParams();
    p.debugmode = true;
    String json = buildFullConfigJson(p);
    TEST_ASSERT_TRUE(contains(json.c_str(), "\"debugmode\":\"y\""));
}

void test_full_config_json_xbee_hex_format() {
    AmidalaParameters p = makeParams();
    p.xbr = 0x0A1B2C3D;
    p.xbl = 0x00000000;
    String json = buildFullConfigJson(p);
    TEST_ASSERT_TRUE(contains(json.c_str(), "\"xbr\":\"0A1B2C3D\""));
    TEST_ASSERT_TRUE(contains(json.c_str(), "\"xbl\":\"00000000\""));
}

void test_full_config_json_btaddr_empty_by_default() {
    AmidalaParameters p = makeParams();
    String json = buildFullConfigJson(p);
    TEST_ASSERT_TRUE(contains(json.c_str(), "\"btaddr\":\"\""));
}

void test_full_config_json_btaddr_stored_correctly() {
    AmidalaParameters p = makeParams();
    strncpy(p.btaddr, "AA:BB:CC:DD:EE:FF", sizeof(p.btaddr));
    String json = buildFullConfigJson(p);
    TEST_ASSERT_TRUE(contains(json.c_str(), "\"btaddr\":\"AA:BB:CC:DD:EE:FF\""));
}

void test_full_config_json_btcontrolleron_false_by_default() {
    AmidalaParameters p = makeParams(); // btcontrolleron left zeroed = false
    String json = buildFullConfigJson(p);
    TEST_ASSERT_TRUE(contains(json.c_str(), "\"btcontrolleron\":\"n\""));
}

void test_full_config_json_btcontrolleron_true() {
    AmidalaParameters p = makeParams();
    p.btcontrolleron = true;
    String json = buildFullConfigJson(p);
    TEST_ASSERT_TRUE(contains(json.c_str(), "\"btcontrolleron\":\"y\""));
}

void test_full_config_json_wcbenable_false_by_default() {
    AmidalaParameters p = makeParams(); // wcbenable left zeroed = false
    String json = buildFullConfigJson(p);
    TEST_ASSERT_TRUE(contains(json.c_str(), "\"wcbenable\":\"n\""));
}

void test_full_config_json_wcb_identity_stored_correctly() {
    AmidalaParameters p = makeParams();
    p.wcbenable = true;
    p.wcboct2 = 10;
    p.wcboct3 = 20;
    strncpy(p.wcbpassword, "hunter2mesh", sizeof(p.wcbpassword));
    p.wcbquantity = 8;
    p.wcbid = 3;
    p.outboundserial = 1;
    String json = buildFullConfigJson(p);
    const char* s = json.c_str();
    TEST_ASSERT_TRUE(contains(s, "\"wcbenable\":\"y\""));
    TEST_ASSERT_TRUE(contains(s, "\"wcboct2\":\"0A\""));
    TEST_ASSERT_TRUE(contains(s, "\"wcboct3\":\"14\""));
    TEST_ASSERT_TRUE(contains(s, "\"wcbpassword\":\"hunter2mesh\""));
    TEST_ASSERT_TRUE(contains(s, "\"wcbquantity\":8"));
    TEST_ASSERT_TRUE(contains(s, "\"wcbid\":3"));
    TEST_ASSERT_TRUE(contains(s, "\"outboundserial\":1"));
}

void test_full_config_json_hcrlink() {
    AmidalaParameters p = makeParams();
    TEST_ASSERT_TRUE(contains(buildFullConfigJson(p).c_str(), "\"hcrlink\":0"));
    p.hcrlink = 1;
    TEST_ASSERT_TRUE(contains(buildFullConfigJson(p).c_str(), "\"hcrlink\":1"));
}

void test_full_config_json_dps_powers() {
    AmidalaParameters p = makeParams();
    p.dps1powers = 9;
    p.dps2powers = 6;
    String s = buildFullConfigJson(p);
    TEST_ASSERT_TRUE(contains(s.c_str(), "\"dps1powers\":9"));
    TEST_ASSERT_TRUE(contains(s.c_str(), "\"dps2powers\":6"));
}

void test_full_config_json_dps_serial_ports() {
    AmidalaParameters p = makeParams();
    p.dpsPort[0] = OptionalSerialPort::kNone;
    p.dpsBaud[0] = 115200;
    String s = buildFullConfigJson(p);
    TEST_ASSERT_TRUE(contains(s.c_str(), "\"dpsport1\":\"none\",\"dpsbaud1\":115200"));
    p.dpsPort[1] = OptionalSerialPort::kSerial2;
    p.dpsBaud[1] = 57600;
    s = buildFullConfigJson(p);
    TEST_ASSERT_TRUE(contains(s.c_str(), "\"dpsport2\":\"serial2\",\"dpsbaud2\":57600,\"dpswcb2\":\"\""));
    // Behind a WCB, the port on the WCB.
    p.dpsPort[0] = OptionalSerialPort::kWcb;
    strcpy(p.dpsWcb[0], "W2S3");
    s = buildFullConfigJson(p);
    TEST_ASSERT_TRUE(contains(s.c_str(), "\"dpsport1\":\"wcb\",\"dpsbaud1\":115200,\"dpswcb1\":\"W2S3\""));
}

void test_full_config_json_maestro() {
    AmidalaParameters p = makeParams();
    p.maestroPort = OptionalSerialPort::kSerial1;
    p.maestroBaud = 57600;
    p.maestroDev = 5;
    String s = buildFullConfigJson(p);
    TEST_ASSERT_TRUE(contains(s.c_str(), "\"maestroport\":\"serial1\",\"maestrobaud\":57600,\"maestrodev\":5"));
}

void test_full_config_json_can_routes() {
    AmidalaParameters p = makeParams();
    String s = buildFullConfigJson(p);
    TEST_ASSERT_TRUE(contains(s.c_str(), "\"canroute1\":\"\""));
    can_routes::parseRoute("30,BD:", p.canRoutes[0]);
    s = buildFullConfigJson(p);
    TEST_ASSERT_TRUE(contains(s.c_str(), "\"canroute1\":\"30,BD:\""));
    TEST_ASSERT_TRUE(contains(s.c_str(), "\"canroute8\":\"\""));
}

void test_network_page_explains_a_bootloader_handoff() {
    TEST_ASSERT_TRUE(contains(WEB_PAGE_NETWORK, "if (u.handed_off && u.state === 'sending' && !u.sent)"));
}

void test_network_page_edits_can_routes() {
    TEST_ASSERT_TRUE(contains(WEB_PAGE_NETWORK, "saveSetting('canroute'+row.dataset.i"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_NETWORK, "id=\"cmd-sec\""));
}

// Power boards pick a port on the Serial Ports page: never one a motor link
// or the other board holds, and a motor link isn't offered a board's port.
void test_serial_ports_page_has_power_board_rows() {
    TEST_ASSERT_TRUE(contains(WEB_PAGE_SERIAL_PORTS, "'Power Board ' + slot + ' Serial Port'"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_SERIAL_PORTS, "key: 'dpsbaud' + slot"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_SERIAL_PORTS, "if (motorHolds(d, v) || (holder !== 0 && holder !== slot) || d.maestroport === v) return;"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_SERIAL_PORTS, "dpsSlotOn(d, v) === 0"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_SERIAL_PORTS, "dpsport[12]"));
}

// A Maestro takes a port no motor link or power board holds, and its port
// isn't offered to them; the page lists its commands and points a Maestro
// on a WCB at the WCB's own ;M commands.
void test_serial_ports_page_has_a_maestro_section() {
    TEST_ASSERT_TRUE(contains(WEB_PAGE_SERIAL_PORTS, "key: 'maestroport', label: 'Maestro Serial Port'"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_SERIAL_PORTS, "if (motorHolds(d, v) || dpsSlotOn(d, v) !== 0) return;"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_SERIAL_PORTS, "(dpsSlotOn(d, v) === 0 && d.maestroport !== v)"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_SERIAL_PORTS, "key: 'maestrobaud'"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_SERIAL_PORTS, "key: 'maestrodev'"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_SERIAL_PORTS, "<code>MA,sub,4</code>"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_SERIAL_PORTS, "<code>;M11</code>"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_SERIAL_PORTS, "|maestroport|serialdelim|i2cenable)$/"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_SERIAL_PORTS, "PORT_LABELS.serial1 + ' and ' + PORT_LABELS.serial2 + ' are both in use"));
}

// A power board can sit behind a WCB instead: its WCB port replaces the
// baud, with the ?MAP line to set up and the rules that come with it.
void test_serial_ports_page_offers_a_wcb_for_power_boards() {
    TEST_ASSERT_TRUE(contains(WEB_PAGE_SERIAL_PORTS, "opts.push({v: 'wcb', l: 'Through a WCB (on '"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_SERIAL_PORTS, "key: 'dpswcb' + slot"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_SERIAL_PORTS, "?MAP,SERIAL,"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_SERIAL_PORTS, "behind a WCB must be circuit"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_SERIAL_PORTS, "dpswcb[12]"));
}

// With WCB Client on, a board on another WCB maps its port straight to
// Amidala's WCB id over the mesh, and the page gives that exact line.
void test_serial_ports_page_maps_a_remote_wcb_over_the_mesh() {
    TEST_ASSERT_TRUE(contains(WEB_PAGE_SERIAL_PORTS, "var mesh = d.wcbenable === 'y' && d.wcbid > 0;"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_SERIAL_PORTS, "',W' + d.wcbid + 'S1</code>"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_SERIAL_PORTS, "to keep the mesh quiet"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_SERIAL_PORTS, "Or turn on WCB Client on the Connectivity page"));
}

void test_serial_ports_page_labels_conflicted_saved_port() {
    TEST_ASSERT_TRUE(contains(WEB_PAGE_SERIAL_PORTS, "var cur = d['dpsport' + slot];"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_SERIAL_PORTS, "l: PORT_LABELS[cur] + ' (conflict)'"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_SERIAL_PORTS, "l: PORT_LABELS[d.maestroport] + ' (conflict)'"));
}

// The Power pages say when a board behind a WCB is at the wrong port, and
// that its SERIAL_BAUD can't be set from here.
void test_power_pages_handle_boards_behind_a_wcb() {
    const char *pages[] = {WEB_PAGE_POWER, WEB_PAGE_POWER_CIRCUIT};
    for (const char *p : pages) {
        TEST_ASSERT_TRUE(contains(p, "_data.serial_problems[id-1]"));
        TEST_ASSERT_TRUE(contains(p, "wcbProblem(c.id) + alertBox(c)"));
    }
    TEST_ASSERT_TRUE(contains(WEB_PAGE_POWER_CIRCUIT, "WCB_PARAM_NOTES[p.name]"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_POWER_CIRCUIT, "the WCB port it’s on must be at 115200"));
}

void test_power_page_shows_the_serial_port_and_links_to_its_setting() {
    TEST_ASSERT_TRUE(contains(WEB_PAGE_POWER, "_data.serial_ports[slot-1]"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_POWER, "<a href=\"/config/serial-ports\">Serial &amp; I&#178;C</a>"));
}

void test_audio_page_has_hcr_serial_configuration_toggle() {
    // Only relevant to an HCR audio board -- the row must be gated on it.
    TEST_ASSERT_TRUE(contains(WEB_PAGE_AUDIO, "'hcrlink'"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_AUDIO, "label:'HCR Link'"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_AUDIO, "WCB Native"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_AUDIO, "key:'hcrlink'"));
    // A DroidCANBridge only where there's CAN, with the bridge's label beside it.
    TEST_ASSERT_TRUE(contains(WEB_PAGE_AUDIO, "if (d.can_available || String(d.hcrlink) === '2') o.push({v:'2', l:'DroidCANBridge'});"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_AUDIO, "key:'hcrbridge',      label:'Bridge Label', type:'text', maxlength:32, when:HCR_BRIDGE"));
}

void test_audio_page_lets_the_audio_board_be_chosen() {
    // Editable (it applies live), with HCR and None, and no VMusic left.
    TEST_ASSERT_TRUE(contains(WEB_PAGE_AUDIO, "key:'audiohw',        label:'Audio Board',        type:'select'"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_AUDIO, "{v:'hcr'"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_AUDIO, "{v:'none'"));
    TEST_ASSERT_FALSE(contains(WEB_PAGE_AUDIO, "vmusic"));
    // Its sections are picked at load, so a change reloads the page.
    TEST_ASSERT_TRUE(contains(WEB_PAGE_AUDIO, "key === 'audiohw'"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_AUDIO, "location.reload()"));
}

void test_full_config_json_reports_no_audio_board() {
    AmidalaParameters p = makeParams();
    p.audiohw = AUDIO_HW_NONE;
    String json = buildFullConfigJson(p);
    TEST_ASSERT_TRUE(contains(json.c_str(), "\"audiohw\":\"none\""));
}

void test_full_config_json_audio_keys() {
    AmidalaParameters p = makeParams();
    p.audiohw = AUDIO_HW_HCR;
    String json = buildFullConfigJson(p);
    const char* s = json.c_str();
    TEST_ASSERT_TRUE(contains(s, "\"audiohw\":\"hcr\""));
    TEST_ASSERT_TRUE(contains(s, "\"volumeChA\""));
    TEST_ASSERT_TRUE(contains(s, "\"volumeChB\""));
    TEST_ASSERT_TRUE(contains(s, "\"startupem\""));
    TEST_ASSERT_TRUE(contains(s, "\"ackem\""));
}

void test_full_config_json_rc_radio_keys() {
    AmidalaParameters p = makeParams();
    String json = buildFullConfigJson(p);
    const char* s = json.c_str();
    TEST_ASSERT_TRUE(contains(s, "\"rcchn\""));
    TEST_ASSERT_TRUE(contains(s, "\"rcd\""));
    TEST_ASSERT_TRUE(contains(s, "\"fst\""));
    TEST_ASSERT_TRUE(contains(s, "\"rvrmin\""));
    TEST_ASSERT_TRUE(contains(s, "\"j1adjv\""));
}

void test_full_config_json_dome_keys() {
    AmidalaParameters p = makeParams();
    String json = buildFullConfigJson(p);
    const char* s = json.c_str();
    TEST_ASSERT_TRUE(contains(s, "\"domespeed\""));
    TEST_ASSERT_TRUE(contains(s, "\"domeflip\""));
    TEST_ASSERT_TRUE(contains(s, "\"domeimu\""));
    TEST_ASSERT_TRUE(contains(s, "\"domercaddr\""));
    TEST_ASSERT_TRUE(contains(s, "\"domestall\""));
    TEST_ASSERT_TRUE(contains(s, "\"domeerrlog\""));
}

void test_full_config_json_default_volume() {
    AmidalaParameters p = makeParams();
    String json = buildFullConfigJson(p);
    TEST_ASSERT_TRUE(contains(json.c_str(), "\"volume\":50"));
}

void test_full_config_json_bool_true_encodes_as_y() {
    AmidalaParameters p = makeParams();
    String json = buildFullConfigJson(p);
    TEST_ASSERT_TRUE(contains(json.c_str(), "\"startup\":\"y\""));
    TEST_ASSERT_TRUE(contains(json.c_str(), "\"rndon\":\"y\""));
    TEST_ASSERT_TRUE(contains(json.c_str(), "\"seqpausemuse\":\"y\""));
}

void test_full_config_json_bool_false_encodes_as_n() {
    AmidalaParameters p = makeParams();
    String json = buildFullConfigJson(p);
    TEST_ASSERT_TRUE(contains(json.c_str(), "\"ackon\":\"n\""));
    TEST_ASSERT_TRUE(contains(json.c_str(), "\"goslow\":\"n\""));
}

void test_full_config_json_reflects_changed_volume() {
    AmidalaParameters p = makeParams();
    p.volume = 77;
    String json = buildFullConfigJson(p);
    TEST_ASSERT_TRUE(contains(json.c_str(), "\"volume\":77"));
}

void test_full_config_json_reflects_changed_serialbaud() {
    AmidalaParameters p = makeParams();
    p.serialbaud = 115200;
    String json = buildFullConfigJson(p);
    TEST_ASSERT_TRUE(contains(json.c_str(), "\"serialbaud\":115200"));
}

void test_full_config_json_servos_array() {
    AmidalaParameters p = makeParams(); // S[] is zeroed
    String json = buildFullConfigJson(p);
    TEST_ASSERT_TRUE(contains(json.c_str(), "\"servos\":["));
}

// Each servo names its owner when this build's drive or dome uses it
// (servo_channels.h): the Servos page labels it, the Controllers page warns.
void test_full_config_json_servos_name_their_owner() {
    AmidalaParameters p = makeParams();
    for (int i = 0; i < 5; i++) p.pinRole[i] = PinRoleType::kServo;
    String json = buildFullConfigJson(p);
    servo_channels::Channels c = servo_channels::build();
    for (int ch = 0; ch < 5; ch++) {
        const char* owner = servo_channels::label(servo_channels::ownerOf(c, ch));
        if (!*owner) continue;
        std::string want = std::string("\"o\":\"") + owner + "\"";
        TEST_ASSERT_TRUE_MESSAGE(contains(json.c_str(), want.c_str()), want.c_str());
    }
    // A free channel carries no "o".
    int owned = 0;
    for (int ch = 0; ch < 5; ch++) owned += !servo_channels::isFree(c, ch);
    int count = 0;
    for (const char* q = json.c_str(); (q = strstr(q, "\"o\":\"")) != nullptr; q++) count++;
    TEST_ASSERT_EQUAL(owned, count);
    TEST_ASSERT_TRUE(contains(WEB_PAGE_SERVOS, "Reserved by "));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_CONTROLLERS, "servoOwner"));
}

void test_full_config_json_servos_channel_fields() {
    AmidalaParameters p = makeParams();
    // makeParams() leaves pinRole[] all-zero (kDout), so getServoCount()
    // would be 0 and the servos array empty (issue #133, live-truncated) --
    // give channel 0 a servo-typed pin so it's actually emitted.
    p.pinRole[0] = PinRoleType::kServo;  // GPIO1
    p.S[0].min = 10;
    p.S[0].max = 170;
    p.S[0].n   = 90;
    p.S[0].d   = 5;
    p.S[0].t   = -3;
    p.S[0].s   = 75;
    p.S[0].r   = true;
    String json = buildFullConfigJson(p);
    const char* s = json.c_str();
    TEST_ASSERT_TRUE(contains(s, "\"min\":10"));
    TEST_ASSERT_TRUE(contains(s, "\"max\":170"));
    TEST_ASSERT_TRUE(contains(s, "\"sp\":75"));
    TEST_ASSERT_TRUE(contains(s, "\"r\":1"));
}

void test_full_config_json_assignable_pins_array() {
    // Fixed constant (pin_assignment.h's kAssignablePins) -- exact match.
    AmidalaParameters p = makeParams();
    String json = buildFullConfigJson(p);
    TEST_ASSERT_TRUE(contains(json.c_str(), "\"assignablePins\":[1,2,3,4,5,6,39,40,41,42,47]"));
}

void test_full_config_json_pin_role_fields() {
    // makeParams() leaves pinRole[] all-zero -- every pin defaults to kDout
    // (enum value 0) -- so doutPins should list the whole pool by default.
    AmidalaParameters p = makeParams();
    String json = buildFullConfigJson(p);
    const char* s = json.c_str();
    TEST_ASSERT_TRUE(contains(s, "\"pinRoles\":[\"dout\",\"dout\",\"dout\",\"dout\",\"dout\","
                              "\"dout\",\"dout\",\"dout\",\"dout\",\"dout\",\"dout\"]"));
    TEST_ASSERT_TRUE(contains(s, "\"doutPins\":[1,2,3,4,5,6,39,40,41,42,47]"));
    TEST_ASSERT_TRUE(contains(s, "\"analogPins\":[]"));
}

void test_full_config_json_pin_role_fields_reflect_reassignment() {
    AmidalaParameters p = makeParams();
    p.pinRole[0] = PinRoleType::kServo;   // GPIO1
    p.pinRole[1] = PinRoleType::kAnalog;  // GPIO2
    p.pinRole[7] = PinRoleType::kHall;    // GPIO40
    String json = buildFullConfigJson(p);
    const char* s = json.c_str();
    TEST_ASSERT_TRUE(contains(s, "\"pinRoles\":[\"servo\",\"analog\",\"dout\",\"dout\",\"dout\","
                              "\"dout\",\"dout\",\"hall\",\"dout\",\"dout\",\"dout\"]"));
    TEST_ASSERT_TRUE(contains(s, "\"doutPins\":[3,4,5,6,39,41,42,47]"));
    TEST_ASSERT_TRUE(contains(s, "\"analogPins\":[2]"));
}

void test_full_config_json_sstr_empty_array() {
    AmidalaParameters p = makeParams(); // serialcount == 0
    String json = buildFullConfigJson(p);
    TEST_ASSERT_TRUE(contains(json.c_str(), "\"sstr\":[]"));
}

void test_full_config_json_sstr_with_entries() {
    AmidalaParameters p = makeParams();
    p.serialcount = 2;
    strncpy(p.Str[0].name, "Leia Sequence", sizeof(p.Str[0].name));
    strncpy(p.Str[0].str,  ":LD00",         sizeof(p.Str[0].str));
    strncpy(p.Str[1].name, "Happy R2",      sizeof(p.Str[1].name));
    strncpy(p.Str[1].str,  ":001",          sizeof(p.Str[1].str));
    String json = buildFullConfigJson(p);
    const char* s = json.c_str();
    TEST_ASSERT_TRUE(contains(s, "\"sstr\":["));
    TEST_ASSERT_TRUE(contains(s, "\"n\":\"Leia Sequence\""));
    TEST_ASSERT_TRUE(contains(s, "\"s\":\":LD00\""));
    TEST_ASSERT_TRUE(contains(s, "\"n\":\"Happy R2\""));
}

// ---------------------------------------------------------------------------
// Library config page (formerly Gadgets)
// ---------------------------------------------------------------------------

void test_library_page_uses_config_endpoint() {
    TEST_ASSERT_TRUE(contains(WEB_PAGE_LIBRARY, "/api/config"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_LIBRARY, "href=\"/\""));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_LIBRARY, "<title>Library"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_LIBRARY, "var COMMAND_LIBRARY ="));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_LIBRARY, "liboff"));
    TEST_ASSERT_FALSE(contains(WEB_PAGE_LIBRARY, "gadgets_cfg"));
    TEST_ASSERT_FALSE(contains(WEB_PAGE_LIBRARY, "/api/gadget-cmd"));
}

void test_library_page_includes_uppity_spinner_in_library() {
    TEST_ASSERT_TRUE(contains(WEB_PAGE_LIBRARY, "\"id\":\"uppity\""));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_LIBRARY, ":PH"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_LIBRARY, "#PSC"));
    TEST_ASSERT_FALSE(contains(WEB_PAGE_LIBRARY, "gadgets_cfg"));
}

void test_droid_control_has_axes_tab() {
    // Auto-shown Axes tab (AXIS v1); legacy Gadgets tab was retired
    TEST_ASSERT_TRUE(contains(WEB_PAGE_DROID_CONTROL, "id=\"axes-tab\""));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_DROID_CONTROL, "/api/axes"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_DROID_CONTROL, "var AxesUI"));
    TEST_ASSERT_FALSE(contains(WEB_PAGE_DROID_CONTROL, "data-tab=\"gadgets\""));
}

// ---------------------------------------------------------------------------
// Safety page
// ---------------------------------------------------------------------------

void test_safety_page_uses_config_endpoint() {
    TEST_ASSERT_TRUE(contains(WEB_PAGE_SAFETY, "/api/config"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_SAFETY, "href=\"/\""));
}

void test_safety_page_has_schema_keys() {
    TEST_ASSERT_TRUE(contains(WEB_PAGE_SAFETY, "'fst'"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_SAFETY, "'domestall'"));
}

// ---------------------------------------------------------------------------
// Power page (DroidPowerSense boards)
// ---------------------------------------------------------------------------

void test_power_page_uses_power_endpoints() {
    TEST_ASSERT_TRUE(contains(WEB_PAGE_POWER, "<title>Power"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_POWER, "'/api/power'"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_POWER, "'/api/resume'"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_POWER, "href=\"/\""));
    // The per-circuit "powers" settings save through the shared config API.
    TEST_ASSERT_TRUE(contains(WEB_PAGE_POWER, "'key=dps'+id+'powers&value='"));
}

void test_power_page_never_hard_codes_the_preset_catalog() {
    // The board owns its battery presets; the page lists what it reports.
    TEST_ASSERT_TRUE(contains(WEB_PAGE_POWER, "c.presets.forEach"));
    TEST_ASSERT_FALSE(contains(WEB_PAGE_POWER, "tool pack"));
    TEST_ASSERT_FALSE(contains(WEB_PAGE_POWER, "6S LiPo"));
}

void test_power_page_cutoff_needs_confirmation() {
    TEST_ASSERT_TRUE(contains(WEB_PAGE_POWER, "Confirm: cut off circuit"));
}

void test_power_page_warns_about_unconfigured_boards() {
    TEST_ASSERT_TRUE(contains(WEB_PAGE_POWER, "no low-battery protection"));
}

// Droid packs are sold in Ah: the page shows and takes capacity in Ah and
// converts to the board's mAh, and explains that 0 means the board learns it.
void test_power_page_capacity_is_in_amp_hours() {
    TEST_ASSERT_TRUE(contains(WEB_PAGE_POWER_CIRCUIT, "Capacity (Ah)"));
    TEST_ASSERT_FALSE(contains(WEB_PAGE_POWER_CIRCUIT, "Capacity (mAh)"));
    TEST_ASSERT_FALSE(contains(WEB_PAGE_POWER_CIRCUIT, " mAh'"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_POWER_CIRCUIT, "Math.round(v * 1000)"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_POWER_CIRCUIT, "Leave it at 0 and the board learns"));
    // A learned capacity is shown as learned and never pre-filled as a setting.
    TEST_ASSERT_TRUE(contains(WEB_PAGE_POWER_CIRCUIT, "Ah (learned)"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_POWER_CIRCUIT, "c.capacity_mah == null || c.capacity_learned ? ''"));
}

// The shared power.js/power.css are inlined into both Power pages (the
// firmware serves no separate asset files).
void test_power_pages_inline_the_shared_script_and_styles() {
    const char *pages[] = {WEB_PAGE_POWER, WEB_PAGE_POWER_CIRCUIT};
    for (const char *p : pages) {
        TEST_ASSERT_FALSE(contains(p, "src=\"/assets/"));
        TEST_ASSERT_FALSE(contains(p, "href=\"/assets/"));
        TEST_ASSERT_TRUE(contains(p, "function chartSvg("));
        TEST_ASSERT_TRUE(contains(p, ".ch-band{"));
        TEST_ASSERT_TRUE(contains(p, "pwStart();"));
    }
}

void test_power_page_links_each_circuit_and_has_the_log() {
    TEST_ASSERT_TRUE(contains(WEB_PAGE_POWER, "href=\"/power/circuit?c='+c.id+'\""));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_POWER, "fetchHistory(id, SPARK_S)"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_POWER, "fetch('/api/powerlog'"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_POWER, "saveSetting(\\'powerlog\\', this.value)"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_POWER, "/api/powerlog?file="));
    // The browser's clock goes with every poll, for real times in the log.
    TEST_ASSERT_TRUE(contains(WEB_PAGE_POWER, "'/api/power?t='+Date.now()"));
}

void test_power_circuit_page_has_graph_peaks_and_battery() {
    TEST_ASSERT_TRUE(contains(WEB_PAGE_POWER_CIRCUIT, "href=\"/power\""));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_POWER_CIRCUIT, "chartSvg(_hist, _range*60000, false)"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_POWER_CIRCUIT, "peaksHtml(_hist)"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_POWER_CIRCUIT, "body:'op=resetpeaks'"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_POWER_CIRCUIT, "presetForm(c)"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_POWER_CIRCUIT, "powersForm(c)"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_POWER_CIRCUIT, "advanced(c)"));
    // The page can't be the overview's: it must not be shadowed by window.history.
    TEST_ASSERT_FALSE(contains(WEB_PAGE_POWER_CIRCUIT, "function history("));
}

void test_full_config_json_power_log_settings() {
    AmidalaParameters p = makeParams();
    p.powerlog = true;
    p.powerloginterval = 30;
    p.powerlogmaxkb = 8192;
    String s = buildFullConfigJson(p);
    TEST_ASSERT_TRUE(contains(s.c_str(), "\"powerlog\":\"y\",\"powerloginterval\":30,\"powerlogmaxkb\":8192,"));
}

void test_full_config_json_dps_can_settings() {
    AmidalaParameters p = makeParams();
    p.can = true;
    p.cannode = 20;
    p.dpscan = true;
    String s = buildFullConfigJson(p);
    TEST_ASSERT_TRUE(contains(s.c_str(), "\"can\":\"y\",\"cannode\":20,\"dpscan\":\"y\","));
}

// WirelessCAN's settings, and never its key (it lives in flash).
void test_full_config_json_wireless_can_settings_without_the_key() {
    AmidalaParameters p = makeParams();
    p.wcanenable = true;
    p.wcanmode = (uint8_t)wcan::Mode::kMonitor;
    p.wcannet = 0x1A2B;
    p.wcankeyset = true;
    for (uint8_t i = 0; i < wcan::kKeyBytes; i++) p.wcankey[i] = 0xAB;
    String s = buildFullConfigJson(p);
    TEST_ASSERT_TRUE(contains(s.c_str(), "\"wcanenable\":\"y\",\"wcanmode\":\"monitor\",\"wcannet\":\"0x00001A2B\",\"wcankeyset\":true,"));
    TEST_ASSERT_FALSE(contains(s.c_str(), "ABABAB"));
    TEST_ASSERT_FALSE(contains(s.c_str(), "abab"));
    TEST_ASSERT_FALSE(contains(s.c_str(), "\"wcankey\":"));
}

void test_home_page_links_to_power() {
    TEST_ASSERT_TRUE(contains(WEB_PAGE_HOME, "href=\"/power\""));
}

void test_power_banner_on_every_page_but_power() {
    // embed_web.py injects it everywhere; it skips itself on /power and
    // /power/circuit.
    TEST_ASSERT_TRUE(contains(WEB_PAGE_HOME, "power-banner"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_SAFETY, "power-banner"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_POWER, "if(location.pathname.indexOf('/power')===0)return;"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_MONITOR, "d.power_seen"));
}

// ---------------------------------------------------------------------------
// Controllers page
// ---------------------------------------------------------------------------

void test_controllers_page_uses_config_endpoint() {
    TEST_ASSERT_TRUE(contains(WEB_PAGE_CONTROLLERS, "/api/config"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_CONTROLLERS, "href=\"/\""));
}

void test_controllers_page_groups_serial_cmds_by_category() {
    // Commands are grouped by sstr_cats; optgroup labels are generated
    // dynamically so no hardcoded "Periscope" label exists in the static page.
    TEST_ASSERT_TRUE(contains(WEB_PAGE_CONTROLLERS, "sstr_cats"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_CONTROLLERS, "sstr_user_cnt"));
    // Uncategorised commands fall under "Commands"
    TEST_ASSERT_TRUE(contains(WEB_PAGE_CONTROLLERS, "cat || 'Commands'"));
    TEST_ASSERT_FALSE(contains(WEB_PAGE_CONTROLLERS, "Serial Commands"));
}

void test_pages_use_transport_neutral_command_and_monitor_labels() {
    // Commands and the Monitor aren't serial-only (CAN bus is coming), so
    // no page should call them "Serial Commands" or "Serial Monitor".
    const char *pages[] = {WEB_PAGE_HOME, WEB_PAGE_MONITOR, WEB_PAGE_SERIAL_STRINGS,
                           WEB_PAGE_DROID_CONTROL, WEB_PAGE_LIBRARY, WEB_PAGE_CONTROLLERS,
                           WEB_PAGE_SAFETY, WEB_PAGE_DEBUGGING, WEB_PAGE_POWER};
    for (const char *page : pages) {
        TEST_ASSERT_FALSE(contains(page, "Serial Commands"));
        TEST_ASSERT_FALSE(contains(page, "Serial Monitor"));
    }
    TEST_ASSERT_TRUE(contains(WEB_PAGE_HOME, "<div class=\"name\">Commands</div>"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_HOME, "<div class=\"name\">Monitor</div>"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_MONITOR, "<title>Monitor"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_SERIAL_STRINGS, "<title>Commands"));
}

void test_controllers_page_offers_each_motor_toggle() {
    TEST_ASSERT_TRUE(contains(WEB_PAGE_CONTROLLERS, "label: 'All Motors On/Off'"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_CONTROLLERS, "{ val: '14', label: 'Foot Motors On/Off'"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_CONTROLLERS, "{ val: '15', label: 'Dome Motor On/Off'"));
    // Saved actions map back to the right value/label when the page loads.
    TEST_ASSERT_TRUE(contains(WEB_PAGE_CONTROLLERS, "if (act.t === 14) return '14';"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_CONTROLLERS, "if (act.t === 15) return '15';"));
}

void test_controllers_page_has_bluetooth_gamepad_labels() {
    TEST_ASSERT_TRUE(contains(WEB_PAGE_CONTROLLERS, "CONTROLLER_TYPE_BLUETOOTH"));
    // Dual-labeled face buttons so users aren't guessing Xbox vs. PlayStation.
    TEST_ASSERT_TRUE(contains(WEB_PAGE_CONTROLLERS, "A / Cross"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_CONTROLLERS, "B / Circle"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_CONTROLLERS, "X / Square"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_CONTROLLERS, "Y / Triangle"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_CONTROLLERS, "Left Bumper"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_CONTROLLERS, "Left Trigger"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_CONTROLLERS, "Right Bumper"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_CONTROLLERS, "Right Trigger"));
}

// ---------------------------------------------------------------------------
// Droid control page
// ---------------------------------------------------------------------------

void test_droid_control_page_uses_config_endpoint() {
    TEST_ASSERT_TRUE(contains(WEB_PAGE_DROID_CONTROL, "/api/config"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_DROID_CONTROL, "href=\"/\""));
}

void test_droid_control_page_has_three_tabs() {
    TEST_ASSERT_TRUE(contains(WEB_PAGE_DROID_CONTROL, "Favorites"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_DROID_CONTROL, "Dome"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_DROID_CONTROL, "Sequences"));
    TEST_ASSERT_FALSE(contains(WEB_PAGE_DROID_CONTROL, "data-tab=\"gadgets\""));
}

// ---------------------------------------------------------------------------
// Serial strings page — respects sstr_user_cnt
// ---------------------------------------------------------------------------

void test_serial_strings_page_respects_user_cnt() {
    TEST_ASSERT_TRUE(contains(WEB_PAGE_SERIAL_STRINGS, "sstr_user_cnt"));
}

// ---------------------------------------------------------------------------
// buildFullConfigJson — gadgets overloads
// ---------------------------------------------------------------------------

void test_full_config_json_gadgets_overload_valid_json() {
    AmidalaParameters p = makeParams();
    String gadgets = "[{\"type\":0,\"sstr\":[]}]";
    String json = buildFullConfigJson(p, gadgets);
    const char* s = json.c_str();
    TEST_ASSERT_EQUAL('{', s[0]);
    TEST_ASSERT_EQUAL('}', s[strlen(s) - 1]);
    TEST_ASSERT_TRUE(contains(s, "\"gadgets_cfg\":[{\"type\":0"));
}

void test_full_config_json_with_sstr_user_cnt() {
    AmidalaParameters p = makeParams();
    p.serialcount = 5;
    String gadgets = "[]";
    String json = buildFullConfigJson(p, gadgets, 3);
    const char* s = json.c_str();
    TEST_ASSERT_TRUE(contains(s, "\"sstr_user_cnt\":3"));
    TEST_ASSERT_EQUAL('}', s[strlen(s) - 1]);
}

void test_full_config_json_sstr_user_cnt_zero() {
    AmidalaParameters p = makeParams(); // serialcount = 0
    String json = buildFullConfigJson(p, "[]", 0);
    TEST_ASSERT_TRUE(contains(json.c_str(), "\"sstr_user_cnt\":0"));
}

// The boot value (drivespeedpct) and the current drive speed (drivespeedcur)
// are reported separately, so the Controllers page can't show a button-stepped
// speed as the boot setting.
void test_full_config_json_reports_boot_and_current_drive_speed() {
    AmidalaParameters p = makeParams();
    p.driveSpeedPct = 40;
    String json = buildFullConfigJson(p, "[]", 0, 90);
    const char* s = json.c_str();
    TEST_ASSERT_TRUE(contains(s, "\"drivespeedpct\":40,"));
    TEST_ASSERT_TRUE(contains(s, "\"drivespeedcur\":90"));
    TEST_ASSERT_TRUE(contains(s, "\"sstr_user_cnt\":0"));
    TEST_ASSERT_EQUAL('}', s[strlen(s) - 1]);
}

void test_full_config_json_reports_drive_modes() {
    AmidalaParameters p = makeParams();
    // makeParams() zeroes params rather than running init().
    for (uint8_t i = 0; i < drive_modes::kCount; i++) p.driveModes[i] = drive_modes::defaultMode(i);
    p.driveModes[0] = {"Parade", 40, 50, 25};
    p.driveModeBoot = 3;
    String json = buildFullConfigJson(p, "[]", 0, 90, 1);
    const char* s = json.c_str();
    TEST_ASSERT_TRUE(contains(s, "\"drivemode1\":\"Parade,40,50,25\","));
    TEST_ASSERT_TRUE(contains(s, "\"drivemode2\":\"Normal,100,1,1\","));
    TEST_ASSERT_TRUE(contains(s, "\"drivemode3\":\"Smooth,100,30,15\","));
    TEST_ASSERT_TRUE(contains(s, "\"drivemodeboot\":3,"));
    TEST_ASSERT_TRUE(contains(s, "\"drivemodecur\":1}"));
    // Without a current mode (the plain overload), none is reported.
    TEST_ASSERT_FALSE(contains(buildFullConfigJson(p, "[]", 0, 90).c_str(), "drivemodecur"));
}

void test_full_config_json_overloads_emit_complete_valid_json() {
    AmidalaParameters p = makeParams();
    p.driveSpeedPct = 55;
    for (uint8_t i = 0; i < drive_modes::kCount; i++) p.driveModes[i] = drive_modes::defaultMode(i);
    String twoArg = buildFullConfigJson(p, "[{\"id\":1}]");
    TEST_ASSERT_TRUE(twoArg.startsWith("{"));
    TEST_ASSERT_TRUE(twoArg.endsWith("}"));
    TEST_ASSERT_TRUE(contains(twoArg.c_str(), "\"gadgets_cfg\":[{\"id\":1}]}"));

    String fiveArg = buildFullConfigJson(p, "[]", 4, 75, 2);
    TEST_ASSERT_TRUE(fiveArg.startsWith("{"));
    TEST_ASSERT_TRUE(fiveArg.endsWith("}"));
    TEST_ASSERT_TRUE(contains(fiveArg.c_str(), "\"gadgets_cfg\":[],\"sstr_user_cnt\":4,\"drivespeedcur\":75,\"drivemodecur\":2}"));

    String info = buildInfoJson("pwm", "roboclaw", "native", "amidala", "192.168.4.1",
                                12, 65000, true, false, false, true, 180,
                                nullptr, nullptr, true, false, false, nullptr,
                                "power on", false, false, false, nullptr, false, false, nullptr,
                                85, -1, true, false);
    TEST_ASSERT_TRUE(info.startsWith("{"));
    TEST_ASSERT_TRUE(info.endsWith("}"));
    TEST_ASSERT_TRUE(contains(info.c_str(), "\"snips_right_batt\":85,\"snips_left_batt\":null"));
}

// Drive speed and modes live on the Foot Drive page; the Controllers page
// keeps the Drive Mode button actions and points there.
void test_drive_page_has_drive_modes() {
    TEST_ASSERT_TRUE(contains(WEB_PAGE_DRIVE, "/api/config"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_DRIVE, "href=\"/\""));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_DRIVE, "Drive Modes"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_DRIVE, "drivemodecur"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_DRIVE, "apiPost('drivemode' + n,"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_DRIVE, "apiPost(\\'drivemodeboot\\',this.value)"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_HOME, "href=\"/config/drive\""));
}

void test_drive_page_has_center_stick_setting() {
    TEST_ASSERT_TRUE(contains(WEB_PAGE_DRIVE, "Center Stick to Drive"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_DRIVE, "_cfg.drivecenter !== 'n'"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_DRIVE, "apiPost(\\'drivecenter\\',this.value)"));
}

void test_drive_page_shows_boot_and_current_drive_speed() {
    TEST_ASSERT_TRUE(contains(WEB_PAGE_DRIVE, "Drive Speed at Boot"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_DRIVE, "Current Drive Speed"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_DRIVE, "drivespeedcur"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_DRIVE, "apiPost(\\'drivespeedpct\\',this.value)"));
}

void test_controllers_page_keeps_drive_mode_actions_only() {
    TEST_ASSERT_TRUE(contains(WEB_PAGE_CONTROLLERS, "Next Drive Mode"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_CONTROLLERS, "href=\"/config/drive\""));
    TEST_ASSERT_FALSE(contains(WEB_PAGE_CONTROLLERS, "Drive Speed at Boot"));
    TEST_ASSERT_FALSE(contains(WEB_PAGE_CONTROLLERS, "saveDriveMode"));
}

// ---------------------------------------------------------------------------
// buildInfoJson — JSON content
// ---------------------------------------------------------------------------

void test_info_json_power_defaults() {
    String json = buildInfoJson("pwm", "pwm", "hcr", "amidala", "192.168.4.1");
    TEST_ASSERT_TRUE(contains(json.c_str(), "\"debugmode\":false,"));
    TEST_ASSERT_TRUE(contains(json.c_str(), "\"power_seen\":false"));
    TEST_ASSERT_TRUE(contains(json.c_str(), "\"powerstop\":false"));
    TEST_ASSERT_TRUE(contains(json.c_str(), "\"poweralert\":null,"));
}

void test_info_json_power_alert() {
    String json = buildInfoJson("pwm", "pwm", "hcr", "amidala", "192.168.4.1", 0, 0, false, false,
                                false, false, 0, nullptr, nullptr, false, true, true,
                                "{\"level\":\"danger\"}");
    TEST_ASSERT_TRUE(contains(json.c_str(), "\"power_seen\":true"));
    TEST_ASSERT_TRUE(contains(json.c_str(), "\"powerstop\":true"));
    TEST_ASSERT_TRUE(contains(json.c_str(), "\"poweralert\":{\"level\":\"danger\"},"));
}

void test_info_json_reset_reason() {
    String none = buildInfoJson("pwm", "pwm", "hcr", "amidala", "192.168.4.1");
    TEST_ASSERT_TRUE(contains(none.c_str(), "\"reset_reason\":\"unknown\",\"reset_unexpected\":false}"));
    String json = buildInfoJson("pwm", "pwm", "hcr", "amidala", "192.168.4.1", 0, 0, false, false,
                                false, false, 0, nullptr, nullptr, false, false, false,
                                nullptr, "watchdog", true);
    TEST_ASSERT_TRUE(contains(json.c_str(), "\"reset_reason\":\"watchdog\",\"reset_unexpected\":true}"));
}

void test_info_json_estop_and_dome_status() {
    String json = buildInfoJson("pwm", "roboclaw", "hcr", "amidala", "192.168.4.1",
                                0, 0, false, false, false, true, 90,
                                nullptr, nullptr, false, false, false, nullptr,
                                "power on", false, false,
                                true, "obstructed", true, true, "FAULT \"X\"",
                                -1, -1, false, false, 4);
    TEST_ASSERT_TRUE(contains(json.c_str(), "\"estop\":true,"));
    TEST_ASSERT_TRUE(contains(json.c_str(), "\"dome_state\":\"obstructed\","));
    TEST_ASSERT_TRUE(contains(json.c_str(), "\"dome_hall_active\":true,"));
    TEST_ASSERT_TRUE(contains(json.c_str(), "\"dome_hall_count\":4,"));
    TEST_ASSERT_TRUE(contains(json.c_str(), "\"dome_homing_failed\":true,"));
    TEST_ASSERT_TRUE(contains(json.c_str(), "\"dome_error\":\"FAULT \\\"X\\\"\","));
}

void test_info_json_contains_version_key() {
    String json = buildInfoJson("roboteq-pwm", "roboclaw", "hcr", "amidala", "192.168.4.1");
    TEST_ASSERT_TRUE(contains(json.c_str(), "\"version\""));
}

void test_network_page_reads_the_network_api_and_saves_can_settings() {
    TEST_ASSERT_TRUE(contains(WEB_PAGE_NETWORK, "/api/network"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_NETWORK, "saveSetting(\\'can\\'"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_NETWORK, "saveSetting(\\'cannode\\'"));
    // The Power page no longer edits Amidala's node ID; it points here.
    TEST_ASSERT_FALSE(contains(WEB_PAGE_POWER, "dpscannode"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_POWER, "href=\"/network\""));
    // The home page shows the Network card on every board (daughter boards,
    // #361), and mentions the CAN bus only on a board that has one.
    TEST_ASSERT_FALSE(contains(WEB_PAGE_HOME, "id=\"net-card\" style=\"display:none\""));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_HOME, "if (d.can_available) document.getElementById('net-sub')"));
}

// The daughter boards (Capabilities API, #361): the page reads /api/capi and
// finds, registers, re-reads and forgets boards through it.
void test_network_page_finds_and_registers_capi_boards() {
    TEST_ASSERT_TRUE(contains(WEB_PAGE_NETWORK, "fetch('/api/capi')"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_NETWORK, "post('/api/capi/find')"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_NETWORK, "'/api/capi/'+op+'?id='"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_NETWORK, "'/api/capi/forget?id='"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_NETWORK, "'/api/capi/wifiap?id='"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_NETWORK, "'/api/capi/sys?id='"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_NETWORK, "function capiWifiAp("));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_NETWORK, "function capiSys("));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_NETWORK, "var CapiBoards"));  // capi-boards.js, inlined
    TEST_ASSERT_TRUE(contains(WEB_PAGE_NETWORK, "id=\"capi-routes\""));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_NETWORK, "CapiBoards.routesTableHtml"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_NETWORK, "Manual overrides (CAN)"));
}

void test_network_page_uploads_and_starts_board_updates() {
    TEST_ASSERT_TRUE(contains(WEB_PAGE_NETWORK, "'/api/network/image'"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_NETWORK, "'/api/network/update?node='"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_NETWORK, "'/api/network/clear'"));
    // Update buttons only for boards the staged image fits.
    TEST_ASSERT_TRUE(contains(WEB_PAGE_NETWORK, "if (!n.fits || !n.online)"));
}

void test_network_page_shows_the_motion_permit() {
    TEST_ASSERT_TRUE(contains(WEB_PAGE_NETWORK, "if (d.safety)"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_NETWORK, "everything may move"));
}

void test_restart_button_stops_when_amidala_refuses_to_restart() {
    // A 409 from /api/reboot (a board on CAN is being updated) must not
    // start polling /api/info, which would find Amidala up and reload,
    // dropping the restart-required flag.
    TEST_ASSERT_TRUE(contains(WEB_PAGE_NETWORK, "if (r.status !== 409) return;"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_NETWORK, "if (!refused) _pollForRestart(btn, span);"));
}

// The update page asks /api/restartcheck before uploading, so a droid that's
// moving refuses before the upload, and a 409 reads as "Not updated".
void test_update_page_checks_it_can_restart_first() {
    TEST_ASSERT_TRUE(contains(WEB_PAGE_UPDATE, "/api/restartcheck"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_UPDATE, "Not updated: "));
}

void test_update_page_offers_install_anyway_and_shows_the_board() {
    // The board check (ota_guard.h) refuses an image with no descriptor
    // unless the upload asks with ?force=1.
    TEST_ASSERT_TRUE(contains(WEB_PAGE_UPDATE, "id=\"fw-force\""));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_UPDATE, "'?force=1'"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_UPDATE, "id=\"cur-board\""));
}

// Backup & Restore (config_restore.h): download, restore with the check's
// problems shown and Restore Anyway, restore previous, and the shared
// reconnect polling.
void test_backup_page_downloads_and_restores() {
    TEST_ASSERT_TRUE(contains(WEB_PAGE_HOME, "href=\"/backup\""));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_DEBUGGING, "href=\"/backup\""));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_BACKUP, "href=\"/\""));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_BACKUP, "endpoint: '/api/configfile'"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_BACKUP, "fetch(opts.endpoint,"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_BACKUP, "a.download = backupFileName();"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_BACKUP, "xhr.open('POST', opts.endpoint + (force ? '?force=1' : ''));"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_BACKUP, "xhr.setRequestHeader('Content-Type', 'text/plain');"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_BACKUP, "if (rep.canForce)"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_BACKUP, "opts.endpoint + '/info'"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_BACKUP, "fetch(opts.endpoint + '/previous', { method: 'POST' })"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_BACKUP, "waitForRestart("));
    // The problem text is from the file: escaped before it's shown.
    TEST_ASSERT_TRUE(contains(WEB_PAGE_BACKUP, "esc(pr.text)"));
    // Servos & Sequences backup/restore (/servos.txt, /sequences.txt) endpoints live on the same page.
    TEST_ASSERT_TRUE(contains(WEB_PAGE_BACKUP, "endpoint: '/api/servosfile'"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_BACKUP, "endpoint: '/api/sequencesfile'"));
}

// One reconnect poll, in edit.js, for the restart banner, the update page
// and the backup page.
void test_restart_polling_is_shared() {
    TEST_ASSERT_TRUE(contains(WEB_PAGE_UPDATE, "function waitForRestart(onBack, onTimeout)"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_UPDATE, "waitForRestart(function(d) {"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_NETWORK, "function _pollForRestart(btn, span) {\n  waitForRestart("));
}

// On a phone the page header didn't fit on one row and pushed E-Stop
// partly off-screen on every page. Below 560px it wraps: BACK and the
// controls on the first row, the title on its own row (common.css).
void test_page_header_wraps_on_a_phone_so_estop_stays_on_screen() {
    const char *pages[] = {WEB_PAGE_BACKUP, WEB_PAGE_UPDATE, WEB_PAGE_MONITOR, WEB_PAGE_DRIVE};
    for (const char *page : pages) {
        TEST_ASSERT_TRUE(contains(page, "@media (max-width: 560px)"));
        TEST_ASSERT_TRUE(contains(page, ".page-header { flex-wrap: wrap;"));
        TEST_ASSERT_TRUE(contains(page, ".page-title { order: 3; flex: 1 0 100%;"));
    }
}

// On a phone, Droid Control comes first: a wide card under the header,
// shown only below 560px, replacing the one in Tools there.
void test_home_puts_droid_control_first_on_phones() {
    TEST_ASSERT_TRUE(contains(WEB_PAGE_HOME, "<a class=\"card quick\" href=\"/droid-control\">"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_HOME, "<a class=\"card in-tools\" href=\"/droid-control\">"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_HOME, ".card.quick{display:none;}"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_HOME, "  .card.in-tools{display:none;}"));
    // The quick card comes before the configuration cards.
    const char *quick = strstr(WEB_PAGE_HOME, "card quick");
    const char *config = strstr(WEB_PAGE_HOME, "href=\"/config/audio\"");
    TEST_ASSERT_NOT_NULL(quick);
    TEST_ASSERT_NOT_NULL(config);
    TEST_ASSERT_TRUE(quick < config);
}

// After an update (whats_new.h): the home page says so until it's seen or
// dismissed, and the update page shows the release notes and marks them seen.
void test_home_shows_updated_banner() {
    TEST_ASSERT_TRUE(contains(WEB_PAGE_HOME, "id=\"whats-new\" hidden"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_HOME, "fetch('/api/whatsnew'"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_HOME, "href=\"/update#notes\""));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_HOME, "fetch('/api/whatsnew/seen', {method:'POST'})"));
}

// The hidden attribute only hides an element whose class doesn't set display:
// .whats-new{display:flex} showed the home page's banner, empty, on every
// load once the notes had been seen. common.css has the [hidden] rule; a page
// that doesn't load it (the home page) needs its own.
void test_every_page_keeps_hidden_elements_hidden() {
    struct Page { const char *name; const char *html; };
    const Page pages[] = {
        {"HOME", WEB_PAGE_HOME},
        {"CONFIG_CONNECTIVITY", WEB_PAGE_CONFIG_CONNECTIVITY},
        {"AUDIO", WEB_PAGE_AUDIO},
        {"RC_RADIO", WEB_PAGE_RC_RADIO},
        {"DRIVE", WEB_PAGE_DRIVE},
        {"SERIAL_STRINGS", WEB_PAGE_SERIAL_STRINGS}, {"LIBRARY", WEB_PAGE_LIBRARY},
        {"SERVOS", WEB_PAGE_SERVOS}, {"PINS", WEB_PAGE_PINS},
        {"SERIAL_PORTS", WEB_PAGE_SERIAL_PORTS}, {"CONTROLLERS", WEB_PAGE_CONTROLLERS},
        {"DROID_CONTROL", WEB_PAGE_DROID_CONTROL}, {"SAFETY", WEB_PAGE_SAFETY},
        {"POWER", WEB_PAGE_POWER}, {"NETWORK", WEB_PAGE_NETWORK},
        {"POWER_CIRCUIT", WEB_PAGE_POWER_CIRCUIT}, {"MONITOR", WEB_PAGE_MONITOR},
        {"UPDATE", WEB_PAGE_UPDATE}, {"BACKUP", WEB_PAGE_BACKUP},
        {"DIAGNOSTICS", WEB_PAGE_DIAGNOSTICS},
        {"DEBUGGING", WEB_PAGE_DEBUGGING},
    };
    for (const Page &pg : pages) {
        if (!contains(pg.html, " hidden") && !contains(pg.html, ".hidden =")) continue;
        const char *rule = strstr(pg.html, "[hidden]");
        TEST_ASSERT_NOT_NULL_MESSAGE(rule, pg.name);
        const char *end = strchr(rule, '}');
        TEST_ASSERT_NOT_NULL_MESSAGE(end, pg.name);
        std::string body(rule, end);
        TEST_ASSERT_TRUE_MESSAGE(body.find("none") != std::string::npos &&
                                 body.find("!important") != std::string::npos, pg.name);
    }
}

// U2 audit: on a phone, editing a setting put the input, SAVE and cancel
// beside the label, and they didn't fit (SAVE cut off at the edge, cancel
// dropped under the label). While a row is edited it gets .editing, and on a
// narrow screen the label takes its own line.
void test_settings_rows_stack_while_editing_on_a_phone() {
    TEST_ASSERT_TRUE(contains(WEB_PAGE_AUDIO, "row.classList.add('editing');"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_AUDIO, "row.classList.remove('editing');"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_AUDIO, ".row.editing .row-label { flex: 1 0 100%; }"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_AUDIO, ".row.long-val .row-label { flex: 1 0 100%; }"));
}

// Phone layout stacks each servo row vertically so sliders and controls fit 390px.
void test_servos_page_shows_channels_as_cards_on_a_phone() {
    TEST_ASSERT_TRUE(contains(WEB_PAGE_SERVOS, ".sv-main{flex-direction:column;align-items:stretch;gap:8px}"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_SERVOS, ".sv-edit-grid{grid-template-columns:repeat(2,minmax(0,1fr))}"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_SERVOS, "minpulse"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_SERVOS, "maxpulse"));
}

void test_command_editor_keeps_checkbox_labels_whole() {
    TEST_ASSERT_TRUE(contains(WEB_PAGE_SERIAL_STRINGS, ".flag-cards { display: grid; grid-template-columns: repeat(3, minmax(0, 1fr));"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_SERIAL_STRINGS, "@media (max-width: 560px) { .flag-cards { grid-template-columns: 1fr; } }"));
}

void test_commands_page_has_categories_rail_and_editor_modal() {
    TEST_ASSERT_TRUE(contains(WEB_PAGE_SERIAL_STRINGS, "class=\"cat-rail\""));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_SERIAL_STRINGS, "class=\"mobile-pills\""));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_SERIAL_STRINGS, "id=\"cat-drawer\""));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_SERIAL_STRINGS, "id=\"ed-backdrop\""));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_SERIAL_STRINGS, "id=\"ed-used\""));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_SERIAL_STRINGS, "var CommandsModel ="));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_SERIAL_STRINGS, "M.filterCommands"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_SERIAL_STRINGS, "M.buildUsageMap"));
}

// "Unavailable - check XBee wiring/power" beside each value squeezed the labels;
// it's now said once, under the section label.
void test_connectivity_says_once_that_the_xbee_is_not_answering() {
    TEST_ASSERT_FALSE(contains(WEB_PAGE_CONFIG_CONNECTIVITY, "Unavailable \u2014 check XBee"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_CONFIG_CONNECTIVITY,
        "The XBee isn\\u2019t answering: check its wiring and power."));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_CONFIG_CONNECTIVITY,
        "(bool(_xbeeAT.isCoordinator) ? ' long-val' : '')"));
}

void test_update_page_shows_release_notes() {
    TEST_ASSERT_TRUE(contains(WEB_PAGE_UPDATE, "id=\"notes-box\""));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_UPDATE, "id=\"new-notes\""));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_UPDATE, "fetch('/api/whatsnew', { cache: 'no-store' })"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_UPDATE, "if (w.pending) fetch('/api/whatsnew/seen', { method: 'POST' })"));
    // Notes are escaped before the few Markdown tags are added.
    TEST_ASSERT_TRUE(contains(WEB_PAGE_UPDATE, "return escHtml(t)"));
    // A build without notes points at the release instead.
    TEST_ASSERT_TRUE(contains(WEB_PAGE_UPDATE, "This build has no release notes built in"));
    // After a Wi-Fi update, the new version's notes show with the result.
    TEST_ASSERT_TRUE(contains(WEB_PAGE_UPDATE, "loadNotes(document.getElementById('new-notes'));"));
}

void test_info_json_contains_board_rev_and_mcu() {
    String json = buildInfoJson("roboteq-pwm", "roboclaw", "hcr", "amidala", "192.168.4.1");
    TEST_ASSERT_TRUE(contains(json.c_str(), "\"board_rev\":\"1.2\""));
    TEST_ASSERT_TRUE(contains(json.c_str(), "\"board\":\"V1\""));
    TEST_ASSERT_TRUE(contains(json.c_str(), "\"can_available\":false"));  // V1: no CAN
    TEST_ASSERT_TRUE(contains(json.c_str(), "\"mcu\":\"ESP32-S3 N16R8\""));
}

// The Serial Monitor names the main serial port as the board's silkscreen
// does: S0 / Serial 0 on V1 (this env), S1 / SERIAL 1 on V2 and later.
void test_info_json_names_main_serial_port() {
    String json = buildInfoJson("roboteq-pwm", "roboclaw", "hcr", "amidala", "192.168.4.1");
    TEST_ASSERT_TRUE(contains(json.c_str(), "\"main_serial_label\":\"Serial 0\""));
    TEST_ASSERT_TRUE(contains(json.c_str(), "\"main_serial_tag\":\"S0\""));
    TEST_ASSERT_TRUE(contains(json.c_str(), "\"serial1_label\":\"Serial 1\",\"serial1_tag\":\"S1\""));
    TEST_ASSERT_TRUE(contains(json.c_str(), "\"serial2_label\":\"Serial 2\",\"serial2_tag\":\"S2\""));
    TEST_ASSERT_TRUE(contains(json.c_str(), "\"main_serial_role\":\"wcb\""));
}

// maestroport=main: the Serial Monitor hides the main port and won't send there.
void test_info_json_main_serial_role_maestro() {
    String json = buildInfoJson("roboteq-pwm", "roboclaw", "hcr", "amidala", "192.168.4.1",
                                0, 0, false, false, false, false, 0, nullptr, nullptr, false,
                                false, false, nullptr, nullptr, false, true);
    TEST_ASSERT_TRUE(contains(json.c_str(), "\"main_serial_role\":\"maestro\""));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_MONITOR, "if (d.main_serial_role === 'maestro') {"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_MONITOR, "_sendEligible.S0 = false;"));
}

void test_full_config_json_maestro_on_main_port() {
    AmidalaParameters p = makeParams();
    p.maestroPort = OptionalSerialPort::kMain;
    String s = buildFullConfigJson(p);
    TEST_ASSERT_TRUE(contains(s.c_str(), "\"maestroport\":\"main\""));
}

// The Serial Ports page offers the main port only while nothing else needs
// it, and takes "Through a WCB" away from power boards while it's the Maestro's.
void test_serial_ports_page_offers_the_main_port_to_the_maestro() {
    TEST_ASSERT_TRUE(contains(WEB_PAGE_SERIAL_PORTS, "if (d.audiohw === 'hcr') return 'audio is an HCR board';"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_SERIAL_PORTS, "if (d.dpsport1 === 'wcb' || d.dpsport2 === 'wcb') return 'a power board is behind a WCB';"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_SERIAL_PORTS, "if (!mainPortBusy(d) || d.maestroport === 'main')"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_SERIAL_PORTS, "if (d.maestroport !== 'main' || d['dpsport' + slot] === 'wcb')"));
}

void test_monitor_page_uses_board_main_serial_tag() {
    // A line's tag is the board's name for the port (V2's S1 is the main
    // port), looked up from what /api/info said, as are the buttons' names.
    TEST_ASSERT_TRUE(contains(WEB_PAGE_MONITOR, "return _tagKeys[m[1]] || m[1];"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_MONITOR, "namePort('S0', d.main_serial_tag"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_MONITOR, "namePort('S1', d.serial1_tag"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_MONITOR, "namePort('S2', d.serial2_tag"));
}

void test_info_json_drive_string_appears() {
    String json = buildInfoJson("roboteq-pwm", "roboclaw", "hcr", "amidala", "192.168.4.1");
    TEST_ASSERT_TRUE(contains(json.c_str(), "\"roboteq-pwm\""));
}

void test_info_json_null_drive_emits_null() {
    String json = buildInfoJson(nullptr, nullptr, "hcr", "amidala", "192.168.4.1");
    TEST_ASSERT_TRUE(contains(json.c_str(), "\"drive\":null"));
    TEST_ASSERT_TRUE(contains(json.c_str(), "\"dome\":null"));
}

void test_info_json_ssid_appears() {
    String json = buildInfoJson("pwm", "pwm", "hcr", "myrobot", "192.168.4.1");
    TEST_ASSERT_TRUE(contains(json.c_str(), "\"wifi_ssid\":\"myrobot\""));
}

void test_info_json_wraps_in_braces() {
    String json = buildInfoJson("pwm", "pwm", "hcr", "amidala", "192.168.4.1");
    const char* s = json.c_str();
    TEST_ASSERT_EQUAL('{', s[0]);
    TEST_ASSERT_EQUAL('}', s[strlen(s) - 1]);
}

void test_info_json_has_xbee_and_bt_fields_default_false() {
    String json = buildInfoJson("pwm", "pwm", "hcr", "amidala", "192.168.4.1");
    TEST_ASSERT_TRUE(contains(json.c_str(), "\"xbee_drive\":false"));
    TEST_ASSERT_TRUE(contains(json.c_str(), "\"xbee_dome\":false"));
    TEST_ASSERT_TRUE(contains(json.c_str(), "\"bt_connected\":false"));
}

void test_info_json_xbee_drive_true() {
    String json = buildInfoJson("pwm", "pwm", "hcr", "amidala", "192.168.4.1",
                                0, 0, /*xbeeDrive=*/true);
    TEST_ASSERT_TRUE(contains(json.c_str(), "\"xbee_drive\":true"));
    TEST_ASSERT_TRUE(contains(json.c_str(), "\"xbee_dome\":false"));
}

void test_info_json_bt_connected_true() {
    String json = buildInfoJson("pwm", "pwm", "hcr", "amidala", "192.168.4.1",
                                0, 0, false, false, /*btConnected=*/true);
    TEST_ASSERT_TRUE(contains(json.c_str(), "\"bt_connected\":true"));
}

void test_info_json_dome_homed_and_degrees() {
    String json = buildInfoJson("pwm", "pwm", "hcr", "amidala", "192.168.4.1",
                                0, 0, false, false, false,
                                /*domeHomed=*/true, /*domeDegrees=*/127);
    TEST_ASSERT_TRUE(contains(json.c_str(), "\"dome_homed\":true"));
    TEST_ASSERT_TRUE(contains(json.c_str(), "\"dome_degrees\":127"));
}

void test_info_json_dome_not_homed_default() {
    String json = buildInfoJson("pwm", "pwm", "hcr", "amidala", "192.168.4.1");
    TEST_ASSERT_TRUE(contains(json.c_str(), "\"dome_homed\":false"));
    TEST_ASSERT_TRUE(contains(json.c_str(), "\"dome_degrees\":0"));
}

void test_info_json_debugmode_false_by_default() {
    String json = buildInfoJson("pwm", "pwm", "hcr", "amidala", "192.168.4.1");
    TEST_ASSERT_TRUE(contains(json.c_str(), "\"debugmode\":false"));
}

void test_info_json_debugmode_true() {
    String json = buildInfoJson("pwm", "pwm", "hcr", "amidala", "192.168.4.1",
                                0, 0, false, false, false, false, 0,
                                nullptr, nullptr, /*debugMode=*/true);
    TEST_ASSERT_TRUE(contains(json.c_str(), "\"debugmode\":true"));
}

// ---------------------------------------------------------------------------
// Debugging page (issue #199) — debug-mode log capture + config.txt viewer
// ---------------------------------------------------------------------------

void test_debugging_page_uses_config_endpoint() {
    TEST_ASSERT_TRUE(contains(WEB_PAGE_DEBUGGING, "/api/config"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_DEBUGGING, "href=\"/\""));
}

void test_debugging_page_has_debugmode_toggle() {
    TEST_ASSERT_TRUE(contains(WEB_PAGE_DEBUGGING, "'debugmode'"));
}

void test_debugging_page_has_log_and_configfile_endpoints() {
    TEST_ASSERT_TRUE(contains(WEB_PAGE_DEBUGGING, "/api/logs"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_DEBUGGING, "/api/configfile"));
}

void test_diagnostics_page_has_connectivity_rows() {
    TEST_ASSERT_TRUE(contains(WEB_PAGE_DIAGNOSTICS, "conn-xd"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_DIAGNOSTICS, "conn-xo"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_DIAGNOSTICS, "conn-bt"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_DIAGNOSTICS, "dome-pos"));
}

void test_diagnostics_page_polls_api_info() {
    TEST_ASSERT_TRUE(contains(WEB_PAGE_DIAGNOSTICS, "/api/info"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_DIAGNOSTICS, "xbee_drive"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_DIAGNOSTICS, "snips_right_batt"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_DIAGNOSTICS, "snips_left_batt"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_DIAGNOSTICS, "dome_homed"));
}

void test_info_json_snips_battery_fields() {
    String defJson = buildInfoJson("pwm", "pwm", "hcr", "amidala", "192.168.4.1");
    TEST_ASSERT_TRUE(contains(defJson.c_str(), "\"snips_right_batt\":null,"));
    TEST_ASSERT_TRUE(contains(defJson.c_str(), "\"snips_left_batt\":null,"));
    TEST_ASSERT_TRUE(contains(defJson.c_str(), "\"snips_right_charging\":false,"));
    TEST_ASSERT_TRUE(contains(defJson.c_str(), "\"snips_left_charging\":false,"));

    String json = buildInfoJson("pwm", "pwm", "hcr", "amidala", "192.168.4.1",
                                0, 0, true, true, false, false, 0,
                                nullptr, nullptr, false, false, false, nullptr,
                                "power on", false, false, false,
                                nullptr, false, false, nullptr,
                                84, 15, true, false);
    TEST_ASSERT_TRUE(contains(json.c_str(), "\"snips_right_batt\":84,"));
    TEST_ASSERT_TRUE(contains(json.c_str(), "\"snips_left_batt\":15,"));
    TEST_ASSERT_TRUE(contains(json.c_str(), "\"snips_right_charging\":true,"));
    TEST_ASSERT_TRUE(contains(json.c_str(), "\"snips_left_charging\":false,"));

    String oob = buildInfoJson("pwm", "pwm", "hcr", "amidala", "192.168.4.1",
                               0, 0, true, true, false, false, 0,
                               nullptr, nullptr, false, false, false, nullptr,
                               "power on", false, false, false,
                               nullptr, false, false, nullptr,
                               105, -2, false, false);
    TEST_ASSERT_TRUE(contains(oob.c_str(), "\"snips_right_batt\":null,"));
    TEST_ASSERT_TRUE(contains(oob.c_str(), "\"snips_left_batt\":null,"));
}

// With Snips controllers, the connectivity rows name them instead of the
// XBee remotes (xbee_drive/xbee_dome carry their state, see handleApiInfo).
void test_diagnostics_labels_snips_controllers() {
    TEST_ASSERT_TRUE(contains(WEB_PAGE_DIAGNOSTICS, "Snips Right"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_DIAGNOSTICS, "Snips Left"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_DIAGNOSTICS, "controllertype"));
}

void test_diagnostics_page_has_heap_hall_errors_and_summaries() {
    TEST_ASSERT_TRUE(contains(WEB_PAGE_DIAGNOSTICS, "free-heap"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_DIAGNOSTICS, "dome-hall-st"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_DIAGNOSTICS, "errors-list"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_DIAGNOSTICS, "/api/power"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_DIAGNOSTICS, "/api/network"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_DIAGNOSTICS, "/api/capi"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_DIAGNOSTICS, "DiagnosticsLogic"));
}

// ---------------------------------------------------------------------------
// Board pin labels -- the UI must never show firmware pin numbers
// ---------------------------------------------------------------------------
// End users identify pins by what's printed on the board (A1, D2, Servo 3,
// PPMIN), not by the ESP32's GPIO numbers, which mean nothing to them. This
// scans every embedded page (markup, scripts and comments alike, so a
// label, tooltip, or template string can't slip through) for the word.
// If it trips, label the pin with pinLabel() from web/assets/edit.js or
// drop the number; internal identifiers/comments should say "pin".

void test_no_embedded_page_mentions_gpio() {
    struct Page { const char *name; const char *html; };
    const Page pages[] = {
        {"HOME", WEB_PAGE_HOME},
        {"CONFIG_CONNECTIVITY", WEB_PAGE_CONFIG_CONNECTIVITY},
        {"AUDIO", WEB_PAGE_AUDIO},
        {"RC_RADIO", WEB_PAGE_RC_RADIO}, {"DRIVE", WEB_PAGE_DRIVE},
        {"SERIAL_STRINGS", WEB_PAGE_SERIAL_STRINGS}, {"LIBRARY", WEB_PAGE_LIBRARY},
        {"SERVOS", WEB_PAGE_SERVOS}, {"PINS", WEB_PAGE_PINS},
        {"SERIAL_PORTS", WEB_PAGE_SERIAL_PORTS}, {"CONTROLLERS", WEB_PAGE_CONTROLLERS},
        {"DROID_CONTROL", WEB_PAGE_DROID_CONTROL}, {"SAFETY", WEB_PAGE_SAFETY},
        {"MONITOR", WEB_PAGE_MONITOR}, {"UPDATE", WEB_PAGE_UPDATE},
        {"DIAGNOSTICS", WEB_PAGE_DIAGNOSTICS},
        {"DEBUGGING", WEB_PAGE_DEBUGGING}, {"POWER", WEB_PAGE_POWER},
    };
    for (const Page &pg : pages) {
        TEST_ASSERT_FALSE_MESSAGE(contains(pg.html, "GPIO"), pg.name);
        TEST_ASSERT_FALSE_MESSAGE(contains(pg.html, "gpio"), pg.name);
    }
}

// U2 audit: pages that ran off a 390 px phone screen, so the page scrolled
// sideways and controls were out of sight.
void test_power_cards_fit_a_phone() {
    // minmax(420px, ...) forced a 420 px column on a 390 px screen.
    TEST_ASSERT_TRUE(contains(WEB_PAGE_POWER, "minmax(min(420px,100%),1fr)"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_POWER_CIRCUIT, "class=\"seg-switch\" id=\"ranges\""));
}

void test_droid_control_tabs_fit_a_phone() {
    // Five tabs; HCR was off screen.
    TEST_ASSERT_TRUE(contains(WEB_PAGE_DROID_CONTROL,
        ".tab { min-width: 0; padding: .6rem .2rem; letter-spacing: .04em; font-size: .66rem; }"));
}

void test_controllers_selects_and_gesture_form_fit_a_phone() {
    // Settings drawer inputs, compact button summary headers, and gesture add
    // forms wrap/shrink cleanly on 390px phone screens without overflowing.
    TEST_ASSERT_TRUE(contains(WEB_PAGE_CONTROLLERS, "min-width: 0;"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_CONTROLLERS, "@media (max-width: 500px)"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_CONTROLLERS, "flex-wrap: wrap;"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_CONTROLLERS, "max-width: 1020px;"));
}

void test_foot_drive_notes_and_current_values_fit_a_phone() {
    TEST_ASSERT_TRUE(contains(WEB_PAGE_DRIVE, ".row.long-note .row-note{flex:1 0 100%;"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_DRIVE, "<span class=\"cur-val\" id=\"drive-speed-cur\">"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_DRIVE, "<span class=\"cur-val\" id=\"drive-mode-cur\">"));
}

void test_home_build_line_wraps_between_items() {
    TEST_ASSERT_TRUE(contains(WEB_PAGE_HOME, ".build-meta span{white-space:nowrap;}"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_HOME, "var sp = document.createElement('span');"));
}

void test_full_config_json_pin_labels_cover_every_assignable_pin() {
    // The firmware sends the silkscreen labels (pin_assignment.h), so a pin
    // can't reach the UI unlabeled. Spot-check against the V1 silkscreen.
    AmidalaParameters p = makeParams();
    String json = buildFullConfigJson(p);
    TEST_ASSERT_TRUE(contains(json.c_str(),
        "\"pinLabels\":[\"Analog A1\",\"Analog A2\",\"Servo 1\",\"Servo 2\",\"Servo 3\","
        "\"Servo 4\",\"Digital D1\",\"Digital D2\",\"Digital D3\",\"Digital D4\",\"PPMIN\"]"));
}

void test_full_config_json_pin_allowed_roles_follow_adc1() {
    // V1 headers take any role; Analog only on the ADC1 pins (GPIO1-10).
    AmidalaParameters p = makeParams();
    String json = buildFullConfigJson(p);
    const char *s = json.c_str();
    TEST_ASSERT_TRUE(contains(s, "\"pinAllowedRoles\":[[\"dout\",\"analog\",\"ppm\",\"servo\",\"hall\"]"));
    TEST_ASSERT_TRUE(contains(s, "[\"dout\",\"ppm\",\"servo\",\"hall\"]]"));  // GPIO47, last
}

void test_full_config_json_main_serial_label() {
    AmidalaParameters p = makeParams();
    String json = buildFullConfigJson(p);
    TEST_ASSERT_TRUE(contains(json.c_str(), "\"mainSerialLabel\":\"Serial 0\""));
    TEST_ASSERT_TRUE(contains(json.c_str(), "\"serial1Label\":\"Serial 1\",\"serial2Label\":\"Serial 2\""));
}

void test_pin_pages_load_labels_from_config() {
    TEST_ASSERT_TRUE(contains(WEB_PAGE_PINS, "setPinLabels(d);"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_DIAGNOSTICS, "setPinLabels(cfg);"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_PINS, "d.pinAllowedRoles"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_SERIAL_PORTS, "d.mainSerialLabel"));
}

void test_pins_page_rows_use_board_labels() {
    TEST_ASSERT_TRUE(contains(WEB_PAGE_PINS, "label: pinLabel(pin)"));
}

// Hall is a single input, so picking it on another pin moves it in one step
// (firmware demotes the old pin) instead of being rejected. The page must
// say so on the option, and reload afterward because the OTHER row changed
// server-side too.
void test_pins_page_hall_option_says_it_moves_from_the_current_pin() {
    TEST_ASSERT_TRUE(contains(WEB_PAGE_PINS, "' (moves from ' + pinLabel(holder) + ')'"));
}

void test_pins_page_reloads_after_saving_hall() {
    TEST_ASSERT_TRUE(contains(WEB_PAGE_PINS, "_configData[key] === 'hall'"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_PINS, "load(); return;"));
}

// Serial ports likewise swap in one step when both subsystems use a link --
// there are only two ports, so "already in use" would make a swap impossible.
void test_serial_ports_page_offers_a_swap_instead_of_in_use() {
    TEST_ASSERT_TRUE(contains(WEB_PAGE_SERIAL_PORTS, "' — swaps with '"));
    TEST_ASSERT_FALSE(contains(WEB_PAGE_SERIAL_PORTS, "in use by"));
}

void test_serial_ports_page_reloads_config_after_a_save() {
    // The other row's value changes server-side on a swap.
    TEST_ASSERT_TRUE(contains(WEB_PAGE_SERIAL_PORTS, "_configData = d;\n    render();"));
}

// Regression: a setting's helper text (SCHEMA `note:`) used to be rendered
// INSIDE the row's input container (.ri, flex-shrink:0), so a long note made
// that container as wide as the text and squeezed the row label into a
// sliver (e.g. a three-word label wrapping to three lines) while pushing the
// input off its usual position. The note is now its own full-width line
// below the row, so it can't affect the input's placement.
void test_edit_notes_render_below_the_row_not_beside_the_input() {
    TEST_ASSERT_TRUE(contains(WEB_PAGE_SERIAL_PORTS, "'<div class=\"edit-note\" hidden>'"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_SERIAL_PORTS, ".row.has-note { flex-wrap: wrap;"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_SERIAL_PORTS, ".edit-note {"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_SERIAL_PORTS, "flex: 0 0 100%"));
    // Right-aligned so it sits under the input and buttons.
    TEST_ASSERT_TRUE(contains(WEB_PAGE_SERIAL_PORTS, "text-align: right;\n}"));
}

void test_edit_notes_are_not_inside_the_input_container() {
    // The old markup appended the note right after the input, inside .ri.
    TEST_ASSERT_FALSE(contains(WEB_PAGE_SERIAL_PORTS, "buildInput(s, val) + note"));
    TEST_ASSERT_FALSE(contains(WEB_PAGE_SERIAL_PORTS, "margin-left:.3rem\">' + s.note"));
}

void test_edit_notes_toggle_with_the_edit_ui() {
    // Shown while editing, hidden again on save/cancel -- same as the input.
    TEST_ASSERT_TRUE(contains(WEB_PAGE_SERIAL_PORTS, "if (note) note.hidden = false;"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_SERIAL_PORTS, "if (note) note.hidden = true;"));
}

void test_diagnostics_page_rows_use_board_labels() {
    // Rows are labeled by the physical header, so they stay correct when a
    // pin is reassigned (e.g. D2 traded to Hall leaves D1/D3/D4, not D1-D3).
    TEST_ASSERT_TRUE(contains(WEB_PAGE_DIAGNOSTICS, "label: pinLabel(pin)"));
}

// ---------------------------------------------------------------------------
// buttonActionJson
// ---------------------------------------------------------------------------

static ButtonAction makeAction(uint8_t type) {
    ButtonAction b;
    memset(&b, 0, sizeof(b));
    b.action = type;
    return b;
}

void test_buttonActionJson_kNone_emits_type_only() {
    ButtonAction b = makeAction(ButtonAction::kNone);
    String j = buttonActionJson(b);
    TEST_ASSERT_TRUE(contains(j.c_str(), "\"t\":0"));
    TEST_ASSERT_FALSE(contains(j.c_str(), "\"x\""));
    TEST_ASSERT_FALSE(contains(j.c_str(), "\"y\""));
}

void test_buttonActionJson_kHCRMuse_emits_type_only() {
    ButtonAction b = makeAction(ButtonAction::kHCRMuse);
    String j = buttonActionJson(b);
    TEST_ASSERT_TRUE(contains(j.c_str(), "\"t\":8"));
    TEST_ASSERT_FALSE(contains(j.c_str(), "\"x\""));
}

void test_buttonActionJson_kSerialStr_emits_index() {
    ButtonAction b = makeAction(ButtonAction::kSerialStr);
    b.serialid = 3;
    String j = buttonActionJson(b);
    TEST_ASSERT_TRUE(contains(j.c_str(), "\"t\":5"));
    TEST_ASSERT_TRUE(contains(j.c_str(), "\"x\":3"));
    TEST_ASSERT_FALSE(contains(j.c_str(), "\"y\""));
}

// kPlaySound (button_sound.h): source, number, and the sound library name.
void test_buttonActionJson_kPlaySound_native_names_the_sound() {
    AmidalaParameters p = makeParams();
    TEST_ASSERT_TRUE(button_sound::Parse::kOk == button_sound::parse(p, p.B[0], "0,0,happy/chirp"));
    String j = buttonActionJson(p.B[0], &p);
    TEST_ASSERT_TRUE(contains(j.c_str(), "\"t\":17"));
    TEST_ASSERT_TRUE(contains(j.c_str(), "\"x\":0"));
    TEST_ASSERT_TRUE(contains(j.c_str(), "\"r\":\"happy/chirp\""));
    // In the full config, for buttons and gestures alike.
    TEST_ASSERT_TRUE(button_sound::Parse::kOk == button_sound::parse(p, p.G[0].action, "2,42"));
    p.G[0].gesture.setGesture("258");
    p.gcount = 1;
    String full = buildFullConfigJson(p);
    TEST_ASSERT_TRUE(contains(full.c_str(), "{\"p\":{\"t\":17,\"x\":0,\"y\":0,\"r\":\"happy/chirp\"}"));
    TEST_ASSERT_TRUE(contains(full.c_str(), "\"seq\":\"258\",\"t\":17,\"x\":2,\"y\":42}"));
}

void test_buttonActionJson_kPlaySound_hcr_has_no_name() {
    ButtonAction b = makeAction(ButtonAction::kNone);
    button_sound::set(b, ButtonAction::kPlayHcrA, 12);
    String j = buttonActionJson(b);
    TEST_ASSERT_TRUE(contains(j.c_str(), "\"x\":1,\"y\":12"));
    TEST_ASSERT_FALSE(contains(j.c_str(), "\"r\""));
}

void test_buttonActionJson_kCapiCmd_names_board_and_cmd() {
    AmidalaParameters p = makeParams();
    TEST_ASSERT_TRUE(button_capi::Parse::kOk == button_capi::parse(p, p.B[0], "0,ASTRO,DM:LEIA"));
    String j = buttonActionJson(p.B[0], &p);
    TEST_ASSERT_TRUE(contains(j.c_str(), "\"t\":18"));
    TEST_ASSERT_TRUE(contains(j.c_str(), "\"b\":\"ASTRO\""));
    TEST_ASSERT_TRUE(contains(j.c_str(), "\"c\":\"DM:LEIA\""));

    TEST_ASSERT_TRUE(button_capi::Parse::kOk == button_capi::parse(p, p.G[0].action, "0,BODY,BD:WAVE"));
    p.G[0].gesture.setGesture("258");
    p.gcount = 1;
    String full = buildFullConfigJson(p);
    TEST_ASSERT_TRUE(contains(full.c_str(), "{\"p\":{\"t\":18,\"x\":0,\"b\":\"ASTRO\",\"c\":\"DM:LEIA\"}"));
    TEST_ASSERT_TRUE(contains(full.c_str(), "\"seq\":\"258\",\"t\":18,\"x\":1,\"b\":\"BODY\",\"c\":\"BD:WAVE\"}"));

    ButtonAction empty = makeAction(ButtonAction::kCapiCmd);
    empty.capi.slot = 3;
    String emptyJson = buttonActionJson(empty, &p);
    TEST_ASSERT_FALSE(contains(emptyJson.c_str(), "\"b\""));
    TEST_ASSERT_FALSE(contains(emptyJson.c_str(), "\"c\""));
}

void test_buttonActionJson_kRunSequence_names_sequence() {
    AmidalaParameters p = makeParams();
    TEST_ASSERT_TRUE(button_sequence::Parse::kOk == button_sequence::parse(p, p.B[0], "0,Scream & Panels"));
    String j = buttonActionJson(p.B[0], &p);
    TEST_ASSERT_TRUE(contains(j.c_str(), "\"t\":19"));
    TEST_ASSERT_TRUE(contains(j.c_str(), "\"x\":0"));
    TEST_ASSERT_TRUE(contains(j.c_str(), "\"n\":\"Scream & Panels\""));

    TEST_ASSERT_TRUE(button_sequence::Parse::kOk == button_sequence::parse(p, p.G[0].action, "0,Cantina"));
    p.G[0].gesture.setGesture("258");
    p.gcount = 1;
    String full = buildFullConfigJson(p);
    TEST_ASSERT_TRUE(contains(full.c_str(), "{\"p\":{\"t\":19,\"x\":0,\"n\":\"Scream & Panels\"}"));
    TEST_ASSERT_TRUE(contains(full.c_str(), "\"seq\":\"258\",\"t\":19,\"x\":1,\"n\":\"Cantina\"}"));
}

void test_buttonActionJson_kSerialStr_index_one() {
    ButtonAction b = makeAction(ButtonAction::kSerialStr);
    b.serialid = 1;
    String j = buttonActionJson(b);
    TEST_ASSERT_TRUE(contains(j.c_str(), "\"x\":1"));
}

void test_buttonActionJson_kHCREmote_emits_emotion_and_level() {
    ButtonAction b = makeAction(ButtonAction::kHCREmote);
    b.emote.emotion = 2; // MAD
    b.emote.level   = 1; // STRONG
    String j = buttonActionJson(b);
    TEST_ASSERT_TRUE(contains(j.c_str(), "\"t\":7"));
    TEST_ASSERT_TRUE(contains(j.c_str(), "\"x\":2"));
    TEST_ASSERT_TRUE(contains(j.c_str(), "\"y\":1"));
}

void test_buttonActionJson_kHCREmote_happy_moderate() {
    ButtonAction b = makeAction(ButtonAction::kHCREmote);
    b.emote.emotion = 0; // HAPPY
    b.emote.level   = 0; // MODERATE
    String j = buttonActionJson(b);
    TEST_ASSERT_TRUE(contains(j.c_str(), "\"x\":0"));
    TEST_ASSERT_TRUE(contains(j.c_str(), "\"y\":0"));
}

void test_buttonActionJson_kDomeCmd_emits_subcmd() {
    ButtonAction b = makeAction(ButtonAction::kDomeCmd);
    b.dome.subcmd = ButtonAction::kDomeRand;
    String j = buttonActionJson(b);
    TEST_ASSERT_TRUE(contains(j.c_str(), "\"t\":9"));
    TEST_ASSERT_TRUE(contains(j.c_str(), "\"x\":"));
    TEST_ASSERT_FALSE(contains(j.c_str(), "\"y\""));
}

void test_buttonActionJson_kDomeCmd_front_subcmd() {
    ButtonAction b = makeAction(ButtonAction::kDomeCmd);
    b.dome.subcmd = ButtonAction::kDomeFront; // kDomeFront = 2
    String j = buttonActionJson(b);
    TEST_ASSERT_TRUE(contains(j.c_str(), "\"t\":9"));
    TEST_ASSERT_TRUE(contains(j.c_str(), "\"x\":2"));
}

void test_buttonActionJson_kVolumeStep_emits_dir_and_target() {
    ButtonAction b = makeAction(ButtonAction::kVolumeStep);
    b.volstep.dir = 1;
    b.volstep.target = 1;
    String j = buttonActionJson(b);
    TEST_ASSERT_TRUE(contains(j.c_str(), "\"t\":10"));
    TEST_ASSERT_TRUE(contains(j.c_str(), "\"x\":1"));
    TEST_ASSERT_TRUE(contains(j.c_str(), "\"y\":1"));
}

void test_buttonActionJson_kThrottleStep_emits_dir_only() {
    ButtonAction b = makeAction(ButtonAction::kThrottleStep);
    b.throttlestep.dir = 0;
    String j = buttonActionJson(b);
    TEST_ASSERT_TRUE(contains(j.c_str(), "\"t\":11"));
    TEST_ASSERT_TRUE(contains(j.c_str(), "\"x\":0"));
    TEST_ASSERT_FALSE(contains(j.c_str(), "\"y\""));
}

void test_buttonActionJson_kDriveMode_emits_choice() {
    ButtonAction b = makeAction(ButtonAction::kDriveMode);
    b.drivemode.choice = 2;
    String j = buttonActionJson(b);
    TEST_ASSERT_TRUE(contains(j.c_str(), "\"t\":16"));
    TEST_ASSERT_TRUE(contains(j.c_str(), "\"x\":2"));
}

void test_buttonActionJson_motor_toggles_emit_type_only() {
    uint8_t types[] = {ButtonAction::kMotorsToggle, ButtonAction::kDriveMotorsToggle,
                       ButtonAction::kDomeMotorToggle};
    const char* expected[] = {"{\"t\":13}", "{\"t\":14}", "{\"t\":15}"};
    for (int i = 0; i < 3; i++) {
        String j = buttonActionJson(makeAction(types[i]));
        TEST_ASSERT_EQUAL_STRING(expected[i], j.c_str());
    }
}

void test_buttonActionJson_wraps_in_braces() {
    ButtonAction b = makeAction(ButtonAction::kNone);
    String j = buttonActionJson(b);
    const char* s = j.c_str();
    TEST_ASSERT_EQUAL('{', s[0]);
    TEST_ASSERT_EQUAL('}', s[strlen(s) - 1]);
}

// ---------------------------------------------------------------------------
// Runner
// ---------------------------------------------------------------------------

// The Audio page offers Amidala's own player only where there's a DAC, and
// links to the Sounds page for the sound files.
void test_audio_page_offers_the_native_player() {
    TEST_ASSERT_TRUE(contains(WEB_PAGE_AUDIO, "if (lib && lib.available) SCHEMA[1].options.splice(1, 0, {v:'native', l:'Amidala (own player)'});"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_AUDIO, "{section:'Volume', when:HCR_OR_NATIVE},"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_AUDIO, "buildPage(SCHEMA, '/api/config', linkSounds);"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_AUDIO, "on the <a href=\"/sounds\">Sounds</a> page."));
    // The lists themselves moved to the Sounds page.
    TEST_ASSERT_FALSE(contains(WEB_PAGE_AUDIO, "var NativeSounds = (function () {"));
    TEST_ASSERT_FALSE(contains(WEB_PAGE_AUDIO, "var HcrWavs = (function () {"));
}

void test_audio_page_uses_volume_sliders_and_presets() {
    TEST_ASSERT_TRUE(contains(WEB_PAGE_AUDIO, "var _volPresets = [{v:0, l:'Mute'}, {v:50, l:'50%'}, {v:100, l:'100%'}];"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_AUDIO, "label:'R2 Sounds Volume',   type:'range'"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_AUDIO, "label:'Channel A Volume',   type:'range'"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_AUDIO, "label:'Channel B Volume',   type:'range'"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_AUDIO, "_saveRange"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_AUDIO, "_pickRangePreset"));
}

void test_monitor_page_has_command_cheatsheet() {
    TEST_ASSERT_TRUE(contains(WEB_PAGE_MONITOR, "id=\"cmd-help\""));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_MONITOR, "toggleHelp(this, event)"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_MONITOR, "AM,DOME,HOME"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_MONITOR, "dome=home"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_MONITOR, "dome=status"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_MONITOR, "AM,AUDIO,PLAY"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_MONITOR, "AM,SEQ"));
}

void test_older_config_sections_include_help_popovers() {
    const char *pages[] = {
        WEB_PAGE_AUDIO, WEB_PAGE_DRIVE, WEB_PAGE_SAFETY,
        WEB_PAGE_RC_RADIO, WEB_PAGE_CONFIG_CONNECTIVITY
    };
    for (const char *p : pages) {
        TEST_ASSERT_TRUE(contains(p, "helpTip("));
        TEST_ASSERT_TRUE(contains(p, "help-btn"));
    }
    TEST_ASSERT_TRUE(contains(WEB_PAGE_SOUNDS, "Switch Audio Board to HCR"));
}

// The Sounds page (/sounds, its own tile on the home page): the SD card's
// sound library for Amidala's own player, with play, stop and upload, or
// the HCR's WAV list (P4.5) with play and stop on channel A or B.
void test_sounds_page_shows_the_audio_boards_files() {
    TEST_ASSERT_TRUE(contains(WEB_PAGE_HOME, "<a class=\"card\" href=\"/sounds\" id=\"sounds-card\">"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_SOUNDS, "<title>Sounds"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_SOUNDS, "href=\"/\""));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_SOUNDS, "/api/estop"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_SOUNDS, "var NativeSounds = (function () {"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_SOUNDS, "var HcrWavs = (function () {"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_SOUNDS, "if (d.audiohw === 'native') {"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_SOUNDS, "NativeSounds.mount(document.getElementById('sounds'));"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_SOUNDS, "HcrWavs.mount(document.getElementById('wavs'));"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_SOUNDS, "function play(r) { return post('/api/sounds/play', {ref: r}); }"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_SOUNDS, "x.open('POST', '/api/sounds/upload' + q);"));
    // Organizing: folders and moves, by drag and drop or Select mode.
    TEST_ASSERT_TRUE(contains(WEB_PAGE_SOUNDS, "change('/api/sounds/folder', {name: name})"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_SOUNDS, "change('/api/sounds/folder/delete', {name: name})"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_SOUNDS, "change('/api/sounds/move', {ref: r, to: to})"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_SOUNDS, "el.addEventListener('drop', function (e) {"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_SOUNDS, ".snd-movebar{position:fixed;"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_SOUNDS, "return send({cmd: 'play', n: n, ch: channel()});"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_SOUNDS, "fetch('/api/hcr/wavs', {method: method || 'GET'})"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_SOUNDS, "function helpTip(html, label)"));
}

// Long how-to text sits behind a "?" popover (helpTip() in edit.js, inlined
// into each page that links it) instead of filling the page.
void test_long_help_is_behind_popovers() {
    const char *pages[] = {WEB_PAGE_CONTROLLERS, WEB_PAGE_DRIVE, WEB_PAGE_SERIAL_PORTS, WEB_PAGE_POWER_CIRCUIT};
    for (const char *p : pages) {
        TEST_ASSERT_TRUE(contains(p, "function helpTip(html, label)"));
        TEST_ASSERT_TRUE(contains(p, "function toggleHelp(btn, ev)"));
        TEST_ASSERT_TRUE(contains(p, ".help-pop {"));
    }
    TEST_ASSERT_TRUE(contains(WEB_PAGE_CONTROLLERS, "'How analog inputs work')"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_CONTROLLERS, "'Joystick grid positions')"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_DRIVE, "'How drive modes work')"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_SERIAL_PORTS, "'Setting up a Maestro')"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_SERIAL_PORTS, "'Connecting a power board')"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_POWER_CIRCUIT, "'How capacity is learned')"));
    TEST_ASSERT_FALSE(contains(WEB_PAGE_POWER_CIRCUIT, "<div class=\"hint\">Leave it at 0"));
}

void test_controllers_page_has_an_analog_tab() {
    // Snips underside trigger lives inline on Buttons; tilt & rotation IMU
    // inputs live on the Motion tab (shown only for Snips, with #analog hash alias).
    TEST_ASSERT_TRUE(contains(WEB_PAGE_CONTROLLERS, "data-tab=\"btn\"    onclick=\"showHashTab('btn')\">Buttons</button>\n"
                                                    "  <button class=\"tab\" data-tab=\"motion\" onclick=\"showHashTab('motion')\">Motion</button>\n"
                                                    "  <button class=\"tab\" data-tab=\"gest\""));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_CONTROLLERS, "else if (_tab === 'motion') main.innerHTML = renderMotionPanel();"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_CONTROLLERS, "location.hash === '#analog'"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_CONTROLLERS, "renderSnipsTriggerEditor(item.side)"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_CONTROLLERS, "renderBtTriggerEditor(item.id, item.name)"));
}

// Analog triggers can stream percent commands (analog_percent.h): a Snips
// trigger or IMU input target with its command, and an inline Button vs.
// Send Percent switch on the BT gamepad's L2/R2.
void test_controllers_page_offers_percent_commands() {
    TEST_ASSERT_TRUE(contains(WEB_PAGE_CONTROLLERS, "'Send percent', 'Dome flick', 'Servo group', 'CAPI servo']"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_CONTROLLERS, "BIND_TARGET_PERCENT     = 6"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_CONTROLLERS, "if (b.ap) return csv + ',' + (b.p || '') + ',' + b.ap;"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_CONTROLLERS, "name=\"bind-' + i + '-altprefix\""));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_CONTROLLERS, "var BT_TRIGGER_ALT_KEYS = {11: 'btl2altpct', 13: 'btr2altpct'};"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_CONTROLLERS, "name=\"btn-' + n + '-altprefix\""));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_CONTROLLERS, "name=\"bind-' + i + '-prefix\""));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_CONTROLLERS, "var BT_TRIGGER_KEYS     = {11: 'btl2pct', 13: 'btr2pct'};"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_CONTROLLERS, "return BT_BUTTONS.filter(function (i) { return !btTriggerAnalog(cfg, i, btPctPicked); });"));
    // Same rule as AnalogPercent::validPrefix(), and the prefix is escaped.
    TEST_ASSERT_TRUE(contains(WEB_PAGE_CONTROLLERS, "/^[!#-+\\--\\[\\]-~]{1,15}$/"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_CONTROLLERS, "escAttr(b.p || '')"));
}

// Conflicting analog settings: a refused save (409) shows the firmware's
// reason and puts the control back; a new motion row starts with no target;
// rows that clash or share an input, and BT triggers sending one command,
// are flagged from the config JSON's x/sh/btpctclash.
void test_controllers_page_shows_conflicts() {
    TEST_ASSERT_TRUE(contains(WEB_PAGE_CONTROLLERS, "showToast(r.status === 409 && t ? t : 'Save failed', true);"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_CONTROLLERS, "saveBinding(i, {s: 1, src: 5, t: 0, a: 0, min: -180, max: 180, inv: 0});"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_CONTROLLERS, "if (b.x) h += '<div class=\"card-note bind-warn\">&#9888; ' + escAttr(b.x)"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_CONTROLLERS, "if (Number(b.sh) && !b.x)"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_CONTROLLERS, "if (_cfg.btpctclash) h +="));
}

// Dome flick (dome_flick.h): a Motion input target with start/full-speed
// rates, defaulting to Rotation Z and the firmware's defaults, with the
// droid-wide top speed and friction on its row (clamped like
// cfg_flicktop/cfg_flickfriction), and hints when there's no rotation
// source or Alt button.
void test_controllers_page_offers_dome_flick() {
    TEST_ASSERT_TRUE(contains(WEB_PAGE_CONTROLLERS, "'Send percent', 'Dome flick', 'Servo group', 'CAPI servo']"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_CONTROLLERS, "var BIND_TARGET_FLICK       = 7;"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_CONTROLLERS, "var BIND_SOURCE_RATE_Z      = 5;"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_CONTROLLERS, "b.min = 120; b.max = 400; b.a = 0;"));
    TEST_ASSERT_FALSE(contains(WEB_PAGE_CONTROLLERS, "-glide"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_CONTROLLERS, "(_cfg.flicktop || 80)"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_CONTROLLERS, "saveFlickSetting(\\'flicktop\\',this,10)"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_CONTROLLERS, "(_cfg.flickfriction || 33)"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_CONTROLLERS, "saveFlickSetting(\\'flickfriction\\',this,5)"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_CONTROLLERS, "A dome flick needs a rotation source"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_CONTROLLERS, "a flick only counts while it’s held"));
}

// Both Motion and inline trigger editors respect activeAltButton() and hide
// alt command fields when none is set.
void test_controllers_page_analog_tab_follows_the_alt_button() {
    TEST_ASSERT_TRUE(contains(WEB_PAGE_CONTROLLERS, "function activeAltButton(cfg, btPctPicked) {"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_CONTROLLERS, "Alt Button = "));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_CONTROLLERS, "No Alt Button is set."));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_CONTROLLERS, "if (alt) h += '<label>Alt command <input"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_CONTROLLERS, "if (M.activeAltButton(_cfg, _btPctPicked))"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_CONTROLLERS, "<span class=\"badge\" title=\"Works while the Alt button is held\">ALT</span>"));
}

void test_controllers_page_has_visual_svgs_settings_and_picker() {
    // All four top-down SVGs are embedded cleanly inside templates (zero /assets/ paths left).
    TEST_ASSERT_FALSE(contains(WEB_PAGE_CONTROLLERS, "data-svg="));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_CONTROLLERS, "class=\"snips-top\""));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_CONTROLLERS, "class=\"xbee-top\""));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_CONTROLLERS, "class=\"gamepad-top\""));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_CONTROLLERS, "class=\"frsky-top\""));
    // Collapsible settings drawer, Option 4 trigger pill, callout, and Action Picker modal.
    TEST_ASSERT_TRUE(contains(WEB_PAGE_CONTROLLERS, "id=\"settings-drawer\""));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_CONTROLLERS, "id=\"under-trig-btn\""));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_CONTROLLERS, "id=\"ctl-callout\""));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_CONTROLLERS, "id=\"picker-backdrop\""));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_CONTROLLERS, "M.buildActionCatalog"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_CONTROLLERS, "M.filterActionCatalog"));
}

void test_controllers_page_polishes_tabs_settings_and_adds_toggle_mute() {
    TEST_ASSERT_TRUE(contains(WEB_PAGE_CONTROLLERS, "Toggle Mute"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_CONTROLLERS, "Controller Settings"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_CONTROLLERS, "if (act.t === 20) return '20';"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_CONTROLLERS, "font: 700 11px/1"));
    TEST_ASSERT_FALSE(contains(WEB_PAGE_CONTROLLERS, "Set as Mute Button"));
    TEST_ASSERT_FALSE(contains(WEB_PAGE_CONTROLLERS, "Done &#10005;"));
}

void test_sequences_page_has_editor_deck_ripple_and_unsaved_guard() {
    TEST_ASSERT_TRUE(contains(WEB_PAGE_HOME, "href=\"/sequences\""));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_SEQUENCES, "id=\"unsaved-dialog\""));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_SEQUENCES, "id=\"btn-deck-toggle\""));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_SEQUENCES, "data-deck-mode=\"bin\""));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_SEQUENCES, "id=\"opt-home-on-stop\""));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_SEQUENCES, "id=\"opt-relax-on-end\""));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_SEQUENCES, "data-cat=\"library\""));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_SEQUENCES, "id=\"bin-lib-device\""));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_SEQUENCES, "command-library.js"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_SEQUENCES, "command-picker.js"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_SEQUENCES, "data-cat=\"timing\""));
    TEST_ASSERT_FALSE(contains(WEB_PAGE_SEQUENCES, "id=\"opt-pause-dome\""));
    TEST_ASSERT_FALSE(contains(WEB_PAGE_SEQUENCES, "id=\"opt-on-stop\""));
    TEST_ASSERT_FALSE(contains(WEB_PAGE_SEQUENCES, "id=\"pattern-ctrl\""));
    TEST_ASSERT_FALSE(contains(WEB_PAGE_SEQUENCES, "id=\"btn-add-loop\""));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_SEQUENCES, "id=\"btn-jump-start\""));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_SEQUENCES, "id=\"btn-prev-edge\""));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_SEQUENCES, "id=\"btn-play\""));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_SEQUENCES, "id=\"btn-next-edge\""));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_SEQUENCES, "id=\"btn-jump-end\""));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_SEQUENCES, "id=\"tool-select\""));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_SEQUENCES, "id=\"tool-forward\""));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_SEQUENCES, "isTextEntryElement"));
    TEST_ASSERT_FALSE(contains(WEB_PAGE_SEQUENCES, "id=\"btn-gap-remove\""));
    TEST_ASSERT_FALSE(contains(WEB_PAGE_SEQUENCES, "id=\"btn-gap-add\""));
    TEST_ASSERT_FALSE(contains(WEB_PAGE_SEQUENCES, "id=\"gap-step\""));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_SEQUENCES, "id=\"live-toggle\""));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_SEQUENCES, "e.code === 'Space'"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_SEQUENCES, "/api/sequences/preview"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_SEQUENCES, "/api/sequences/stop"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_SEQUENCES, "/api/sounds/file"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_SEQUENCES, "id=\"deck-resize-handle\""));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_SEQUENCES, "id=\"bin-filter-clear\""));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_SEQUENCES, "filterBinAssets"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_SEQUENCES, "clampDeckHeight"));
}

void test_controllers_and_droid_control_integrate_sequences() {
    TEST_ASSERT_TRUE(contains(WEB_PAGE_CONTROLLERS, "SequenceAction"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_CONTROLLERS, "Run a Sequence"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_CONTROLLERS, "/api/sequences"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_DROID_CONTROL, "/api/sequences/run"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_DROID_CONTROL, "/api/sequences/stop"));
    TEST_ASSERT_TRUE(contains(WEB_PAGE_DROID_CONTROL, "href=\"/sequences\""));
}

void test_all_pages_and_assets_are_valid_gzip() {
    TEST_ASSERT_EQUAL_UINT32(23u, (uint32_t)kWebPageCount);
    TEST_ASSERT_TRUE(kWebAssetCount >= 21u);
    for (size_t i = 0; i < kWebPageCount; i++) {
        const WebAsset& p = kWebPages[i];
        TEST_ASSERT_TRUE_MESSAGE(p.len >= 10u, p.uri);
        TEST_ASSERT_EQUAL_HEX8_MESSAGE(0x1f, p.data[0], p.uri);
        TEST_ASSERT_EQUAL_HEX8_MESSAGE(0x8b, p.data[1], p.uri);
        std::string raw = gunzipBytes(p.data, p.len);
        TEST_ASSERT_FALSE_MESSAGE(raw.empty(), p.uri);
    }
    for (size_t i = 0; i < kWebAssetCount; i++) {
        const WebAsset& a = kWebAssets[i];
        TEST_ASSERT_TRUE_MESSAGE(a.len >= 10u, a.uri);
        TEST_ASSERT_EQUAL_HEX8_MESSAGE(0x1f, a.data[0], a.uri);
        TEST_ASSERT_EQUAL_HEX8_MESSAGE(0x8b, a.data[1], a.uri);
        std::string raw = gunzipBytes(a.data, a.len);
        TEST_ASSERT_FALSE_MESSAGE(raw.empty(), a.uri);
    }
}

void test_pages_link_versioned_assets_instead_of_inlining() {
    std::string drive = gunzipBytes(WEB_PAGE_DRIVE_GZ, WEB_PAGE_DRIVE_GZ_LEN);
    TEST_ASSERT_TRUE(drive.find("/assets/common.css?v=") != std::string::npos);
    TEST_ASSERT_TRUE(drive.find("/assets/edit.js?v=") != std::string::npos);
    TEST_ASSERT_TRUE(drive.find("function waitForRestart(") == std::string::npos);
    TEST_ASSERT_TRUE(drive.find(".page-header { flex-wrap: wrap;") == std::string::npos);

    std::string ctl = gunzipBytes(WEB_PAGE_CONTROLLERS_GZ, WEB_PAGE_CONTROLLERS_GZ_LEN);
    TEST_ASSERT_TRUE(ctl.find("/assets/common.css?v=") != std::string::npos);
    TEST_ASSERT_TRUE(ctl.find("/assets/edit.js?v=") != std::string::npos);
    TEST_ASSERT_TRUE(ctl.find("function waitForRestart(") == std::string::npos);

    for (size_t i = 0; i < kWebPageCount; i++) {
        std::string raw = gunzipBytes(kWebPages[i].data, kWebPages[i].len);
        size_t pos = 0;
        while ((pos = raw.find("\"/assets/", pos)) != std::string::npos) {
            size_t endQ = raw.find('"', pos + 1);
            TEST_ASSERT_TRUE_MESSAGE(endQ != std::string::npos, kWebPages[i].uri);
            std::string url = raw.substr(pos + 1, endQ - (pos + 1));
            size_t q = url.find("?v=");
            TEST_ASSERT_TRUE_MESSAGE(q != std::string::npos, url.c_str());
            std::string bare = url.substr(0, q);
            TEST_ASSERT_NOT_NULL_MESSAGE(findWebAsset(bare.c_str()), bare.c_str());
            pos = endQ;
        }
    }
}

void test_findWebAsset_resolves_known_and_rejects_unknown() {
    const WebAsset* css = findWebAsset("/assets/common.css");
    TEST_ASSERT_NOT_NULL(css);
    TEST_ASSERT_EQUAL_STRING("text/css; charset=utf-8", css->mime);

    const WebAsset* js = findWebAsset("/assets/edit.js");
    TEST_ASSERT_NOT_NULL(js);
    TEST_ASSERT_EQUAL_STRING("application/javascript; charset=utf-8", js->mime);

    TEST_ASSERT_NULL(findWebAsset(nullptr));
    TEST_ASSERT_NULL(findWebAsset("/assets/does-not-exist.js"));
}

int main(int /*argc*/, char** /*argv*/) {
    initWebPages();
    UNITY_BEGIN();

    // Landing page
    RUN_TEST(test_home_page_has_info_api_endpoint);
    RUN_TEST(test_home_page_has_all_config_nav_links);
    RUN_TEST(test_home_page_cards_are_alphabetized_in_each_section);
    RUN_TEST(test_home_page_has_tools_nav_links);
    RUN_TEST(test_home_page_has_viewport_meta);
    RUN_TEST(test_home_page_has_clean_cards_and_no_stats_strip);

    // Config pages — endpoint + back-link
    RUN_TEST(test_serial_ports_page_uses_config_endpoint);
    RUN_TEST(test_serial_ports_page_has_viewport_meta);
    RUN_TEST(test_connectivity_page_has_all_sections);
    RUN_TEST(test_connectivity_page_has_xbee_at_command_panel);
    RUN_TEST(test_connectivity_page_has_xbee_encryption_controls);
    RUN_TEST(test_connectivity_page_sets_link_key_before_enabling_encryption);
    RUN_TEST(test_connectivity_page_link_key_is_typed_as_text);
    RUN_TEST(test_connectivity_page_panid_uses_shared_edit_in_place_row);
    RUN_TEST(test_connectivity_page_disables_sleep_before_setting_coordinator);
    RUN_TEST(test_connectivity_page_keeps_coordinator_joining_open);
    RUN_TEST(test_audio_page_uses_config_endpoint);
    RUN_TEST(test_rc_radio_page_uses_config_endpoint);
    RUN_TEST(test_dome_page_uses_config_endpoint);

    // Config pages — SCHEMA keys
    RUN_TEST(test_retired_general_settings_moved_to_new_homes);
    RUN_TEST(test_serial_ports_page_eol_has_lf_cr_crlf_options);
    RUN_TEST(test_serial_ports_page_delimiter_uses_ascii_char_type);
    RUN_TEST(test_estop_present_on_config_pages);
    RUN_TEST(test_audio_page_schema_keys);
    RUN_TEST(test_rc_radio_page_schema_keys);
    RUN_TEST(test_dome_page_schema_keys);
    RUN_TEST(test_drive_page_shows_hardware_type);
    RUN_TEST(test_monitor_page_uses_monitor_api);
    RUN_TEST(test_monitor_page_has_send_and_pause_ui);
    RUN_TEST(test_monitor_page_clear_does_not_replay_history);
    RUN_TEST(test_monitor_page_resume_does_not_replay_paused_traffic);
    RUN_TEST(test_monitor_page_has_wcb_filter_gated_on_status);
    RUN_TEST(test_monitor_page_s1_filter_gated_on_dome_variant);
    RUN_TEST(test_monitor_page_has_log_filter_for_console_output);
    RUN_TEST(test_monitor_page_appends_instead_of_rebuilding_on_poll);
    RUN_TEST(test_servos_page_uses_config_endpoint);
    RUN_TEST(test_servos_page_has_edit_ui);
    RUN_TEST(test_serial_strings_page_uses_config_endpoint);
    RUN_TEST(test_serial_strings_page_has_add_and_delete_ui);
    RUN_TEST(test_serial_strings_page_has_send_button);
    RUN_TEST(test_serial_strings_page_has_filter_bar);
    RUN_TEST(test_serial_strings_page_has_library_picker);
    RUN_TEST(test_serial_strings_page_respects_user_cnt);

    // Library config page (formerly Gadgets)
    RUN_TEST(test_library_page_uses_config_endpoint);
    RUN_TEST(test_library_page_includes_uppity_spinner_in_library);

    // Safety page
    RUN_TEST(test_safety_page_uses_config_endpoint);
    RUN_TEST(test_safety_page_has_schema_keys);

    // Controllers page
    RUN_TEST(test_controllers_page_uses_config_endpoint);
    RUN_TEST(test_controllers_page_groups_serial_cmds_by_category);
    RUN_TEST(test_pages_use_transport_neutral_command_and_monitor_labels);
    RUN_TEST(test_controllers_page_offers_each_motor_toggle);
    RUN_TEST(test_controllers_page_has_bluetooth_gamepad_labels);

    // Droid control page
    RUN_TEST(test_droid_control_page_uses_config_endpoint);
    RUN_TEST(test_droid_control_page_has_three_tabs);
    RUN_TEST(test_droid_control_has_axes_tab);

    // buildFullConfigJson
    RUN_TEST(test_full_config_json_has_the_muse_folder);
    RUN_TEST(test_full_config_json_has_liboff);
    RUN_TEST(test_full_config_json_wraps_in_braces);
    RUN_TEST(test_full_config_json_no_trailing_comma);
    RUN_TEST(test_full_config_json_general_keys);
    RUN_TEST(test_full_config_json_wifi_keys);
    RUN_TEST(test_full_config_json_debugmode_false_by_default);
    RUN_TEST(test_full_config_json_debugmode_true);
    RUN_TEST(test_full_config_json_xbee_hex_format);
    RUN_TEST(test_full_config_json_btaddr_empty_by_default);
    RUN_TEST(test_full_config_json_btaddr_stored_correctly);
    RUN_TEST(test_full_config_json_btcontrolleron_false_by_default);
    RUN_TEST(test_full_config_json_btcontrolleron_true);
    RUN_TEST(test_full_config_json_wcbenable_false_by_default);
    RUN_TEST(test_full_config_json_wcb_identity_stored_correctly);
    RUN_TEST(test_full_config_json_hcrlink);
    RUN_TEST(test_full_config_json_dps_powers);
    RUN_TEST(test_full_config_json_dps_serial_ports);
    RUN_TEST(test_full_config_json_maestro);
    RUN_TEST(test_power_pages_inline_the_shared_script_and_styles);
    RUN_TEST(test_power_page_links_each_circuit_and_has_the_log);
    RUN_TEST(test_power_circuit_page_has_graph_peaks_and_battery);
    RUN_TEST(test_full_config_json_power_log_settings);
    RUN_TEST(test_full_config_json_dps_can_settings);
    RUN_TEST(test_full_config_json_wireless_can_settings_without_the_key);
    RUN_TEST(test_serial_ports_page_has_power_board_rows);
    RUN_TEST(test_serial_ports_page_has_a_maestro_section);
    RUN_TEST(test_serial_ports_page_offers_a_wcb_for_power_boards);
    RUN_TEST(test_serial_ports_page_maps_a_remote_wcb_over_the_mesh);
    RUN_TEST(test_power_pages_handle_boards_behind_a_wcb);
    RUN_TEST(test_power_page_shows_the_serial_port_and_links_to_its_setting);
    RUN_TEST(test_info_json_power_defaults);
    RUN_TEST(test_info_json_power_alert);
    RUN_TEST(test_info_json_reset_reason);
    RUN_TEST(test_info_json_estop_and_dome_status);
    RUN_TEST(test_power_page_uses_power_endpoints);
    RUN_TEST(test_power_page_never_hard_codes_the_preset_catalog);
    RUN_TEST(test_power_page_cutoff_needs_confirmation);
    RUN_TEST(test_power_page_warns_about_unconfigured_boards);
    RUN_TEST(test_power_page_capacity_is_in_amp_hours);
    RUN_TEST(test_home_page_links_to_power);
    RUN_TEST(test_power_banner_on_every_page_but_power);
    RUN_TEST(test_audio_page_has_hcr_serial_configuration_toggle);
    RUN_TEST(test_audio_page_lets_the_audio_board_be_chosen);
    RUN_TEST(test_full_config_json_reports_no_audio_board);
    RUN_TEST(test_full_config_json_audio_keys);
    RUN_TEST(test_full_config_json_rc_radio_keys);
    RUN_TEST(test_full_config_json_dome_keys);
    RUN_TEST(test_full_config_json_default_volume);
    RUN_TEST(test_full_config_json_bool_true_encodes_as_y);
    RUN_TEST(test_full_config_json_bool_false_encodes_as_n);
    RUN_TEST(test_full_config_json_reflects_changed_volume);
    RUN_TEST(test_full_config_json_reflects_changed_serialbaud);
    RUN_TEST(test_full_config_json_servos_array);
    RUN_TEST(test_full_config_json_servos_channel_fields);
    RUN_TEST(test_full_config_json_servos_name_their_owner);
    RUN_TEST(test_full_config_json_assignable_pins_array);
    RUN_TEST(test_full_config_json_pin_role_fields);
    RUN_TEST(test_full_config_json_pin_role_fields_reflect_reassignment);
    RUN_TEST(test_full_config_json_sstr_empty_array);
    RUN_TEST(test_full_config_json_sstr_with_entries);
    RUN_TEST(test_full_config_json_gadgets_overload_valid_json);
    RUN_TEST(test_full_config_json_with_sstr_user_cnt);
    RUN_TEST(test_full_config_json_sstr_user_cnt_zero);
    RUN_TEST(test_full_config_json_reports_boot_and_current_drive_speed);
    RUN_TEST(test_drive_page_shows_boot_and_current_drive_speed);
    RUN_TEST(test_drive_page_has_center_stick_setting);
    RUN_TEST(test_full_config_json_reports_drive_modes);
    RUN_TEST(test_full_config_json_overloads_emit_complete_valid_json);
    RUN_TEST(test_drive_page_has_drive_modes);
    RUN_TEST(test_backup_page_downloads_and_restores);
    RUN_TEST(test_restart_polling_is_shared);
    RUN_TEST(test_page_header_wraps_on_a_phone_so_estop_stays_on_screen);
    RUN_TEST(test_home_puts_droid_control_first_on_phones);
    RUN_TEST(test_home_shows_updated_banner);
    RUN_TEST(test_every_page_keeps_hidden_elements_hidden);
    RUN_TEST(test_settings_rows_stack_while_editing_on_a_phone);
    RUN_TEST(test_servos_page_shows_channels_as_cards_on_a_phone);
    RUN_TEST(test_command_editor_keeps_checkbox_labels_whole);
    RUN_TEST(test_connectivity_says_once_that_the_xbee_is_not_answering);
    RUN_TEST(test_update_page_shows_release_notes);
    RUN_TEST(test_controllers_page_keeps_drive_mode_actions_only);

    // buildInfoJson
    RUN_TEST(test_info_json_contains_version_key);
    RUN_TEST(test_info_json_contains_board_rev_and_mcu);
    RUN_TEST(test_info_json_names_main_serial_port);
    RUN_TEST(test_info_json_main_serial_role_maestro);
    RUN_TEST(test_full_config_json_maestro_on_main_port);
    RUN_TEST(test_serial_ports_page_offers_the_main_port_to_the_maestro);
    RUN_TEST(test_monitor_page_uses_board_main_serial_tag);
    RUN_TEST(test_network_page_reads_the_network_api_and_saves_can_settings);
    RUN_TEST(test_network_page_finds_and_registers_capi_boards);
    RUN_TEST(test_update_page_offers_install_anyway_and_shows_the_board);
    RUN_TEST(test_update_page_checks_it_can_restart_first);
    RUN_TEST(test_network_page_uploads_and_starts_board_updates);
    RUN_TEST(test_restart_button_stops_when_amidala_refuses_to_restart);
    RUN_TEST(test_network_page_shows_the_motion_permit);
    RUN_TEST(test_full_config_json_can_routes);
    RUN_TEST(test_network_page_edits_can_routes);
    RUN_TEST(test_network_page_explains_a_bootloader_handoff);
    RUN_TEST(test_info_json_drive_string_appears);
    RUN_TEST(test_info_json_null_drive_emits_null);
    RUN_TEST(test_info_json_ssid_appears);
    RUN_TEST(test_info_json_wraps_in_braces);
    RUN_TEST(test_info_json_has_free_heap);
    RUN_TEST(test_info_json_has_xbee_and_bt_fields_default_false);
    RUN_TEST(test_info_json_xbee_drive_true);
    RUN_TEST(test_diagnostics_labels_snips_controllers);
    RUN_TEST(test_info_json_bt_connected_true);
    RUN_TEST(test_info_json_dome_homed_and_degrees);
    RUN_TEST(test_info_json_dome_not_homed_default);
    RUN_TEST(test_info_json_debugmode_false_by_default);
    RUN_TEST(test_info_json_debugmode_true);
    RUN_TEST(test_diagnostics_page_has_connectivity_rows);
    RUN_TEST(test_diagnostics_page_polls_api_info);
    RUN_TEST(test_info_json_snips_battery_fields);

    // Debugging page
    RUN_TEST(test_debugging_page_uses_config_endpoint);
    RUN_TEST(test_debugging_page_has_debugmode_toggle);
    RUN_TEST(test_debugging_page_has_log_and_configfile_endpoints);

    // buttonActionJson
    RUN_TEST(test_buttonActionJson_kNone_emits_type_only);
    RUN_TEST(test_buttonActionJson_kHCRMuse_emits_type_only);
    RUN_TEST(test_buttonActionJson_kSerialStr_emits_index);
    RUN_TEST(test_buttonActionJson_kPlaySound_native_names_the_sound);
    RUN_TEST(test_buttonActionJson_kPlaySound_hcr_has_no_name);
    RUN_TEST(test_buttonActionJson_kCapiCmd_names_board_and_cmd);
    RUN_TEST(test_buttonActionJson_kRunSequence_names_sequence);
    RUN_TEST(test_buttonActionJson_kSerialStr_index_one);
    RUN_TEST(test_buttonActionJson_kHCREmote_emits_emotion_and_level);
    RUN_TEST(test_buttonActionJson_kHCREmote_happy_moderate);
    RUN_TEST(test_buttonActionJson_kDomeCmd_emits_subcmd);
    RUN_TEST(test_buttonActionJson_kDomeCmd_front_subcmd);
    RUN_TEST(test_buttonActionJson_kVolumeStep_emits_dir_and_target);
    RUN_TEST(test_buttonActionJson_kThrottleStep_emits_dir_only);
    RUN_TEST(test_buttonActionJson_kDriveMode_emits_choice);
    RUN_TEST(test_buttonActionJson_wraps_in_braces);
    RUN_TEST(test_buttonActionJson_motor_toggles_emit_type_only);

    // Board pin labels
    RUN_TEST(test_no_embedded_page_mentions_gpio);
    RUN_TEST(test_power_cards_fit_a_phone);
    RUN_TEST(test_droid_control_tabs_fit_a_phone);
    RUN_TEST(test_controllers_selects_and_gesture_form_fit_a_phone);
    RUN_TEST(test_foot_drive_notes_and_current_values_fit_a_phone);
    RUN_TEST(test_home_build_line_wraps_between_items);
    RUN_TEST(test_full_config_json_pin_labels_cover_every_assignable_pin);
    RUN_TEST(test_full_config_json_pin_allowed_roles_follow_adc1);
    RUN_TEST(test_full_config_json_main_serial_label);
    RUN_TEST(test_pin_pages_load_labels_from_config);
    RUN_TEST(test_pins_page_rows_use_board_labels);
    RUN_TEST(test_pins_page_hall_option_says_it_moves_from_the_current_pin);
    RUN_TEST(test_pins_page_reloads_after_saving_hall);
    RUN_TEST(test_serial_ports_page_offers_a_swap_instead_of_in_use);
    RUN_TEST(test_serial_ports_page_reloads_config_after_a_save);
    RUN_TEST(test_serial_ports_page_labels_conflicted_saved_port);
    RUN_TEST(test_edit_notes_render_below_the_row_not_beside_the_input);
    RUN_TEST(test_edit_notes_are_not_inside_the_input_container);
    RUN_TEST(test_edit_notes_toggle_with_the_edit_ui);
    RUN_TEST(test_diagnostics_page_rows_use_board_labels);
    RUN_TEST(test_diagnostics_page_has_heap_hall_errors_and_summaries);

    RUN_TEST(test_controllers_page_offers_percent_commands);
    RUN_TEST(test_controllers_page_shows_conflicts);
    RUN_TEST(test_controllers_page_has_an_analog_tab);
    RUN_TEST(test_controllers_page_offers_dome_flick);
    RUN_TEST(test_controllers_page_analog_tab_follows_the_alt_button);
    RUN_TEST(test_controllers_page_has_visual_svgs_settings_and_picker);
    RUN_TEST(test_controllers_page_polishes_tabs_settings_and_adds_toggle_mute);
    RUN_TEST(test_commands_page_has_categories_rail_and_editor_modal);
    RUN_TEST(test_long_help_is_behind_popovers);
    RUN_TEST(test_audio_page_offers_the_native_player);
    RUN_TEST(test_audio_page_uses_volume_sliders_and_presets);
    RUN_TEST(test_monitor_page_has_command_cheatsheet);
    RUN_TEST(test_older_config_sections_include_help_popovers);
    RUN_TEST(test_sounds_page_shows_the_audio_boards_files);
    RUN_TEST(test_sequences_page_has_editor_deck_ripple_and_unsaved_guard);
    RUN_TEST(test_controllers_and_droid_control_integrate_sequences);
    RUN_TEST(test_all_pages_and_assets_are_valid_gzip);
    RUN_TEST(test_pages_link_versioned_assets_instead_of_inlining);
    RUN_TEST(test_findWebAsset_resolves_known_and_rejects_unknown);
    return UNITY_END();
}
