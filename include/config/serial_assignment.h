// serial_assignment.h
// Pure validation logic for runtime dome/drive serial port reassignment
// (issue #147).
//
// Model: the two reassignable hardware UARTs on this board -- Serial1
// (GPIO17/18) and Serial2/AUX_SERIAL (GPIO21/38) -- form a 2-member pool.
// Each of the (at most two) serial-consuming subsystems in a given build --
// the dome drive (RoboClaw or Sabertooth) and the drive system (Sabertooth
// or Roboteq-serial/Roboteq-PWM-serial) -- picks one port from that pool.
// The only rule: two active consumers can't both claim the same port, since
// each port is a single physical UART and only one protocol can own it.
//
// Serial0 (the WCB/body-controller "main serial out" path) is fixed and out
// of scope -- it already has its own live destination toggle (see params.h's
// outboundserial). I2C and true software serial are also out of scope: the
// ESP32-S3 has exactly 3 hardware UART peripherals in silicon, and all 3
// are already spoken for (Serial0/Serial1/Serial2), so a genuinely
// independent 4th concurrent serial port would require bit-banged software
// serial -- a different, bigger feature than reassigning the two ports that
// already exist.
//
// Deliberately free of any Arduino/params dependency so it's unit-testable
// natively (same pattern as pin_assignment.h/safety_stop_latch.h/
// bt_scan_policy.h/dome_position_math.h).

#pragma once

#include <stdint.h>
#include <string.h>

enum class SerialPortId : uint8_t { kSerial1, kSerial2, kCount };

// Which subsystem is asking -- used only to know which "other" consumer's
// current port to check against when validating a change.
enum class SerialConsumer : uint8_t { kDome, kDrive };

struct SerialPortValidationResult {
    bool ok;
    const char *reason;  // static string literal; nullptr when ok
};

// String encoding for port ids -- the config.txt/web JSON representation
// (e.g. "domeserialport=serial2"). Shared by config parsing/persistence
// (config.cpp, config_file.h) and the web API (web_api.h) so the scheme
// lives in exactly one place.
inline const char *serialPortToString(SerialPortId p) {
    return (p == SerialPortId::kSerial2) ? "serial2" : "serial1";
}

// Parses a serialPortToString()-encoded string back to a SerialPortId.
// Returns false (leaving *outPort untouched) if `s` doesn't match either
// known port.
inline bool serialPortFromString(const char *s, SerialPortId *outPort) {
    if (strcmp(s, "serial1") == 0) { *outPort = SerialPortId::kSerial1; return true; }
    if (strcmp(s, "serial2") == 0) { *outPort = SerialPortId::kSerial2; return true; }
    return false;
}

// Full check for assigning `requested` to `consumer`. `otherConsumerActive`
// is false when the build's other subsystem (dome vs. drive) doesn't
// consume a serial port at all (e.g. a PWM-only drive) -- in that case
// there's nothing to conflict with and any port is valid. When the other
// consumer IS active, `otherConsumerPort` is its current port; re-selecting
// a consumer's own current port is always valid regardless of what the
// other consumer holds, since this function is never told the requesting
// consumer's own current port -- callers simply don't call it unless the
// value is actually changing.
inline SerialPortValidationResult validateSerialPortChange(
        SerialConsumer consumer, SerialPortId requested,
        bool otherConsumerActive, SerialPortId otherConsumerPort) {
    (void)consumer;
    if (otherConsumerActive && requested == otherConsumerPort) {
        return {false, "port already used by the other serial subsystem"};
    }
    return {true, nullptr};
}

