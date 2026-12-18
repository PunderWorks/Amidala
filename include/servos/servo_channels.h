// servo_channels.h
// Which servo outputs (servoDispatch channels, 0-based; "Servo N" on the
// board is channel N-1) the drive and dome own in a build, so nothing else
// moves them:
//   - emergencyStop()/domeEmergencyStop() force only these to centre (a
//     serial drive or dome owns none, and a servo there is someone else's);
//   - motor_guard's freeze timer stops only the motor ones;
//   - an analog input bound to a servo leaves an owned channel alone;
//   - the Servos page names the owner, and sequences (P3.4) offer only the
//     free ones.
// The channels match AmidalaController::setup()'s TankDrive/DomeDrive
// constructors. Plain C++, tested for every DRIVE_SYSTEM and DOME_DRIVE in
// test/test_servo_channels.
#pragma once

#include <stdint.h>

#include "drive/drive_config.h"

namespace servo_channels {

enum class Owner : uint8_t { kFree, kDriveLeft, kDriveRight, kDriveThrottle, kDome };

constexpr int8_t kNone = -1;

struct Channels {
  int8_t driveLeft = kNone;
  int8_t driveRight = kNone;
  int8_t driveThrottle = kNone;  // a Roboteq's or PWM drive's throttle input, not a motor
  int8_t dome = kNone;
};

// The channels a drive system and dome drive take (0 for "none" either way).
inline Channels forBuild(int driveSystem, int domeDrive) {
  Channels c;
  switch (driveSystem) {
  case DRIVE_SYSTEM_PWM:
  case DRIVE_SYSTEM_ROBOTEQ_PWM:
    c.driveLeft = 1;
    c.driveRight = 0;
    c.driveThrottle = 2;
    break;
  case DRIVE_SYSTEM_ROBOTEQ_PWM_SERIAL:
    c.driveLeft = 1;
    c.driveRight = 0;
    c.driveThrottle = 4;
    break;
  default:  // Sabertooth, Roboteq serial: on a serial port, no servo channel
    break;
  }
  if (domeDrive == DOME_DRIVE_PWM) c.dome = 3;  // Sabertooth, RoboClaw: serial
  return c;
}

// This build's channels.
inline Channels build() {
#ifdef DRIVE_SYSTEM
  const int drive = DRIVE_SYSTEM;
#else
  const int drive = 0;
#endif
#ifdef DOME_DRIVE
  const int dome = DOME_DRIVE;
#else
  const int dome = 0;
#endif
  return forBuild(drive, dome);
}

inline Owner ownerOf(const Channels &c, int ch) {
  if (ch < 0) return Owner::kFree;
  if (ch == c.driveLeft) return Owner::kDriveLeft;
  if (ch == c.driveRight) return Owner::kDriveRight;
  if (ch == c.driveThrottle) return Owner::kDriveThrottle;
  if (ch == c.dome) return Owner::kDome;
  return Owner::kFree;
}

inline bool isFree(const Channels &c, int ch) { return ownerOf(c, ch) == Owner::kFree; }

// The Servos page's name for an owner ("" when free).
inline const char *label(Owner o) {
  switch (o) {
  case Owner::kDriveLeft: return "Drive left";
  case Owner::kDriveRight: return "Drive right";
  case Owner::kDriveThrottle: return "Drive throttle";
  case Owner::kDome: return "Dome";
  default: return "";
  }
}

// The channels that drive motors (not the throttle input): the ones a stop
// forces to centre. Writes them to out (room for 3) and returns how many.
inline uint8_t motorChannels(const Channels &c, uint8_t out[3]) {
  uint8_t n = 0;
  if (c.driveLeft != kNone) out[n++] = (uint8_t)c.driveLeft;
  if (c.driveRight != kNone) out[n++] = (uint8_t)c.driveRight;
  if (c.dome != kNone) out[n++] = (uint8_t)c.dome;
  return n;
}

}  // namespace servo_channels
