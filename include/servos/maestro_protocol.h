// maestro_protocol.h
// Pololu Maestro serial commands, in the Pololu protocol (issue #275).
//
// Source: Pololu's Maestro Servo Controller User's Guide (0J40):
//   5.c Serial Protocols  https://www.pololu.com/docs/0J40/5.c
//   5.e Serial Servo Commands  https://www.pololu.com/docs/0J40/5.e
//   5.f Serial Script Commands  https://www.pololu.com/docs/0J40/5.f
//
// A Pololu-protocol packet is 0xAA, the device number, the compact
// command byte with its top bit cleared, then the data bytes. Every data
// byte carries 7 bits; a 14-bit value goes low 7 bits first, then bits 7-13.
// Unlike the compact protocol, the device number lets several Maestros
// share one serial line, and its 0xAA start byte is the one a Maestro set to
// "UART, detect baud rate" learns the baud rate from. The Maestro's CRC
// option must be off: these packets carry no CRC byte.
//
// Pure and Arduino-free, so the bytes are checked in test/test_maestro.

#pragma once

#include <stddef.h>
#include <stdint.h>

namespace maestro {

constexpr uint8_t kStartByte = 0xAA;
constexpr uint8_t kDefaultDevice = 12;     // 5.c: "The default Device Number for the Maestro is 12"
constexpr uint8_t kMaxDevice = 127;        // 5.a: device number 0-127
constexpr uint8_t kMaxChannel = 23;        // the largest Maestro (Mini Maestro 24) has channels 0-23
constexpr uint8_t kMaxSubroutine = 127;    // a data byte
constexpr uint16_t kMax14Bit = 16383;      // targets, speeds and script parameters
constexpr uint8_t kMaxAcceleration = 255;  // 5.e: "a value from 0 to 255"
constexpr uint32_t kDefaultBaud = 9600;
constexpr uint32_t kMinBaud = 300;
constexpr uint32_t kMaxBaud = 200000;      // 5.b: "the Maestro's maximum baud rate of 200,000"

// Compact-protocol command bytes (5.e, 5.f). The Pololu protocol sends each
// with its top bit cleared.
enum Command : uint8_t {
  kSetTarget = 0x84,
  kSetSpeed = 0x87,
  kSetAcceleration = 0x89,
  kGoHome = 0xA2,
  kStopScript = 0xA4,
  kRestartScript = 0xA7,
  kRestartScriptWithParameter = 0xA8,
};

// The longest packet: 0xAA, device, command, three data bytes.
constexpr size_t kMaxPacket = 6;

struct Packet {
  uint8_t bytes[kMaxPacket];
  uint8_t len = 0;
};

namespace detail {
inline Packet start(uint8_t device, Command cmd) {
  Packet p;
  p.bytes[0] = kStartByte;
  p.bytes[1] = device & 0x7F;
  p.bytes[2] = (uint8_t)(cmd & 0x7F);
  p.len = 3;
  return p;
}
inline void add(Packet &p, uint8_t b) { p.bytes[p.len++] = b & 0x7F; }
inline void add14(Packet &p, uint16_t v) {
  add(p, (uint8_t)(v & 0x7F));
  add(p, (uint8_t)((v >> 7) & 0x7F));
}
inline Packet channelValue(uint8_t device, Command cmd, uint8_t channel, uint16_t value) {
  Packet p = start(device, cmd);
  add(p, channel);
  add14(p, value);
  return p;
}
}  // namespace detail

// target: quarter-microseconds (6000 = 1500 µs); 0 stops the pulses.
inline Packet setTarget(uint8_t device, uint8_t channel, uint16_t target) {
  return detail::channelValue(device, kSetTarget, channel, target);
}
// speed: (0.25 µs)/(10 ms); 0 is unlimited.
inline Packet setSpeed(uint8_t device, uint8_t channel, uint16_t speed) {
  return detail::channelValue(device, kSetSpeed, channel, speed);
}
// acceleration: 0-255, (0.25 µs)/(10 ms)/(80 ms); 0 is unlimited.
inline Packet setAcceleration(uint8_t device, uint8_t channel, uint8_t acceleration) {
  return detail::channelValue(device, kSetAcceleration, channel, acceleration);
}
inline Packet goHome(uint8_t device) { return detail::start(device, kGoHome); }
inline Packet stopScript(uint8_t device) { return detail::start(device, kStopScript); }
// Subroutines are numbered from 0, in the order the script defines them.
inline Packet restartScript(uint8_t device, uint8_t subroutine) {
  Packet p = detail::start(device, kRestartScript);
  detail::add(p, subroutine);
  return p;
}
// parameter: 0-16383, pushed onto the script's stack before it starts.
inline Packet restartScript(uint8_t device, uint8_t subroutine, uint16_t parameter) {
  Packet p = detail::start(device, kRestartScriptWithParameter);
  detail::add(p, subroutine);
  detail::add14(p, parameter);
  return p;
}

// A move: Set Speed then Set Target for one channel, back to back, as one
// buffer (a link that sends all of it or none, like a DroidCANBridge's).
// Returns the length, 2 * kMaxPacket at most.
constexpr size_t kMaxMove = 2 * kMaxPacket;
inline uint8_t moveBytes(uint8_t device, uint8_t channel, uint16_t target, uint16_t speed,
                         uint8_t out[kMaxMove]) {
  Packet a = setSpeed(device, channel, speed > kMax14Bit ? kMax14Bit : speed);
  Packet b = setTarget(device, channel, target > kMax14Bit ? kMax14Bit : target);
  uint8_t n = 0;
  for (uint8_t i = 0; i < a.len; i++) out[n++] = a.bytes[i];
  for (uint8_t i = 0; i < b.len; i++) out[n++] = b.bytes[i];
  return n;
}

}  // namespace maestro
