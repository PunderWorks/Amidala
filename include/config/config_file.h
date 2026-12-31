// config_file.h
// SD card config.txt write-back helpers.
//
// Header-only so it compiles in both the firmware (SD.h from the ESP32 Arduino
// framework) and native unit tests (SD / File from test/arduino_mock.h).
//
// Nothing here depends on WiFi, WebServer, or controller state — all it needs
// is an SD global that provides open(path, mode) / remove(path) and a File
// type with available() / readStringUntil() / print() / close().

#pragma once

#include "config/params.h"

// ---------------------------------------------------------------------------
// updateConfigFile — update or insert a single key=value line in /config.txt.
//
// Behaviour:
//   - If the file does not exist, creates a minimal one: #START / key=value / #END
//   - If the file exists and contains an uncommented "key=" line, replaces it.
//   - If the key is not present, inserts key=value immediately before the
//     last "#END" marker (or appends if there is no #END).
//   - Lines starting with '#' or '//' are never treated as key matches.
//   - Windows-style \r\n endings are normalised (trailing \r stripped).
//
// Returns false only on SD write failure.
// ---------------------------------------------------------------------------
inline bool updateConfigFile(const char* key, const char* value) {
    String path    = "/config.txt";
    String prefix  = String(key) + "=";
    String newLine = prefix + String(value);

    File f = SD.open(path, "r");
    if (!f) {
        File wf = SD.open(path, "w");
        if (!wf) return false;
        wf.println("#START");
        wf.println(newLine);
        wf.println("#END");
        wf.close();
        return true;
    }

    String out;
    out.reserve(8192);
    bool found = false;
    while (f.available()) {
        String line = f.readStringUntil('\n');
        if (line.endsWith("\r")) line.remove(line.length() - 1);

        if (!line.startsWith("#") && !line.startsWith("//") && line.startsWith(prefix)) {
            out += newLine + "\n";
            found = true;
        } else {
            out += line + "\n";
        }
    }
    f.close();

    if (!found) {
        int endIdx = out.lastIndexOf("#END");
        if (endIdx >= 0)
            out = out.substring(0, endIdx) + newLine + "\n" + out.substring(endIdx);
        else
            out += newLine + "\n";
    }

    SD.remove(path);
    File wf = SD.open(path, "w");
    if (!wf) return false;
    wf.print(out);
    wf.close();
    return true;
}

// ---------------------------------------------------------------------------
// rewriteConfigSection — strip all uncommented lines matching any prefix in
// `prefixes[0..prefixCount)` from /config.txt and insert `newBlock` (if
// non-empty) immediately before the last `#END` marker (or append at EOF).
// When `/config.txt` does not exist, returns false if `!createIfMissing`,
// else creates `#START\n#END\n`. Returns false only on SD write failure.
// ---------------------------------------------------------------------------
inline bool rewriteConfigSection(const char* const* prefixes, size_t prefixCount,
                                 const String& newBlock, bool createIfMissing = true) {
    const char* path = "/config.txt";
    File f = SD.open(path, "r");
    String out;
    out.reserve(8192);
    if (f) {
        while (f.available()) {
            String line = f.readStringUntil('\n');
            if (line.endsWith("\r")) line.remove(line.length() - 1);
            bool drop = false;
            if (!line.startsWith("#") && !line.startsWith("//")) {
                for (size_t i = 0; i < prefixCount; i++) {
                    if (line.startsWith(prefixes[i])) {
                        drop = true;
                        break;
                    }
                }
            }
            if (!drop) {
                out += line;
                out += '\n';
            }
        }
        f.close();
    } else if (!createIfMissing) {
        return false;
    } else {
        out = "#START\n#END\n";
    }

    if (!newBlock.isEmpty()) {
        int endIdx = out.lastIndexOf("#END");
        if (endIdx >= 0)
            out = out.substring(0, endIdx) + newBlock + out.substring(endIdx);
        else
            out += newBlock;
    }

    SD.remove(path);
    File wf = SD.open(path, "w");
    if (!wf) return false;
    wf.print(out);
    wf.close();
    return true;
}

