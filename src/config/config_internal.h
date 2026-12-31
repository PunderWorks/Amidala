// config_internal.h — private shared helpers across src/config/config*.cpp
#pragma once

#include "core/controller.h"
#include <esp_heap_caps.h>
#include <new>
#include "console/debug_file_logger.h"
#include "controllers/xbee_link_key.h"
#include "buttons/button_sound.h"
#include "buttons/button_capi.h"
#include "buttons/button_config_parse.h"
#include "audio/native_muse.h"

constexpr bool domeNeedsSerialPort() {
#if DOME_DRIVE == DOME_DRIVE_ROBOCLAW || DOME_DRIVE == DOME_DRIVE_SABER
  return true;
#else
  return false;
#endif
}

constexpr bool driveNeedsSerialPort() {
#if DRIVE_SYSTEM == DRIVE_SYSTEM_SABER || \
    DRIVE_SYSTEM == DRIVE_SYSTEM_ROBOTEQ_SERIAL || \
    DRIVE_SYSTEM == DRIVE_SYSTEM_ROBOTEQ_PWM_SERIAL
  return true;
#else
  return false;
#endif
}

inline bool applyPinRoleParam(AmidalaParameters &params, const char *cmd,
                              const char *match, uint8_t pin, Print *out,
                              bool loadingConfigFile) {
  if (!startswith(cmd, match)) return false;
  PinRoleType newRole;
  if (!pinRoleFromString(cmd, &newRole)) {
    if (out) out->println(F("pin role rejected: unrecognized role"));
    return false;
  }
  uint8_t demotedPin = kNoPin;
  PinRoleValidationResult r =
      applyPinRoleChange(params.pinRole, pin, newRole, loadingConfigFile, &demotedPin);
  if (!r.ok) {
    if (out) {
      char why[96];
      describePinRoleRejection(why, sizeof(why), pin, newRole, r.reason);
      out->print(F("pin role rejected: "));
      out->println(why);
    }
    return false;
  }
  if (out && demotedPin != kNoPin)
    out->println(F("hall sensor moved -- its previous pin is now a digital output"));
  return true;
}

inline bool applySerialPortParam(AmidalaParameters &params, const char *cmd,
                                 const char *match, SerialConsumer consumer,
                                 Print *out, bool loadingConfigFile) {
  if (!startswith(cmd, match)) return false;
  SerialPortId newPort;
  if (!serialPortFromString(cmd, &newPort)) {
    if (out) out->println(F("serial port rejected: unrecognized port"));
    return false;
  }
  if (!loadingConfigFile) {
    SerialPortValidationResult r =
        validateMotorPortAgainstDps(AmidalaConfig::serialPortHolders(params), newPort);
    if (!r.ok) {
      if (out) { out->print(F("serial port rejected: ")); out->println(r.reason); }
      return false;
    }
  }
  bool swapped = applySerialPortChange(params.domeSerialPort, params.driveSerialPort,
                                       domeNeedsSerialPort(), driveNeedsSerialPort(),
                                       consumer, newPort, loadingConfigFile);
  if (out && swapped)
    out->println(F("serial ports swapped -- the other subsystem took this one's previous port"));
  return true;
}

inline bool parseButtonLine(const char *cmd, AmidalaParameters &params,
                            ButtonAction *arr) {
  return button_config::parseButtonLine(cmd, params, arr);
}
