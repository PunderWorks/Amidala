// button_config_parse.h
// Pure C++ parsers for config.txt button (`b=`, `lb=`, `ab=`, `db=`) and
// gesture (`g=`) lines, shared by src/config.cpp and native unit tests.
#pragma once

#include <stdint.h>
#include <string.h>

#include "buttons/button_capi.h"
#include "buttons/button_seq_toggle.h"
#include "buttons/button_sequence.h"
#include "buttons/button_axis.h"
#include "buttons/button_light.h"
#include "buttons/button_servo_toggle.h"
#include "buttons/button_sound.h"
#include "config/params.h"

namespace button_config {

inline int minInt(int a, int b) { return a < b ? a : b; }
inline int maxInt(int a, int b) { return a > b ? a : b; }

// Parse the action fields after `<btn>,` (for buttons) or `<gesture>,` (for
// gestures). `typeArg` is the action type integer; `args` has `argcount`
// elements starting at `typeArg` (`args[0] == typeArg`). `restAfterType` is
// the raw substring immediately after `<type>,` (for string-valued actions).
inline void parseActionFields(AmidalaParameters &params, ButtonAction *b,
                              const uint16_t *args, uint8_t argcount,
                              const char *restAfterType) {
  memset(b, '\0', sizeof(*b));
  if (argcount < 1) return;
  uint16_t type = args[0];

  if (type == ButtonAction::kPlaySound) {
    button_sound::parse(params, *b, restAfterType ? restAfterType : "");
    return;
  }
  if (type == ButtonAction::kCapiCmd) {
    button_capi::parse(params, *b, restAfterType ? restAfterType : "");
    return;
  }
  if (type == ButtonAction::kRunSequence) {
    button_sequence::parse(params, *b, restAfterType ? restAfterType : "");
    return;
  }
  if (type == ButtonAction::kServoToggle) {
    button_servo_toggle::parse(params, *b, restAfterType ? restAfterType : "");
    return;
  }
  if (type == ButtonAction::kSeqToggle) {
    button_seq_toggle::parse(params, *b, restAfterType ? restAfterType : "");
    return;
  }
  if (type == ButtonAction::kAxisCmd) {
    button_axis::parse(params, *b, restAfterType ? restAfterType : "");
    return;
  }
  if (type == ButtonAction::kLightCmd) {
    button_light::parse(params, *b, restAfterType ? restAfterType : "");
    return;
  }

  b->action = (uint8_t)type;
  switch (type) {
    case ButtonAction::kSound:
      b->sound.soundbank = (uint8_t)maxInt(1, minInt((int)args[1], (int)params.sbcount));
      b->sound.sound = (argcount >= 3) ? (uint8_t)args[2] : 0;
      if (b->sound.soundbank > 0)
        b->sound.sound = (uint8_t)minInt((int)b->sound.sound, (int)params.SB[b->sound.soundbank - 1].numfiles);
      b->serialid = (argcount >= 4) ? args[3] : 0;
      break;
    // Retired action types 2 (kServo) and 3 (kDigitalOut): keep loading old
    // config.txt lines cleanly, treated as no action (kNone).
    case 2:
    case 3:
      memset(b, '\0', sizeof(*b));
      b->action = ButtonAction::kNone;
      break;
    case ButtonAction::kI2CCmd:
      b->i2ccmd.target = (uint8_t)minInt((int)args[1], 100);
      b->i2ccmd.cmd = (argcount >= 3) ? (uint8_t)args[2] : 0;
      b->serialid = (argcount >= 4) ? args[3] : 0;
      break;
    case ButtonAction::kSerialStr:
      b->serialid = args[1];
      break;
    case ButtonAction::kI2CStr:
      b->i2cstr.target = (uint8_t)minInt((int)args[1], 100);
      b->serialid = args[2];
      break;
    case ButtonAction::kHCREmote:
      b->emote.emotion = (uint8_t)minInt((int)args[1], 4);
      b->emote.level = (argcount >= 3) ? (uint8_t)minInt((int)args[2], 1) : 0;
      b->serialid = (argcount >= 4) ? args[3] : 0;
      break;
    case ButtonAction::kHCRMuse:
    case ButtonAction::kEstop:
    case ButtonAction::kMotorsToggle:
    case ButtonAction::kDriveMotorsToggle:
    case ButtonAction::kDomeMotorToggle:
    case ButtonAction::kMuteToggle:
      b->serialid = (argcount >= 2) ? args[1] : 0;
      break;
    case ButtonAction::kDomeCmd:
      b->dome.subcmd = (uint8_t)args[1];
      b->dome.arg = (argcount >= 3) ? (uint8_t)args[2] : 0;
      b->serialid = (argcount >= 4) ? args[3] : 0;
      break;
    case ButtonAction::kVolumeStep:
      b->volstep.dir = (uint8_t)args[1];
      b->volstep.target = (argcount >= 3) ? (uint8_t)args[2] : 0;
      b->serialid = (argcount >= 4) ? args[3] : 0;
      break;
    case ButtonAction::kThrottleStep:
      b->throttlestep.dir = (uint8_t)args[1];
      b->serialid = (argcount >= 3) ? args[2] : 0;
      break;
    case ButtonAction::kDriveMode:
      b->drivemode.choice = (argcount >= 2) ? (uint8_t)args[1] : 0;
      b->serialid = (argcount >= 3) ? args[2] : 0;
      break;
    default:
      b->action = ButtonAction::kNone;
      break;
  }
}

inline bool parseButtonLine(const char *cmd, AmidalaParameters &params, ButtonAction *arr) {
  uint16_t args[6] = {};
  uint8_t argcount = parseUintArgs(cmd, args, 6);
  if (argcount < 2 || args[0] < 1 || args[0] > params.getButtonCount()) return false;
  ButtonAction *b = &arr[args[0] - 1];
  const char *rest = strchr(cmd, ',');
  rest = rest ? strchr(rest + 1, ',') : nullptr;
  parseActionFields(params, b, args + 1, (uint8_t)(argcount - 1), rest ? rest + 1 : "");
  return true;
}

inline bool parseGestureLine(const char *cmd, AmidalaParameters &params) {
  char gesture[MAX_GESTURE_LENGTH + 1];
  char *gesture_end = &gesture[sizeof(gesture) - 1];
  char *gest = gesture;
  while (*cmd != ',' && *cmd != '\0') {
    if (gest <= gesture_end) {
      *gest++ = *cmd;
      *gest = '\0';
    }
    cmd++;
  }
  if (*cmd == ',') cmd++;
  unsigned gIdx = params.gcount < params.getGestureCount() ? params.gcount : (params.getGestureCount() - 1);
  GestureAction *g = &params.G[gIdx];
  g->gesture.setGesture(gesture);
  if (g->gesture.isEmpty()) return false;
  uint16_t args[5] = {};
  uint8_t argcount = parseUintArgs(cmd, args, 5);
  if (argcount < 1) return false;
  const char *rest = strchr(cmd, ',');
  parseActionFields(params, &g->action, args, argcount, rest ? rest + 1 : "");
  if (params.gcount < params.getGestureCount()) params.gcount++;
  return true;
}

}  // namespace button_config
