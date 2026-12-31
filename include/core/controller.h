#pragma once

///////////////////////////////////////////////////////////////////////////////
// AmidalaController class declaration.
//
// The constructor, setup(), animate(), emergencyStop(), and domeEmergencyStop()
// are declared here and defined in src/controller.cpp — they reference
// servoDispatch, which is a global defined in src/globals.cpp (accessed via
// extern declaration in controller.cpp).
///////////////////////////////////////////////////////////////////////////////

#include "drive/drive_config.h"
#include "core/step_value.h"
#include "drive/drive_speed.h"
#include "controllers/alt_hold.h"
#include "core/loop_stats.h"
#include "ReelTwo.h"
#include "console/debug_monitor_tee.h"  // must follow ReelTwo.h -- see its own header comment
// Needed unconditionally: globals.cpp/controller.cpp/servo.cpp reference the
// ServoDispatch base class for the physical PWM servo outputs regardless of
// DRIVE_SYSTEM. TankDrivePWM.h and TankDriveRoboteq.h happen to pull this in
// transitively, but TankDriveSabertooth.h (packet-serial, no PWM) does not —
// include it directly so DRIVE_SYSTEM_SABER builds don't lose it.
#include "ServoDispatch.h"
#if DRIVE_SYSTEM == DRIVE_SYSTEM_PWM
#include "drive/TankDrivePWM.h"
#endif
#if DRIVE_SYSTEM >= DRIVE_SYSTEM_ROBOTEQ_PWM &&                                \
    DRIVE_SYSTEM <= DRIVE_SYSTEM_ROBOTEQ_PWM_SERIAL
#include "drive/TankDriveRoboteq.h"
#endif
#if DRIVE_SYSTEM == DRIVE_SYSTEM_SABER
#include "drive/TankDriveSabertooth.h"
#endif
#if DOME_DRIVE == DOME_DRIVE_PWM
#include "drive/DomeDrivePWM.h"
#elif DOME_DRIVE == DOME_DRIVE_SABER
#include "drive/DomeDriveSabertooth.h"
// DomeDriveSabertooth keeps SabertoothDriver protected; this exposes the
// one call motor_guard needs, to send the serial timeout again.
class AmidalaDomeSabertooth : public DomeDriveSabertooth {
public:
  using DomeDriveSabertooth::DomeDriveSabertooth;
  void sendTimeout(int ms) { SabertoothDriver::setTimeout(ms); }
};
#elif DOME_DRIVE == DOME_DRIVE_ROBOCLAW
#include "dome/dome_drive_roboclaw.h"
#endif
#include "core/MedianSampleBuffer.h"
#include "core/motor_guard.h"
#include "core/stillness.h"
#include "core/DelayCall.h"
#include <Wire.h>
#include <hcr.h>
#include "audio/hcr_link_transport.h"
#include "core/core.h"
#include "buttons/button_axis.h"
#include "buttons/button_light.h"
#include "buttons/button_servo_toggle.h"
#include "buttons/button_seq_toggle.h"
#include "version.h"
#include "config/pin_config.h"
#include <EEPROM.h>
#include "controllers/ppm_decoder.h"
#include "core/i2c_utils.h"
#include "wcb/wcb_client_controller.h"
#include "capi/capi_hub.h"

// Forward-declare AmidalaController before the headers that use it as a pointer.
class AmidalaController;

// Firmware side of hcr_link.h: HCR lines go to the mesh via WCBClientController,
// wired bytes to UART0 (the same port HCRVocalizer itself writes to).
class HcrLinkSinkImpl : public HcrLinkSink {
public:
  // txLog: the controller's fSerialTxLog slot (set later by the web UI), taken
  // by reference so HCR TX lands in the monitor exactly like serial strings do.
  HcrLinkSinkImpl(WCBClientController &wcb, void (*&txLog)(const char *, bool))
      : fWCB(wcb), fTxLog(txLog) {}
  bool sendMesh(const char *line) override { return fWCB.broadcastHcr(line); }
  bool sendMeshToHost(const char *line) override { return fWCB.sendHcrToHost(line); }
  void writeSerial(const char *bytes) override {
    SERIAL.write((const uint8_t *)bytes, strlen(bytes));
  }
  void logTx(const char *text, bool viaMesh) override {
    if (fTxLog) fTxLog(text, viaMesh);
  }
  // Set by the controller on a board with CAN (hcrlink 2).
  void setBridge(bool (*send)(void *ctx, const char *frame), void *ctx) {
    fBridge = send;
    fBridgeCtx = ctx;
  }
  bool sendBridge(const char *frame) override { return fBridge && fBridge(fBridgeCtx, frame); }

private:
  WCBClientController &fWCB;
  void (*&fTxLog)(const char *, bool);
  bool (*fBridge)(void *ctx, const char *frame) = nullptr;
  void *fBridgeCtx = nullptr;
};

#include "buttons/button_actions.h"
#include "audio/audio.h"
#include "config/config.h"
#include "console/console.h"
#include "dome/rdh_serial.h"
#include "controllers/xbee_remote.h"
#include "core/motor_lock.h"
#include "drive/drive_center.h"
#include "power/power_system.h"
#include "power/dps_serial_link.h"
#include "power/power_recorder.h"
#include "core/board.h"
#if AMIDALA_HAS_CAN
#include "punder_can/esp32/esp32_twai_bus.h"
#include "wireless_can/esp32/wireless_can.h"
#include "can/wireless_can_plan.h"
#include "can/wcan_monitor_log.h"
#include "power/dps_can_link.h"
#include "can/can_update.h"
#include "can/can_safety.h"
#include "can/can_commands.h"
#include "can/can_routes.h"
#include "can/can_audio_server.h"
#include "can/can_bridges.h"
#include "can/can_bridge_sender.h"
#include "can/bridge_reply_monitor.h"
#include "punder_can/safety.h"
#include "punder_can/static_node.h"
#endif
#if AMIDALA_HAS_NATIVE_AUDIO
#include "audio/sound_library.h"
#endif
#include "console/recent_commands.h"
#include "controllers/snips_downlink.h"
#include "controllers/snips_remote.h"
#include "controllers/xbee_at_session.h"
#include "config/params.h"
#include "web/wifi_ap.h"

#include "console/serial_output.h"
#include "servos/maestro_command.h"
#include "console/amidala_command.h"
#include "capi/capi_routes.h"
#include "servos/servo_store.h"
#include "sequences/sequence_store.h"
#include "sequences/sequence_runner.h"

class AmidalaController : public SetupEvent, public AnimatedEvent {
public:
  // Defined in src/controller.cpp — initialiser list references
  // servoDispatch (extern declared in that translation unit).
  AmidalaController();

  inline void processGesture(const char *gesture) {
    fConsole.processGesture(gesture);
  }

  inline void processButton(unsigned num) { fConsole.processButton(num); }

  inline void processLongButton(unsigned num) {
    fConsole.processLongButton(num);
  }

