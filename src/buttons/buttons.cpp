#include "core/controller.h"
#include "buttons/button_names.h"
#include "buttons/button_capi.h"
#include "buttons/button_seq_toggle.h"
#include "buttons/button_sequence.h"
#include "buttons/button_axis.h"
#include "buttons/button_light.h"
#include "buttons/button_servo_toggle.h"

static int findSerialStringById(AmidalaParameters &params, uint16_t id) {
  if (id == 0) return -1;
  for (int i = 0; i < (int)params.serialcount; i++) {
    if (params.Str[i].id == id) return i;
  }
  return -1;
}

static void triggerSerialString(AmidalaController *ctrl, uint16_t serialId, const char *tag) {
  AmidalaParameters &params = ctrl->params;
  int idx = findSerialStringById(params, serialId);
  if (idx < 0) return;
  DEBUG_PRINT(tag);
  DEBUG_PRINTLN(params.Str[idx].str);
  ctrl->sendSerialString(params.Str[idx].str);
  ctrl->noteCommandSent(params.Str[idx].name);
  if (!params.isSstrUtility(idx + 1))
    ctrl->fSequences.start(params.Str[idx].name, millis());
}

void AmidalaConsole::process(ButtonAction &button) {
  AmidalaParameters &params = fController->params;
  switch (button.action) {
  case button.kSound:
    DEBUG_PRINT("PLAY SOUND BANK ");
    DEBUG_PRINT(button.sound.soundbank);
    DEBUG_PRINT(" # ");
    DEBUG_PRINTLN(button.sound.sound);
    if (button.sound.sound != 0) {
      fController->fAudio.playSound(button.sound.soundbank, button.sound.sound);
    } else {
      fController->fAudio.playSound(button.sound.soundbank);
    }
    break;
  case button.kPlaySound:
    fController->fAudio.playButtonSound(button);
    break;
  case button.kI2CCmd:
    DEBUG_PRINT("I2C CMD addr=");
    DEBUG_PRINT(button.i2ccmd.target);
    DEBUG_PRINT(" cmd=");
    DEBUG_PRINTLN(button.i2ccmd.cmd);
    sendI2CCmd(button.i2ccmd.target, button.i2ccmd.cmd);
    break;
  case button.kI2CStr: {
    int idx = findSerialStringById(params, button.serialid);
    if (idx >= 0) {
      const char *str = params.Str[idx].str;
      DEBUG_PRINT("I2C STR addr=");
      DEBUG_PRINT(button.i2cstr.target);
      DEBUG_PRINT(" str=");
      DEBUG_PRINTLN(str);
      sendI2CStr(button.i2cstr.target, str);
    }
    break;
  }
  case button.kSerialStr:
    triggerSerialString(fController, button.serialid, "SERIAL: ");
    break;
  case button.kCapiCmd: {
    const CapiCmdRef *r = button_capi::ref(params, button);
    if (r) {
      DEBUG_PRINT("CAPI CMD: ");
      DEBUG_PRINTLN(r->cmd);
      fController->sendSerialString(r->cmd);
      fController->noteCommandSent(r->cmd);
      fController->fSequences.start(r->cmd, millis());
    }
    break;
  }
  case button.kHCREmote:
    fController->fAudio.playEmote(button.emote.emotion, button.emote.level);
    break;
  case button.kHCRMuse:
    fController->fAudio.toggleMuse();
    break;
  case button.kDomeCmd:
    fController->processDomeCmd(button.dome.subcmd, button.dome.arg);
    break;
  case button.kVolumeStep:
    fController->stepVolume(button.volstep.dir, button.volstep.target);
    break;
  case button.kThrottleStep:
    fController->stepDriveSpeed(button.throttlestep.dir);
    break;
  case button.kDriveMode:
    fController->selectDriveMode(button.drivemode.choice);
    print(F("Drive mode: "));
    println(fController->params.driveModes[fController->currentDriveMode()].name);
    break;
  case button.kRunSequence: {
    const char *name = button_sequence::ref(params, button);
    if (name) fController->startSequence(name);
    break;
  }
  case button.kServoToggle: {
    const char *target = button_servo_toggle::ref(params, button);
    if (target) fController->toggleServoTarget(button.servotoggle.slot, target);
    break;
  }
  case button.kSeqToggle: {
    const SeqToggleRef *pair = button_seq_toggle::ref(params, button);
    if (pair) fController->toggleSequencePair(button.seqtoggle.slot, *pair);
    break;
  }
  case button.kAxisCmd: {
    const char *spec = button_axis::ref(params, button);
    if (spec) fController->runAxisButton(button.axiscmd.slot, spec);
    break;
  }
  case button.kLightCmd: {
    const char *spec = button_light::ref(params, button);
    if (spec) fController->runLightButton(button.lightcmd.slot, spec);
    break;
  }
  case button.kEstop:
    println(fController->isEstopActive() ? "RESUME (button)" : "! EMERGENCY STOP (button)");
    fController->toggleEstop();
    break;
  case button.kMotorsToggle:
    fController->toggleMotors();
    println(fController->areMotorsDisabled() ? "MOTORS OFF (button)" : "MOTORS ON (button)");
    break;
  case button.kDriveMotorsToggle:
    fController->toggleDriveMotors();
    println(fController->areDriveMotorsDisabled() ? "FOOT MOTORS OFF (button)" : "FOOT MOTORS ON (button)");
    break;
  case button.kDomeMotorToggle:
    fController->toggleDomeMotor();
    println(fController->isDomeMotorDisabled() ? "DOME MOTOR OFF (button)" : "DOME MOTOR ON (button)");
    break;
  case button.kMuteToggle:
    fController->toggleMute();
    println("MUTE TOGGLE (button)");
    break;
  }
  // Play ack emote for non-audio actions when ackon is enabled (a sound
  // would only talk over it)
  if (button.action != ButtonAction::kNone &&
      button.action != ButtonAction::kHCREmote &&
      button.action != ButtonAction::kHCRMuse &&
      button.action != ButtonAction::kMuteToggle &&
      button.action != ButtonAction::kPlaySound &&
      button.action != ButtonAction::kRunSequence &&
      button.action != ButtonAction::kSeqToggle) {
    fController->fAudio.playAck();
  }
  // Side-effect serial string (only for actions where serialid is not already the primary ref)
  if (button.action != ButtonAction::kSerialStr &&
      button.action != ButtonAction::kI2CStr &&
      button.serialid != 0) {
    triggerSerialString(fController, button.serialid, "SERIAL (side-effect): ");
  }
}

