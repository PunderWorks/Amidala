// board.h
// Which Amidala board this firmware is built for. Set by the PlatformIO
// environment (-DAMIDALA_BOARD=2 in env:esp32s3-v2); unset means V1.
//
// The board decides the GPIO map (pin_config.h) and the reassignable pin
// pool (pin_assignment.h). Everything else is a runtime setting. Kept in its
// own header, free of Arduino and pin macros, so both of those headers and
// the native tests can include it.
//
//   V1: the V1.x shield on an ESP32-S3 DevKitC-1 N16R8 (PCB/v1.x).
//   V2: the integrated V2 board (PCB/v2.x).
//   V2 Lite: AMIDALA_BOARD=2 plus AMIDALA_V2_LITE=1 (env:esp32s3-v2lite).
//       The same GPIO map as V2 (PCB/v2.x-lite), but GP1-GP3, I2C, the SPI
//       header and the audio DAC aren't fitted: its pin pool has no GP
//       headers, and Amidala's own audio player is compiled out (HCR only).

#pragma once

#define AMIDALA_BOARD_V1 1
#define AMIDALA_BOARD_V2 2

#ifndef AMIDALA_BOARD
#define AMIDALA_BOARD AMIDALA_BOARD_V1
#endif

#ifndef AMIDALA_V2_LITE
#define AMIDALA_V2_LITE 0
#endif
#if AMIDALA_V2_LITE && AMIDALA_BOARD != AMIDALA_BOARD_V2
#error "AMIDALA_V2_LITE is a V2 variant: build it with AMIDALA_BOARD=2"
#endif

// BOARD_NAME: what the UI calls this build's board.
#if AMIDALA_BOARD == AMIDALA_BOARD_V1
#define BOARD_NAME "V1"
#elif AMIDALA_V2_LITE
#define BOARD_NAME "V2 Lite"
#else
#define BOARD_NAME "V2"
#endif

// The silkscreen names of the serial headers. MAIN is UART0, the fixed WCB /
// main serial out; UART1 (the RoboClaw by default) and UART2 (the extra port)
// are the reassignable two. V2's silkscreen counts from 1, so each name is one
// up from V1's, in the same order. The TAGs are the short names the Serial
// Monitor puts on each port's lines ("S1: ...").
#if AMIDALA_BOARD == AMIDALA_BOARD_V1
#define MAIN_SERIAL_LABEL   "Serial 0"
#define MAIN_SERIAL_TAG     "S0"
#define UART1_SERIAL_LABEL  "Serial 1"
#define UART1_SERIAL_TAG    "S1"
#define UART2_SERIAL_LABEL  "Serial 2"
#define UART2_SERIAL_TAG    "S2"
#elif AMIDALA_BOARD == AMIDALA_BOARD_V2
#define MAIN_SERIAL_LABEL   "Serial 1"
#define MAIN_SERIAL_TAG     "S1"
#define UART1_SERIAL_LABEL  "Serial 2"
#define UART1_SERIAL_TAG    "S2"
#define UART2_SERIAL_LABEL  "Serial 3"
#define UART2_SERIAL_TAG    "S3"
#else
#error "AMIDALA_BOARD must be AMIDALA_BOARD_V1 (1) or AMIDALA_BOARD_V2 (2)"
#endif

// AMIDALA_HAS_CAN: the board has a CAN transceiver (V2 and later: a TCAN334
// on GPIO48/GPIO38). Everything CAN (the DroidPowerSense CAN link, the TWAI
// driver, libcanard) is compiled only when it's 1, and only env:esp32s3-v2
// links the DroneCAN library, so a V1 image carries none of it.
#if AMIDALA_BOARD >= AMIDALA_BOARD_V2
#define AMIDALA_HAS_CAN 1
#else
#define AMIDALA_HAS_CAN 0
#endif

// AMIDALA_HAS_NATIVE_AUDIO: the board has Amidala's own audio output (the
// PCM5102A DAC on the full V2). Everything for the native player (decoders,
// I2S, the SD sound library) is compiled only when it's 1. V1 and V2 Lite
// play sound through an HCR board only.
#if AMIDALA_BOARD == AMIDALA_BOARD_V2 && !AMIDALA_V2_LITE
#define AMIDALA_HAS_NATIVE_AUDIO 1
#else
#define AMIDALA_HAS_NATIVE_AUDIO 0
#endif

// The SD card's SPI clock. 4 MHz (the SD library's default) is plenty for
// config files, but the native player streams WAV at up to 176 KB/s while
// the XBee shares the bus, so boards with native audio run the card at
// 20 MHz. If the card won't start that fast (a slow card, long wires), the
// last tries fall back to 4 MHz so the config still loads.
#define SD_SPI_SAFE_HZ 4000000u
#if AMIDALA_HAS_NATIVE_AUDIO
#define SD_SPI_HZ 20000000u
#else
#define SD_SPI_HZ SD_SPI_SAFE_HZ
#endif
static constexpr int kSdInitAttempts = 5;
inline unsigned sdClockForAttempt(int attempt) {
  return attempt <= kSdInitAttempts - 2 ? SD_SPI_HZ : SD_SPI_SAFE_HZ;
}

// The hardware version in the app descriptor and DroneCAN's GetNodeInfo
// (major.minor), and the range of minors this build's image runs on. Amidala's
// own Wi-Fi update refuses an image whose range doesn't hold this board
// (ota_guard.h). V2 Lite has its own minors, so a V2 image and a V2 Lite
// image can't be swapped.
//   V1:      1.2 (the V1.2 shield), runs on 1.0-1.99
//   V2:      2.0, runs on 2.0-2.99
//   V2 Lite: 2.100, runs on 2.100-2.199
#if AMIDALA_BOARD == AMIDALA_BOARD_V1
#define AMIDALA_HW_MAJOR 1
#define AMIDALA_HW_MINOR 2
#define AMIDALA_HW_MINOR_MIN 0
#define AMIDALA_HW_MINOR_MAX 99
#elif AMIDALA_V2_LITE
#define AMIDALA_HW_MAJOR 2
#define AMIDALA_HW_MINOR 100
#define AMIDALA_HW_MINOR_MIN 100
#define AMIDALA_HW_MINOR_MAX 199
#else
#define AMIDALA_HW_MAJOR 2
#define AMIDALA_HW_MINOR 0
#define AMIDALA_HW_MINOR_MIN 0
#define AMIDALA_HW_MINOR_MAX 99
#endif

// The DroneCAN node name, and the board name in the app descriptor.
#define AMIDALA_NODE_NAME "com.punderworks.amidala"

