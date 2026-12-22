// WirelessCAN: which bus runs, and what the air does, from the settings.
// Plain C++ with no hardware, so it's tested natively (test_wireless_can_plan);
// AmidalaController::pollCan() applies it to the TWAI driver
// (punder_can::Esp32TwaiBus, "the wire") and WirelessCan ("the air").
//
// The modes:
//   monitor  the wire runs as before and Amidala's node stays on it; the air
//            only listens, for the Network page.
//   node     no wire: Amidala's node talks over the air only, as one more
//            WirelessCAN board.
//   gateway  WirelessCan takes the TWAI driver and joins the wire and the air
//            into one bus; Amidala's node goes through it.
// The air needs CAN on, a network ID, a key, and WCB Client not running (WCB
// can't be stopped without a restart). Until then the wire runs as if
// WirelessCAN were off, and hold says why. So it does when the air's start
// failed (airFailed), until a setting changes and it's tried again.
#pragma once

#include <stdint.h>
#include <string.h>

#include "can/wireless_can_settings.h"

namespace wcan {

struct PlanInput {
  bool can = false;         // params.can
  bool enabled = false;     // params.wcanenable
  Mode mode = Mode::kGateway;
  bool netSet = false;      // params.wcannet != 0
  bool keySet = false;      // a key is in flash
  bool wcbRunning = false;  // WCB Client joined its mesh (it can't leave)
  // The air's start failed and stays failed until a setting changes
  // (AirSupervisor::failed()), with no retry pending this loop.
  bool airFailed = false;
};

// Why the air isn't running.
enum class Hold : uint8_t { kNone, kOff, kNoCan, kNoNetwork, kNoKey, kWcbRunning };

inline const char *holdText(Hold h) {
  switch (h) {
    case Hold::kNone: return "";
    case Hold::kOff: return "off";
    case Hold::kNoCan: return "CAN is off";
    case Hold::kNoNetwork: return "no network ID";
    case Hold::kNoKey: return "no network key";
    case Hold::kWcbRunning: return "WCB Client is still joined until Amidala restarts";
  }
  return "";
}

struct Plan {
  bool wire = false;       // the TWAI driver runs on its own (Esp32TwaiBus)
  bool air = false;        // WirelessCan runs, in mode
  Mode mode = Mode::kGateway;
  bool nodeOnAir = false;  // Amidala's node uses WirelessCan as its bus
  Hold hold = Hold::kOff;
};

inline Plan plan(const PlanInput &in) {
  Plan p;
  p.mode = in.mode;
  if (!in.can) {
    p.hold = in.enabled ? Hold::kNoCan : Hold::kOff;
    return p;
  }
  p.wire = true;  // unless the air takes over below
  if (!in.enabled) p.hold = Hold::kOff;
  else if (!in.netSet) p.hold = Hold::kNoNetwork;
  else if (!in.keySet) p.hold = Hold::kNoKey;
  else if (in.wcbRunning) p.hold = Hold::kWcbRunning;
  else p.hold = Hold::kNone;
  if (p.hold != Hold::kNone) return p;
  p.air = true;
  if (in.airFailed) {
    // Fall back to the wire, as if WirelessCAN were off, so Amidala isn't
    // left on no bus at all; the page still says why the air didn't start.
    p.nodeOnAir = false;
    return p;
  }
  p.wire = in.mode == Mode::kMonitor;
  p.nodeOnAir = in.mode != Mode::kMonitor;
  return p;
}

// What the air was started with. A change to any of it starts the air again
// (each begin() is a new boot to the peers).
struct AirSettings {
  Mode mode = Mode::kGateway;
  uint32_t net = 0;
  uint8_t key[kKeyBytes] = {0};
  uint8_t nodeId = 0;

  bool operator==(const AirSettings &o) const {
    return mode == o.mode && net == o.net && nodeId == o.nodeId && memcmp(key, o.key, kKeyBytes) == 0;
  }
  bool operator!=(const AirSettings &o) const { return !(*this == o); }
};

// Starts, stops and restarts the air as the plan and its settings change. A
// begin() that failed isn't retried every loop: it stays failed until the
// settings change or the air is turned off and on.
class AirSupervisor {
public:
  enum class Step : uint8_t { kNone, kStart, kStop, kRestart };

  Step next(bool wantAir, const AirSettings &want) const {
    if (!wantAir) return active_ ? Step::kStop : Step::kNone;
    if (!active_) return Step::kStart;
    if (want != applied_) return Step::kRestart;
    return Step::kNone;
  }
  // After a begin() for `s`, which failed unless ok.
  void started(const AirSettings &s, bool ok) {
    active_ = true;
    failed_ = !ok;
    applied_ = s;
  }
  void stopped() {
    active_ = false;
    failed_ = false;
  }
  bool active() const { return active_; }
  bool failed() const { return failed_; }

private:
  bool active_ = false;  // begin() was called (and may have failed)
  bool failed_ = false;
  AirSettings applied_;
};

}  // namespace wcan