// ---------------------------------------------------------------------------
// ensureConfigDefaults — append "key=value" to /config.txt for any scalar
// setting that isn't already present, using its current (already-defaulted)
// value from params.
//
// Unlike updateConfigFile(), this NEVER overwrites an existing key -- it only
// adds lines for keys that are completely absent, so a setting added after a
// user's config.txt was written self-heals into the file (instead of
// silently living only in an in-memory default forever, invisible to anyone
// reading the file) without ever touching a value the user deliberately set.
//
// Deliberately excludes repeatable/list-style keys (b=, lb=, ab=, db=, g=,
// sstr=, sb=, gadget=, cat=, estopstr=, resumestr=, f=) since "0 or more of
// these" has no single sensible default line to add.
// Keep this list in sync with the scalar keys processConfig() understands.
//
// Returns false only on SD read/write failure; true (including when nothing
// was missing) otherwise.
// ---------------------------------------------------------------------------
// ---------------------------------------------------------------------------
// dropV1PinRoles — on a V2 board, remove the pin settings a V1 board left in
// /config.txt.
//
// "pin<N>role=" names a GPIO, and the boards wire them differently: V1's
// Analog A2 is V2's Servo 1, and V1's Servo 2-4 are V2's GP 3-1. So a V1
// file's lines either get refused or quietly turn the GP block into servos.
//
// Only V1 writes a line for GPIO 3, 39-42 or 47, so a file with one came from
// a V1 board. Those lines always go. The GPIOs both boards have go too, unless
// the file has already been used on a V2 board (it has a line for GPIO 7, 14
// or 15) and the value isn't V1's default: then somebody chose it here.
// Without the V1-only lines, later boots leave the file alone.
//
// Returns how many lines were removed; 0 also if the file can't be opened. If
// the file can't be rewritten, returns 0 and leaves the settings to be read.
// ---------------------------------------------------------------------------
#if AMIDALA_BOARD == AMIDALA_BOARD_V2
namespace config_file_detail {
// The GPIO in an uncommented "pin<N>role=" line, or -1. *value is what follows.
inline int pinRoleLine(const String& line, String* value) {
    unsigned pin = 0;
    int used = 0;
    if (sscanf(line.c_str(), "pin%3urole=%n", &pin, &used) != 1 || used == 0) return -1;
    *value = line.substring(used);
    value->trim();
    return (int)pin;
}
inline bool isV1OnlyPin(int pin) {
    return pin == 3 || (pin >= 39 && pin <= 42) || pin == 47;
}
inline bool isV2OnlyPin(int pin) { return pin == 7 || pin == 14 || pin == 15; }
inline bool isV1DefaultRole(int pin, const String& role) {
    return role == ((pin == 1 || pin == 2) ? "analog" : "servo");
}
}  // namespace config_file_detail

inline int dropV1PinRoles() {
    const char* path = "/config.txt";
    File f = SD.open(path, "r");
    if (!f) return 0;
    bool fromV1 = false, usedOnV2 = false;
    String value;
    while (f.available()) {
        String line = f.readStringUntil('\n');
        int pin = config_file_detail::pinRoleLine(line, &value);
        fromV1 |= config_file_detail::isV1OnlyPin(pin);
        usedOnV2 |= config_file_detail::isV2OnlyPin(pin);
    }
    f.close();
    if (!fromV1) return 0;

    f = SD.open(path, "r");
    if (!f) return 0;
    String out;
    out.reserve(8192);
    int dropped = 0;
    while (f.available()) {
        String line = f.readStringUntil('\n');
        if (line.endsWith("\r")) line.remove(line.length() - 1);
        int pin = config_file_detail::pinRoleLine(line, &value);
        bool shared = pin == 1 || pin == 2 || (pin >= 4 && pin <= 6);
        if (config_file_detail::isV1OnlyPin(pin) ||
            (shared && (!usedOnV2 || config_file_detail::isV1DefaultRole(pin, value)))) {
            dropped++;
            continue;
        }
        out += line;
        out += '\n';
    }
    f.close();

    SD.remove(path);
    File wf = SD.open(path, "w");
    if (!wf) return 0;
    wf.print(out);
    wf.close();
    return dropped;
}
#endif

