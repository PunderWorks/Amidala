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

#include "capi/capi_hub.h"
#include "core/json_text.h"
#include "core/motor_lock.h"
#include "config/params.h"
#include "config/pin_assignment.h"
#include "servos/servo_channels.h"
#include "servos/servo_store.h"

namespace servos_json {

inline const char *stopReason(const MotorLock &lock) {
  if (lock.estopActive()) return "Emergency stop is active";
  if (lock.powerStopActive()) return "A power stop is active";
  return "";
}

inline String build(const AmidalaParameters &p, const capi_hub::Hub &hub,
                    const servo_channels::Channels &owned, const MotorLock &lock,
                    const servo_store::ServoStore &store, bool hasCan = false,
                    bool canReady = false, const char *bridgesJson = "[]") {
  const char *why = stopReason(lock);
  String json;
  json.reserve(4096);
  json += "{\"stopped\":";
  json += (*why) ? "true" : "false";
  json += ",\"stop_reason\":";
  json_text::appendString(json, why);
  json += ",\"minpulse\":";
  json += String((unsigned)p.minpulse);
  json += ",\"maxpulse\":";
  json += String((unsigned)p.maxpulse);
  json += ",\"maestro_ready\":";
  json += (p.maestroPort != OptionalSerialPort::kNone) ? "true" : "false";
  json += ",\"maestro_dev\":";
  json += String((unsigned)p.maestroDev);
  json += ",\"wcb_ready\":";
  json += p.wcbenable ? "true" : "false";
  // Whether this board has CAN (V2+), whether it's on, and the DroidCANBridge labels on the bus, for a Maestro
  // behind a bridge: [{"label":..,"maestro":bool,"shared":bool}], one per label.
  json += ",\"has_can\":";
  json += hasCan ? "true" : "false";
  json += ",\"can_ready\":";
  json += canReady ? "true" : "false";
  json += ",\"bridges\":";
  json += (bridgesJson && *bridgesJson) ? bridgesJson : "[]";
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
    const servo_store::LabelOverride *ov = store.findOverride(servo_store::kAmidalaBoardId, i);
    const bool hasLabelOv = ov && ov->label[0] != '\0';
    const bool hasGroupOv = ov && ov->group[0] != '\0';
    const char *effLabel = hasLabelOv ? ov->label : silk;
    const char *effGroup = hasGroupOv ? ov->group : "Amidala/Outputs";
    json += "{\"index\":";
    json += String((unsigned)i);
    json += ",\"channel\":";
    json_text::appendString(json, silk);
    json += ",\"label\":";
    json_text::appendString(json, effLabel);
    json += ",\"group\":";
    json_text::appendString(json, effGroup);
    json += ",\"orig_label\":";
    json_text::appendString(json, silk);
    json += ",\"orig_group\":\"Amidala/Outputs\"";
    json += ",\"label_override\":";
    json += hasLabelOv ? "true" : "false";
    json += ",\"group_override\":";
    json += hasGroupOv ? "true" : "false";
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
  hub.appendServosBoardsJson(json, &store);
  json += ",\"manual\":[";
  for (uint8_t i = 0; i < store.manualCount(); i++) {
    const servo_store::ManualServo &m = store.manualAt(i);
    if (i > 0) json += ',';
    json += "{\"id\":";
    json += String((unsigned)m.id);
    json += ",\"kind\":\"";
    json += servo_store::kindName(m.kind);
    json += "\",\"board\":";
    json_text::appendString(json, m.board);
    json += ",\"device\":";
    json += m.hasDevice ? String((unsigned)m.device) : String("null");
    json += ",\"channel_num\":";
    json += String((unsigned)m.channelNum);
    json += ",\"channel\":";
    json_text::appendString(json, m.channel);
    json += ",\"group\":";
    json_text::appendString(json, m.group);
    json += ",\"label\":";
    json_text::appendString(json, m.label);
    json += ",\"closed\":";
    json += String((unsigned)m.closedUs);
    json += ",\"open\":";
    json += String((unsigned)m.openUs);
    json += ",\"speed\":";
    json += String((unsigned)m.speedMs);
    json += '}';
  }
  json += "],\"groups\":[";
  for (uint8_t i = 0; i < store.groupCount(); i++) {
    const servo_store::NamedGroup &g = store.groupAt(i);
    if (i > 0) json += ',';
    json += "{\"name\":";
    json_text::appendString(json, g.name);
    json += ",\"members\":[";
    for (uint8_t j = 0; j < g.memberCount; j++) {
      const servo_store::GroupMember &m = g.members[j];
      if (j > 0) json += ',';
      json += "{\"kind\":\"";
      json += servo_store::memberKindName(m.kind);
      json += "\",\"board\":";
      json_text::appendString(json, m.board);
      json += ",\"id\":";
      json += String((unsigned)m.id);
      json += ",\"invert\":";
      json += m.invert ? "true" : "false";
      json += '}';
    }
    json += "]}";
  }
  json += "]}";
  return json;
}

}  // namespace servos_json
