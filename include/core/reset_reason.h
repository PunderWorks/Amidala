// reset_reason.h
// Why the board last started: the text Diagnostics and the Monitor show for
// ESP-IDF's esp_reset_reason() code. A watchdog, crash or brownout restart
// in the middle of a run is worth noticing; a power-on or a requested
// restart is not.
//
// Pure and Arduino-free, so it's covered natively (test/test_reset_reason).
// The codes are esp_reset_reason_t's values; src/controller.cpp checks them
// against the ESP-IDF headers at compile time.
#pragma once

namespace reset_reason {

enum Code : int {
  kUnknown = 0,
  kPowerOn = 1,
  kExternal = 2,      // the reset button or EN pin
  kSoftware = 3,      // esp_restart(): a requested restart or an update
  kPanic = 4,         // a crash
  kIntWatchdog = 5,   // an interrupt handler or critical section hung
  kTaskWatchdog = 6,  // the main loop (or another watched task) hung
  kOtherWatchdog = 7,
  kDeepSleep = 8,
  kBrownout = 9,      // the supply dipped too low
  kSdio = 10,
  kUsb = 11,          // the USB peripheral reset the chip (e.g. a flash)
  kJtag = 12,
  kEfuse = 13,
  kPowerGlitch = 14,
  kCpuLockup = 15,
};

// Short text for the code, e.g. "watchdog" or "brownout".
inline const char *name(int code) {
  switch (code) {
    case kPowerOn: return "power on";
    case kExternal: return "reset button";
    case kSoftware: return "restart";
    case kPanic: return "crash";
    case kIntWatchdog: return "interrupt watchdog";
    case kTaskWatchdog: return "watchdog";
    case kOtherWatchdog: return "hardware watchdog";
    case kDeepSleep: return "wake from sleep";
    case kBrownout: return "brownout";
    case kSdio: return "SDIO";
    case kUsb: return "USB";
    case kJtag: return "JTAG";
    case kEfuse: return "eFuse error";
    case kPowerGlitch: return "power glitch";
    case kCpuLockup: return "CPU lockup";
    default: return "unknown";
  }
}

// True when the board restarted on its own because something went wrong:
// a hang, a crash or a power problem.
inline bool unexpected(int code) {
  switch (code) {
    case kPanic:
    case kIntWatchdog:
    case kTaskWatchdog:
    case kOtherWatchdog:
    case kBrownout:
    case kPowerGlitch:
    case kCpuLockup:
      return true;
    default:
      return false;
  }
}

}  // namespace reset_reason
