// controller_internal.h — private shared helpers across src/core/controller*.cpp
#pragma once

#include "core/controller.h"
#include "audio/sound_library_sd.h"
#if AMIDALA_HAS_CAN
#include <esp_mac.h>
#include "core/app_identity.h"
#include <capabilities/pundercan/exchange.h>
#endif
#include "controllers/snips_drive.h"
#include "console/debug.h"
#include "dome/dome_position_math.h"
#include "controllers/xbee_spi.h"
#include "controllers/bt_gamepad.h"
#include "config/config_file.h"
#include "console/debug_file_logger.h"
#include "console/monitor_buf.h"
#include "servos/servo_channels.h"
#include "servos/servos_json.h"
#include "console/monitor_drain.h"
#include <esp_heap_caps.h>
#include <esp_random.h>
#include <esp_system.h>
#include <new>
#include "core/reset_reason.h"

// Hardware globals defined in src/globals.cpp.
// ServoDispatch& avoids including ServoDispatchDirect.h here, which would
// pull in ServoDispatchPrivate.h and duplicate ISR definitions.
extern ServoDispatch& servoDispatch;

// ---------------------------------------------------------------------------
// Reassignable dome/drive serial ports (issue #147) -- see
// include/config/serial_assignment.h for the port-conflict validation this
// relies on. Only Serial1 and Serial2/AUX_SERIAL are ever reassignable;
// Serial0 (WCB/body-controller out) is fixed and handled separately.
// ---------------------------------------------------------------------------

inline HardwareSerial& resolveSerialPort(SerialPortId id) {
  return (id == SerialPortId::kSerial2) ? AUX_SERIAL : Serial1;
}

// Explicit pins required for both ports: ESP32-S3 UART1/UART2 have no
// hardware-fixed default pins and won't route to the right GPIOs without
// them (see pin_config.h's SERIAL1_*_PIN/AUX_SERIAL_*_PIN).
inline void beginSerialPort(SerialPortId id, uint32_t baud) {
  if (id == SerialPortId::kSerial2) {
    AUX_SERIAL.begin(baud, SERIAL_8N1, AUX_SERIAL_RX_PIN, AUX_SERIAL_TX_PIN);
  } else {
    Serial1.begin(baud, SERIAL_8N1, SERIAL1_RX_PIN, SERIAL1_TX_PIN);
  }
}

template <typename PortT, typename ChunkFn>
inline void drainBoundedSerial(PortT &port, ChunkFn onChunk) {
  char buf[64];
  // Bounded per loop, so a flood can't starve everything else.
  for (int round = 0; round < 8; round++) {
    int n = port.available();
    if (n <= 0) break;
    if (n > (int)sizeof(buf)) n = sizeof(buf);
    n = port.read((uint8_t *)buf, n);
    if (n <= 0) break;
    onChunk(buf, (size_t)n);
  }
}
