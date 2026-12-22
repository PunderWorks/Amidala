// bridge_reply_monitor.h
// Shows what devices behind DroidCANBridges send back (an HCR Vocalizer's
// answer to a query, a PSI Pro's reply) in the Serial Monitor, one line per
// reply, the same way a serial port's RX is shown (monitor_drain.h): split
// at CR or LF, or after 100 ms of silence, printable ASCII only.
//
// Each line starts with the bridge's label, or "CAN <id>" when it has none
// ("dome-psi: OK"). CanBridgeSender hands over the bytes (its reply sink);
// the label comes from the caller as each reply arrives, so a relabelled
// bridge's next line has its new name.
//
// Free of any Arduino dependency, so it's unit-testable natively. Needs
// monitor_buf.h's monAppend() (the web layer owns the buffer).
#pragma once

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "console/monitor_drain.h"
#include "punder_can/node_ids.h"

class BridgeReplyMonitor {
public:
  static constexpr uint8_t kBridges = punder_can::node_ids::kBridgeMax - punder_can::node_ids::kBridgeMin + 1;
  // A line's label prefix: a long label is cut so the reply keeps most of
  // the monitor line.
  static constexpr uint8_t kMaxPrefix = 20;

  BridgeReplyMonitor() {
    for (uint8_t i = 0; i < kBridges; i++) {
      fPrefix[i][0] = '\0';
      monDrainInit(fState[i], fPrefix[i]);
    }
  }

  // Bytes bridge `bridge` (labelled `label`, "" for none) passed on.
  void feed(uint8_t bridge, const char *label, const uint8_t *data, uint8_t len, uint32_t nowMs) {
    if (!punder_can::node_ids::isBridge(bridge) || !data) return;
    uint8_t i = (uint8_t)(bridge - punder_can::node_ids::kBridgeMin);
    MonDrainState &s = fState[i];
    for (uint8_t k = 0; k < len; k++) {
      if (s.pos == 0) setPrefix(i, bridge, label);
      monDrainSeedLabel(s);
      monDrainByte(s, data[k], nowMs);
    }
  }

  // Flushes a reply that stopped without a line ending.
  void tick(uint32_t nowMs) {
    for (uint8_t i = 0; i < kBridges; i++) monDrainSilenceCheck(fState[i], nowMs);
  }

private:
  void setPrefix(uint8_t i, uint8_t bridge, const char *label) {
    char name[kMaxPrefix - 1];
    if (label && *label) {
      strncpy(name, label, sizeof(name) - 1);
      name[sizeof(name) - 1] = '\0';
    } else {
      snprintf(name, sizeof(name), "CAN %u", (unsigned)bridge);
    }
    snprintf(fPrefix[i], sizeof(fPrefix[i]), "%s: ", name);
    fState[i].labelLen = (uint8_t)strlen(fPrefix[i]);
  }

  char fPrefix[kBridges][kMaxPrefix + 1];
  MonDrainState fState[kBridges];
};
