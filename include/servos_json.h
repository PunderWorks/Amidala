// servos_json.h
// Builds the GET /api/servos JSON payload (#359):
// - MotorLock state ("stopped", "stop_reason")
// - Amidala's own servo outputs labelled by PCB silkscreen name via
//   pinLabelFor() (never GPIO numbers), with motor owners from
//   servo_channels.h
// - Every registered CAPI board with the SERVO capability, including its
//   cached servo list, readonly fields, dirty state, and last op status.
//
// Pure C++, natively tested.
#pragma once

#include <stdio.h>

#include "capi_hub.h"
#include "json_text.h"
#include "motor_lock.h"
#include "params.h"
#include "pin_assignment.h"
#include "servo_channels.h"

namespace servos_json {

inline const char *stopReason(const MotorLock &lock) {
  if (lock.estopActive()) return "Emergency stop is active";
  if (lock.powerStopActive()) return "A power stop is active";
  return "";
}

inline String build(const AmidalaParameters &p, const capi_hub::Hub &hub,
                    const servo_channels::Channels &owned, const MotorLock &lock) {
  const char *why = stopReason(lock);
  String json;
  json.reserve(2048);
  json += "{\"stopped\":";
  json += (*why) ? "true" : "false";
  json += ",\"stop_reason\":";
  json_text::appendString(json, why);
  json += ",\"minpulse\":";
  json += String((unsigned)p.minpulse);
  json += ",\"maxpulse\":";
  json += String((unsigned)p.maxpulse);
  json += ",\"amidala\":[";
  for (uint8_t i = 0; i < p.getServoCount(); i++) {
    if (i > 0) json += ',';
    uint8_t gpio = nthPinWithRole(p.pinRole, PinRoleType::kServo, i);
    const char *silk = gpio != kNoPin ? pinLabelFor(gpio) : nullptr;
    char fallback[16];
    if (!silk) {
      snprintf(fallback, sizeof(fallback), "Servo %u", (unsigned)(i + 1));
      silk = fallback;
    }
    const char *owner = servo_channels::label(servo_channels::ownerOf(owned, i));
    json += "{\"index\":";
    json += String((unsigned)i);
    json += ",\"channel\":";
    json_text::appendString(json, silk);
    json += ",\"owner\":";
    json_text::appendString(json, owner);
    json += ",\"min\":";
    json += String((unsigned)p.S[i].min);
    json += ",\"max\":";
    json += String((unsigned)p.S[i].max);
    json += ",\"n\":";
    json += String((unsigned)p.S[i].n);
    json += ",\"d\":";
    json += String((unsigned)p.S[i].d);
    json += ",\"t\":";
    json += String((int)p.S[i].t);
    json += ",\"sp\":";
    json += String((unsigned)p.S[i].s);
    json += ",\"r\":";
    json += p.S[i].r ? "true" : "false";
    json += '}';
  }
  json += "],\"boards\":";
  hub.appendServosBoardsJson(json);
  json += '}';
  return json;
}

}  // namespace servos_json