// Applies a port change for `consumer`, given both consumers' current ports
// (`domePort`/`drivePort`, modified in place) and whether each actually
// consumes a serial port in this build.
//
// With only two ports and two consumers, "reject a port the other consumer
// holds" (validateSerialPortChange() above) makes SWAPPING impossible -- each
// half of a swap conflicts with the other's not-yet-updated value. So live
// edits (`loadingConfigFile` false) instead SWAP: when both consumers are
// active and `requested` is the other's port, the other takes this
// consumer's old port. Returns true if that swap happened, so the caller
// knows to persist the other consumer's new port as well. If either
// consumer is inactive there's nothing physical to conflict with (an
// inactive consumer's stored port is inert), so the value is just assigned.
//
// While parsing config.txt (`loadingConfigFile` true) lines arrive in file
// order, and a swap is saved as domeserialport=serial2 followed by
// driveserialport=serial1 -- the first line looks like a conflict against
// the not-yet-updated drive value. So loading assigns unconditionally and
// leaves the (rare, hand-edited-file) case of both consumers ending up on
// one port to AmidalaConfig::validateSerialPortAssignments() after the
// file is fully read.
inline bool applySerialPortChange(SerialPortId &domePort, SerialPortId &drivePort,
                                  bool domeActive, bool driveActive,
                                  SerialConsumer consumer, SerialPortId requested,
                                  bool loadingConfigFile) {
    SerialPortId &mine  = (consumer == SerialConsumer::kDome) ? domePort : drivePort;
    SerialPortId &other = (consumer == SerialConsumer::kDome) ? drivePort : domePort;
    bool swapped = false;
    if (!loadingConfigFile && domeActive && driveActive &&
        requested == other && requested != mine) {
        other   = mine;
        swapped = true;
    }
    mine = requested;
    return swapped;
}

// ---- DroidPowerSense boards (dpsport1/dpsport2) -------------------------------
// A DroidPowerSense power board (dps_serial_link.h) can take either port too,
// one board per port -- usually only on a build whose dome or drive needs no
// serial link, since V1 has just these two. Unlike dome/drive these are
// optional (none by default), apply live, and never swap: a port a motor
// link or the other power board holds is simply unavailable. Motor links
// win -- a dome/drive change onto a power board's port is refused, and a
// conflict left by a hand-edited config.txt drops the power board, never
// the motor link.
//
// "wcb" puts a board behind a WCB instead (dps_wcb_route.h): its lines come
// in on Serial 0, which the WCB link already uses, so it holds no port and
// both boards can be there at once.

// kMain is the main serial port itself (UART0: Serial 0 on V1, SERIAL 3 on
// V2), which only the Maestro can take: see the Maestro section below.
enum class OptionalSerialPort : uint8_t { kNone, kSerial1, kSerial2, kWcb, kMain };

constexpr uint8_t kDpsSerialSlots = 2;
constexpr uint32_t kDpsDefaultBaud = 115200;
constexpr uint32_t kDpsMinBaud = 9600;
constexpr uint32_t kDpsMaxBaud = 1000000;

inline const char *optionalSerialPortToString(OptionalSerialPort p) {
    switch (p) {
    case OptionalSerialPort::kSerial1: return "serial1";
    case OptionalSerialPort::kSerial2: return "serial2";
    case OptionalSerialPort::kWcb: return "wcb";
    case OptionalSerialPort::kMain: return "main";
    default: return "none";
    }
}

// "none", "serial1", "serial2" or "wcb"; false (leaving *out untouched)
// otherwise. Not "main": that's the Maestro's alone (maestroPortFromString()).
inline bool optionalSerialPortFromString(const char *s, OptionalSerialPort *out) {
    if (strcmp(s, "none") == 0) { *out = OptionalSerialPort::kNone; return true; }
    if (strcmp(s, "wcb") == 0) { *out = OptionalSerialPort::kWcb; return true; }
    SerialPortId id;
    if (!serialPortFromString(s, &id)) return false;
    *out = (id == SerialPortId::kSerial2) ? OptionalSerialPort::kSerial2 : OptionalSerialPort::kSerial1;
    return true;
}

inline bool optionalPortIs(OptionalSerialPort p, SerialPortId id) {
    return (p == OptionalSerialPort::kSerial1 && id == SerialPortId::kSerial1) ||
           (p == OptionalSerialPort::kSerial2 && id == SerialPortId::kSerial2);
}

// Who holds what. Inactive motor links (not in this build) hold nothing.
// maestro: the port a Pololu Maestro is on (maestroport, issue #275):
// none, serial1, serial2 or main, never wcb (a Maestro on a WCB takes the
// WCB's own ;M commands instead).
// hcrAudio: audio is an HCR board (audiohw=hcr), which takes the main port
// over whether its commands go over the wire or the mesh: HCRVocalizer
// reopens the port at its own baud when it starts.
struct SerialPortHolders {
    bool domeActive;
    SerialPortId domePort;
    bool driveActive;
    SerialPortId drivePort;
    OptionalSerialPort dps[kDpsSerialSlots];
    OptionalSerialPort maestro;
    bool hcrAudio;
};

inline bool motorHoldsPort(const SerialPortHolders &h, SerialPortId id) {
    return (h.domeActive && h.domePort == id) || (h.driveActive && h.drivePort == id);
}

