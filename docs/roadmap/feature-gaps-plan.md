# Feature gaps plan

The checklist is [feature-gaps-tasks.md](feature-gaps-tasks.md). This file has the detail for each
task: why it matters, where the code is, how to build it, and how to know it's done. Task IDs match
the checklist.

## Background

Republic Command (republiccommand.com, 2026) is a closed, account-gated droid control system. It uses
five ESP32-S3 board roles paired over ESP-NOW: Central (drive, dome, RC, sound, routines), Motion
(servos, LED strips, serial accessories), MotionFX (adds dome lighting), Effects (AstroPixels), and
Display (a touchscreen watch). Its site lists features and safety behaviour in detail. This plan closes
the gaps a builder would notice, in Amidala's own style. It does not copy RC's architecture, names or
UI.

Amidala already leads in:

- open source, with no account or licence;
- a CAN motion permit that stops every moving board when it goes quiet;
- DPS power monitoring with power cutoffs;
- controller choice (XBee pocket remote, Snips, Bluetooth gamepad, RC PPM);
- the firmware board guard on Wi-Fi updates;
- CAN firmware updates;
- a browser USB installer (`wizard/firmware-installer`).

Don't trade any of these away.

## Rules for every task (read before picking one up)

These come from `AGENTS.md` and the global instructions. Agents and people both follow them.

- One task per PR on its own branch off up-to-date `main`. Rebase, never merge. Never push to `main`.
- New logic goes in plain, Arduino-free headers or classes with unit tests in `test/`. Keep hardware
  adapters thin.
- Settings are runtime config (`params.h` plus a `config.cpp` key plus `web_api.h` plus a web SCHEMA
  row) and apply live where possible. Use `restart:true` only when they can't.
- Never edit `include/web_pages.h`. Edit `web/` and run `python3 scripts/embed_web.py`. Mock any new
  endpoint in `scripts/web_dev.py`.
- Never show GPIO numbers in the UI. Use `pinLabel()`.
- Before pushing, run:
  - `pio test -e native`, `pio test -e native-v2`, `pio test -e native-v2lite`;
  - `scripts/coverage.sh --fail-under 80`;
  - `pio run -e esp32s3-n16r8 && pio run -e esp32s3-v2 && pio run -e esp32s3-v2lite`.
- Code for CAN stays inside `#if AMIDALA_HAS_CAN`. After touching it, run the V1 `nm` check from
  `AGENTS.md`.
- A new way to stop the droid goes through `MotorLock`, so CAN boards hear it through the motion permit.
- Hardware behaviour the tests can't prove goes on a "Bench check" list in the PR body. Never claim
  it's hardware-verified.
- When a task is done, tick it in the tasks file in the same PR, with the PR number.

## Phase 1: Safety hardening

### P1.1 Loop watchdog and reset reason

**Why.** Nothing restarts Amidala if `loop()` hangs. A hang with a motor commanded keeps that command
alive, as long as the motor controller keeps obeying its last input (see P1.2). `grep esp_task_wdt`
finds nothing.

