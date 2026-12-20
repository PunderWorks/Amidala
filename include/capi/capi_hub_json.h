// capi_hub_json.h
// Shared JSON serialization helpers for Amidala's Capabilities API hub
// (capi_hub.h) and its capability-specific board lists.
//
// Pure, heap-free (beyond Arduino String output), no hardware dependencies.
#pragma once

#include <CapabilitiesAPI.h>

#include "capi/capi_hub_types.h"
#include "core/json_text.h"

namespace capi_hub {
namespace capi_json {

inline void appendLinkAndNode(String &json, const cap::KnownBoard &b, const BoardExtra &x,
                              uint8_t canNode) {
  json += "\"link\":\"";
  json += !b.portKnown ? "" : b.port == kMeshPort ? "mesh" : b.port == kCanPort ? "can" : "main";
  json += "\",\"node\":";
  if (b.portKnown && b.port == kMeshPort && x.meshKnown)
    json += String((unsigned)x.meshNode);
  else if (canNode)
    json += String((unsigned)canNode);
  else
    json += "null";
}

// Writes the opening fields of a capability board JSON object:
// {"id":...,"name":...,"status":...,"link":...,"node":...[,"unsaved":...],
inline void appendBoardStatusHeader(String &json, const cap::KnownBoard &b, const BoardExtra &x,
                                    cap::BoardStatus status, uint8_t canNode, bool includeUnsaved) {
  json += "{\"id\":";
  json_text::appendString(json, b.id);
  json += ",\"name\":";
  json_text::appendString(json, b.name);
  json += ",\"status\":\"";
  json += statusName(status);
  json += "\",";
  appendLinkAndNode(json, b, x, canNode);
  if (includeUnsaved) {
    json += ",\"unsaved\":";
    json += x.dirty ? "true" : "false";
  }
  json += ',';
}

inline void appendHubBoardJson(String &json, const cap::KnownBoard &b, const BoardExtra &x,
                               cap::BoardStatus status, uint8_t canNode, uint8_t telemFaults,
                               uint8_t telemWarnings) {
  json += "{\"id\":";
  json_text::appendString(json, b.id);
  json += ",\"name\":";
  json_text::appendString(json, b.name);
  json += ",\"type\":";
  json_text::appendString(json, x.boardType);
  json += ",\"firmware\":";
  json_text::appendString(json, b.firmware);
  json += ",\"date\":";
  json_text::appendString(json, b.firmwareDate);
  json += ",\"status\":\"";
  json += statusName(status);
  json += "\",";
  appendLinkAndNode(json, b, x, canNode);
  json += ",\"registered\":";
  json += x.registered ? "true" : "false";
  json += ",\"unsaved\":";
  json += x.dirty ? "true" : "false";
  json += ",\"capsRead\":";
  json += x.capsRead ? "true" : "false";
  json += ",\"caps\":[";
  for (uint8_t c = 0; c < x.capCount; c++) {
    if (c) json += ',';
    json += "{\"name\":";
    json_text::appendString(json, x.caps[c].name);
    json += ",\"version\":";
    json += String((unsigned)x.caps[c].version);
    json += ",\"count\":";
    json += x.caps[c].hasCount ? String((unsigned)x.caps[c].count) : String("null");
    json += '}';
  }
  json += "],\"prefixes\":[";
  for (uint8_t p = 0; p < x.prefixCount; p++) {
    if (p) json += ',';
    json_text::appendString(json, x.prefixes[p]);
  }
  json += "],\"wifiAp\":";
  if (x.capabilityVersion("WIFIAP") >= 2) {
    bool busy = x.wifiAp.wantSet || x.inFlight == InFlight::kWifiApSet;
    json += "{\"controllable\":true,\"known\":";
    json += x.wifiAp.known ? "true" : "false";
    json += ",\"busy\":";
    json += busy ? "true" : "false";
    json += ",\"state\":\"";
    const char *sn = cap::wifiApStateName(x.wifiAp.state);
    json += (sn && *sn) ? sn : "unknown";
    json += "\",\"ssid\":";
    json_text::appendString(json, x.wifiAp.ssid);
    json += ",\"ip\":";
    json_text::appendString(json, x.wifiAp.ip);
    json += ",\"error\":";
    json_text::appendString(json, x.wifiAp.error);
    json += '}';
  } else {
    json += "null";
  }
  json += ",\"telemFaults\":";
  json += String((unsigned)telemFaults);
  json += ",\"telemWarnings\":";
  json += String((unsigned)telemWarnings);
  json += '}';
}

}  // namespace capi_json
}  // namespace capi_hub
