// WirelessCAN monitor mode: the frames heard over the air, as Serial Monitor
// lines. Plain C++ with no radio library, so it's tested natively
// (test_wcan_monitor_log); AmidalaController::pollCan() copies each
// wireless_can::ReceivedFrame into a HeardFrame.
//
// A busy bus carries hundreds of frames a second and the Serial Monitor keeps
// 256 lines, so MonitorThrottle shows at most a few a second and counts the
// rest, for one "not shown" line per second.
#pragma once

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

namespace wcan {

struct HeardFrame {
  uint32_t id = 0;
  bool extended = false;
  bool remote = false;
  uint8_t dlc = 0;  // the data length (the requested length, for a remote frame)
  uint8_t data[8] = {0};
  uint8_t peerNode = 0;        // the board it came through: its node ID, 0 if not yet known
  uint8_t peerMacTail[2] = {0, 0};  // and its MAC's last two bytes, shown when the node isn't
  int8_t rssi = 0;
};

// "AIR n42 -58dBm 1A2B3C4D [8] 01 02 03 04 05 06 07 08"; a standard ID is 3
// digits, a remote frame shows "R" instead of data, and a board whose node
// isn't known yet shows "?01:C4" (its MAC's tail). Always terminated; returns
// the length written (truncated to fit `n`).
inline size_t formatHeard(const HeardFrame &f, char *out, size_t n) {
  if (!out || !n) return 0;
  char from[8];
  if (f.peerNode) snprintf(from, sizeof from, "n%u", (unsigned)f.peerNode);
  else snprintf(from, sizeof from, "?%02X:%02X", f.peerMacTail[0], f.peerMacTail[1]);
  int len = snprintf(out, n, f.extended ? "AIR %s %ddBm %08lX [%u]" : "AIR %s %ddBm %03lX [%u]", from,
                     (int)f.rssi, (unsigned long)f.id, (unsigned)f.dlc);
  if (len < 0) {
    out[0] = '\0';
    return 0;
  }
  size_t at = (size_t)len < n ? (size_t)len : n - 1;
  if (f.remote) {
    if (at + 2 < n) at += (size_t)snprintf(out + at, n - at, " R");
    return at;
  }
  uint8_t bytes = f.dlc > 8 ? 8 : f.dlc;
  for (uint8_t i = 0; i < bytes && at + 3 < n; i++) at += (size_t)snprintf(out + at, n - at, " %02X", f.data[i]);
  return at;
}

// At most `perSecond` lines in each one-second window; the rest are counted
// and handed back once the window ends. Rollover-safe (millis() wraps).
class MonitorThrottle {
public:
  explicit MonitorThrottle(uint16_t perSecond = 20) : perSecond_(perSecond) {}

  // Whether to show a frame heard now.
  bool allow(uint32_t nowMs) {
    roll(nowMs);
    if (shown_ < perSecond_) {
      shown_++;
      return true;
    }
    skipped_++;
    return false;
  }
  // Ends the window once a second has passed, even with no frames; call it
  // every loop so the "not shown" count comes out on time.
  void roll(uint32_t nowMs) {
    if (started_ && (uint32_t)(nowMs - windowStart_) < kWindowMs) return;
    pending_ += skipped_;
    skipped_ = 0;
    shown_ = 0;
    windowStart_ = nowMs;
    started_ = true;
  }
  // The frames not shown in windows that have ended, once; 0 if none.
  uint32_t takeNotShown() {
    uint32_t n = pending_;
    pending_ = 0;
    return n;
  }
  // Forgets everything (the air stopped).
  void reset() {
    started_ = false;
    shown_ = 0;
    skipped_ = 0;
    pending_ = 0;
  }

private:
  static constexpr uint32_t kWindowMs = 1000;
  uint16_t perSecond_;
  bool started_ = false;
  uint32_t windowStart_ = 0;
  uint16_t shown_ = 0;
  uint32_t skipped_ = 0;
  uint32_t pending_ = 0;
};

}  // namespace wcan
