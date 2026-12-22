// network_json.h
// JSON for the Network page (GET /api/network): Amidala's CAN settings, its
// own node, the bus, and every other node it has heard (the node table of
// punder_can::Node).
//
//   {"available":true,"enabled":true,"node":10,
//    "self":{"state":"online","id":10},
//    "bus":{"state":"running","tx":120,"rx":340,"tx_failed":0,"bus_off":0,"tec":0,"rec":0},
//    "nodes":[{"id":61,"name":"com.punderworks.droidpowersense","online":true,
//              "health":"ok","mode":"operational","uptime_s":42,
//              "info":"known","sw":"1.2","vcs":"1a2b3c4d","hw":"1.0","fits":true}],
//    "update":{"busy":false,"state":"done","result":"updated","target":61,
//              "sent":1048576,"size":1048576,"handed_off":false,"refusal":"",
//              "image":{"board":"com.punderworks.droidpowersense","hw":"1.0-1.99",
//                       "sw":"1.3.0","vcs":"1a2b3c4d","size":1048576}}}
//
//    "safety":{"stopped":["drive","dome"],"reason":"e-stop","timeout_ms":500,
//              "sent":1200,"failed":0}
//
//    "routes":["30,BD:","","","","","","",""]
//
//    "wireless":{"enabled":false,"mode":"gateway","net":"0x0000BEEF",
//                "key_set":true,"wcb":false,"wcb_running":false,
//                "state":"running","hold":"","error":"","mac":"AA:BB:CC:DD:EE:FF",
//                "stats":{"to_air":10,"from_air":12,"tx_failed":0,"rejected":0,
//                         "dropped":0,"refused":0,"loop_suspect":0,"stack_free":2800},
//                "peers":[{"mac":"..","role":"node","node":42,"rssi":-60,
//                          "online":true,"heard_ms":120,"lost":0}]}
//
//    a DroidCANBridge's node also has (can_bridges.h):
//    "bridge":{"info":"known","label":"dome-front-psi","profile":"PSI Pro",
//              "profile_id":2,"baud":2400,"format":"8N1","host":10,"shares":0}
//
//    and, from the sender (can_bridge_sender.h), what Amidala has sent it:
//    "amidala":{"claimed":true,"sent":12,"bytes":340,"refused":1,"received":5}
//
// `shares` is another online bridge with the same label (ignoring case), or
// 0; `host` is the node that claimed the port, 0 for none. Until `info` is
// "known", only `info` is given.
// `wireless` is WirelessCAN's settings (wireless_can_settings.h): `net` is ""
// when unset, and the key itself is never sent. `wcb_running`: a joined WCB
// keeps running until a restart even once turned off. `state` is the air
// (WirelessCan); `hold` says why it isn't running when WirelessCAN is on
// (wireless_can_plan.h); `error` why its start failed. `mac`, `stats` and
// `peers` are there only while it runs.
// `routes` are canroute1-canroute8 (can_routes.h), "" when unused.
// `safety` is the motion permit Amidala broadcasts (can_safety.h).
// `handed_off`: the board restarted into its bootloader before reading
// (the STM32 bridge does), and the update carried on there.
// `fits` (with an update object) is whether the staged image is for that
// node; `image` is null when nothing is staged.
//
// `available` is false on boards without CAN (V1), with nothing else. Pure,
// so it's natively testable; relies on String already being visible
// (Arduino's, or arduino_mock.h's in tests).
#pragma once

#include <stdint.h>
#include <stdio.h>

#include "core/json_text.h"
#include "punder_can/bus_monitor.h"
#include "punder_can/node.h"
#include "can/can_update.h"
#include "can/can_safety.h"
#include "can/can_routes.h"
#include "can/can_bridge_sender.h"
#include "can/wireless_can_settings.h"
#include "can/can_bridges.h"
#include "punder_can/safety.h"

