#include "config_internal.h"

// ---- Dome/RoboClaw settings (formerly processDomeConfig()) -----------------

bool AmidalaConfig::cfg_domeimu(const char *cmd) {
  return boolparam(cmd, "domeimu=", P().domeimu);
}

bool AmidalaConfig::cfg_domeflip(const char *cmd) {
  AmidalaParameters &params = P();
  if (!boolparam(cmd, "domeflip=", params.domeflip))
    return false;
  // domeDrive is still null when config.txt is parsed at boot (it's
  // constructed later in AmidalaController::setup(), which re-applies
  // params.domeflip to it once it exists) -- only a live post-boot change
  // needs to apply it here immediately.
  if (applying() && fController->fDomeDrive)
    fController->fDomeDrive->setInverted(params.domeflip);
  return true;
}

bool AmidalaConfig::cfg_domespeed(const char *cmd) {
  AmidalaParameters &params = P();
  if (!intparam(cmd, "domespeed=", params.domespeed, 0, 100))
    return false;
  // setMaxSpeed()/setMaxSpeedPct() expect a 0.0-1.0 fraction, not the raw
  // 0-100 UI value -- matches what boot-time setup() already does
  // (src/controller.cpp). setMaxSpeedPct() is a RoboClaw-only convenience
  // wrapper; other dome-drive variants only have the base setMaxSpeed().
  // domeDrive is null when config.txt is parsed at boot -- setup() applies
  // params.domespeed to the drive once it's constructed, so skip here.
  if (applying() && fController->fDomeDrive) {
#if DOME_DRIVE == DOME_DRIVE_ROBOCLAW
    static_cast<DomeDriveRoboClaw*>(fController->fDomeDrive)->setMaxSpeedPct(float(params.domespeed) / 100.0f);
#else
    fController->fDomeDrive->setMaxSpeed(float(params.domespeed) / 100.0f);
#endif
  }
  return true;
}

bool AmidalaConfig::cfg_domepos(const char *cmd) {
  int32_t sintarg;
  if (!sintparam(cmd, "domepos=", sintarg))
    return false;
#ifdef RDH_SERIAL
  if (applying()) Serial.print("NEWPOS: ");
  if (applying()) Serial.println(sintarg);
  if (applying()) fController->fAutoDome.setAbsolutePosition(sintarg);
  return true;
#else
  return false;
#endif
}

bool AmidalaConfig::cfg_domepos2(const char *cmd) {
  int32_t sintarg, sintarg2;
  if (!sintparam2(cmd, "domepos=", sintarg, sintarg2))
    return false;
#ifdef RDH_SERIAL
  if (applying()) Serial.print("NEWPOS: ");
  if (applying()) Serial.println(sintarg);
  if (applying()) fController->fAutoDome.setAbsolutePosition(sintarg, sintarg2);
  return true;
#else
  return false;
#endif
}

bool AmidalaConfig::cfg_domerpos(const char *cmd) {
  int32_t sintarg;
  if (!sintparam(cmd, "domerpos=", sintarg))
    return false;
#ifdef RDH_SERIAL
  if (applying()) Serial.print("NEWPOS: ");
  if (applying()) Serial.println(sintarg);
  if (applying()) fController->fAutoDome.setRelativePosition(sintarg);
  return true;
#else
  return false;
#endif
}

bool AmidalaConfig::cfg_domerpos2(const char *cmd) {
  int32_t sintarg, sintarg2;
  if (!sintparam2(cmd, "domerpos=", sintarg, sintarg2))
    return false;
#ifdef RDH_SERIAL
  if (applying()) Serial.print("NEWPOS: ");
  if (applying()) Serial.println(sintarg);
  if (applying()) fController->fAutoDome.setRelativePosition(sintarg, sintarg2);
  return true;
#else
  return false;
#endif
}

bool AmidalaConfig::cfg_domehome(const char *cmd) {
  AmidalaParameters &params = P();
  if (!intparam(cmd, "domehome=", params.domehome, 0, 360))
    return false;
#ifdef RDH_SERIAL
  if (applying()) fController->fAutoDome.setDomeHomePosition(params.domehome);
#endif
  return true;
}

bool AmidalaConfig::cfg_domemode(const char *cmd) {
  AmidalaParameters &params = P();
  if (!intparam(cmd, "domemode=", params.domemode, 1, 5))
    return false;
#ifdef RDH_SERIAL
  if (applying()) fController->fAutoDome.setDomeDefaultMode(params.domemode);
#endif
  return true;
}

