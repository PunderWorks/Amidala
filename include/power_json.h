// power_json.h
// JSON for the Power page (GET /api/power) and the one-line power alert
// that /api/info carries for the banner on every page.
//
// Pure: takes the model, the safety policy and the operation tracker, so
// it's natively testable. Like wcb_status_json.h, it relies on String
// already being visible (Arduino's, or arduino_mock.h's in native tests).
#pragma once

#include <stdint.h>
#include <stdio.h>
#include "power_model.h"
#include "power_manager.h"
#include "power_peaks.h"
#include "power_safety_policy.h"

namespace dps {

// Text the board controls (preset and parameter names) goes into the JSON
// as a string, so quote it safely.
inline void appendJsonString(String &json, const char *s) {
  json += "\"";
  char buf[8];
  for (const char *p = s ? s : ""; *p; p++) {
    unsigned char ch = (unsigned char)*p;
    if (ch == '"' || ch == '\\') { buf[0] = '\\'; buf[1] = (char)ch; buf[2] = '\0'; json += buf; }
    else if (ch < 0x20) { snprintf(buf, sizeof(buf), "\\u%04x", ch); json += buf; }
    else { buf[0] = (char)ch; buf[1] = '\0'; json += buf; }
  }
  json += "\"";
}

inline void appendJsonInt(String &json, const char *key, int32_t v) {
  char buf[48];
  if (v == kAbsent) snprintf(buf, sizeof(buf), "\"%s\":null", key);
  else snprintf(buf, sizeof(buf), "\"%s\":%ld", key, (long)v);
  json += buf;
}

inline void appendJsonNumber(String &json, double v) {
  char buf[32];
  snprintf(buf, sizeof(buf), "%.6g", v);
  json += buf;
}

// How serious a circuit's state is, for the badges and the banner.
enum class AlertLevel : uint8_t { kNone, kWarn, kDanger };

struct PowerAlert {
  AlertLevel level = AlertLevel::kNone;
  uint8_t circuit = 0;
  char text[96] = {0};
};

// The single most serious thing to tell the user about one circuit.
inline PowerAlert circuitAlert(const PowerModel &model, const PowerSafetyPolicy &policy,
                               uint8_t id, uint32_t nowMs) {
  PowerAlert a;
  const CircuitState *c = model.circuit(id);
  if (!c || !c->everSeen) return a;
  a.circuit = id;
  uint16_t f = (uint16_t)c->flags;
  uint8_t reason = cutoffReasonCode(f);
  int32_t left = policy.countdownRemainingMs(id, nowMs);
  if (!model.online(id, nowMs)) {
    a.level = AlertLevel::kWarn;
    snprintf(a.text, sizeof(a.text), "Circuit %u: power board offline", id);
  } else if (f & kFlagHwFault) {
    a.level = AlertLevel::kDanger;
    snprintf(a.text, sizeof(a.text), "Circuit %u: LM5060 fault, load is off", id);
  } else if (f & kFlagCutoff) {
    a.level = AlertLevel::kDanger;
    snprintf(a.text, sizeof(a.text), "Circuit %u: load cut off (%s)", id, cutoffReasonName(reason));
  } else if (f & kFlagCutoffPendingRegen) {
    a.level = AlertLevel::kDanger;
    snprintf(a.text, sizeof(a.text), "Circuit %u: cutoff waiting for regen to end", id);
  } else if (f & kFlagLowBattCritical) {
    a.level = AlertLevel::kDanger;
    if (left >= 0)
      snprintf(a.text, sizeof(a.text), "Circuit %u: battery critical, cutoff in %ld s", id,
               (long)((left + 999) / 1000));
    else
      snprintf(a.text, sizeof(a.text), "Circuit %u: battery critical", id);
  } else if (f & kFlagSensorFault) {
    a.level = AlertLevel::kDanger;
    snprintf(a.text, sizeof(a.text), "Circuit %u: current sensor fault", id);
  } else if (model.conflict(id, nowMs)) {
    a.level = AlertLevel::kWarn;
    snprintf(a.text, sizeof(a.text), "Circuit %u: two boards report this circuit", id);
  } else if (f & kFlagUnconfigured) {
    a.level = AlertLevel::kWarn;
    snprintf(a.text, sizeof(a.text), "Circuit %u: no battery chosen, no low-battery protection", id);
  } else if (f & kFlagLowBattWarning) {
    a.level = AlertLevel::kWarn;
    snprintf(a.text, sizeof(a.text), "Circuit %u: battery low", id);
  } else {
    a.circuit = 0;
  }
  return a;
}

// The most serious alert across circuits (the lower circuit wins a tie).
inline PowerAlert worstAlert(const PowerModel &model, const PowerSafetyPolicy &policy, uint32_t nowMs) {
  PowerAlert worst;
  for (uint8_t id = 1; id <= kCircuitCount; id++) {
    PowerAlert a = circuitAlert(model, policy, id, nowMs);
    if (a.level > worst.level) worst = a;
  }
  return worst;
}

inline const char *alertLevelName(AlertLevel l) {
  return l == AlertLevel::kDanger ? "danger" : l == AlertLevel::kWarn ? "warn" : "none";
}

// {"level":"danger","circuit":2,"text":"..."} or null when all is well.
inline String buildPowerAlertJson(const PowerAlert &a) {
  if (a.level == AlertLevel::kNone) return String("null");
  String json;
  json.reserve(160);
  json = "{\"level\":\"";
  json += alertLevelName(a.level);
  json += "\",\"circuit\":";
  json += String((unsigned)a.circuit);
  json += ",\"text\":";
  appendJsonString(json, a.text);
  json += "}";
  return json;
}

inline const char *policyTriggerName(PolicyTrigger t) {
  switch (t) {
  case PolicyTrigger::kLowBattCritical: return "lowbatt";
  case PolicyTrigger::kCutoff: return "cutoff";
  default: return "none";
  }
}

// Link-level facts the page shows, filled in by the firmware.
struct PowerLinksInfo {
  bool canAvailable = false;  // this board has a CAN transceiver
  // The rest of the CAN facts mean something only when canAvailable.
  bool canEnabled = false;           // params.dpscan: power boards on CAN
  bool canBusOn = false;             // params.can: Amidala on the bus at all
  uint8_t canNode = 0;               // params.cannode
  const char *canState = "off";      // the bus (punder_can::Esp32TwaiBus::stateName)
  uint8_t canBoards = 0;             // DPS boards heard from lately
  // The port each serial slot (power board 1/2) is set to, as printed on
  // the board (e.g. "Serial 2", or "WCB S3" behind a WCB), or nullptr when
  // it has none.
  const char *serialPorts[2] = {nullptr, nullptr};
  // Behind a WCB (dps_serial_link.h): whether the slot is, and the circuit
  // the board at its WCB port says it is when that isn't the slot's.
  bool serialWcb[2] = {false, false};
  uint8_t wcbWrongCircuit[2] = {0, 0};
};

inline int32_t lastSeenAgeMs(const CircuitState &c, uint32_t nowMs) {
  if (!c.everSeen) return kAbsent;
  if (c.lastCanMs != 0 && c.lastSerialMs != 0) {
    uint32_t aCan = PowerModel::age(nowMs, c.lastCanMs);
    uint32_t aSer = PowerModel::age(nowMs, c.lastSerialMs);
    return (int32_t)(aCan < aSer ? aCan : aSer);
  }
  if (c.lastCanMs != 0) return (int32_t)PowerModel::age(nowMs, c.lastCanMs);
  if (c.lastSerialMs != 0) return (int32_t)PowerModel::age(nowMs, c.lastSerialMs);
  return kAbsent;
}

inline void appendCircuitJson(String &json, const PowerModel &model, const PowerSafetyPolicy &policy,
                              const PowerManager &mgr, uint8_t id, uint32_t nowMs,
                              const PeakTracker *peaks = nullptr) {
  const CircuitState &c = *model.circuit(id);
  char buf[64];
  snprintf(buf, sizeof(buf), "{\"id\":%u,\"seen\":%s,\"online\":%s,", id,
           c.everSeen ? "true" : "false", model.online(id, nowMs) ? "true" : "false");
  json += buf;
  json += "\"can_node\":";
  json += model.onlineVia(id, LinkType::kCan, nowMs) ? String((unsigned)c.canNode) : String("null");
  json += ",\"serial_slot\":";
  json += model.onlineVia(id, LinkType::kSerial, nowMs) ? String((unsigned)c.serialSlot) : String("null");
  json += ",\"conflict\":";
  json += model.conflict(id, nowMs) ? "true" : "false";
  // Age of the last data, for "last seen N s ago" when offline.
  json += ",";
  appendJsonInt(json, "age_ms", lastSeenAgeMs(c, nowMs));
  json += ",";
  appendJsonInt(json, "flags", c.flags);
  json += ",\"reason\":";
  appendJsonString(json, cutoffReasonName(cutoffReasonCode((uint16_t)c.flags)));
  json += ",";
  appendJsonInt(json, "vbat_mv", c.vbatMv);
  json += ",";
  appendJsonInt(json, "vout_mv", c.voutMv);
  json += ",";
  appendJsonInt(json, "ma", c.currentMa);
  // This session's highest draw (power_peaks.h), or null.
  json += ",";
  appendJsonInt(json, "peak_ma", (peaks && peaks->count(id)) ? peaks->at(id, 0)->ma : kAbsent);
  json += ",";
  appendJsonInt(json, "soc", c.socPct == kSocUnknown ? kAbsent : c.socPct);
  json += ",";
  appendJsonInt(json, "preset_id", c.presetId);
  json += ",\"preset_name\":";
  appendJsonString(json, c.presetName);
  json += ",";
  appendJsonInt(json, "rest_mv", c.restMv);
  json += ",";
  appendJsonInt(json, "capacity_mah", c.capacityMah);
  json += ",\"capacity_learned\":";
  json += capacityLearned(c) ? "true" : "false";
  json += ",";
  appendJsonInt(json, "used_mah", c.usedMah);
  json += ",";
  appendJsonInt(json, "r_mohm", c.rMohm);
  json += ",";
  appendJsonInt(json, "temp_c", c.boardTempC);
  json += ",";
  int32_t left = policy.countdownRemainingMs(id, nowMs);
  appendJsonInt(json, "countdown_ms", left < 0 ? kAbsent : left);
  json += ",";
  appendJsonInt(json, "powers", policy.powers(id));

  PowerAlert alert = circuitAlert(model, policy, id, nowMs);
  json += ",\"alert\":";
  json += buildPowerAlertJson(alert);

  json += ",\"events\":[";
  for (uint8_t i = 0; i < c.eventCount; i++) {
    const EventEntry *e = model.recentEvent(id, i);
    if (i) json += ",";
    snprintf(buf, sizeof(buf), "{\"age_ms\":%lu,\"code\":%u,\"arg\":%u,\"name\":",
             (unsigned long)(nowMs - e->rxMs), e->code, e->arg);
    json += buf;
    const char *name = eventName(e->code);
    if (name) appendJsonString(json, name);
    else json += "null";
    json += "}";
  }
  json += "]";

  json += ",\"catalog_complete\":";
  json += model.catalogComplete(id) ? "true" : "false";
  json += ",\"presets\":[";
  for (uint8_t i = 0; i < c.presetCount; i++) {
    const Preset &p = c.presets[i];
    if (i) json += ",";
    snprintf(buf, sizeof(buf), "{\"id\":%u,\"cells\":%u,\"full_mv\":%u,\"empty_mv\":%u,\"chemistry\":",
             p.id, p.cells, p.fullMv, p.emptyMv);
    json += buf;
    appendJsonString(json, chemistryName(p.chemistry));
    json += ",\"name\":";
    appendJsonString(json, p.name);
    json += "}";
  }
  json += "]";

  json += ",\"params_complete\":";
  json += c.paramsComplete ? "true" : "false";
  json += ",\"params\":[";
  for (uint8_t i = 0; i < c.paramCount; i++) {
    const Param &p = c.params[i];
    if (i) json += ",";
    json += "{\"name\":";
    appendJsonString(json, p.name);
    json += p.isReal ? ",\"real\":true" : ",\"real\":false";
    json += ",\"value\":"; appendJsonNumber(json, p.value);
    json += ",\"def\":";   appendJsonNumber(json, p.def);
    json += ",\"min\":";   appendJsonNumber(json, p.min);
    json += ",\"max\":";   appendJsonNumber(json, p.max);
    json += "}";
  }
  json += "]";

  const Operation &op = mgr.op(id);
  json += ",\"op\":{\"kind\":\"";
  json += opKindName(op.kind);
  json += "\",\"state\":\"";
  json += opStateName(op.state);
  json += "\",\"detail\":";
  appendJsonString(json, op.detail);
  json += "}}";
}

inline String buildPowerJson(const PowerModel &model, const PowerSafetyPolicy &policy,
                             const PowerManager &mgr, const PowerLinksInfo &links, uint32_t nowMs,
                             const PeakTracker *peaks = nullptr) {
  String json;
  json.reserve(4096);
  json = "{\"can_available\":";
  json += links.canAvailable ? "true" : "false";
  if (links.canAvailable) {
    json += ",\"can\":{\"enabled\":";
    json += links.canEnabled ? "true" : "false";
    json += ",\"bus_on\":";
    json += links.canBusOn ? "true" : "false";
    json += ",\"node\":";
    json += String((unsigned)links.canNode);
    json += ",\"state\":";
    appendJsonString(json, links.canState ? links.canState : "off");
    json += ",\"boards\":";
    json += String((unsigned)links.canBoards);
    json += "}";
  }
  json += ",\"serial_ports\":[";
  for (uint8_t i = 0; i < 2; i++) {
    if (i) json += ",";
    if (links.serialPorts[i]) appendJsonString(json, links.serialPorts[i]);
    else json += "null";
  }
  json += "],\"serial_wcb\":[";
  json += links.serialWcb[0] ? "true" : "false";
  json += ",";
  json += links.serialWcb[1] ? "true" : "false";
  // A board behind a WCB at the wrong port gets no commands: say why.
  json += "],\"serial_problems\":[";
  for (uint8_t i = 0; i < 2; i++) {
    if (i) json += ",";
    if (links.serialWcb[i] && links.wcbWrongCircuit[i]) {
      char why[160];
      snprintf(why, sizeof(why),
               "the board at %s is circuit %u, but power board %u behind a WCB must be circuit %u "
               "(its IO7 jumper): swap the two WCB ports, or move the jumper",
               links.serialPorts[i] ? links.serialPorts[i] : "its WCB port",
               (unsigned)links.wcbWrongCircuit[i], (unsigned)(i + 1), (unsigned)(i + 1));
      appendJsonString(json, why);
    } else {
      json += "null";
    }
  }
  json += "],\"powerstop\":{\"active\":";
  json += policy.active() ? "true" : "false";
  json += ",\"trigger\":\"";
  json += policyTriggerName(policy.lastTrigger());
  json += "\",\"circuit\":";
  json += String((unsigned)policy.lastCircuit());
  json += ",\"drive_stopped\":";
  json += policy.driveStopped() ? "true" : "false";
  json += ",\"dome\":\"";
  json += policy.domeStopped() ? "stopped" : policy.domeParking() ? "parking" : "running";
  json += "\"},\"circuits\":[";
  for (uint8_t id = 1; id <= kCircuitCount; id++) {
    if (id > 1) json += ",";
    appendCircuitJson(json, model, policy, mgr, id, nowMs, peaks);
  }
  json += "]}";
  return json;
}

}  // namespace dps