namespace network_json {

inline const char *healthName(uint8_t h) {
  switch (h) {
  case 0: return "ok";
  case 1: return "warning";
  case 2: return "error";
  case 3: return "critical";
  default: return "unknown";
  }
}

inline const char *modeName(uint8_t m) {
  switch (m) {
  case 0: return "operational";
  case 1: return "starting";
  case 2: return "maintenance";
  case 3: return "updating";
  case 7: return "offline";
  default: return "unknown";
  }
}

inline const char *nodeStateName(punder_can::Node::State s) {
  switch (s) {
  case punder_can::Node::State::kListening: return "listening";
  case punder_can::Node::State::kOnline: return "online";
  case punder_can::Node::State::kIdConflict: return "ID conflict";
  default: return "off";
  }
}

inline const char *infoName(punder_can::NodeInfo::Info i) {
  switch (i) {
  case punder_can::NodeInfo::Info::kAsking: return "asking";
  case punder_can::NodeInfo::Info::kKnown: return "known";
  case punder_can::NodeInfo::Info::kNone: return "none";
  default: return "unknown";
  }
}

inline void appendSafety(String &json, const punder_can::SafetyPublisher &p) {
  using namespace punder_can::safety;
  static const struct { uint8_t bit; const char *name; } kGroups[] = {
      {kDrive, "drive"}, {kDome, "dome"}, {kBody, "body"}, {kOther, "other"}};
  json += ",\"safety\":{\"stopped\":[";
  bool first = true;
  for (const auto &g : kGroups) {
    if (!(p.stopped() & g.bit)) continue;
    if (!first) json += ',';
    first = false;
    json += '"';
    json += g.name;
    json += '"';
  }
  char buf[120];
  snprintf(buf, sizeof(buf), "],\"reason\":\"%s\",\"timeout_ms\":%u,\"sent\":%lu,\"failed\":%lu}",
           can_safety::reasonName(p.reason()), (unsigned)p.timeout(), (unsigned long)p.stats().sent,
           (unsigned long)p.stats().failed);
  json += buf;
}

}  // namespace network_json

// What the firmware knows about CAN beyond the node: its settings and the bus.
struct NetworkInfo {
  bool enabled = false;          // params.can
  uint8_t nodeId = 0;            // params.cannode
  const char *busState = "off";  // punder_can::Esp32TwaiBus::stateName
  const punder_can::BusStats *bus = nullptr;
  const CanUpdate *update = nullptr;  // firmware updates over CAN
  const punder_can::SafetyPublisher *safety = nullptr;  // the motion permit
  const can_routes::Route *routes = nullptr;  // kMaxRoutes of them: commands over CAN
  const CanBridges *bridges = nullptr;        // DroidCANBridge boards
  const CanBridgeSender *bridgeSender = nullptr;  // what Amidala sent them
  // WirelessCAN's settings (wireless_can_settings.h); never the key itself.
  struct Wireless {
    bool enabled = false;      // params.wcanenable
    uint8_t mode = 2;          // a wcan::Mode
    uint32_t net = 0;          // 0: unset
    bool keySet = false;
    bool wcb = false;          // params.wcbenable: on turns WirelessCAN off
    bool wcbRunning = false;   // joined WCB can't stop until a restart
    // What's running (wireless_can_plan.h and WirelessCan), filled by the
    // firmware; plain values, so this file needs no radio library.
    const char *state = "off";  // off, running, recovering, failed
    const char *hold = "";      // why it isn't running: wcan::holdText()
    const char *error = "";     // why begin() failed, when state is failed
    uint8_t mac[6] = {0};       // the MAC ESP-NOW sends from; all 0: unknown
    bool haveStats = false;     // the counters and peers below are filled
    uint32_t toAir = 0, fromAir = 0, txFailed = 0, rejected = 0, dropped = 0, refused = 0, loopSuspect = 0;
    uint32_t stackFree = 0;     // the task's least free stack (bytes)
    struct Peer {
      uint8_t mac[6];
      const char *role;         // gateway, node, monitor, or "" before it says
      uint8_t node;             // its DroneCAN node ID, 0 if none yet
      int8_t rssi;
      bool online;
      uint16_t heardMs;         // since it was last heard (65535: long ago)
      uint32_t lost;            // packets missed (sequence gaps)
    };
    static constexpr uint8_t kMaxPeers = 6;
    uint8_t peerCount = 0;
    Peer peers[kMaxPeers] = {};
  } wireless;
};

