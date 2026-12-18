// version.h
// Firmware identity and communication-baud constants.
//
// Included by controller.h so every .cpp that pulls in the controller
// header automatically gets these definitions.  FIRMWARE_NAME, VERSION_NUM,
// BUILD_NUM, and BUILD_DATE are used by AmidalaConsole; RDH_BAUD_RATE is used
// by AmidalaController::setup() and the .ino entry point.

#pragma once

#include "core/board.h"

// Plain C string literals — usable in web_api.h and anywhere F() can't be used
// The version as numbers (the app descriptor and DroneCAN's GetNodeInfo carry
// them) and as text, built from them so the two can't disagree.
#define FIRMWARE_MAJOR     1
#define FIRMWARE_MINOR     4
#define FIRMWARE_PATCH     1
#define AMIDALA_STR_(x)    #x
#define AMIDALA_STR(x)     AMIDALA_STR_(x)
#define FIRMWARE_VERSION   AMIDALA_STR(FIRMWARE_MAJOR) "." AMIDALA_STR(FIRMWARE_MINOR) "." AMIDALA_STR(FIRMWARE_PATCH)
#if AMIDALA_BOARD == AMIDALA_BOARD_V2
#define BOARD_REV          "2.0"   // V2 and V2 Lite (see board.h BOARD_NAME)
#else
#define BOARD_REV          "1.2"
#endif
#define MCU_VARIANT        "ESP32-S3 N16R8"

// Flash-string versions for Arduino serial output (saves RAM)
#define FIRMWARE_NAME   F("Amidala")
#define VERSION_NUM     F(FIRMWARE_VERSION)
#define BUILD_NUM       F("1")
#define BUILD_DATE      F(__DATE__)

#define RDH_BAUD_RATE   9600