  inline void processAltButton(unsigned num) { fConsole.processAltButton(num); }

  inline void processDoubleButton(unsigned num) { fConsole.processDoubleButton(num); }

  // Called on button_up for normal (non-alt, non-long) presses.
  // If a double-press action is configured for this button, starts/completes
  // detection; otherwise fires the single-press immediately with no delay.
  inline void noteButtonUp(unsigned num) {
    if (num < 1 || num > params.getButtonCount()) return;
    unsigned idx = num - 1;
    uint16_t timeout = params.dbtimeout;
    if (params.DB[idx].action == ButtonAction::kNone || timeout == 0) {
      fConsole.processButton(num);
      return;
    }
    uint32_t now = millis();
    if (fDblPressActive[idx] && now - fDblPressTime[idx] <= timeout) {
      fDblPressActive[idx] = false;
      fConsole.processDoubleButton(num);
    } else {
      fDblPressActive[idx] = true;
      fDblPressTime[idx] = now;
    }
  }

  // Called every animate() frame to fire pending single-presses after timeout.
  inline void checkDoublePressPending() {
    uint16_t timeout = params.dbtimeout;
    if (timeout == 0) return;
    uint32_t now = millis();
    for (unsigned i = 0; i < params.getButtonCount(); i++) {
      if (fDblPressActive[i] && now - fDblPressTime[i] > timeout) {
        fDblPressActive[i] = false;
        fConsole.processButton(i + 1);
      }
    }
  }

  // Alt is held while any controller holds it (see alt_hold.h).
  inline bool isAltHeld() const { return fAltHold.held(); }
  inline void setAltHeld(AltSource src, bool held) { fAltHold.set(src, held); }

  inline void setVolumeNoResponse(unsigned volume) {
    fAudio.setVolumeNoResponse(volume);
  }
  inline void setAltVolumeNoResponse(unsigned volume) {
    fAudio.setAltVolumeNoResponse(volume);
  }

  // ButtonAction::kVolumeStep handler (issue #204 phase 2) -- target 0 =
  // plain (routes via params.volumewheel), 1 = alt (params.altvolumewheel,
  // falling through to params.volumewheel when altvolumewheel==0 -- must
  // match AmidalaAudio::setAltVolumeNoResponse()'s own fallthrough exactly,
  // or this reads back the wrong channel's current value before stepping
  // it). "Alt" isn't a second value space -- see
  // AmidalaAudio::getEffectiveVolume() -- so this just reads back whichever
  // channel that wheel selector currently points at, steps it, and writes
  // it back through the same routing.
  inline void stepVolume(uint8_t dir, uint8_t target) {
    uint8_t wheel = (target && params.altvolumewheel != 0) ? params.altvolumewheel
                                                            : params.volumewheel;
    uint8_t current = fAudio.getEffectiveVolume(wheel);
    uint8_t next = stepValue(current, params.snipsVolumeStep, dir != 0);
    if (target) setAltVolumeNoResponse(next);
    else setVolumeNoResponse(next);
  }

  // Applies the current drive speed cap (fDriveSpeed, a percentage of
  // MAXIMUM_SPEED) to fTankDrive -- the single formula shared by setup()
  // (boot-time), this class's stepDriveSpeed() (live button adjustment), and
  // the binding/controller-type changes that re-apply it, so a future change
  // to the formula (clamping, a non-linear curve, etc.) can't land on only
  // one call site.
  //
  // The drive mode's top speed (drive_modes.h) multiplies the cap.
  //
  // fDriveAccelScale (0..1) is a Snips drive-accelerator binding's share of
  // that cap (see snips_bindings.h); 1 with none.
  //
  // Roboteq PWM builds also have a throttle pin (SERVO3, Reeltwo's
  // TankDriveRoboteq throttle channel) and don't scale the drive commands
  // themselves: the cap goes out on that pin for the Roboteq's speed script
  // (SnipsVariableSpeedControl.mbs) to apply. With useThrottle on, Reeltwo
  // sends the drive stick's analog trigger there instead -- the pocket
  // remote's wheel or a gamepad's trigger. Snips' analog triggers are kept
  // out of the drive stick on purpose (snips_drive.h pins it at 0; they're
  // bindable actions instead), so for Snips the pin carries this cap, which
  // the step buttons change. Applied live, so a controllertype change takes
  // effect without a reboot. The accelerator binding is left out there: the
  // pin sets the Roboteq's top speed, and a trigger shouldn't move that.
  inline void applyDriveSpeedPct() {
#ifdef DRIVE_SYSTEM
    if (fTankDrive) {
#if DRIVE_SYSTEM == DRIVE_SYSTEM_ROBOTEQ_PWM || DRIVE_SYSTEM == DRIVE_SYSTEM_ROBOTEQ_PWM_SERIAL
      fTankDrive->setUseThrottle(params.controllertype != CONTROLLER_TYPE_SNIPS);
      fTankDrive->setMaxSpeed(MAXIMUM_SPEED * driveModeFraction());
#else
      fTankDrive->setMaxSpeed(MAXIMUM_SPEED * driveModeFraction() * fDriveAccelScale);
#endif
    }
#endif
  }

  // ButtonAction::kThrottleStep handler (issue #204 phase 2). Drive-only --
  // there is no dome throttle. Steps only the current cap (fDriveSpeed),
  // never params.driveSpeedPct, the configured boot value: every boot starts
  // from the boot value however far the buttons moved it. fTankDrive's
  // actual fSpeedModifier (see Reeltwo's TankDrive::setMaxSpeed()) has no
  // live getter of its own, so fDriveSpeed is the single source of truth for
  // both applying and echoing the current value.
  inline void stepDriveSpeed(uint8_t dir) {
    fDriveSpeed.step(params.snipsThrottleStep, dir != 0);
    applyDriveSpeedPct();
  }

  // Drive modes (drive_modes.h). The current one starts from
  // params.driveModeBoot every boot; mode buttons (ButtonAction::kDriveMode)
  // move it. Applies the mode's top speed and smoothing to fTankDrive.
  uint8_t currentDriveMode() const { return fDriveMode; }  // 0-based
  void applyDriveMode() {
#ifdef DRIVE_SYSTEM
    if (!fTankDrive) return;
    drive_modes::Ramp r = drive_modes::rampFor(params.driveModes[fDriveMode]);
    fTankDrive->setThrottleAccelerationScale(r.throttleUp);
    fTankDrive->setThrottleDecelerationScale(r.throttleDown);
    fTankDrive->setTurnAccelerationScale(r.turnUp);
    fTankDrive->setTurnDecelerationScale(r.turnDown);
    fTankDrive->setScaling(r.scaling);
#endif
    applyDriveSpeedPct();
  }
  // choice 0 steps to the next mode, 1-3 picks one.
  void selectDriveMode(uint8_t choice) {
    fDriveMode = drive_modes::select(choice, fDriveMode);
    applyDriveMode();
  }

