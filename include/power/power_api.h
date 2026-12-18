// power_api.h
// POST /api/power: checks a Power page request and starts it on the power
// system. Pure (the web server passes in the form fields as strings), so
// it's natively testable; wifi_ap.cpp only reads the arguments and sends the
// reply.
//
// Fields: circuit (1 or 2) and op, plus
//   op=save      preset (id), capacity (mAh, optional; blank = leave as is)
//   op=setparam  name, value
//   op=cutoff / op=restore / op=refresh
//   op=defaults  the board's default parameters, kept
//   op=reboot    restarts the board (CAN_NODE_ID takes effect then)
//
// amidalaNode: Amidala's own DroneCAN node ID while it's on the bus, else 0.
// A CAN_NODE_ID that two nodes would share is refused.
#pragma once

#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include "power/power_system.h"

namespace dps {

struct PowerApiResult {
  int status;        // HTTP status
  const char *text;  // reply body
};

inline bool parseUint(const char *s, uint32_t maxValue, uint32_t *out) {
  if (!s || !*s) return false;
  char *end = nullptr;
  unsigned long v = strtoul(s, &end, 10);
  if (*end != '\0' || s[0] == '-' || v > maxValue) return false;
  *out = (uint32_t)v;
  return true;
}

inline bool parseNumber(const char *s, double *out) {
  if (!s || !*s) return false;
  char *end = nullptr;
  double v = strtod(s, &end);
  if (*end != '\0' || v != v) return false;  // trailing junk or NaN
  *out = v;
  return true;
}

inline PowerApiResult handlePowerRequest(PowerSystem &sys, const char *circuitArg, const char *op,
                                         const char *preset, const char *capacity, const char *name,
                                         const char *value, uint32_t nowMs, uint8_t amidalaNode = 0) {
  uint32_t circuit = 0;
  if (!parseUint(circuitArg, kCircuitCount, &circuit) || circuit < 1) return {400, "bad circuit"};
  if (!op || !*op) return {400, "missing op"};
  PowerManager &mgr = sys.manager();
  uint8_t c = (uint8_t)circuit;

  if (strcmp(op, "refresh") == 0) {
    return mgr.refresh(c, nowMs) ? PowerApiResult{200, "OK"} : PowerApiResult{503, "board offline"};
  }
  if (mgr.busy(c)) return {409, "busy"};

  bool started = false;
  if (strcmp(op, "save") == 0) {
    uint32_t presetId = 0;
    if (!parseUint(preset, 255, &presetId)) return {400, "bad preset"};
    int32_t capacityMah = -1;
    if (capacity && *capacity) {
      uint32_t v = 0;
      if (!parseUint(capacity, 100000, &v)) return {400, "bad capacity"};
      capacityMah = (int32_t)v;
    }
    started = mgr.startSave(c, (uint8_t)presetId, capacityMah, nowMs);
  } else if (strcmp(op, "setparam") == 0) {
    double v = 0;
    if (!name || !*name || strlen(name) >= kParamNameLen) return {400, "bad name"};
    if (!parseNumber(value, &v)) return {400, "bad value"};
    const char *refused = mgr.paramRefusal(c, name);
    if (refused) return {409, refused};
    if (strcmp(name, "CAN_NODE_ID") == 0) {
      const char *clash = sys.model().nodeIdClash(c, v, amidalaNode);
      if (clash) return {409, clash};
    }
    started = mgr.startSetParam(c, name, v, nowMs);
  } else if (strcmp(op, "cutoff") == 0) {
    started = mgr.startCommand(c, BoardCommand::kCutoff, nowMs);
  } else if (strcmp(op, "restore") == 0) {
    started = mgr.startCommand(c, BoardCommand::kRestore, nowMs);
  } else if (strcmp(op, "defaults") == 0) {
    started = mgr.startReset(c, nowMs);
  } else if (strcmp(op, "reboot") == 0) {
    started = mgr.startRestart(c, nowMs);
  } else {
    return {400, "unknown op"};
  }
  // Started, or failed at once: the operation's detail says why, and the
  // page shows it from GET /api/power.
  return started ? PowerApiResult{200, "OK"} : PowerApiResult{503, mgr.op(c).detail};
}

}  // namespace dps
