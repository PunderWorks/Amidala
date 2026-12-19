// snips_bindings_apply.cpp
// AmidalaController's side of the Snips analog bindings: turns the pure
// SnipsBindings::Outputs (include/snips_bindings.h) into drive/dome speed,
// dome position, servo moves, virtual button presses and percent commands.

#include "core/controller.h"
#include "buttons/button_dispatch.h"
#include "dome/dome_flick.h"
#include "controllers/snips_drive.h"
#include "servos/servo_channels.h"

// See src/servo.cpp: the base-class reference avoids pulling in
// ServoDispatchDirect.h's ISR handlers a second time.
extern ServoDispatch& servoDispatch;

namespace {

// goToAngle() is a RoboClaw command, so don't resend it for less than this
// change, or more often than this.
constexpr int kDomeStepDeg = 2;
constexpr uint32_t kDomeCommandMs = 100;

float effectiveScale(const float sides[2]) {
  float best = -1;
  for (int i = 0; i < 2; i++) {
    if (sides[i] > best) best = sides[i];
  }
  return best < 0 ? 1.0f : best;
}

void sendPercents(AmidalaController &ctrl, const SnipsBindings::Outputs &out) {
  for (int i = 0; i < out.percentCount; i++) {
    ctrl.sendSerialString(out.percents[i].command);
  }
}

void sendServoTargets(AmidalaController &ctrl, const SnipsBindings::Outputs &out, uint32_t nowMs) {
  for (int i = 0; i < out.servoTargetCount; i++) {
    const SnipsBindings::ServoTargetSend &t = out.servoTargets[i];
    if (t.kind == SnipsBindings::Target::kServoGroup) {
      ctrl.moveServoGroup(t.target, t.pct);
    } else if (t.kind == SnipsBindings::Target::kCapiServo) {
      char board[17];
      uint8_t idx = 0;
      if (!SnipsBindings::parseCapiServoTarget(t.target, board, sizeof(board), idx)) continue;
      capi_hub::Hub &hub = ctrl.capi();
      int bi = hub.find(board);
      if (bi >= 0) {
        const capi_servos::ServoItem *item = hub.servos((uint8_t)bi).findByIndex(idx);
        if (item && item->isManaged) continue;
      }
      hub.queueServoMove(board, idx, true, t.pct, false, 0, nowMs);
    }
  }
}

float wrapDegrees(float deg) {
  while (deg >= 360.0f) deg -= 360.0f;
  while (deg < 0.0f) deg += 360.0f;
  return deg;
}

}  // namespace

void AmidalaController::applySnipsBindings(uint8_t side, const Snips::UplinkPacket &pkt) {
  const uint32_t now = millis();
  SnipsBindings::Outputs out;
  fBindingEval.setFlickTuning(params.flicktop, params.flickfriction);
  fBindingEval.evaluate(side, pkt, now, params.sbind, &out, isAltHeld());

  fSideDriveScale[side] = out.driveScale;
  fSideDomeScale[side] = out.domeScale;
  applyBindingScales();

  if (out.hasDomeAngle) steerDomeTo(out.domeAngle, now);
  if (out.domeTurn != 0) {
#if DOME_DRIVE == DOME_DRIVE_ROBOCLAW
    // A rotation-rate binding turns the dome by as much as the controller
    // turned. Start from wherever the dome is now if it's been a while.
    if (!fBindingHeadingValid || now - fBindingHeadingLastMs > 1000) {
      fBindingHeading = fDomeDrive ? fDomeDrive->getCurrentDegrees() : 0;
      fBindingHeadingValid = true;
    }
    // Controller rates are + counterclockwise seen from above; goToAngle()
    // is + clockwise.
    fBindingHeading = wrapDegrees(fBindingHeading - out.domeTurn);
    steerDomeTo(fBindingHeading, now);
#endif
  }

  for (int i = 0; i < out.servoCount; i++) {
    const SnipsBindings::ServoMove &m = out.servos[i];
    // Never a channel the drive or dome owns (servo_channels.h).
    if (m.channel >= 1 && m.channel <= params.getServoCount() &&
        servo_channels::isFree(servo_channels::build(), m.channel - 1))
      servoDispatch.moveTo(m.channel - 1, m.pos);
  }

  for (int i = 0; i < out.buttonCount; i++) {
    const SnipsBindings::ButtonEvent &b = out.buttons[i];
    dispatchButtonPress(*this, b.num, b.up, b.longUp, params.altbtn, isAltHeld(),
                        params.mutebutton);
  }
  sendPercents(*this, out);
  sendServoTargets(*this, out, now);
}