  // The drive speed cap in effect right now (percentage of MAXIMUM_SPEED):
  // the boot value as stepped by the speed buttons since boot. Reported to
  // Snips controllers and the web UI.
  uint8_t currentDriveSpeedPct() const { return fDriveSpeed.currentPct(); }

  inline void toggleMute() { fAudio.toggleMute(); }

  // E-stop: the web UI's E-STOP, the OTA upload's automatic one, or a
  // ButtonAction::kEstop button. Stops and disables the drive and dome,
  // broadcasts the estopstr= commands, and blocks re-enabling (see
  // motor_lock.h) until resume(). The lag-based safety stop and
  // controller-disconnect stops also call emergencyStop() but recover on
  // their own, so they don't count. Reported to Snips controllers' status
  // screens.
  void estop() {
    fMotorLock.setEstop(true);
#if AMIDALA_HAS_CAN
    fCanBridgeSender.setEstop(true);  // drops text still waiting for a bridge
#endif
    stopSequence(sequence_runner::StopReason::kEstop);
    emergencyStop();
    domeEmergencyStop();
    capi().broadcastSysStop();
    for (uint8_t i = 0; i < params.estopCmdCount; i++)
      sendSerialString(params.EstopCmds[i].str);
#if AMIDALA_HAS_CAN
    // At once, not at the next loop: a caller may block the loop next (the
    // Wi-Fi firmware upload does).
    updateCanSafety();
#endif
  }

  // Clears the e-stop and any power stop (a DroidPowerSense low battery or
  // cutoff, see power_safety_policy.h), broadcasts the resumestr= commands,
  // and re-enables the drive and dome, except whichever is also switched off.
  void resume() {
    fMotorLock.setEstop(false);
    fMotorLock.clearPowerStop();
    fPower.resume();
    enableController();
    enableDomeController();
    for (uint8_t i = 0; i < params.resumeCmdCount; i++)
      sendSerialString(params.ResumeCmds[i].str);
  }

  // A power stop counts as stopped too, so the same button resumes it.
  void toggleEstop() {
    if (isEstopActive() || isPowerStopActive()) resume();
    else estop();
  }

  bool isEstopActive() const { return fMotorLock.estopActive(); }

  // A DroidPowerSense board's low battery or cutoff stopped the drive or
  // dome (see animatePower()). Cleared by resume().
  bool isPowerStopActive() const { return fMotorLock.powerStopActive(); }

  const MotorLock &motorLock() const { return fMotorLock; }

  // Moves one of Amidala's own free servo channels (0-based, pct 0..100).
  // False while MotorLock holds motion or when the channel is motor-owned.
  // Defined in src/controller.cpp.
  bool moveLocalServo(uint8_t index, uint8_t pct);
  bool relaxLocalServo(uint8_t index);

  // Moves a channel on a Pololu Maestro connected to Amidala's serial port
  // or via a WCB on the mesh (#359 part 2). Refuses while MotorLock stops
  // motion or the link isn't active. Defined in src/controller.cpp.
  bool moveMaestroServo(bool hasDevice, uint8_t device, uint8_t channel,
                        uint16_t targetQuarterUs, uint16_t maestroSpeed);
  bool moveWcbMaestroServo(uint8_t maestroNum, uint8_t channel,
                           uint16_t targetQuarterUs, uint16_t maestroSpeed);
  // Moves a manual servo whichever way it's connected: a Maestro on
  // Amidala's port, on the WCB mesh, or behind a DroidCANBridge. False when
  // it didn't go; then *why (when given) says why, for the web API.
  bool moveManualServo(const servo_store::ManualServo &m, uint16_t targetQuarterUs,
                       uint16_t maestroSpeed, const char **why = nullptr);

  // DroidPowerSense boards: what's known about each power circuit. The
  // links feed it; the web API reads it and starts operations through it.
  dps::PowerSystem &power() { return fPower; }
  const dps::DpsSerialLinks &dpsSerial() const { return fDpsSerial; }
#if AMIDALA_HAS_CAN
  // The power boards on CAN (V2 and later), and the bus they're on.
  const dps::DpsCanLink &dpsCan() const { return fDpsCan; }
  const punder_can::Node &canNode() const { return fCanNode; }
  // The bus Amidala's node is on: the wire (Esp32TwaiBus), or WirelessCan
  // in node and gateway modes (see wireless_can_plan.h). Its state as
  // Esp32TwaiBus::stateName() spells it, and its wire counters (zeros in
  // node mode, which has no wire).
  const char *canStateName() const;
  punder_can::BusStats canBusStats() const;
  // WirelessCAN (the Network page): what the plan is, why the air last
  // failed to start, and the air itself.
  const wcan::Plan &wcanPlan() const { return fWcanPlan; }
  const char *wcanErrorText() const;  // why the air last failed to start, or ""
  const wireless_can::WirelessCan &wcan() const { return fWcan; }
  // Other boards' firmware updates over CAN (the Network page).
  CanUpdate &canUpdate() { return fCanUpdate; }
  // The motion permit Amidala broadcasts on CAN (can_safety.h).
  const punder_can::SafetyPublisher &canSafety() const { return fCanSafety; }
  // The DroidCANBridge boards on the bus, by node ID and label.
  const CanBridges &canBridges() const { return fCanBridges; }
  // What Amidala has sent each bridge (the Network page).
  const CanBridgeSender &canBridgeSender() const { return fCanBridgeSender; }
  // A sequence's bridge event: text to the bridge with this label, logged
  // either way (can_bridge_sender.h).
  void sendBridgeText(const char *bridge, const char *text, sequence_store::BridgeEol eol);
  // Text to a bridge (a sequence step, or AM,BRIDGE), in the CAN TX log.
  CanBridgeSender::Outcome bridgeSend(const char *bridge, const char *text, sequence_store::BridgeEol eol);
  // A Maestro behind the bridge with this label: Set Speed and Set Target
  // together (device 12, the Maestro's default, unless the servo names one).
  bool moveBridgeMaestroServo(const servo_store::ManualServo &m, uint16_t targetQuarterUs,
                              uint16_t maestroSpeed, const char **why);
  // Runs the CAN bus once now: for a web handler that blocks the loop for
  // seconds (an image upload), so the node doesn't drop off the bus.
  void serviceCan() { pollCan(millis()); }
#endif
  // Stopping the motors when Amidala goes quiet (motor_guard.h; the
  // adapters are in src/motor_guard.cpp). loopAlive() runs every loop()
  // pass; startMotorFreezeGuard() once, at the end of setup().
  void loopAlive(uint32_t nowMs);
  void startMotorFreezeGuard();

  // Why the board last started, as esp_reset_reason() gave it at boot
  // (reset_reason.h names it).
  int resetReason() const { return fResetReason; }

