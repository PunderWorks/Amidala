// button_actions.h
// Data types for button and gesture action mappings in Amidala Firmware.
//
// ButtonAction  — what happens when a button is pressed or a gesture fires.
// GestureAction — a (Gesture, ButtonAction) pair stored in config.
// SerialString  — a short string sent to the primary serial port (SERIAL / Serial0).
//
// Depends on: Gesture (core.h), Print (Arduino / arduino_mock.h)
// In embedded builds hcr.h is included before this header and supplies the
// HCR constants. The #ifndef guards below provide fallbacks for native tests.

#pragma once

#include "core/core.h"

// ---- HCR emotion / level constants (fallbacks for non-embedded builds) ------

#ifndef HAPPY
#define HAPPY    0
#define SAD      1
#define MAD      2
#define SCARED   3
#define OVERLOAD 4
#endif

#ifndef EMOTE_MODERATE
#define EMOTE_MODERATE 0
#define EMOTE_STRONG   1
#endif

// ---- ButtonAction -----------------------------------------------------------

// Sound names that kPlayNative actions play, kept in params.soundRefs
// (button_sound.h): a name doesn't fit in an action. Identical names share a
// slot, so this many different sounds across every button and gesture.
static const uint8_t kSoundRefSlots = 64;
// "folder/name" with a NUL: SoundLibrary's 31 + 1 + 47 + 1.
static const uint8_t kSoundRefLen = 80;

// CAPI board commands that kCapiCmd actions send, kept in params.capiCmdRefs
// (button_capi.h): identical (board, cmd) pairs share a slot.
static const uint8_t kCapiCmdSlots = 64;
static const uint8_t kCapiBoardLen = 8;   // board id (up to 6 chars + NUL)
static const uint8_t kCapiCmdLen = 64;    // command text (kMaxCommandLength = 63 + NUL)
struct CapiCmdRef {
  char board[kCapiBoardLen];
  char cmd[kCapiCmdLen];
};

// Sequence names that kRunSequence actions play, kept in params.seqRefs
// (button_sequence.h): identical names share a slot.
static const uint8_t kSeqRefSlots = 64;
static const uint8_t kSeqRefLen = 36;  // sequence name (up to 35 chars + NUL)

// Servo/group targets that kServoToggle actions toggle open/closed, kept in
// params.servoToggleRefs (button_servo_toggle.h): identical targets share a slot.
static const uint8_t kServoToggleSlots = 32;
static const uint8_t kServoToggleTargetLen = 32;  // e.g. "g:Pie Panels" or "c:DOME:0"
struct ServoToggleRef {
  char target[kServoToggleTargetLen];
};

// Open/Close sequence pairs that kSeqToggle actions alternate between, kept in
// params.seqToggleRefs (button_seq_toggle.h): identical pairs share a slot.
static const uint8_t kSeqToggleSlots = 32;
struct SeqToggleRef {
  char openName[kSeqRefLen];
  char closeName[kSeqRefLen];
};

// CAPI AXIS v1 command specs that kAxisCmd actions send, kept in
// params.axisCmdRefs (button_axis.h): identical specs share a slot.
static const uint8_t kAxisCmdSlots = 32;
static const uint8_t kAxisCmdSpecLen = 40;
struct AxisCmdRef {
  char spec[kAxisCmdSpecLen];
};

// CAPI LIGHT v1 command specs that kLightCmd actions send, kept in
// params.lightCmdRefs (button_light.h): identical specs share a slot.
static const uint8_t kLightCmdSlots = 32;
static const uint8_t kLightCmdSpecLen = 40;
struct LightCmdRef {
  char spec[kLightCmdSpecLen];
};

struct ButtonAction {
  enum {
    kNone      = 0,
    kSound     = 1,
    // 2 (kServo) and 3 (kDigitalOut) are retired: never run, parsed as kNone.
    kI2CCmd    = 4,
    kSerialStr = 5,
    kI2CStr    = 6,
    kHCREmote  = 7,  // Trigger an HCR emotion (emotion, level)
    kHCRMuse   = 8,  // Toggle muse (random sounds) on/off: HCR or native (native_muse.h)
    kDomeCmd   = 9,  // Dome drive command (subcmd, arg)
    kVolumeStep = 10,   // Step volume up/down by params.snipsVolumeStep (dir, target)
    kThrottleStep = 11, // Step drive speed cap up/down by params.snipsThrottleStep (dir)
    kEstop     = 12,  // E-stop, or resume if already e-stopped (no args)
    kMotorsToggle = 13,     // Switch foot and dome motors off/on together (no args)
    kDriveMotorsToggle = 14, // Switch only the foot motors off/on (no args)
    kDomeMotorToggle = 15,  // Switch only the dome motor off/on (no args)
    kDriveMode = 16,        // Next drive mode (choice 0) or mode 1-3 (drive_modes.h)
    kPlaySound = 17,        // Play a sound or a WAV (button_sound.h): play.code
    kCapiCmd = 18,          // Send a CAPI board command (button_capi.h): capi.slot
    kRunSequence = 19,      // Run a saved timeline sequence (button_sequence.h): seq.slot
    kMuteToggle = 20,       // Toggle audio mute on/off (no args)
    kServoToggle = 21,      // Toggle a servo or named servo group 0%/100% (button_servo_toggle.h)
    kSeqToggle = 22,        // Toggle between an open and close sequence pair (button_seq_toggle.h)
    kAxisCmd = 23,          // Send a CAPI AXIS v1 command (button_axis.h)
    kLightCmd = 24          // Send a CAPI LIGHT v1 command (button_light.h)
  };