**How (done in #303).**
- `include/loop_watchdog.h`: `begin()` at the end of `setup()` reconfigures the core's task
  watchdog to 8 s (longer than WebServer's 5 s wait for a stalled upload chunk) with panic on, and
  calls `enableLoopWDT()`. The core then feeds it once per `loop()` pass.
- `loop_watchdog::feed()` is called wherever one pass blocks for long:
  - the Wi-Fi update and CAN image upload handlers, per chunk;
  - the SD sound scan, per file;
  - file downloads (power logs, debug logs, config.txt), which now go through `streamFileFed()`
    in `src/wifi_ap.cpp` instead of `WebServer::streamFile()`.
- Boot-time work (config load, the first sound scan) runs before `begin()`.
- `include/reset_reason.h` names `esp_reset_reason()`'s codes and flags the unexpected ones.
  `controller.cpp` static_asserts the codes against ESP-IDF. The reason is in `/api/info`
  (`reset_reason`, `reset_unexpected`), on the console at boot, and in Diagnostics' "Last Start" row
  (amber when unexpected).

**Done when.**
- Tests cover the reset-reason text (`test/test_reset_reason`, `test_web_pages`).
- **Bench check:**
  - a Wi-Fi firmware update, a multi-MB power log download over the AP, and a sound rescan don't
    restart the board;
  - Diagnostics says "restart" after a restart from the UI, and "power on" after a power cycle.
  - A deliberate hang is left to the bench, with a temporary `while(1)` build; there's no hang
    command in the firmware.

### P1.2 Motor controllers stop by themselves when Amidala goes quiet

**Why.** If Amidala freezes, crashes or loses its serial link, the motor controller should stop on its
own.

**What was there.**
- Reeltwo's Sabertooth `setup()` sends a 950 ms serial timeout once, but Sabertooth forgets it when its
  power goes off. A controller that powers up after Amidala, or comes back after a power stop, ran
  without it.
- Roboteq serial gets `^RWD 100` in Reeltwo's `setup()`. Roboteq's own default watchdog (1 s) covers
  a power cycle.
- RoboClaw never got a serial timeout.
- PWM outputs keep sending the last pulse while the chip runs.

**How (done in #304).**
- `include/motor_guard.h` (pure, tested):
  - `TimeoutRefresh` resends the timeout every 2 s, and gives up on a controller that refused the
    first request (old RoboClaw firmware);
  - `FreezeGuard` trips once per loop stall longer than 1 s;
  - pulse/duty maths.
- `src/motor_guard.cpp`:
  - Sabertooth drive and dome, and RoboClaw (`DomeDriveRoboClaw::sendSerialTimeout`), get their
    timeout resent from `animate()`. The RoboClaw sends a speed every 25 ms in every active state,
    so 0.9 s never stops a steady turn.
  - A 100 ms `esp_timer` writes each PWM motor channel's stop pulse (the midpoint of its range,
    where `emergencyStop()`'s `moveTo(0.5)` puts it) straight to LEDC when `loop()` has stalled for
    more than 1 s. Channels: drive 1/0, and dome 3 on PWM dome. The Roboteq throttle channel is left
    alone. The loop logs the stall when it comes back.

**Bench check:**
- wheels up: a temporary `while(1)` build stops PWM motors within about 1 s, and Sabertooth/RoboClaw
  within about 1 s;
- power-cycle a Sabertooth while Amidala runs, then repeat the hang: it still stops;
- normal driving and dome turning are unchanged.

### P1.3 Drive modes with acceleration

**Why.** Drive acceleration was hard-coded off (`#define SCALING false`). Builders want a gentle mode for
crowds and a full-speed one for open floors, each with its own ramp.

**How (done in #306).**
- `include/drive_modes.h` (pure, tested). Three modes: `drivemode1-3=name,top%,speedup,slowdown`, and
  `drivemodeboot=1-3`.
  - Defaults: Crowd 35 %/60/30, Normal 100 %/instant (the boot mode, so upgrades drive as before),
    Smooth 100 %/30/15.
  - Smoothing is Reeltwo's TankDrive scale (1 is instant). Turning uses double the speed-up scale, as
    the old fixed settings did.
- The mode's top speed multiplies the speed-button cap (`driveModeFraction()` in `controller.h`), for
  Roboteq's throttle pin too.
- Stops never ramp: Reeltwo zeroes the motors on `stop()`, disable, hard stop and a lost stick.
- Button action 16 (`kDriveMode`): choice 0 is the next mode, 1-3 picks one. It works on XBee, Snips,
  BT and gestures.
- Settings apply live. The current mode resets to the boot mode every boot.
- Controllers page: a "Drive Modes" section and "Drive Mode" button actions. `drivemodecur` is in
  `/api/config`.
- `ACCELERATION_SCALE`, `DECELRATION_SCALE` and `SCALING` are gone from `drive_config.h`.

**Bench check:** wheels up:
- each mode ramps differently;
- a mode button switches and the Monitor names the mode;
- e-stop and motors-off stop instantly in Smooth and Crowd;
- the speed buttons still step within a mode.

### P1.4 No updates or restarts while moving

**Why.** `restartBlocked()` only blocked during a CAN update. A Wi-Fi firmware update or a restart
started while the droid moved cut the motor commands mid-move.

**How (done in #307).**
- `include/stillness.h` (pure, tested): a tracker the loop samples with `Motion::driving()` (the
  drive stick past its deadzone) and `Motion::domeMoving()`. The droid is still once nothing has
  moved for 3 s, which covers a smoothed drive mode easing to a stop.
- A part whose motors are locked (e-stop, switched off, power stop) never blocks, so pressing E-stop
  is always a way through, even with a drifting stick.
- `restartBlocked()` returns its reason. That gates `/update`, `/api/reboot`, the `reboot` command
  and the CAN-update rules already in place.
- `GET /api/restartcheck` (200, or 409 with the reason) lets the update page refuse before
  uploading. A 409 reads "Not updated: …".
- Motors during an accepted update: unchanged. The OTA upload already triggers an e-stop, which
  `MotorLock` and the CAN motion permit carry to every board. P2.1's restore must use the same gate.

**Bench check:**
- driving or turning the dome refuses an update or restart with the reason;
- 3 s after stopping, it proceeds;
- with E-stop on while a stick is held, it proceeds.

### P1.5 Web motion controls (audited)

**Audit (2026-12-11).**
- No web control drives the wheels.
- Nothing on any page moves the dome only while held. Droid Control's dome tab sends finite moves
  (`/api/dome`: face front, an angle, ±45°/±90°, home), STOP, and toggles (random, abs-stick).
- The servo and gadget pages send serial strings. External boards hear e-stop through WCB and the
  CAN motion permit.
- So no dead-man timeout is needed today. P4.3's hold-to-turn dome must add one (a keepalive every
  100-200 ms; stop after 300 ms without one).

**Found and fixed: #308.** The RoboClaw dome checked its enable flag only on the joystick path. A
dome move asked for after an e-stop, dome-off or power stop (from the web page, a button or random
mode) still drove the motor. Now:
- every motor command is zero while disabled;
- new moves are refused;
- homing holds.

The Reeltwo PWM/Sabertooth dome wasn't affected.

## Phase 2: Backup, restore and updates

### P2.1 Config backup and restore from the web UI

**Why.** `GET /api/configfile` (`src/wifi_ap.cpp:1870`) only shows config.txt in a viewer. Builders
want to download a backup and restore one (after an SD card dies, or to clone a droid).

**How (done in #317).**
- **Parse/apply split** (its own commit). Every `cfg_*` handler in `src/config.cpp` writes through
  `P()` and gates each side effect (drive/dome setters, servo pulses, DPS ports, debug logging,
  printing) on `applying()`. `AmidalaConfig::checkConfigText()` points `P()` at a zeroed scratch
  `AmidalaParameters` in PSRAM, silences output, sets the loading flag as boot does, and runs every
  line through the real handlers.
  - The list keys (`sstr`, `f`, `hidden`, `cat`, `estopstr`, `resumestr`) now return true when they
    accept a line. The generic `POST /api/config` refuses them, since it rewrites one line.
  - A `reboot` line fails the check: at boot it would restart the droid forever.
- `include/config_restore.h` (pure, tested):
  - `check()` skips blank and `#` lines and handles `\n`, `\r\n` and `\r` endings. A line longer
    than the console buffer is a problem, since boot would cut it short.
  - It reports the first 20 problems with line numbers, and counts the rest.
  - `gadget=` lines (read by the web server, not the parser) count as accepted. The size limit is
    64 KB.
  - `install()` writes `/config.new`, renames `config.txt` to `config.bak`, then `config.new` to
    `config.txt`, and rolls back on any failure.
  - `restorePrevious()` swaps the two through `/config.swp`, so doing it again undoes it.
- `include/config_restore_json.h` builds the report.
- **Endpoints:**
  - `POST /api/configfile` (raw text body): 409 while `restartBlocked()`; 400, 413 or 503 with the
    report; 200 and restart once installed. `?force=1` ("Restore Anyway") installs a file with
    problems as long as some lines were accepted, since boot skips lines it doesn't take (an older
    backup can have keys this firmware dropped).
  - `POST /api/configfile/previous` swaps the files back and restarts.
  - `GET /api/configfile/info` says whether there's a `config.txt` and a backup.
- **Backup & Restore page** (`/backup`; a home card and a link from Debugging):
  - Download saves `<droid name>-config-<date>.txt`, named by the browser (the board has no clock).
  - Restore shows progress: uploading, checking, restarting, reconnected. Problems are listed, and
    Restore Anyway is offered when it applies.
  - If the backup sets other Wi-Fi, the page says which network to join.
- The reconnect polling is one `waitForRestart()` in `edit.js`, used by the restart banner, the update
  page and this page.
- `web_dev.py` mocks all of it in memory. It checks keys only, against the ones `config.cpp` handles.

**Found:** `params.domeseekmin`/`domeseekmax` have no config handler, so they can't be set (the old
`example_config.txt` set them to no effect; it was replaced by a dev fixture in #318).

**Bench check:**
- download a backup, restore it: the droid restarts with the same settings;
- change a setting, restore the backup, then Restore Previous: the change comes back;
- a file with a bad line is refused with its line number and nothing changes;
- restoring while driving is refused with the reason.

### P2.2 Station mode (join home Wi-Fi)

**Why.** `WiFi.mode(WIFI_AP_STA)` is set (`src/wifi_ap.cpp:2395`), but the STA side never joins
anything. Joining the builder's home network lets the UI open on their LAN, and P2.3 needs internet.

**How.**
- Add settings: `wifistassid`, `wifistapass` (write-only in the UI, like the XBee key), and
  `wifistaon` (default off).
- Connect without blocking. Show the status and the LAN IP on the Network page. Keep the AP up.
  mDNS (`amidala.local`) should answer on both interfaces.
- **Channel conflict.** Joining a router forces the radio onto the router's channel, and the AP and
  ESP-NOW follow it. The WCB Client mesh needs every node on the same channel, so turning on station
  mode can silently break the WCB mesh. Detect it: if WCB Client is on and the station channel differs
  from the mesh channel, refuse to join with a clear explanation (or warn hard), and don't let the
  mesh die silently. Put the decision in a pure function and test it. Read
  `wcb_client_controller.cpp` and memory notes on WCB channel handling first.
- Use backoff on retries. A wrong password must not spam the radio or block the AP.

**Done when.**
- Tests cover the conflict decision and retry backoff.
- **Bench check:** the board joins a home network and the UI opens by LAN IP and by `amidala.local`;
  the WCB mesh still works when channels match, and a mismatch is refused with a clear message.

### P2.3 Check for updates from GitHub Releases

**Why.** Builders don't know when a new Amidala release exists. With P2.2 the board can check for
itself. Releases are public, so no account is needed.

**How.**
- `GET https://api.github.com/repos/PunderWorks/Amidala/releases?per_page=10` over HTTPS. Use the
  ESP-IDF certificate bundle (`esp_crt_bundle_attach`). Send a generic User-Agent with no user data.
- Pick the newest release, skipping pre-releases unless a "beta channel" setting is on. Compare with
  `FIRMWARE_MAJOR/MINOR/PATCH`. Find the asset for this board (asset names follow the env names in
  the release workflow). Show the release name, notes (the `body`, as plain text) and size.
- "Install" streams the asset straight into `Update`, through the same path and guards as a manual
  upload: `ota_guard.h` board check and `restartBlocked()`. Then restart and show the installed
  version after reconnecting.
- Provide a manual "Check now" and an optional automatic check (off by default; daily or weekly).
  The automatic check only notifies and never installs.
- Parse the JSON with a streaming or filtered parse; the releases JSON can be large. Put version
  compare, asset pick and release filtering in a pure header with tests built from recorded JSON
  fixtures.

**Done when.**
- Tests cover version comparison, the pre-release filter and asset matching for each board.
- `web_dev.py` mocks the flow.
- **Bench check:** on a home network, the board finds a release and installs it.

### P2.4 Release notes on the update page after restart

The update page shows "Updated to X.Y.Z" and that release's notes once after an update, whether
manual or P2.3. Store a "just updated from" marker in NVS, and show and clear it on the next page
load. Small; can be folded into P2.3.

## Phase 3: Servos, lighting, accessories

### D3 Decision (Jessica): where servo controllers and lighting live

Choose one:
- **(a) On the main board.** I2C PCA9685 and serial Maestro. V2 Lite has no I2C header; V1 and V2
  do, so check the pin maps.
- **(b) On CAN accessory boards.** A PunderWorks servo/lighting node takes commands over CAN.
- **(c) Both.** Main board first, with the same sequence format sent over CAN later.

Phase 3 tasks assume (c) until decided. Don't start P3.2 or later before D3 is answered.

### P3.1 PCA9685 servo outputs

Reeltwo already has `ServoDispatchPCA9685.h`.
- Add a setting to enable a PCA9685 at an I2C address, with up to 2 boards and 32 channels.
- Channels join the existing servo list after the direct GPIO servos, with the same per-servo
  settings (min/max pulse, neutral).
- Settings apply live where Reeltwo allows. Features degrade gracefully: no chip found means a status
  note, not a crash.
- Not available on V2 Lite (no I2C header). The UI hides it.

### P3.2 Pololu Maestro servo outputs

Use the Maestro's serial protocol (compact or Pololu protocol) on an assignable serial port.
- Set targets with per-servo calibration.
- Play the Maestro's stored scripts by number (a "restart script at subroutine" command).
- Put the protocol encoder in a pure header with byte-exact tests.

### P3.3 Servo calibration and groups

- Per-servo min, centre and max; reverse; speed and acceleration (Reeltwo `ServoEasing`); open and
  closed positions; a name.
- Named groups (e.g. "dome panels") that move together.
- Optional release after open/close: disable the output after a configurable delay to stop buzzing.
- A "test" control on the servo page moves one servo with a dead-man hold (see P1.5).

### P3.4 Sequences

- Define a text sequence format on SD (one file per sequence). Each step: time, servo or group,
  position, easing. Reeltwo's `ServoSequencer` can play them.
- Import and export as files. Trigger from buttons, serial strings and CAN text commands.
- Stop holds servos in place; it doesn't release them.
- Put the parser in a pure header with tests.

### P3.5 Holo projector twitch

Random pan/tilt movement for the holo projectors within bounds, with activity weights and on/off
timing. Put the random scheduler in a pure header with a seeded RNG for tests.

### P3.6 Lighting command menus

The Serial Strings page offers prebuilt command pickers for AstroPixels, PSI Pro and Flthy HP (their
public command sets), so builders don't type raw strings. This is data and UI only; the routing
already exists (serial, WCB, CAN routes).

### P3.7 Body LED strip (optional, after D3)

WS2812 strip with simple effects (solid, chase, pulse, random), colour, brightness, speed and length.
If D3 says accessories go on CAN boards, skip this on the main board.

## Phase 4: Behaviour and control

### P4.1 Routines

A named routine is a list of steps:
- run a serial string or command;
- play a sound;
- run a sequence;
- move the dome to a preset;
- wait N ms;
- set lights.

Routines run without blocking `loop()`, can be stopped, and are triggered from buttons, the web UI and
serial. Use `ServoSequencer`-style timing. The step runner goes in a pure header with tests. Storage
in config.txt or `/routines/*.txt`.

### P4.2 Personality (random behaviour)

Profiles of random actions on independent timers: dome look-arounds (the existing random dome),
random sounds, random routines, holo twitch. Rules:
- never drives the droid;
- manual dome input overrides it immediately;
- pauses while motors are locked.

The existing random dome code (`dome_drive_roboclaw.cpp`, `drive_controllers.cpp`) becomes one
behaviour. Put the scheduler in a pure header with tests.

### P4.3 Web Control page for phones

A phone and tablet friendly control page:
- big buttons in user-defined categories, each running a command, routine or sound;
- favorites;
- e-stop and resume always visible;
- dome hold-to-turn using the P1.5 dead-man rules.

The button layout is stored as config.

### P4.4 Sound catalog

Builds on native audio (V2) and HCR:
- named sounds and categories;
- import labels from file names;
- a random-sound action;
- volume steps.

Coordinate with the native audio player work already on the roadmap (`sound_library.h`). Don't
duplicate it.

### P4.5 Dome presets

Named dome angles ("front", "left 90") with import and export. "Move to preset" is an action usable
from buttons, routines and serial. Needs a homed encoder dome (Roboclaw); hidden otherwise. Homing
and stall timeouts already exist (`kHomingTimeoutMs`, `setStallTimeout`). Reuse them.

## Phase 5: Optional

- **P5.1 UI preview on the website.** Build `web/` statically with a JavaScript mock of the API
  (ported from `scripts/web_dev.py`) and publish it with the wizard on Pages, so people can click
  around with no hardware.
- **P5.2 Droid profiles on Snips.** Switch between saved droids. Snips firmware repo, not this one.
- **P5.3 Touchscreen remote.** Only if there's demand; Snips already covers handheld control.