  // Why Amidala mustn't restart or take a firmware update now, or nullptr.
  // While it updates a board over CAN (and the minute after, while the
  // board can still roll back), the board needs Amidala on the bus.
  // And not while the droid moves: a restart cuts the motor commands at once
  // (stillness.h). E-stop or switched-off motors don't count as moving.
  const char *restartBlocked() const {
#if AMIDALA_HAS_CAN
    if (fCanUpdate.busy()) return "a board on CAN is being updated; wait until it finishes";
#endif
    return fStill.why(millis(), !fMotorLock.allowsDriveEnable(), !fMotorLock.allowsDomeEnable());
  }
#if AMIDALA_HAS_NATIVE_AUDIO
  // The sounds in /sounds on the SD card, scanned at boot.
  const SoundLibrary &sounds() const { return fSounds; }
  // For organizing it from the web UI (sound_organize.h), which changes the
  // card and the library together.
  SoundLibrary &editSounds() { return fSounds; }
  // Scans the card again (after files are added or removed).
  void rescanSounds();
#endif

  // Opens, moves or releases the power boards' serial ports to match
  // params.dpsPort/dpsBaud/dpsWcb. Called from setup() and whenever any
  // changes.
  void applyDpsSerialPorts();

  // Opens, moves or releases the Maestro's serial port to match
  // params.maestroPort/maestroBaud (issue #275). Called from setup() and
  // whenever either changes.
  void applyMaestroPort();

  // Whether the Maestro has the main serial port (maestroport=main): nothing
  // else writes to it then.
  // Whether Serial 2 was opened as a general text port (openAuxSerial()). Not
  // worked out from the settings: a motor link moved off it keeps using it
  // until the restart, and mustn't be read or written meanwhile.
  bool auxSerialOpen() const { return fAuxSerialOpen; }
  bool maestroOnMainPort() const { return fMaestroOpenPort == OptionalSerialPort::kMain; }

  // Whether a power board behind a WCB has Serial 0's input: the controller
  // reads it then, and shows it in the Serial Monitor itself.
  bool dpsReadsSerial0() const {
    return fDpsOpenPort[0] == OptionalSerialPort::kWcb || fDpsOpenPort[1] == OptionalSerialPort::kWcb;
  }

  // Foot motors on/off (ButtonAction::kDriveMotorsToggle): stops and
  // disables the foot drive without an e-stop broadcast, and keeps it off
  // until switched back on. The dome is untouched.
  void setDriveMotorsDisabled(bool disabled) {
    fMotorLock.setDriveMotorsOff(disabled);
    if (disabled) emergencyStop();
    else enableController();
  }

  // Dome motor on/off (ButtonAction::kDomeMotorToggle): the same, for the
  // dome only.
  void setDomeMotorDisabled(bool disabled) {
    fMotorLock.setDomeMotorOff(disabled);
    if (disabled) domeEmergencyStop();
    else enableDomeController();
  }

  // "Motors On/Off" (ButtonAction::kMotorsToggle): feet and dome together.
  void setMotorsDisabled(bool disabled) {
    setDriveMotorsDisabled(disabled);
    setDomeMotorDisabled(disabled);
  }

  // If only one is off, the combined toggle switches both off first (see
  // MotorLock::nextAllMotorsOff()).
  void toggleMotors() { setMotorsDisabled(fMotorLock.nextAllMotorsOff()); }
  void toggleDriveMotors() { setDriveMotorsDisabled(!areDriveMotorsDisabled()); }
  void toggleDomeMotor() { setDomeMotorDisabled(!isDomeMotorDisabled()); }

  // Either one off. Reported to Snips controllers as motors disabled.
  bool areMotorsDisabled() const { return fMotorLock.anyMotorsOff(); }
  bool areDriveMotorsDisabled() const { return fMotorLock.driveMotorsOff(); }
  bool isDomeMotorDisabled() const { return fMotorLock.domeMotorOff(); }

  // Snips analog bindings (snips_bindings.h): applies what one uplink from
  // `side` asks for, and lets go of `side`'s bindings when it disconnects
  // (a bound accelerator or dome speed drops to 0). Defined in
  // src/snips_bindings_apply.cpp.
  void applySnipsBindings(uint8_t side, const Snips::UplinkPacket &pkt);
  void snipsSideDisconnected(uint8_t side);
  // Before binding `index` changes: closes what a percent binding opened.
  void snipsBindingChanging(int index);
  // A coasting dome flick (dome_flick.h) drives the dome stick while the
  // left Snips stick is centred; every loop, before the stick's tick.
  void applyDomeFlick();
  bool fFlickDriving = false;
  // Sends kPercent bindings' rate-limited values; every loop.
  void tickSnipsBindings();
  // Back to the unscaled speed cap and dome speed, e.g. after switching
  // away from Snips controllers.
  void clearSnipsBindingScales();

  // Whether the dome is wandering on its own. Only the RoboClaw dome drive
  // tracks this; the RDH auto dome serial link just toggles it blind, so
  // it reads false there.
  bool isAutoDomeOn() const {
#if DOME_DRIVE == DOME_DRIVE_ROBOCLAW
    return fDomeDrive && fDomeDrive->isRandomMode();
#else
    return false;
#endif
  }

  // The last serial string a button or gesture sent, shown on Snips
  // controllers as the running sequence (see snips_downlink.h) -- unless
  // it's marked as a utility command (utility=, the Serial Commands page's
  // "Utility" checkbox).
  SnipsDownlink::SequenceTracker fSequences;

  // Every named command sent out (buttons, gestures, the web pages, utility
  // ones included), so a power peak can say what was running.
  void noteCommandSent(const char *name) { fCommands.note(name, millis()); }

  // The power graph history, session peaks and SD log (power_recorder.h).
  dps::PowerRecorder &recorder() { return fRecorder; }
  dps::LogStore &powerLogStore() { return fPowerLogStore; }

  // Maximum gap between two button-up events to count as a double-press.
  static const uint32_t DOUBLE_PRESS_MS = 400;

  // Call on every button-up of the mute button when it is also the Alt
  // button (see dispatchButtonPress()): there mute takes a double-tap.
  inline void noteMuteBtnUp() {
    uint32_t now = millis();
    if (fMuteBtnPending &&
        now - fLastMuteBtnUpTime <= DOUBLE_PRESS_MS) {
      fMuteBtnPending = false;
      fLastMuteBtnUpTime = 0;
      toggleMute();
    } else {
      fMuteBtnPending = true;
      fLastMuteBtnUpTime = now;
    }
  }

  // Reset the double-press timer (call on controller disconnect).
  inline void resetMutePressTimer() {
    fMuteBtnPending = false;
    fLastMuteBtnUpTime = 0;
  }