namespace config_file_detail {
inline void appendDefaultVal(unsigned idx, const AmidalaParameters& params, String& out) {
    auto fmtHex2 = [&out](uint8_t v) {
        char buf[3];
        snprintf(buf, sizeof(buf), "%02X", v);
        out += buf;
    };
    switch (idx) {
    case 0:  out += String(params.controllertype); break;
    case 1:  out += String(params.volumeChA); break;
    case 2:  out += String(params.volumeChB); break;
    case 3:  out += String(params.domedecelzone); break;
    case 4:  out += params.domeimu ? "y" : "n"; break;
    case 5:  out += params.domeerrlog ? "y" : "n"; break;
    case 6:  out += params.drivecenter ? "y" : "n"; break;
    case 7:  out += params.wifion ? "y" : "n"; break;
    case 8:  out += params.wifiSSID; break;
    case 9:  out += params.wifiPassword; break;
    case 10: out += String(params.wifichannel); break;
    case 11: out += params.debugmode ? "y" : "n"; break;
    case 12: out += params.i2cenable ? "y" : "n"; break;
    case 13: out += params.btcontrolleron ? "y" : "n"; break;
    case 14: out += params.btaddr; break;
    case 15: out += params.btpct[0]; break;
    case 16: out += params.btpct[1]; break;
    case 17: out += params.btaltpct[0]; break;
    case 18: out += params.btaltpct[1]; break;
    case 19: out += params.wcbenable ? "y" : "n"; break;
    case 20: fmtHex2(params.wcboct2); break;
    case 21: fmtHex2(params.wcboct3); break;
    case 22: out += params.wcbpassword; break;
    case 23: out += String(params.wcbquantity); break;
    case 24: out += String(params.wcbid); break;
    case 25: out += String(params.outboundserial); break;
    case 26: out += String(params.hcrlink); break;
    case 27: out += String(params.dps1powers); break;
    case 28: out += String(params.dps2powers); break;
    case 29: out += params.powerlog ? "y" : "n"; break;
    case 30: out += String(params.powerloginterval); break;
    case 31: out += String(params.powerlogmaxkb); break;
    case 32: out += params.can ? "y" : "n"; break;
    case 33: out += String(params.cannode); break;
    case 34: out += params.dpscan ? "y" : "n"; break;
    case 35: out += String(params.mutebutton); break;
    case 36: out += String(params.flicktop); break;
    case 37: out += String(params.flickfriction); break;
    case 38: out += String(params.dbtimeout); break;
    case 39: out += String(params.gesturetimeout); break;
    case 40: case 41: case 42: {
        char buf[40];
        drive_modes::format(params.driveModes[idx - 40], buf, sizeof(buf));
        out += buf;
        break;
    }
    case 43: out += String(params.driveModeBoot); break;
    case 44: out += serialPortToString(params.domeSerialPort); break;
    case 45: out += serialPortToString(params.driveSerialPort); break;
    case 46: out += optionalSerialPortToString(params.dpsPort[0]); break;
    case 47: out += optionalSerialPortToString(params.dpsPort[1]); break;
    case 48: out += String(params.dpsBaud[0]); break;
    case 49: out += String(params.dpsBaud[1]); break;
    case 50: out += params.dpsWcb[0]; break;
    case 51: out += params.dpsWcb[1]; break;
    case 52: out += optionalSerialPortToString(params.maestroPort); break;
    case 53: out += String(params.maestroBaud); break;
    case 54: out += String(params.maestroDev); break;
    default: break;
    }
}
}  // namespace config_file_detail

inline bool ensureConfigDefaults(const AmidalaParameters& params) {
    static const char* const kKeys[] = {
        "controllertype=", "volumeChA=", "volumeChB=",
        "domedecelzone=", "domeimu=", "domeerrlog=", "drivecenter=",
        "wifion=", "wifissid=", "wifipassword=", "wifichannel=",
        "debugmode=", "i2cenable=", "btcontrolleron=", "btaddr=",
        "btl2pct=", "btr2pct=", "btl2altpct=", "btr2altpct=",
        "wcbenable=", "wcboct2=", "wcboct3=", "wcbpassword=",
        "wcbquantity=", "wcbid=", "outboundserial=", "hcrlink=",
        "dps1powers=", "dps2powers=", "powerlog=", "powerloginterval=",
        "powerlogmaxkb=", "can=", "cannode=", "dpscan=",
        "mutebutton=", "flicktop=", "flickfriction=",
        "dbtimeout=", "gesturetimeout=", "drivemode1=", "drivemode2=",
        "drivemode3=", "drivemodeboot=", "domeserialport=", "driveserialport=",
        "dpsport1=", "dpsport2=", "dpsbaud1=", "dpsbaud2=",
        "dpswcb1=", "dpswcb2=", "maestroport=", "maestrobaud=",
        "maestrodev=",
    };
    constexpr unsigned kNumKeys = sizeof(kKeys) / sizeof(kKeys[0]);

    File f = SD.open("/config.txt", "r");
    if (!f) return false;

    bool present[kNumKeys] = {};
    bool pinPresent[kAssignablePinCount] = {};
    char pbuf[20];
    while (f.available()) {
        String line = f.readStringUntil('\n');
        if (line.endsWith("\r")) line.remove(line.length() - 1);
        if (line.startsWith("#") || line.startsWith("//")) continue;
        for (unsigned i = 0; i < kNumKeys; i++) {
            if (!present[i] && line.startsWith(kKeys[i]))
                present[i] = true;
        }
        for (uint8_t i = 0; i < kAssignablePinCount; i++) {
            if (pinPresent[i]) continue;
            snprintf(pbuf, sizeof(pbuf), "pin%urole=", (unsigned)kAssignablePins[i]);
            if (line.startsWith(pbuf)) pinPresent[i] = true;
        }
    }
    f.close();

    String toAdd;
    for (unsigned i = 0; i < kNumKeys; i++) {
        if (!present[i]) {
            toAdd += kKeys[i];
            config_file_detail::appendDefaultVal(i, params, toAdd);
            toAdd += '\n';
        }
    }
    for (uint8_t i = 0; i < kAssignablePinCount; i++) {
        if (!pinPresent[i]) {
            snprintf(pbuf, sizeof(pbuf), "pin%urole=", (unsigned)kAssignablePins[i]);
            toAdd += pbuf;
            toAdd += pinRoleToString(params.pinRole[i]);
            toAdd += '\n';
        }
    }
    if (toAdd.length() == 0) return true;  // nothing missing

    File out = SD.open("/config.txt", "a");
    if (!out) return false;
    out.print("\n# --- Auto-added defaults for settings missing from this file ---\n");
    out.print(toAdd);
    out.close();
    return true;
}
