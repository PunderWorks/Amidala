// motor_guard.h
// Making the motors stop when Amidala goes quiet: a hung loop, a crash on
// the way to the watchdog's restart (loop_watchdog.h), or a motor
// controller that lost its settings when its power went off.
//
//   - FreezeGuard: a timer outside loop() asks it whether loop() has stalled.
//     When it has, the timer sets the PWM motor outputs to their stop pulse,
//     once per stall. A PWM output otherwise keeps sending the last pulse for
//     as long as the chip runs.
//   - TimeoutRefresh: when to send a serial motor controller its "stop if
//     nothing arrives" timeout again. Sabertooth and RoboClaw forget it when
//     they power off, so one that powered up after Amidala, or came back
//     after a power stop, would otherwise run without it.
//
// Pure and Arduino-free, so it's covered natively (test/test_motor_guard).
#pragma once

#include <stdint.h>

namespace motor_guard {

// How long loop() may go without a pass before the PWM outputs stop.
constexpr uint32_t kFreezeTimeoutMs = 1000;
// How often to send a serial controller its timeout again.
constexpr uint32_t kTimeoutRefreshMs = 2000;
// The timeout sent to Sabertooth/SyRen (the value Reeltwo's setup() sends)
// and to RoboClaw.
constexpr uint16_t kControllerTimeoutMs = 950;

// Reeltwo drives servo-style PWM at 50 Hz (a 20 ms period); a motor channel
// stops at the midpoint of its pulse range, where moveTo(0.5) puts it.
constexpr uint32_t kServoPeriodUs = 20000;
inline uint16_t stopPulseUs(uint16_t startUs, uint16_t endUs) {
  return (uint16_t)(((uint32_t)startUs + endUs) / 2);
}
// The LEDC duty for a pulse width at a resolution of `bits`.
inline uint32_t pulseToDuty(uint32_t pulseUs, uint8_t bits, uint32_t periodUs = kServoPeriodUs) {
  return (uint32_t)(((uint64_t)pulseUs << bits) / periodUs);
}

// alive() runs on the loop task; check() runs on a timer task. Each field is
// written by one side only, and 32-bit stores are atomic on the ESP32.
class FreezeGuard {
public:
  explicit FreezeGuard(uint32_t timeoutMs = kFreezeTimeoutMs) : fTimeoutMs(timeoutMs) {}

  // Each loop() pass. Returns how long loop() had stalled if check() acted
  // on that stall (so the loop can log it), or 0.
  uint32_t alive(uint32_t nowMs) {
    uint32_t stalled = 0;
    if (fArmed && fTrippedFor == fLastAliveMs) stalled = nowMs - fLastAliveMs;
    fLastAliveMs = nowMs;
    fArmed = true;
    return stalled;
  }

  // From the timer: true once per stall, when the outputs should stop.
  bool check(uint32_t nowMs) {
    if (!fArmed) return false;  // loop() hasn't run yet
    const uint32_t last = fLastAliveMs;
    if (nowMs - last <= fTimeoutMs) return false;
    if (fTrippedFor == last) return false;  // already acted on this stall
    fTrippedFor = last;
    return true;
  }

private:
  uint32_t fTimeoutMs;
  volatile uint32_t fLastAliveMs = 0;
  volatile uint32_t fTrippedFor = UINT32_MAX;
  volatile bool fArmed = false;
};

// When to send a controller's timeout setting. The first send happens at
// once. A controller that never acknowledges it (old RoboClaw firmware
// without the command) isn't asked again; one that acknowledged it once is
// asked on schedule even while it doesn't answer, so it gets the setting
// back when its power returns.
class TimeoutRefresh {
public:
  explicit TimeoutRefresh(uint32_t intervalMs = kTimeoutRefreshMs) : fIntervalMs(intervalMs) {}

  bool due(uint32_t nowMs) const {
    if (!fSupported) return false;
    return !fSentOnce || nowMs - fLastSentMs >= fIntervalMs;
  }

  // After a send. `acked` is false when the controller didn't confirm it;
  // pass true for controllers that never answer (Sabertooth).
  void sent(uint32_t nowMs, bool acked) {
    if (!fSentOnce && !acked && !fEverAcked) fSupported = false;
    if (acked) fEverAcked = true;
    fSentOnce = true;
    fLastSentMs = nowMs;
  }

  // False once a controller turned the first request down.
  bool supported() const { return fSupported; }

private:
  uint32_t fIntervalMs;
  uint32_t fLastSentMs = 0;
  bool fSentOnce = false;
  bool fEverAcked = false;
  bool fSupported = true;
};

}  // namespace motor_guard