  AmidalaConsole fConsole;
  AmidalaAudio fAudio;
  AmidalaConfig fConfig;
  AmidalaWiFiAP fWiFiAP;
  WCBClientController fWCB;
  HCRVocalizer fHCR;
  DriveController fDriveStick;
  DomeController fDomeStick;
  XBeePocketRemote *remote[2] = {&fDriveStick, &fDomeStick};
  // Snips Controllers (issue #204) -- standalone siblings, not part of
  // remote[] above. See include/snips_remote.h for why.
  SnipsRemote fSnipsRight;
  SnipsRemote fSnipsLeft;
  // XBee PAN ID / coordinator-role read+write over local AT commands
  // (issue #213) -- one shared session regardless of controllertype, same
  // as fDomeStick's web-capture flags above are one shared session for
  // gestures. Registered with xbee_spi.cpp via xbeeSPISetATSession() in
  // setup() so the 0x88 response frame pump can reach it; ticked once per
  // animate() cycle for its own timeout check.
  XBeeATSession fXBeeAT;
  // Main-loop and Snips link timing for GET /api/perf (loop_stats.h).
  LoopStats fLoopStats;
  // Heap-allocated from PSRAM, not a plain member -- Str[MAX_SERIAL_STRINGS]
  // alone is ~67KB, and as static internal-SRAM storage that was ~35% of
  // this firmware's total RAM budget (issue #172). See allocParamsInPSRAM()
  // in controller.cpp. Safe as a reference: declared here, before
  // fAutoDome/fPPMDecoder below, so member construction order (which follows
  // declaration order, not initializer-list order) binds it before anything
  // later in the constructor's initializer list reads from it.
  AmidalaParameters &params;
  // After params (it holds a reference to it) and fWCB (the sink's mesh leg).
  // Installed on fHCR when the HCR audio backend first starts (audio.cpp).
  HcrLinkSinkImpl  fHcrLinkSink{fWCB, fSerialTxLog};
  HcrLinkTransport fHcrLink{params, fHcrLinkSink};
#ifdef RDH_SERIAL
  RDHSerial fAutoDome;
#endif

// fTankDrive/fDomeDrive are constructed lazily in AmidalaController::setup()
// (issue #147), not here in the class body's own default member initializer,
// because their constructors need a HardwareSerial& resolved from params —
// and params isn't loaded from flash until setup() runs. AmidalaController
// itself is a global (see AmidalaFirmware.ino), so plain value members here
// would be bound to a fixed serial port at C++ static-init time, before any
// config value exists to choose one. Nothing dereferences these between
// global construction and setup()'s "new" calls -- see setup()'s comment at
// the construction site for the invariant this relies on.
#if DRIVE_SYSTEM == DRIVE_SYSTEM_SABER
  TankDriveSabertooth* fTankDrive = nullptr;
#elif DRIVE_SYSTEM == DRIVE_SYSTEM_PWM
  TankDrivePWM* fTankDrive = nullptr;
#elif DRIVE_SYSTEM == DRIVE_SYSTEM_ROBOTEQ_PWM
  TankDriveRoboteq* fTankDrive = nullptr;
#elif DRIVE_SYSTEM == DRIVE_SYSTEM_ROBOTEQ_SERIAL
  TankDriveRoboteq* fTankDrive = nullptr;
#elif DRIVE_SYSTEM == DRIVE_SYSTEM_ROBOTEQ_PWM_SERIAL
  TankDriveRoboteq* fTankDrive = nullptr;
#elif defined(DRIVE_SYSTEM)
#error Unsupported DRIVE_SYSTEM
#endif

#if DOME_DRIVE == DOME_DRIVE_SABER
  AmidalaDomeSabertooth* fDomeDrive = nullptr;
#elif DOME_DRIVE == DOME_DRIVE_PWM
  DomeDrivePWM* fDomeDrive = nullptr;
#elif DOME_DRIVE == DOME_DRIVE_ROBOCLAW
  DomeDriveRoboClaw* fDomeDrive = nullptr;
#endif

  unsigned getDomeMode() {
#ifdef RDH_SERIAL
    return fAutoDome.getMode();
#else
    return 0;
#endif
  }

  unsigned getDomeHome() {
#ifdef RDH_SERIAL
    return fAutoDome.getHome();
#else
    return 0;
#endif
  }

  unsigned getDomePosition() {
#if DOME_DRIVE == DOME_DRIVE_ROBOCLAW
    return fDomeDrive->getCurrentDegrees();
#elif defined(RDH_SERIAL)
    return fAutoDome.getAngle();
#else
    return 0;
#endif
  }

  /**
   * Process a "dome=<cmd>" console command for the RoboClaw dome drive.
   * Commands: home, calibrate, stop, front, rand, status, <N>, +<N>, -<N>
   * Defined in src/controller.cpp.
   */
  void processDomeCommand(const char* cmd);

  // Amidala's own commands (amidala_command.h, "AM,DOME,90"): from another
  // board, the console, or a button or saved command that sends one. `from`
  // labels the Serial Monitor line. Defined in src/controller.cpp.
  amcmd::Outcome runAmidalaCommand(const char* line, const char* from);
  // Applies params.i2cenable live (begins or ends Wire cleanly).
  void applyI2CEnabled();
  // The AM,AUDIO,... half of it.
  amcmd::Outcome runAudioCommand(const amcmd::Command &c);
#if AMIDALA_HAS_CAN
  // PunderCAN's audio.Play and audio.Control requests (can_audio_server.h).
  uint8_t canAudioPlay(uint8_t caller, const char *ref, bool queue, uint8_t token);
  bool canAudioControl(uint8_t caller, uint8_t op, uint8_t value);
#endif

  // A byte read from the main serial port, by wifi_ap.cpp's monitor tap or by
  // pollDpsWcb() while a power board behind a WCB reads the port. Not while
  // the Maestro has the port: nothing reads it then. These are the only
  // readers of the port: the HCR driver doesn't read it (audio.cpp).
  void feedMainPort(uint8_t b) {
    if (params.hcrlink != HCR_LINK_CAN_BRIDGE) fAudio.onHcrByte(b);  // the HCR's replies (its WAV list)
    capi().feedMain((char)b, millis());  // daughter boards' CAPI replies
    if (fMainLines.feed(b) && amcmd::isMine(fMainLines.line()))
      runAmidalaCommand(fMainLines.line(), MAIN_SERIAL_TAG);
  }
  amcmd::LineReader fMainLines;

  // The Capabilities API (capi_hub.h, #361): the daughter boards on the main
  // port and the WCB mesh, for the Network page. Made on first use, with a
  // random nonce seed. Defined in src/controller.cpp.
  capi_hub::Hub &capi();
  // Every loop: the hub's timers, its log lines, and saving the registry.
  void tickCapi(uint32_t nowMs);
  // Set by the web server: writes the registry to config.txt.
  void (*fCapiSave)() = nullptr;
  // Set by the web server: writes cached board data to /capi_cache.txt.
  void (*fCapiCacheSave)() = nullptr;

  // Persistent store for manual / Maestro servos and Amidala-side label/group
  // overrides (/servos.txt, #359 part 2). Allocated lazily in PSRAM.
  servo_store::ServoStore &servoStore();

