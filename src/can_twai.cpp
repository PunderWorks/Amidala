// can_twai.cpp -- see include/can_twai.h.
#include "can_twai.h"

#if AMIDALA_HAS_CAN

#include <driver/twai.h>
#include <string.h>
#include "pin_config.h"

bool TwaiCanBus::begin() {
  if (fState != State::kOff && fState != State::kFailed) return true;
  twai_general_config_t g = TWAI_GENERAL_CONFIG_DEFAULT((gpio_num_t)CAN_TX_PIN, (gpio_num_t)CAN_RX_PIN,
                                                        TWAI_MODE_NORMAL);
  g.tx_queue_len = 32;
  g.rx_queue_len = 64;
  twai_timing_config_t t = TWAI_TIMING_CONFIG_1MBITS();
  twai_filter_config_t f = TWAI_FILTER_CONFIG_ACCEPT_ALL();
  if (twai_driver_install(&g, &t, &f) != ESP_OK) {
    fState = State::kFailed;
    return false;
  }
  if (twai_start() != ESP_OK) {
    twai_driver_uninstall();
    fState = State::kFailed;
    return false;
  }
  fState = State::kRunning;
  return true;
}

void TwaiCanBus::end() {
  if (fState == State::kRunning || fState == State::kRecovering) {
    twai_stop();
    twai_driver_uninstall();
  }
  fState = State::kOff;
}

bool TwaiCanBus::send(const CanardCANFrame &frame) {
  if (fState != State::kRunning) return false;
  twai_message_t m;
  memset(&m, 0, sizeof(m));
  m.extd = 1;
  m.identifier = frame.id & CANARD_CAN_EXT_ID_MASK;
  m.data_length_code = frame.data_len;
  memcpy(m.data, frame.data, frame.data_len);
  return twai_transmit(&m, 0) == ESP_OK;
}

bool TwaiCanBus::receive(CanardCANFrame *frame) {
  if (fState != State::kRunning) return false;
  twai_message_t m;
  while (twai_receive(&m, 0) == ESP_OK) {
    if (!m.extd || m.rtr || m.data_length_code > 8) continue;  // not DroneCAN
    memset(frame, 0, sizeof(*frame));
    frame->id = m.identifier | CANARD_CAN_FRAME_EFF;
    frame->data_len = m.data_length_code;
    memcpy(frame->data, m.data, m.data_length_code);
    return true;
  }
  return false;
}

void TwaiCanBus::service() {
  if (fState != State::kRunning && fState != State::kRecovering) return;
  twai_status_info_t s;
  if (twai_get_status_info(&s) != ESP_OK) return;
  if (s.state == TWAI_STATE_BUS_OFF) {
    twai_initiate_recovery();
    fState = State::kRecovering;
  } else if (s.state == TWAI_STATE_STOPPED && fState == State::kRecovering) {
    if (twai_start() == ESP_OK) fState = State::kRunning;  // recovery done
  }
}

#endif  // AMIDALA_HAS_CAN