namespace network_json {

inline void appendUpdate(String &json, const CanUpdate &u) {
  const punder_can::Updater &up = u.updater();
  char buf[200];
  snprintf(buf, sizeof(buf),
           ",\"update\":{\"busy\":%s,\"state\":\"%s\",\"result\":\"%s\",\"target\":%u,\"sent\":%lu,\"size\":%lu,"
           "\"handed_off\":%s,\"refusal\":\"",
           u.busy() ? "true" : "false", punder_can::Updater::stateName(up.state()),
           punder_can::Updater::resultName(up.result()), (unsigned)up.target(), (unsigned long)up.sent(),
           (unsigned long)up.size(), up.handedOff() ? "true" : "false");
  json += buf;
  json_text::appendEscaped(json, up.refusal());
  json += "\",\"image\":";
  const StagedImage &img = u.image();
  if (!img.ready()) {
    json += "null}";
    return;
  }
  const punder_can::AppDescriptor &d = img.descriptor();
  char board[punder_can::AppDescriptor::kBoardLen + 1];
  memcpy(board, d.board, punder_can::AppDescriptor::kBoardLen);
  board[punder_can::AppDescriptor::kBoardLen] = 0;
  json += "{\"board\":\"";
  json_text::appendEscaped(json, board);
  snprintf(buf, sizeof(buf), "\",\"hw\":\"%u.%u-%u.%u\",\"sw\":\"%u.%u.%u\",\"vcs\":\"%08lx\",\"size\":%lu}}",
           (unsigned)d.hwMajor, (unsigned)d.hwMinorMin, (unsigned)d.hwMajor, (unsigned)d.hwMinorMax,
           (unsigned)d.swMajor, (unsigned)d.swMinor, (unsigned)d.swPatch, (unsigned long)d.vcsCommit,
           (unsigned long)img.size());
  json += buf;
}

inline void appendBridge(String &json, const CanBridges &bridges, const CanBridges::Bridge &b,
                         const CanBridgeSender *sender = nullptr) {
  json += ",\"bridge\":{\"info\":\"";
  json += CanBridges::infoName(b.info);
  json += '"';
  if (b.info == CanBridges::Info::kKnown) {
    json += ",\"label\":\"";
    json_text::appendEscaped(json, b.label);
    char buf[140], profile[16];
    snprintf(buf, sizeof(buf),
             "\",\"profile\":\"%s\",\"profile_id\":%u,\"baud\":%lu,\"format\":\"%s\",\"host\":%u,\"shares\":%u",
             CanBridges::profileName(b.profile, profile, sizeof(profile)), (unsigned)b.profile, (unsigned long)b.baud, CanBridges::formatName(b.format),
             (unsigned)b.host, (unsigned)bridges.sharesLabel(b));
    json += buf;
    if (sender) {
      CanBridgeSender::Stats st = sender->stats(b.id);
      snprintf(buf, sizeof(buf), ",\"amidala\":{\"claimed\":%s,\"sent\":%lu,\"bytes\":%lu,\"refused\":%lu,\"received\":%lu}",
               sender->claimed(b.id) ? "true" : "false", (unsigned long)st.sent, (unsigned long)st.bytes,
               (unsigned long)st.refused, (unsigned long)st.received);
      json += buf;
    }
  }
  json += '}';
}

}  // namespace network_json

inline String buildNetworkJsonUnavailable() { return String("{\"available\":false}"); }