  // Timeline sequences (/sequences.txt) and non-blocking runner (#351/#353).
  sequence_store::SequenceStore &sequenceStore();
  sequence_runner::Runner &sequenceRunner();
  bool isSequenceRunning() const { return fSeqRunner && fSeqRunner->running(); }
  bool startSequence(const char *name);
  bool startPreviewSequence(const sequence_store::Sequence &seq, uint32_t seed = 0);
  void stopSequence(sequence_runner::StopReason reason = sequence_runner::StopReason::kUser);
  void tickSequences(uint32_t nowMs);
  bool moveLocalServoTimed(uint8_t index, int8_t startPct, uint8_t endPct,
                           uint32_t durationMs, sequence_store::EasingKind easing);
  bool moveServoGroup(const char *name, uint8_t pct, uint16_t durationMs = 0,
                      sequence_store::EasingKind easing = sequence_store::EasingKind::kLinear);
  bool toggleServoTarget(uint8_t slot, const char *target);
  bool toggleSequencePair(uint8_t slot, const SeqToggleRef &pair);
  bool runAxisButton(uint8_t slot, const char *spec);
  bool runLightButton(uint8_t slot, const char *spec);

  /**
   * Execute a dome command from a button or gesture action.
   * subcmd is a ButtonAction::DomeCmdType value; arg is the angle or delta
   * in degrees (only used for kDomeGotoAbs, kDomeRelPos, kDomeRelNeg).
   * Defined in src/controller.cpp.
   */
  void processDomeCmd(uint8_t subcmd, uint8_t arg);

  bool getDomeIMU() { return params.domeimu; }

  unsigned getVolume() { return params.volume; }

  // No-op while an e-stop or foot-motors-off is in effect (see
  // motor_lock.h), so a reconnecting remote or a recovered safety stop
  // can't bring the drive back behind it. Otherwise the drive turns on once
  // its stick is centered (drive_center.h): now, or from a later loop.
  void enableController() {
    if (!fMotorLock.allowsDriveEnable()) return;
    fDriveCenter.request();
    tryEnableDrive();
  }

  // Turns the drive on if a request is waiting and the stick is centered
  // (or params.drivecenter is off). Every loop, and from enableController().
  // Defined in src/controller.cpp.
  void tryEnableDrive();

  void disableController() {
    emergencyStop();
#ifdef DRIVE_SYSTEM
    fTankDrive->setEnable(false);
#endif
  }

  // Defined in src/controller.cpp — references servoDispatch global.
  void emergencyStop();

  // Gated the same way as enableController(), by e-stop or dome-motor-off.
  void enableDomeController() {
    if (!fMotorLock.allowsDomeEnable()) return;
#ifdef DOME_DRIVE
    fDomeDrive->setEnable(true);
#endif
  }

  void disableDomeController() {
#ifdef DOME_DRIVE
    domeEmergencyStop();
    fDomeDrive->setEnable(false);
#endif
  }

  // Defined in src/controller.cpp — references servoDispatch global.
  void domeEmergencyStop();

  // Applies the DroidPowerSense safety reactions (power_safety_policy.h):
  // stops the drive, parks and stops the dome. Called every animate().
  void animatePower();
  void pollDpsSerial(uint32_t nowMs);
#if AMIDALA_HAS_CAN
  // Joins or leaves the CAN bus to match params.can/cannode (read every
  // loop, so a change applies live), moves its frames, and runs the CAN
  // features (the power boards while params.dpscan).
  void pollCan(uint32_t nowMs);
  // One line on the console for a bridge's news, naming it by label.
  void logCanBridge(const CanBridges::Bridge &b, CanBridges::Event ev);
  // Sets the CAN motion permit from fMotorLock; sends it at once if it
  // changed.
  static bool sendCanCommand(void *ctx, uint8_t node, const char *text) {
    AmidalaController *self = static_cast<AmidalaController *>(ctx);
    return self->fCanCommands.send(self->fCanNode, node, text);
  }
  void updateCanSafety() {
    SafetyPermit p = safetyPermitFrom(fMotorLock);
    fCanSafety.set(p.stopped, p.reason);
  }
#endif
  dps::DomeParkStatus domeParkStatus() const;

  void setDigitalPin(int pin, bool state) {
    // pin is 1-based, indexing however many of the 11 pool pins currently
    // have role Dout (issue #133) -- 0-11, not a fixed 4. Out-of-range pins
    // are silently ignored (mirrors the old fixed-table's "entries beyond
    // the wired count are 0" behavior).
    uint8_t doutCount = countPinsWithRole(params.pinRole, PinRoleType::kDout);
    if (pin >= 1 && (uint8_t)pin <= doutCount) {
      params.D[pin - 1].state = state;
      uint8_t gpio = nthPinWithRole(params.pinRole, PinRoleType::kDout, pin - 1);
      digitalWrite(gpio, state ? HIGH : LOW);
    }
  }

  bool loadConfig() {
    fConfig.setLoadingConfigFile(true);
    bool loaded = readConfig(fConsole);
    fConfig.setLoadingConfigFile(false);
    return loaded;
  }

  // Second arg: true if the command actually went out over the mesh, false
  // if it went out UART0 (either because that's the selected destination,
  // or because WCB was selected but the fail-safe fallback kicked in) — the
  // monitor tap uses this to tag the line "MESH: " vs "S0: " correctly.
  void (*fSerialTxLog)(const char*, bool) = nullptr;

  void writeEol() { writeEolTo(SERIAL, params.serialeol); }

  static void runOwnCommand(void *ctx, const char *piece) {
    static_cast<AmidalaController *>(ctx)->runAmidalaCommand(piece, "Amidala");
  }

  // A CAN command was sent to `node` (outcome nullptr), or came to
  // something worth showing (no answer, refused, a reply). For the monitor.
  void (*fCanTxLog)(uint8_t node, const char *text, const char *outcome) = nullptr;