// The power board slot (1 or 2) holding `id`, or 0.
inline uint8_t dpsSlotHolding(const SerialPortHolders &h, SerialPortId id) {
    for (uint8_t i = 0; i < kDpsSerialSlots; i++)
        if (optionalPortIs(h.dps[i], id)) return (uint8_t)(i + 1);
    return 0;
}

inline bool maestroHoldsPort(const SerialPortHolders &h, SerialPortId id) {
    return optionalPortIs(h.maestro, id);
}

// Whether a power board is behind a WCB, so reads the main port.
inline bool dpsBehindWcb(const SerialPortHolders &h) {
    for (uint8_t i = 0; i < kDpsSerialSlots; i++)
        if (h.dps[i] == OptionalSerialPort::kWcb) return true;
    return false;
}

// Whether any protocol (motor link, power board or Maestro) owns `id`, so
// nothing else (the Serial Monitor, the Commands page) may read or write it.
inline bool portClaimed(const SerialPortHolders &h, SerialPortId id) {
    return motorHoldsPort(h, id) || dpsSlotHolding(h, id) != 0 || maestroHoldsPort(h, id);
}

// Moving power board `slot` (1 or 2) to `requested`.
inline SerialPortValidationResult validateDpsPortChange(const SerialPortHolders &h, uint8_t slot,
                                                        OptionalSerialPort requested) {
    if (slot < 1 || slot > kDpsSerialSlots) return {false, "no such power board"};
    if (requested == OptionalSerialPort::kWcb && h.maestro == OptionalSerialPort::kMain)
        return {false, "the main serial port is the Maestro's"};
    if (requested == OptionalSerialPort::kNone || requested == OptionalSerialPort::kWcb)
        return {true, nullptr};
    if (requested == OptionalSerialPort::kMain) return {false, "a power board can't use the main serial port"};
    SerialPortId id = (requested == OptionalSerialPort::kSerial2) ? SerialPortId::kSerial2
                                                                  : SerialPortId::kSerial1;
    if (motorHoldsPort(h, id)) return {false, "port already used by the dome or drive"};
    uint8_t holder = dpsSlotHolding(h, id);
    if (holder != 0 && holder != slot) return {false, "port already used by the other power board"};
    if (maestroHoldsPort(h, id)) return {false, "port already used by the Maestro"};
    return {true, nullptr};
}

// A live dome/drive change onto `requested` (checked before
// applySerialPortChange(), whose swap only ever trades with the other motor
// link).
inline SerialPortValidationResult validateMotorPortAgainstDps(const SerialPortHolders &h,
                                                              SerialPortId requested) {
    if (dpsSlotHolding(h, requested) != 0) return {false, "port already used by a power board"};
    if (maestroHoldsPort(h, requested)) return {false, "port already used by the Maestro"};
    return {true, nullptr};
}

// After config.txt is read: drops any power board whose port a motor link or
// the earlier slot holds. Returns a mask of the slots reset (bit 0 = slot 1).
// Run before sanitizeMaestroPort(): a power board keeps its port over the
// Maestro.
inline uint8_t sanitizeDpsPorts(SerialPortHolders &h) {
    uint8_t reset = 0;
    for (uint8_t i = 0; i < kDpsSerialSlots; i++) {
        if (h.dps[i] == OptionalSerialPort::kNone || h.dps[i] == OptionalSerialPort::kWcb) continue;
        SerialPortId id = (h.dps[i] == OptionalSerialPort::kSerial2) ? SerialPortId::kSerial2
                                                                     : SerialPortId::kSerial1;
        bool earlier = false;
        for (uint8_t j = 0; j < i; j++) earlier = earlier || optionalPortIs(h.dps[j], id);
        if (motorHoldsPort(h, id) || earlier) {
            h.dps[i] = OptionalSerialPort::kNone;
            reset |= (uint8_t)(1u << i);
        }
    }
    return reset;
}

// Sets power board `slot` to `requested`. While config.txt loads it assigns
// unconditionally (a dome/drive line later in the file may move off the
// port), leaving conflicts to sanitizeDpsPorts(); a live change is checked
// first. Either way `h` and `*port` (the stored setting) end up equal.
inline SerialPortValidationResult applyDpsPortChange(SerialPortHolders &h, uint8_t slot,
                                                     OptionalSerialPort requested,
                                                     bool loadingConfigFile,
                                                     OptionalSerialPort *port) {
    if (slot < 1 || slot > kDpsSerialSlots) return {false, "no such power board"};
    if (!loadingConfigFile) {
        SerialPortValidationResult r = validateDpsPortChange(h, slot, requested);
        if (!r.ok) return r;
    }
    h.dps[slot - 1] = requested;
    *port = requested;
    return {true, nullptr};
}