inline String buildNetworkJson(const punder_can::Node &node, const NetworkInfo &info) {
  using namespace network_json;
  String json;
  // Sized for the nodes heard, not the table (48 rows on Amidala).
  size_t heard = 0;
  for (uint8_t i = 0; i < node.nodeCapacity(); i++)
    if (node.nodeAt(i).id) heard++;
  json.reserve(256 + heard * 300);
  char buf[256];
  snprintf(buf, sizeof(buf), "{\"available\":true,\"enabled\":%s,\"node\":%u,\"self\":{\"state\":\"%s\",\"id\":%u},",
           info.enabled ? "true" : "false", (unsigned)info.nodeId, nodeStateName(node.state()),
           (unsigned)node.nodeId());
  json += buf;
  json += "\"bus\":{\"state\":\"";
  json_text::appendEscaped(json, info.busState ? info.busState : "off");
  json += "\"";
  if (info.bus) {
    const punder_can::BusStats &s = *info.bus;
    snprintf(buf, sizeof(buf),
             ",\"tx\":%lu,\"rx\":%lu,\"tx_failed\":%lu,\"bus_off\":%lu,\"tec\":%lu,\"rec\":%lu",
             (unsigned long)s.txFrames, (unsigned long)s.rxFrames, (unsigned long)s.txFailed,
             (unsigned long)s.busOff, (unsigned long)s.tec, (unsigned long)s.rec);
    json += buf;
  }
  json += "},\"nodes\":[";
  bool first = true;
  // In ID order, so the list doesn't reshuffle as slots are reused.
  for (unsigned id = 1; id <= 127; id++) {
    const punder_can::NodeInfo *n = node.find((uint8_t)id);
    if (!n) continue;
    if (!first) json += ',';
    first = false;
    snprintf(buf, sizeof(buf),
             "{\"id\":%u,\"online\":%s,\"health\":\"%s\",\"mode\":\"%s\",\"uptime_s\":%lu,\"info\":\"%s\"",
             (unsigned)n->id, n->online ? "true" : "false", healthName(n->health), modeName(n->mode),
             (unsigned long)n->uptimeS, infoName(n->info));
    json += buf;
    if (n->info == punder_can::NodeInfo::Info::kKnown || n->refreshing) {
      json += ",\"name\":\"";
      json_text::appendEscaped(json, n->name);
      snprintf(buf, sizeof(buf), "\",\"sw\":\"%u.%u\",\"vcs\":\"%08lx\",\"hw\":\"%u.%u\"", (unsigned)n->swMajor,
               (unsigned)n->swMinor, (unsigned long)n->vcsCommit, (unsigned)n->hwMajor, (unsigned)n->hwMinor);
      json += buf;
    }
    if (info.update) json += info.update->fits(*n) ? ",\"fits\":true" : ",\"fits\":false";
    if (info.bridges)
      if (const CanBridges::Bridge *b = info.bridges->bridge(n->id)) appendBridge(json, *info.bridges, *b, info.bridgeSender);
    json += '}';
  }
  json += ']';
  if (info.update) appendUpdate(json, *info.update);
  if (info.safety) appendSafety(json, *info.safety);
  if (info.routes) {
    // Every slot, in order, so the page edits canroute<N> by position.
    json += ",\"routes\":[";
    for (uint8_t i = 0; i < can_routes::kMaxRoutes; i++) {
      char route[24];
      can_routes::formatRoute(info.routes[i], route, sizeof(route));
      if (i) json += ',';
      json += '"';
      json += route;  // parsed: no quotes or backslashes
      json += '"';
    }
    json += ']';
  }
  {
    const NetworkInfo::Wireless &w = info.wireless;
    char net[11];
    wcan::formatNetworkId(w.net, net);
    snprintf(buf, sizeof(buf),
             ",\"wireless\":{\"enabled\":%s,\"mode\":\"%s\",\"net\":\"%s\",\"key_set\":%s,\"wcb\":%s,\"wcb_running\":%s",
             w.enabled ? "true" : "false", wcan::modeName((wcan::Mode)w.mode), net, w.keySet ? "true" : "false",
             w.wcb ? "true" : "false", w.wcbRunning ? "true" : "false");
    json += buf;
    json += ",\"state\":\"";
    json += w.state;
    json += "\",\"hold\":\"";
    json += w.hold;
    json += "\",\"error\":\"";
    json += w.error;
    json += '"';
    bool anyMac = false;
    for (uint8_t b : w.mac) anyMac = anyMac || b;
    if (anyMac) {
      snprintf(buf, sizeof(buf), ",\"mac\":\"%02X:%02X:%02X:%02X:%02X:%02X\"", w.mac[0], w.mac[1], w.mac[2],
               w.mac[3], w.mac[4], w.mac[5]);
      json += buf;
    }
    if (w.haveStats) {
      snprintf(buf, sizeof(buf),
               ",\"stats\":{\"to_air\":%lu,\"from_air\":%lu,\"tx_failed\":%lu,\"rejected\":%lu,\"dropped\":%lu,"
               "\"refused\":%lu,\"loop_suspect\":%lu,\"stack_free\":%lu}",
               (unsigned long)w.toAir, (unsigned long)w.fromAir, (unsigned long)w.txFailed,
               (unsigned long)w.rejected, (unsigned long)w.dropped, (unsigned long)w.refused,
               (unsigned long)w.loopSuspect, (unsigned long)w.stackFree);
      json += buf;
      json += ",\"peers\":[";
      uint8_t n = w.peerCount < NetworkInfo::Wireless::kMaxPeers ? w.peerCount : NetworkInfo::Wireless::kMaxPeers;
      for (uint8_t i = 0; i < n; i++) {
        const NetworkInfo::Wireless::Peer &p = w.peers[i];
        snprintf(buf, sizeof(buf),
                 "%s{\"mac\":\"%02X:%02X:%02X:%02X:%02X:%02X\",\"role\":\"%s\",\"node\":%u,\"rssi\":%d,"
                 "\"online\":%s,\"heard_ms\":%u,\"lost\":%lu}",
                 i ? "," : "", p.mac[0], p.mac[1], p.mac[2], p.mac[3], p.mac[4], p.mac[5], p.role ? p.role : "",
                 (unsigned)p.node, (int)p.rssi, p.online ? "true" : "false", (unsigned)p.heardMs,
                 (unsigned long)p.lost);
        json += buf;
      }
      json += ']';
    }
    json += '}';
  }
  json += '}';
  return json;
}