  void sendSerialString(const char *str) {
    // Two ping-pong line buffers keep stack usage at 512 B (down from 1,024 B)
    // while guaranteeing the output buffer never aliases the current `str`.
    char buf[2][256];
    uint8_t nextBuf = 0;

    // Amidala's own commands run here instead of going out (any board's
    // "AM,..." is meant for Amidala, so nothing else would act on it).
    if (strlen(str) < sizeof(buf[0]) &&
        amcmd::route(str, (char)params.serialdelim, runOwnCommand, this, buf[nextBuf], sizeof(buf[0]))) {
      if (!buf[nextBuf][0]) return;
      str = buf[nextBuf];
      nextBuf ^= 1;
    }
    // Pieces for a Maestro on Amidala's own port (maestro_command.h) go to
    // it as Pololu-protocol bytes; the rest, if any, go on below.
    if (fMaestroSerial && strlen(str) < sizeof(buf[0])) {
      maestro::RouteResult r = maestro::route(str, (char)params.serialdelim, params.maestroDev,
                                              sendMaestroPacket, this, buf[nextBuf], sizeof(buf[0]));
      if (r.bad) {
        fConsole.print(F("Maestro: "));
        fConsole.print(r.bad);
        fConsole.print(F(" command(s) not sent (malformed, or the port was busy): "));
        fConsole.println(str);
      }
      if (r.sent || r.bad) {
        if (!buf[nextBuf][0]) return;
        str = buf[nextBuf];
        nextBuf ^= 1;
      }
    }
#if AMIDALA_HAS_CAN
    // Pieces with a manual CAN route go to their board over CAN (can_routes.h);
    // manual overrides win over board-declared prefixes.
    if (params.can && can_routes::anyRoute(params.canRoutes, can_routes::kMaxRoutes) && strlen(str) < sizeof(buf[0])) {
      if (can_routes::routeCommand(str, (char)params.serialdelim, params.canRoutes, can_routes::kMaxRoutes,
                                   sendCanCommand, this, buf[nextBuf], sizeof(buf[0]))) {
        if (!buf[nextBuf][0]) return;
        str = buf[nextBuf];
        nextBuf ^= 1;
      }
    }
#endif
    // Pieces matching a registered daughter board's declared prefix go out on
    // the link that board answered on (capi_routes.h); unmatched pieces or
    // failed sends fall through to the WCB mesh / main serial port below.
    struct CapiCmdSender : capi_routes::Sender {
      AmidalaController *ctrl;
      explicit CapiCmdSender(AmidalaController *c) : ctrl(c) {}
      bool sendMain(const char *piece) override {
        if (ctrl->maestroOnMainPort()) return false;
        SERIAL.print(piece);
        ctrl->writeEol();
        if (ctrl->fSerialTxLog) ctrl->fSerialTxLog(piece, false);
        return true;
      }
      bool sendMesh(uint8_t node, const char *piece) override {
        bool ok = ctrl->fWCB.sendTo(node, piece);
        if (ok && ctrl->fSerialTxLog) ctrl->fSerialTxLog(piece, true);
        return ok;
      }
#if AMIDALA_HAS_CAN
      bool sendCan(uint8_t node, const char *piece) override {
        if (!ctrl->params.can || strlen(piece) > can_routes::kMaxText) return false;
        return sendCanCommand(ctrl, node, piece);
      }
#endif
    };
    if (strlen(str) < sizeof(buf[0])) {
      capi_hub::Hub &hub = capi();
      if (hub.registeredCount() > 0) {
        CapiCmdSender sender(this);
        if (capi_routes::routeCommand(str, (char)params.serialdelim, hub, sender, buf[nextBuf], sizeof(buf[0]))) {
          if (!buf[nextBuf][0]) return;
          str = buf[nextBuf];
        }
      }
    }
    // With a Maestro on the main port, text never goes out on it: the mesh
    // (any WCB is reached that way then) or nowhere.
    bool mainIsMaestro = maestroOnMainPort();
    bool wentToMesh = fWCB.routeOutbound(str, mainIsMaestro || params.outboundserial == 1, params.serialdelim);
    if (!wentToMesh) {
      if (mainIsMaestro) {
        fConsole.print(F("Not sent (the main serial port is the Maestro's, and the WCB mesh isn't up): "));
        fConsole.println(str);
        return;
      }
      sendSerialStringTo(SERIAL, str, params.serialdelim, params.serialeol);
    }
    if (fSerialTxLog) fSerialTxLog(str, wentToMesh);
  }

  void setRcChannelCount(unsigned n) { fPPMDecoder.setChannelCount(n); }
  void resetRcAuxSlot(uint8_t slot) { fRcAux.resetSlot(slot); }
  unsigned rcChannelCount() const { return fPPMDecoder.channelCount(); }
  bool rcSignalLive() const { return fRcSignalLive; }
  uint16_t rcLiveNorm(unsigned ch) const { return ch < 16 ? fRcLiveNorm[ch] : 500; }
  uint16_t rcLiveRaw(unsigned ch) const { return ch < 16 ? fRcLiveRaw[ch] : 0; }

  // Defined in src/controller.cpp — references servoDispatch (extern declared
  // in that translation unit).
  virtual void setup() override;

  // Defined in src/controller.cpp — references servoDispatch global.
  virtual void animate() override;

private:
  void executeDomeAction(uint8_t subcmd, int arg);
  friend class DriveController;
  friend class DomeController;

