// motor_guard.cpp
// The firmware side of motor_guard.h: sending the serial motor controllers
// their timeout again, and a timer that sets the PWM motor outputs to their
// stop pulse when loop() stalls.
#include "core/controller.h"
#include "core/motor_guard.h"
#include "servos/servo_channels.h"

#include <esp_timer.h>

extern ServoDispatch& servoDispatch;

void AmidalaController::refreshMotorTimeouts(uint32_t nowMs) {
#if DRIVE_SYSTEM == DRIVE_SYSTEM_SABER
  if (fTankDrive && fDriveTimeout.due(nowMs)) {
    fTankDrive->setTimeout(motor_guard::kControllerTimeoutMs);
    fDriveTimeout.sent(nowMs, true);  // Sabertooth never answers
  }
#endif
#if DOME_DRIVE == DOME_DRIVE_SABER
  if (fDomeDrive && fDomeTimeout.due(nowMs)) {
    fDomeDrive->sendTimeout(motor_guard::kControllerTimeoutMs);
    fDomeTimeout.sent(nowMs, true);
  }
#elif DOME_DRIVE == DOME_DRIVE_ROBOCLAW
  if (fDomeDrive && fDomeTimeout.due(nowMs)) {
    bool acked = fDomeDrive->sendSerialTimeout(motor_guard::kControllerTimeoutMs / 1000.0f);
    fDomeTimeout.sent(nowMs, acked);
    if (!fDomeTimeout.supported()) {
      fConsole.println(F("Dome: the RoboClaw didn't accept a serial timeout; it won't stop by itself if Amidala goes quiet"));
    }
  }
#endif
  (void)nowMs;
}

// ---- The freeze timer -------------------------------------------------------

// The servoDispatch channels that drive motors over PWM: servo_channels.h's
// motor channels for this build, the same ones emergencyStop() and
// domeEmergencyStop() centre. The throttle channel isn't a motor; it's left
// alone.
#if DRIVE_SYSTEM == DRIVE_SYSTEM_PWM || DRIVE_SYSTEM == DRIVE_SYSTEM_ROBOTEQ_PWM || \
    DRIVE_SYSTEM == DRIVE_SYSTEM_ROBOTEQ_PWM_SERIAL
#define GUARD_DRIVE_PWM 1
#endif
#if DOME_DRIVE == DOME_DRIVE_PWM
#define GUARD_DOME_PWM 1
#endif

#if defined(GUARD_DRIVE_PWM) || defined(GUARD_DOME_PWM)
static uint8_t kMotorChannels[3];
static const size_t kMotorChannelCount =
    servo_channels::motorChannels(servo_channels::build(), kMotorChannels);

// Reeltwo's LEDC resolution for servo PWM (ServoDispatchDirect.h's
// DEFAULT_TIMER_WIDTH): 14 bits on the S3, 16 on the classic ESP32.
#if CONFIG_IDF_TARGET_ESP32
static constexpr uint8_t kServoPwmBits = 16;
#else
static constexpr uint8_t kServoPwmBits = 14;
#endif

// Written by the loop task, read by the timer only while the loop is
// stalled, so the two never touch it at the same time.
static struct { uint8_t pin; uint32_t duty; } sStopOutputs[3];
static motor_guard::FreezeGuard *sFreeze = nullptr;

void AmidalaController::captureStopOutputs() {
  for (size_t i = 0; i < kMotorChannelCount; i++) {
    const uint8_t ch = kMotorChannels[i];
    sStopOutputs[i].pin = servoDispatch.getPin(ch);
    sStopOutputs[i].duty = motor_guard::pulseToDuty(
        motor_guard::stopPulseUs(servoDispatch.getStart(ch), servoDispatch.getEnd(ch)), kServoPwmBits);
  }
}

static void freezeCheck(void *) {
  if (!sFreeze || !sFreeze->check(millis())) return;
  for (size_t i = 0; i < kMotorChannelCount; i++) {
    if (sStopOutputs[i].pin) ledcWrite(sStopOutputs[i].pin, sStopOutputs[i].duty);
  }
}

void AmidalaController::startMotorFreezeGuard() {
  captureStopOutputs();
  sFreeze = &fFreeze;
  esp_timer_create_args_t args = {};
  args.callback = freezeCheck;
  args.name = "motorfreeze";
  esp_timer_handle_t timer = nullptr;
  if (esp_timer_create(&args, &timer) == ESP_OK) {
    esp_timer_start_periodic(timer, 100 * 1000);  // every 100 ms
  } else {
    fConsole.println(F("Motors: couldn't start the freeze timer"));
  }
}

void AmidalaController::loopAlive(uint32_t nowMs) {
  // The pulse range can change at run time (servo settings): keep the stop
  // duties current while the loop is running.
  captureStopOutputs();
  if (uint32_t stalled = fFreeze.alive(nowMs)) {
    fConsole.print(F("Motors: the main loop stalled for "));
    fConsole.print(stalled);
    fConsole.println(F(" ms; the PWM motor outputs were set to stop"));
  }
}

#else  // no PWM motors: serial controllers have their own timeouts

void AmidalaController::captureStopOutputs() {}
void AmidalaController::startMotorFreezeGuard() {}
void AmidalaController::loopAlive(uint32_t) {}

#endif