bool AmidalaConfig::cfg_domeseekr(const char *cmd) {
  if (!intparam(cmd, "domeseekr=", P().domeseekr, 1, 180))
    return false;
  applyDomePositionParams();
  return true;
}
bool AmidalaConfig::cfg_domeseekl(const char *cmd) {
  if (!intparam(cmd, "domeseekl=", P().domeseekl, 1, 180))
    return false;
  applyDomePositionParams();
  return true;
}
bool AmidalaConfig::cfg_domefudge(const char *cmd) {
  if (!intparam(cmd, "domefudge=", P().domefudge, 1, 45))
    return false;
  applyDomePositionParams();
  return true;
}
bool AmidalaConfig::cfg_domespeedhome(const char *cmd) {
  if (!intparam(cmd, "domespeedhome=", P().domespeedhome, 1, 100))
    return false;
  applyDomePositionParams();
  return true;
}
bool AmidalaConfig::cfg_domespeedseek(const char *cmd) {
  if (!intparam(cmd, "domespeedseek=", P().domespeedseek, 1, 100))
    return false;
  applyDomePositionParams();
  return true;
}
bool AmidalaConfig::cfg_domespeedmin(const char *cmd) {
  if (!intparam(cmd, "domespeedmin=", P().domespeedmin, 0, 30))
    return false;
  applyDomePositionParams();
  return true;
}
bool AmidalaConfig::cfg_domedecelzone(const char *cmd) {
  if (!intparam(cmd, "domedecelzone=", P().domedecelzone, 5, 90))
    return false;
  applyDomePositionParams();
  return true;
}

// ---- RoboClaw dome drive parameters (parsed regardless of active dome
//      drive so config.txt is portable between builds) ----------------------
// domeDrive is null when config.txt is parsed at boot (constructed later in
// AmidalaController::setup(), which re-applies each of these params to it
// once it exists) -- only a live post-boot change needs to apply here.

bool AmidalaConfig::cfg_domercaddr(const char *cmd) {
  AmidalaParameters &params = P();
  if (!intparam(cmd, "domercaddr=", params.domercaddr, 128, 135))
    return false;
#if DOME_DRIVE == DOME_DRIVE_ROBOCLAW
  if (applying() && fController->fDomeDrive)
    static_cast<DomeDriveRoboClaw*>(fController->fDomeDrive)->setAddress(params.domercaddr);
#endif
  return true;
}

bool AmidalaConfig::cfg_domercchan(const char *cmd) {
  AmidalaParameters &params = P();
  if (!intparam(cmd, "domercchan=", params.domercchan, 1, 2))
    return false;
#if DOME_DRIVE == DOME_DRIVE_ROBOCLAW
  if (applying() && fController->fDomeDrive)
    static_cast<DomeDriveRoboClaw*>(fController->fDomeDrive)->setChannel(params.domercchan);
#endif
  return true;
}

bool AmidalaConfig::cfg_domercqpps(const char *cmd) {
  AmidalaParameters &params = P();
  if (!intparam(cmd, "domercqpps=", params.domercqpps, 1, 65535))
    return false;
#if DOME_DRIVE == DOME_DRIVE_ROBOCLAW
  if (applying() && fController->fDomeDrive)
    static_cast<DomeDriveRoboClaw*>(fController->fDomeDrive)->setQPPS(params.domercqpps);
#endif
  return true;
}

bool AmidalaConfig::cfg_domefront(const char *cmd) {
  AmidalaParameters &params = P();
  if (!intparam(cmd, "domefront=", params.domefront, 0, 359))
    return false;
#if DOME_DRIVE == DOME_DRIVE_ROBOCLAW
  if (applying() && fController->fDomeDrive)
    static_cast<DomeDriveRoboClaw*>(fController->fDomeDrive)->setFrontOffset(params.domefront);
#endif
  return true;
}

bool AmidalaConfig::cfg_domestall(const char *cmd) {
  AmidalaParameters &params = P();
  if (!intparam(cmd, "domestall=", params.domestall, 100, 5000))
    return false;
#if DOME_DRIVE == DOME_DRIVE_ROBOCLAW
  if (applying() && fController->fDomeDrive)
    static_cast<DomeDriveRoboClaw*>(fController->fDomeDrive)->setStallTimeout(params.domestall);
#endif
  return true;
}

bool AmidalaConfig::cfg_drivecenter(const char *cmd) {
  return boolparam(cmd, "drivecenter=", P().drivecenter);
}
bool AmidalaConfig::cfg_domeerrlog(const char *cmd) {
  AmidalaParameters &params = P();
  if (!boolparam(cmd, "domeerrlog=", params.domeerrlog))
    return false;
#if DOME_DRIVE == DOME_DRIVE_ROBOCLAW
  if (applying() && fController->fDomeDrive)
    static_cast<DomeDriveRoboClaw*>(fController->fDomeDrive)->setErrorLogging(params.domeerrlog);
#endif
  return true;
}
