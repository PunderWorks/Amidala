// can_twai.h
// The ESP32-S3's CAN controller (TWAI) on the V2 board's CAN connector: a
// TCAN334 on CAN_TX_PIN/CAN_RX_PIN (pin_config.h), classic CAN 2.0B at
// 1 Mbit/s, the PunderWorks CAN bus standard. A thin adapter: it moves
// frames between the driver and the DroidPowerSense CAN link
// (dps_can_link.h), which holds all the logic. V2 and later only.
#pragma once

#include "board.h"

#if AMIDALA_HAS_CAN

#include <canard.h>
#include "dps_can_link.h"

class TwaiCanBus : public dps::CanTx {
public:
  enum class State : uint8_t { kOff, kRunning, kRecovering, kFailed };

  // Installs and starts the driver. False (and kFailed) if it won't.
  bool begin();
  // Stops and removes the driver.
  void end();
  // Non-blocking: false when the driver's transmit queue is full or the bus
  // isn't running.
  bool send(const CanardCANFrame &frame) override;
  // The next received extended data frame, without waiting.
  bool receive(CanardCANFrame *frame);
  // Restarts the controller after it goes bus-off. Call every loop.
  void service();

  State state() const { return fState; }
  static const char *stateName(State s) {
    switch (s) {
    case State::kRunning: return "running";
    case State::kRecovering: return "bus off, recovering";
    case State::kFailed: return "failed to start";
    default: return "off";
    }
  }

private:
  State fState = State::kOff;
};

#endif  // AMIDALA_HAS_CAN