  // kPlaySound's source, in play.code's top two bits (button_sound.h).
  enum PlaySource {
    kPlayNative = 0,  // the sound library; the low bits are a params.soundRefs slot
    kPlayHcrA   = 1,  // an HCR WAV on channel A; the low bits are its number
    kPlayHcrB   = 2   // the same on channel B
  };

  // Sub-commands for kDomeCmd.  Stored in dome.subcmd.
  enum DomeCmdType {
    kDomeRand      = 0,  // Toggle random wander mode
    kDomeStop      = 1,  // Emergency stop
    kDomeFront     = 2,  // Go to front (0°)
    kDomeHome      = 3,  // Re-run homing sweep
    kDomeCalibrate = 4,  // Run 10-revolution calibration
    kDomeGotoAbs   = 5,  // Go to absolute angle (arg = degrees, 0–255)
    kDomeRelPos    = 6,  // Relative move +N degrees (arg = N)
    kDomeRelNeg    = 7,  // Relative move -N degrees (arg = N)
    kDomeAbsStick  = 8   // Toggle absolute-stick mode (joystick angle = dome heading)
  };

  uint8_t action;
  union {
    struct {
      uint8_t soundbank;
      uint8_t sound;
    } sound;
    struct {
      uint8_t target;
      uint8_t cmd;
    } i2ccmd;
    struct {
      uint8_t unused1;
      uint8_t unused2;
    } serial;
    struct {
      uint8_t target;   // I2C address; string looked up by serialid
    } i2cstr;
    struct {
      uint8_t emotion;   // HAPPY=0, SAD=1, MAD=2, SCARED=3, OVERLOAD=4
      uint8_t level;     // EMOTE_MODERATE=0, EMOTE_STRONG=1
    } emote;
    struct {
      uint8_t subcmd;    // DomeCmdType
      uint8_t arg;       // Angle (0–255°) for kDomeGotoAbs; delta for kDomeRelPos/kDomeRelNeg
    } dome;
    struct {
      uint8_t dir;       // 0 = down, 1 = up
      uint8_t target;    // 0 = plain (params.volumewheel), 1 = alt (params.altvolumewheel)
    } volstep;
    struct {
      uint8_t dir;       // 0 = down, 1 = up
    } throttlestep;
    struct {
      uint8_t choice;    // 0 = next mode, 1-3 = that mode
    } drivemode;
    struct {
      uint16_t code;     // source << 14 | number (button_sound.h)
    } play;
    struct {
      uint8_t slot;      // index into params.capiCmdRefs (button_capi.h)
    } capi;
    struct {
      uint8_t slot;      // index into params.seqRefs (button_sequence.h)
    } seq;
    struct {
      uint8_t slot;      // index into params.servoToggleRefs (button_servo_toggle.h)
    } servotoggle;
    struct {
      uint8_t slot;      // index into params.seqToggleRefs (button_seq_toggle.h)
    } seqtoggle;
    struct {
      uint8_t slot;      // index into params.axisCmdRefs (button_axis.h)
    } axiscmd;
    struct {
      uint8_t slot;      // index into params.lightCmdRefs (button_light.h)
    } lightcmd;
  };
  // Stable ID of the serial string to send.  0 = none.
  // For kSerialStr: the string to send (primary ref).
  // For kI2CStr: the string to send via I2C to i2cstr.target.
  // For all other actions: optional side-effect string fired alongside the action.
  uint16_t serialid;