  int fResetReason = 0;  // esp_reset_reason() at boot
  motor_guard::FreezeGuard fFreeze;
  motor_guard::TimeoutRefresh fDriveTimeout;
  motor_guard::TimeoutRefresh fDomeTimeout;
  // Sends the serial motor controllers their timeout again when it's due.
  void refreshMotorTimeouts(uint32_t nowMs);
  // Records each PWM motor output's pin and stop duty for the freeze timer.
  void captureStopOutputs();
  PPMDecoder fPPMDecoder;
  rcaux::SwitchProcessor fRcAux;
  uint16_t fRcLiveNorm[16] = {};
  uint16_t fRcLiveRaw[16] = {};
  bool fRcSignalLive = false;
  bool fI2CBegun = false;
  AltHold fAltHold;
  bool fMuteBtnPending = false;
  uint32_t fLastMuteBtnUpTime = 0;
  MotorLock fMotorLock;
  // A waiting request to turn the drive on, until the stick is centered
  // (drive_center.h, params.drivecenter).
  drive_center::Gate fDriveCenter;
  // ~4 KB (two circuits' catalogs, parameters and event logs), so it lives
  // in PSRAM like params rather than in scarce internal SRAM -- see
  // allocPowerInPSRAM() in src/controller.cpp.
  dps::PowerSystem &fPower;
  // The power boards on serial (dps_serial_link.h), also in PSRAM. Each
  // slot writes through a UartTx bound to the port it's on now.
  dps::DpsSerialLinks &fDpsSerial;
  class UartTx : public dps::SerialTx {
  public:
    HardwareSerial *port = nullptr;
    AmidalaController *ctrl = nullptr;
    uint8_t slot = 0;  // 0 or 1
    bool write(const char *line) override;
    // Follows the board to a new baud rate, and saves it as dpsbaud1/2.
    bool setBaud(uint32_t baud) override;
  };
  UartTx fDpsTx[kDpsSerialSlots];
  OptionalSerialPort fDpsOpenPort[kDpsSerialSlots] = {};
  uint32_t fDpsOpenBaud[kDpsSerialSlots] = {};
  char fDpsOpenWcb[kDpsSerialSlots][dps::kWcbRouteLen] = {};
  // The Maestro's port as opened (applyMaestroPort()); null when there's none.
  void openAuxSerial();
  bool fAuxSerialOpen = false;
  OptionalSerialPort fMaestroOpenPort = OptionalSerialPort::kNone;
  uint32_t fMaestroOpenBaud = 0;
  HardwareSerial *fMaestroSerial = nullptr;
  // Writes one packet to the Maestro's port (maestro::route()'s SendFn).
  static bool sendMaestroPacket(void *ctx, const maestro::Packet &packet);
  // Boards behind a WCB: commands go to the WCB on Serial 0 (SERIAL), whose
  // baud isn't theirs to change.
  class WcbTx : public dps::SerialTx {
  public:
    bool write(const char *line) override;
    bool setBaud(uint32_t) override { return false; }
  };
  WcbTx fDpsWcbTx;
  // ...or straight to another WCB over the mesh, when Amidala is on it.
  class WcbMesh : public dps::WcbMeshTx {
  public:
    AmidalaController *ctrl = nullptr;
    bool live() const override;
    bool send(uint8_t wcb, const char *command) override;
  };
  WcbMesh fDpsWcbMesh;
  // Reads Serial 0 for the boards behind a WCB (and the Serial Monitor).
  void pollDpsWcb(uint32_t nowMs);
#if AMIDALA_HAS_CAN
  // CAN: Amidala's one DroneCAN node (in PSRAM), the features on it, and the
  // TWAI driver it sends through.
  punder_can::AmidalaNode &fCanNode;
  dps::DpsCanLink &fDpsCan;
  CanUpdate &fCanUpdate;
  punder_can::SafetyPublisher fCanSafety;
  CanCommands &fCanCommands;
  // DroidCANBridge and MaestroCAN boards and Vocalizer CAN (can_bridges.h), read through the serial host that
  // will also carry their bytes.
  CanBridgeHost fSerialHost;  // a link for every bridge slot (bridge_slots.h)
  CanBridges &fCanBridges;
  CanBridgeSender &fCanBridgeSender;  // text and Maestro moves to bridges (~48 KB, PSRAM)
  BridgeReplyMonitor &fBridgeReplies;  // their devices' replies, to the Serial Monitor (~7 KB, PSRAM)
  // The last bridge Maestro move that didn't go, so a sequence streaming
  // steps to a missing bridge says so every few seconds, not every step.
  CanBridgeSender::Result fBridgeMaestroLastFail = CanBridgeSender::Result::kQueued;
  uint32_t fBridgeMaestroLastFailMs = 0;
  // Text commands other boards send Amidala (AM,...); see runAmidalaCommand().
  punder_can::TextCommandServer fCanText;
  CanAudioServer fCanAudio;  // punderworks.audio: Play, Control, Status
  punder_can::Esp32TwaiBus fCanBus;
  // WirelessCAN: the CAN bus over ESP-NOW (wireless_can_plan.h). The object
  // and its rings are in PSRAM; its task's stack isn't.
  wireless_can::WirelessCan &fWcan;
  void *fWcanMonitorStore = nullptr;
  void *fWcanNodeRxStore = nullptr;
  wcan::AirSupervisor fWcanSup;
  wcan::Plan fWcanPlan;
  wireless_can::Error fWcanError = wireless_can::Error::None;
  // The bus fCanNode was started on (nullptr: stopped), so a switch between
  // the wire and the air restarts it on the other.
  punder_can::CanBus *fCanNodeBus = nullptr;
  void applyWirelessCan(uint32_t nowMs);
  // Monitor mode: what the air hears, to the Serial Monitor (wcan_monitor_log.h).
  wcan::MonitorThrottle fWcanMonThrottle;
  void logWirelessCanHeard(uint32_t nowMs);
#endif
#if AMIDALA_HAS_NATIVE_AUDIO
  // ~90 KB, so in PSRAM.
  SoundLibrary &fSounds;
#endif
  RecentCommands fCommands;
  // Whether the drive and dome are in use, for a power peak's context.
  class Motion : public dps::MotionSource {
  public:
    explicit Motion(AmidalaController &c) : fCtrl(c) {}
    bool driving() const override;
    bool domeMoving() const override;
  private:
    AmidalaController &fCtrl;
  };
  Motion fMotion{*this};
  // What moved lately, for restartBlocked(); sampled every animate().
  stillness::Tracker fStill;
  // The power log's files, in POWER_LOG_DIR on the SD card.
  class SdLogStore : public dps::LogStore {
  public:
    bool append(const char *name, const char *data, size_t len) override;
    bool remove(const char *name) override;
    uint8_t list(dps::LogFileInfo *out, uint8_t max) override;
  };
  SdLogStore fPowerLogStore;
  // ~20 KB of graph history, so in PSRAM too.
  dps::PowerRecorder &fRecorder;
  // Last failsafe state reported for each Snips controller (right, left);
  // starts true, like XBeePocketRemote::failsafeNotice.
  bool fSnipsFailsafeNotice[2] = {true, true};
  void reportRemoteFailsafe(unsigned index, bool failsafe, bool *notice, bool newlineFirst);
  SnipsBindings::Evaluator &fBindingEval;
  // Per side (SnipsRemote::Side): a bound accelerator/dome speed's latest
  // value, or -1 with no such binding on that side.
  float fSideDriveScale[2] = {-1, -1};
  float fSideDomeScale[2] = {-1, -1};
  float fDriveAccelScale = 1.0f;
  // Current drive speed cap; starts from params.driveSpeedPct in setup().
  DriveSpeedCap fDriveSpeed;
  uint8_t fDriveMode = drive_modes::kDefaultBootMode - 1;  // 0-based
  float driveModeFraction() const {
    return drive_modes::maxFraction(params.driveModes[fDriveMode], fDriveSpeed.currentPct());
  }
  float fDomeAccelScale = 1.0f;
  // Dome heading a rotation-rate binding steers toward, when a binding last
  // steered the dome, and the last goToAngle() sent (it's rate-limited).
  bool fBindingHeadingValid = false;
  float fBindingHeading = 0;
  uint32_t fBindingHeadingLastMs = 0;
  int fBindingHeadingSent = -1;
  uint32_t fBindingHeadingSentMs = 0;
  void applyBindingScales();
  void steerDomeTo(float degrees, uint32_t now);
  bool fDblPressActive[MAX_BUTTONS] = {};
  uint32_t fDblPressTime[MAX_BUTTONS] = {};
  uint32_t fDriveStateMillis = 0;
  uint32_t fDomeStateMillis = 0;
  // Internal drive/dome "recently active" indicators used by animate()'s
  // timing logic. Previously piggybacked on setDigitalPin(7)/(8) against
  // two always-unwired DOUT slots (DRIVE_ACTIVE/DOME_ACTIVE, see
  // pin_config.h) -- now that DOUT-typed pin COUNT is dynamic (issue #133,
  // 0-11 rather than a fixed 4), there's no fixed "slot 7/8" to piggyback
  // on without risking collision with a real user-configured DOUT pin, so
  // these get their own dedicated state instead.
  bool fDriveActiveIndicator = false;
  bool fDomeActiveIndicator = false;
  sequence_runner::Runner *fSeqRunner = nullptr;
  button_servo_toggle::ToggleStateTracker<kServoToggleSlots> fServoToggleState;
  button_servo_toggle::ToggleStateTracker<kSeqToggleSlots> fSeqToggleState;
  button_servo_toggle::ToggleStateTracker<kAxisCmdSlots> fAxisToggleState;
  button_servo_toggle::ToggleStateTracker<kLightCmdSlots> fLightToggleState;
};