void AmidalaConsole::processGesture(const char *gesture) {
  AmidalaParameters &params = fController->params;
  print("GESTURE: ");
  println(gesture);
  for (unsigned i = 0; i < params.getGestureCount(); i++) {
    if (params.G[i].gesture.matches(gesture, params.autocorrect)) {
      process(params.G[i].action);
    }
  }
}

void AmidalaConsole::processButtonLayer(unsigned num, const char *label,
                                        ButtonAction *actions) {
  AmidalaParameters &params = fController->params;
  // Name the button the way the Controllers page does (issue #227), which
  // depends on the active controllertype.
  char name[48];
  print(label);
  println(ButtonNames::label(params.controllertype, num, name, sizeof(name)));
  if (num >= 1 && num <= params.getButtonCount())
    process(actions[num - 1]);
}

void AmidalaConsole::processButton(unsigned num) {
  processButtonLayer(num, "Processing Button ", fController->params.B);
}

void AmidalaConsole::processLongButton(unsigned num) {
  processButtonLayer(num, "Processing Long Button ", fController->params.LB);
}

void AmidalaConsole::processAltButton(unsigned num) {
  processButtonLayer(num, "Processing Alt Button ", fController->params.AB);
}

void AmidalaConsole::processDoubleButton(unsigned num) {
  processButtonLayer(num, "Processing Double Button ", fController->params.DB);
}