  void printDescription(Print *stream) {
    switch (action) {
    case kNone:
      break;
    case kSound:
      stream->print(F("Sound Bank #"));
      stream->print(sound.soundbank);
      if (sound.sound != 0) {
        stream->print(F(","));
        stream->print(sound.sound);
      }
      break;
    case kI2CCmd:
      stream->print(F("i2c Dest #"));
      stream->print(i2ccmd.target);
      stream->print(F(", Cmd="));
      stream->print(i2ccmd.cmd);
      break;
    case kSerialStr:
      stream->print(F("Serial Str #"));
      stream->print(serialid);
      break;
    case kI2CStr:
      stream->print(F("Aux I2C Str #"));
      stream->print(serialid);
      stream->print(F(", Dest "));
      stream->print(i2cstr.target);
      break;
    case kHCREmote:
      stream->print(F("HCR "));
      switch (emote.emotion) {
        case HAPPY:    stream->print(F("Happy"));    break;
        case SAD:      stream->print(F("Sad"));      break;
        case MAD:      stream->print(F("Mad"));      break;
        case SCARED:   stream->print(F("Scared"));   break;
        case OVERLOAD: stream->print(F("Overload")); break;
        default:       stream->print(emote.emotion); break;
      }
      if (emote.emotion != OVERLOAD)
        stream->print(emote.level ? F(" Strong") : F(" Moderate"));
      break;
    case kHCRMuse:
      stream->print(F("Muse Toggle"));
      break;
    case kDomeCmd:
      stream->print(F("Dome: "));
      switch (dome.subcmd) {
        case kDomeRand:      stream->print(F("Random Mode"));            break;
        case kDomeStop:      stream->print(F("Stop"));                   break;
        case kDomeFront:     stream->print(F("Front"));                  break;
        case kDomeHome:      stream->print(F("Home"));                   break;
        case kDomeCalibrate: stream->print(F("Calibrate"));              break;
        case kDomeGotoAbs:   stream->print(F("Goto "));
                             stream->print(dome.arg);
                             stream->print(F("\xb0")); break;
        case kDomeRelPos:    stream->print(F("Relative +"));
                             stream->print(dome.arg);
                             stream->print(F("\xb0")); break;
        case kDomeRelNeg:    stream->print(F("Relative -"));
                             stream->print(dome.arg);
                             stream->print(F("\xb0")); break;
        case kDomeAbsStick:  stream->print(F("Absolute-Stick Toggle"));   break;
        default:             stream->print(dome.subcmd);                 break;
      }
      break;
    case kVolumeStep:
      stream->print(volstep.target ? F("Alt Volume ") : F("Volume "));
      stream->print(volstep.dir ? F("Up") : F("Down"));
      break;
    case kThrottleStep:
      stream->print(F("Drive Throttle "));
      stream->print(throttlestep.dir ? F("Up") : F("Down"));
      break;
    case kEstop:
      stream->print(F("E-stop / Resume"));
      break;
    case kMotorsToggle:
      stream->print(F("All Motors On/Off"));
      break;
    case kDriveMotorsToggle:
      stream->print(F("Foot Motors On/Off"));
      break;
    case kDomeMotorToggle:
      stream->print(F("Dome Motor On/Off"));
      break;
    case kMuteToggle:
      stream->print(F("Toggle Mute"));
      break;
    case kDriveMode:
      if (drivemode.choice == 0) {
        stream->print(F("Next Drive Mode"));
      } else {
        stream->print(F("Drive Mode "));
        stream->print(drivemode.choice);
      }
      break;
    case kPlaySound:
      // The sound's name lives in params.soundRefs, out of reach here.
      if ((play.code >> 14) == kPlayNative) {
        stream->print(F("Play Sound (slot "));
        stream->print(play.code & 0x3FFF);
        stream->print(F(")"));
      } else {
        stream->print(F("Play HCR WAV #"));
        stream->print(play.code & 0x3FFF);
        stream->print((play.code >> 14) == kPlayHcrB ? F(" on B") : F(" on A"));
      }
      break;
    case kCapiCmd:
      stream->print(F("Board Cmd #"));
      stream->print(capi.slot);
      break;
    case kRunSequence:
      stream->print(F("Run Sequence (slot "));
      stream->print(seq.slot);
      stream->print(F(")"));
      break;
    case kServoToggle:
      stream->print(F("Toggle Servo (slot "));
      stream->print(servotoggle.slot);
      stream->print(F(")"));
      break;
    case kSeqToggle:
      stream->print(F("Toggle Sequence Pair (slot "));
      stream->print(seqtoggle.slot);
      stream->print(F(")"));
      break;
    }
    if (action != kSerialStr && action != kI2CStr && serialid != 0) {
      stream->print(F(", Serial #"));
      stream->print(serialid);
    }
    stream->println();
  }
};

// ---- GestureAction ----------------------------------------------------------

struct GestureAction {
  Gesture gesture;
  ButtonAction action;

  void printDescription(Print *stream) {
    char buf[MAX_GESTURE_LENGTH + 1];
    if (!gesture.isEmpty()) {
      stream->print(gesture.getGestureString(buf));
      stream->print(F(": "));
      action.printDescription(stream);
    }
  }
};

// ---- SerialString -----------------------------------------------------------

struct SerialString {
  uint16_t id;    // stable unique ID (assigned at creation; never changes)
  char name[32];  // human-readable label (e.g. "Leia Sequence")
  char str[100];  // serial string to send (e.g. ":LD00")
};