// ---- Pololu Maestro (maestroport, issue #275) --------------------------------
// One Maestro (or a chain of them sharing one line) on Serial 1 or Serial 2,
// or on the main serial port for a build with no WCB wired there. Like a
// power board it's optional (none by default), applies live and never
// swaps; it gives way to motor links and power boards.
//
// On the main port it is the only thing on the wire: text commands go over
// the WCB mesh (or CAN) or nowhere. So it can't share the port with HCR
// audio or a power board behind a WCB, which both need the port themselves.

inline bool maestroPortFromString(const char *s, OptionalSerialPort *out) {
    OptionalSerialPort p;
    if (strcmp(s, "main") == 0) { *out = OptionalSerialPort::kMain; return true; }
    if (!optionalSerialPortFromString(s, &p) || p == OptionalSerialPort::kWcb) return false;
    *out = p;
    return true;
}

inline SerialPortValidationResult validateMaestroPortChange(const SerialPortHolders &h,
                                                            OptionalSerialPort requested) {
    if (requested == OptionalSerialPort::kWcb)
        return {false, "a Maestro on a WCB takes the WCB's own ;M commands"};
    if (requested == OptionalSerialPort::kNone) return {true, nullptr};
    if (requested == OptionalSerialPort::kMain) {
        if (h.hcrAudio) return {false, "the main serial port is the HCR's: set audio to none first"};
        if (dpsBehindWcb(h)) return {false, "a power board behind a WCB uses the main serial port"};
        return {true, nullptr};
    }
    SerialPortId id = (requested == OptionalSerialPort::kSerial2) ? SerialPortId::kSerial2
                                                                  : SerialPortId::kSerial1;
    if (motorHoldsPort(h, id)) return {false, "port already used by the dome or drive"};
    if (dpsSlotHolding(h, id) != 0) return {false, "port already used by a power board"};
    return {true, nullptr};
}

// Switching audio to an HCR board, which needs the main port.
inline SerialPortValidationResult validateHcrAudio(const SerialPortHolders &h) {
    if (h.maestro == OptionalSerialPort::kMain)
        return {false, "the main serial port is the Maestro's: move the Maestro first"};
    return {true, nullptr};
}

// After config.txt is read (and after sanitizeDpsPorts()): turns the Maestro
// off if a motor link or a power board holds its port, or, on the main port,
// HCR audio or a power board behind a WCB needs it. True if it did.
inline bool sanitizeMaestroPort(SerialPortHolders &h) {
    if (h.maestro == OptionalSerialPort::kMain) {
        if (!validateMaestroPortChange(h, OptionalSerialPort::kMain).ok) {
            h.maestro = OptionalSerialPort::kNone;
            return true;
        }
        return false;
    }
    if (h.maestro != OptionalSerialPort::kSerial1 && h.maestro != OptionalSerialPort::kSerial2) {
        bool changed = h.maestro != OptionalSerialPort::kNone;
        h.maestro = OptionalSerialPort::kNone;
        return changed;
    }
    SerialPortId id = (h.maestro == OptionalSerialPort::kSerial2) ? SerialPortId::kSerial2
                                                                  : SerialPortId::kSerial1;
    if (motorHoldsPort(h, id) || dpsSlotHolding(h, id) != 0) {
        h.maestro = OptionalSerialPort::kNone;
        return true;
    }
    return false;
}

// Sets the Maestro's port, the same way applyDpsPortChange() does: checked
// when live, assigned unconditionally while config.txt loads.
inline SerialPortValidationResult applyMaestroPortChange(SerialPortHolders &h, OptionalSerialPort requested,
                                                         bool loadingConfigFile, OptionalSerialPort *port) {
    if (requested == OptionalSerialPort::kWcb) return validateMaestroPortChange(h, requested);
    if (!loadingConfigFile) {
        SerialPortValidationResult r = validateMaestroPortChange(h, requested);
        if (!r.ok) return r;
    }
    h.maestro = requested;
    *port = requested;
    return {true, nullptr};
}