void AmidalaController::snipsBindingChanging(int index) {
  if (index < 0 || index >= SnipsBindings::kMaxBindings) return;
  SnipsBindings::Outputs out;
  fBindingEval.releasePercent(index, &out);
  sendPercents(*this, out);  // with the command it was sending
  sendServoTargets(*this, out, millis());
}

void AmidalaController::applyDomeFlick() {
  // The left stick past the dome's deadband takes the dome back; e-stop,
  // the dome motor off or the left controller gone stop it too.
  if (abs(fSnipsLeft.stickXPercent) >= 20 || !fSnipsLeft.isConnected() ||
      !fMotorLock.allowsDomeEnable())
    fBindingEval.stopFlicks();
  fBindingEval.setFlickTuning(params.flicktop, params.flickfriction);
  float v = fBindingEval.flickSpeed(millis(), params.sbind);
  if (v == 0 && !fFlickDriving) return;
  // Coasting: the flick's speed as the stick, with the throttle boost for
  // speeds past the dome speed setting. Just stopped: the real stick, and
  // the boost off again (Snips never drives it, see snips_drive.h).
  fFlickDriving = v != 0;
  if (fFlickDriving) {
#if defined(DOME_DRIVE)
    float maxSpeed = fDomeDrive ? fDomeDrive->getMaxSpeed() : 1.0f;
#else
    float maxSpeed = 1.0f;
#endif
    DomeFlick::Stick s = DomeFlick::stickFor(v, maxSpeed);
    fDomeStick.x = SnipsDrive::rawForStick(s.x);
    fDomeStick.w2 = SnipsDrive::wheelForThrottle(s.throttle);
  } else {
    fDomeStick.x = SnipsDrive::rawForStick(SnipsDrive::stickXFromPercent(fSnipsLeft.stickXPercent));
    fDomeStick.w2 = SnipsDrive::kWheelOff;
  }
}

void AmidalaController::tickSnipsBindings() {
  uint32_t now = millis();
  SnipsBindings::Outputs out;
  fBindingEval.tick(now, params.sbind, &out);
  sendPercents(*this, out);
  sendServoTargets(*this, out, now);
}


void AmidalaController::snipsSideDisconnected(uint8_t side) {
  // A percent binding left open closes: the panels shouldn't stay open
  // with no one holding the trigger.
  SnipsBindings::Outputs out;
  fBindingEval.reset(side, params.sbind, &out);
  sendPercents(*this, out);
  sendServoTargets(*this, out, millis());
  // A bound accelerator or dome speed lets go: the droid shouldn't keep
  // moving at the last trigger position.
  if (fSideDriveScale[side] >= 0) fSideDriveScale[side] = 0;
  if (fSideDomeScale[side] >= 0) fSideDomeScale[side] = 0;
  applyBindingScales();
  fBindingHeadingValid = false;
}

void AmidalaController::clearSnipsBindingScales() {
  for (int i = 0; i < 2; i++) {
    fSideDriveScale[i] = -1;
    fSideDomeScale[i] = -1;
  }
  applyBindingScales();
}

void AmidalaController::applyBindingScales() {
  const float drive = effectiveScale(fSideDriveScale);
  if (drive != fDriveAccelScale) {
    fDriveAccelScale = drive;
    applyDriveSpeedPct();
  }
  const float dome = effectiveScale(fSideDomeScale);
  if (dome != fDomeAccelScale) {
    fDomeAccelScale = dome;
#if DOME_DRIVE == DOME_DRIVE_ROBOCLAW
    if (fDomeDrive) fDomeDrive->setMaxSpeedPct(float(params.domespeed) / 100.0f * dome);
#elif defined(DOME_DRIVE)
    if (fDomeDrive) fDomeDrive->setMaxSpeed(DOME_MAXIMUM_SPEED * dome);
#endif
  }
}

void AmidalaController::steerDomeTo(float degrees, uint32_t now) {
#if DOME_DRIVE == DOME_DRIVE_ROBOCLAW
  fBindingHeadingLastMs = now;
  if (!fDomeDrive || !fDomeDrive->isHomed() || !fDomeDrive->isCalibrated()) return;
  const int target = (int)wrapDegrees(degrees + 0.5f) % 360;
  if (fBindingHeadingSent >= 0) {
    int diff = abs(target - fBindingHeadingSent);
    if (diff > 180) diff = 360 - diff;
    if (diff < kDomeStepDeg || now - fBindingHeadingSentMs < kDomeCommandMs) return;
  }
  fDomeDrive->goToAngle(target);
  fBindingHeadingSent = target;
  fBindingHeadingSentMs = now;
#else
  // Only the RoboClaw dome drive knows where the dome is pointing.
  (void)degrees;
  (void)now;
#endif
}
