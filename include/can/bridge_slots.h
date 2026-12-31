// bridge_slots.h
// The CAN nodes Amidala treats as one-port serial bridges, each with a
// fixed slot in the tables that track them (CanBridges, CanBridgeSender,
// BridgeReplyMonitor), in node-ID order:
//
//   slot 0       Vocalizer CAN, node 50 (punder_can::node_ids::kVocalizer):
//                a Teensy running HCR with a CAN wrapper, which shows the bus
//                one HCR-profile port, just like a bridge.
//   slots 1-30   DroidCANBridge's block, nodes 70-99.
//   slots 31-50  MaestroCAN's block, nodes 100-119: a CAN shield for a
//                Pololu Maestro, which shows one Maestro-profile port.
//
// A droid has one vocalizer: either Vocalizer CAN at node 50, or an HCR
// behind a DroidCANBridge in 70-99 (found by its label). So one extra slot
// is all node 50 needs.
//
// A MaestroCAN picks its own ID in its block and may move to another after a
// conflict, so its label can turn up under a different ID. Nothing saved
// refers to one by ID.
//
// Each ID belongs to one kind of board, named in its GetNodeInfo:
// nameFits() is whether a node at that ID gives a name it's tracked under.
//
// Free of any Arduino dependency, so it's unit-testable natively.
#pragma once

#include <stdint.h>
#include <string.h>

#include "punder_can/node_ids.h"

namespace bridge_slots {

constexpr const char *kBridgeName = "com.punderworks.droidcanbridge";
constexpr const char *kVocalizerName = "com.punderworks.vocalizercan";

// MaestroCAN's names, one per Maestro size: the channels it has.
struct MaestroModel {
  const char *name;
  uint8_t channels;
};
constexpr MaestroModel kMaestroModels[] = {
    {"com.punderworks.maestrocan.micro6", 6},
    {"com.punderworks.maestrocan.mini12", 12},
    {"com.punderworks.maestrocan.mini18", 18},
    {"com.punderworks.maestrocan.mini24", 24},
};

constexpr uint8_t kBlock = punder_can::node_ids::kBridgeMax - punder_can::node_ids::kBridgeMin + 1;
constexpr uint8_t kMaestroBlock = punder_can::node_ids::kMaestroMax - punder_can::node_ids::kMaestroMin + 1;
constexpr uint8_t kFirstMaestro = kBlock + 1;               // MaestroCAN's first slot
constexpr uint8_t kCount = kFirstMaestro + kMaestroBlock;  // Vocalizer CAN and both blocks

// Whether `id` is tracked as a bridge.
constexpr bool has(uint8_t id) {
  return id == punder_can::node_ids::kVocalizer || punder_can::node_ids::isBridge(id) ||
         punder_can::node_ids::isMaestro(id);
}

// The slot of a tracked ID (has(id) must be true).
constexpr uint8_t slot(uint8_t id) {
  return id == punder_can::node_ids::kVocalizer ? 0
         : punder_can::node_ids::isMaestro(id)
             ? (uint8_t)(id - punder_can::node_ids::kMaestroMin + kFirstMaestro)
             : (uint8_t)(id - punder_can::node_ids::kBridgeMin + 1);
}

// The node ID in slot i (i < kCount).
constexpr uint8_t id(uint8_t i) {
  return i == 0 ? punder_can::node_ids::kVocalizer
         : i >= kFirstMaestro ? (uint8_t)(punder_can::node_ids::kMaestroMin + i - kFirstMaestro)
                              : (uint8_t)(punder_can::node_ids::kBridgeMin + i - 1);
}

// The channels of the Maestro a MaestroCAN named `name` is for; 0 for any
// other board, whose Maestro's size (if it has one) isn't known.
inline uint8_t maestroChannels(const char *name) {
  for (const MaestroModel &m : kMaestroModels)
    if (strcmp(name, m.name) == 0) return m.channels;
  return 0;
}

// Whether a node at `id` that gives `name` is the kind of board the ID is for.
inline bool nameFits(uint8_t id, const char *name) {
  if (id == punder_can::node_ids::kVocalizer) return strcmp(name, kVocalizerName) == 0;
  if (punder_can::node_ids::isBridge(id)) return strcmp(name, kBridgeName) == 0;
  return punder_can::node_ids::isMaestro(id) && maestroChannels(name) != 0;
}

}  // namespace bridge_slots
