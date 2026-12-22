// bridge_slots.h
// The CAN nodes Amidala treats as one-port serial bridges, each with a
// fixed slot in the tables that track them (CanBridges, CanBridgeSender,
// BridgeReplyMonitor):
//
//   slot 0      Vocalizer CAN, node 50 (punder_can::node_ids::kVocalizer):
//               a Teensy running HCR with a CAN wrapper, which shows the bus
//               one HCR-profile port, just like a bridge.
//   slots 1-30  DroidCANBridge's block, nodes 70-99.
//
// A droid has one vocalizer: either Vocalizer CAN at node 50, or an HCR
// behind a DroidCANBridge in 70-99 (found by its label). So one extra slot
// is all node 50 needs.
//
// Each ID belongs to one kind of board, named in its GetNodeInfo:
// expectedName() is the name a node at that ID must give to be tracked.
//
// Free of any Arduino dependency, so it's unit-testable natively.
#pragma once

#include <stdint.h>

#include "punder_can/node_ids.h"

namespace bridge_slots {

constexpr const char *kBridgeName = "com.punderworks.droidcanbridge";
constexpr const char *kVocalizerName = "com.punderworks.vocalizercan";

constexpr uint8_t kBlock = punder_can::node_ids::kBridgeMax - punder_can::node_ids::kBridgeMin + 1;
constexpr uint8_t kCount = kBlock + 1;  // the block, plus Vocalizer CAN

// Whether `id` is tracked as a bridge.
constexpr bool has(uint8_t id) {
  return id == punder_can::node_ids::kVocalizer || punder_can::node_ids::isBridge(id);
}

// The slot of a tracked ID (has(id) must be true).
constexpr uint8_t slot(uint8_t id) {
  return id == punder_can::node_ids::kVocalizer ? 0 : (uint8_t)(id - punder_can::node_ids::kBridgeMin + 1);
}

// The node ID in slot i (i < kCount).
constexpr uint8_t id(uint8_t i) {
  return i == 0 ? punder_can::node_ids::kVocalizer : (uint8_t)(punder_can::node_ids::kBridgeMin + i - 1);
}

// The GetNodeInfo name a node at `id` must give (has(id) must be true).
constexpr const char *expectedName(uint8_t id) {
  return id == punder_can::node_ids::kVocalizer ? kVocalizerName : kBridgeName;
}

}  // namespace bridge_slots
