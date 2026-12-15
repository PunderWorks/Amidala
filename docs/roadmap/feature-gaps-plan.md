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
- So no dead-man timeout is needed today. Any future hold-to-move control must add one (a keepalive every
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

### P2.2 Release notes on the update page after restart

**How (done in #324).**
- **Noticing an update.** `include/whats_new.h` (pure, tested) with NVS storage in
  `src/whats_new.cpp`. The board keeps the version that last ran. A boot where it differs is an update
  (Wi-Fi, USB or web installer alike), and the notice stays pending, across restarts, until the update
  page shows it. With nothing stored (a new board, or the first firmware with this) the notice still
  shows, without a "from".
- **Notes built in.** The droid's network has no internet. `scripts/release_notes.py` (a pre-build
  script) embeds the release's notes: `build-firmware-matrix.yml` fetches the published release's body
  and passes `AMIDALA_RELEASE_TAG` and `AMIDALA_RELEASE_NOTES_FILE`.
  - The script drops the "Prebuilt binaries" paragraph and caps the notes at 6 KB.
  - It fails the build if the tag doesn't match `version.h`.
  - Other builds have no notes, and the page links to the release on GitHub.
  - The workflow now checks out the release tag, so a manual re-run builds that release's code rather
    than `main`.
- **API.** `GET /api/whatsnew` returns the version, `from`, `pending` and the notes.
  `POST /api/whatsnew/seen` clears the notice.
- **UI.**
  - The home page shows "Updated to vX from vY. See what's new" (dismissable) while the notice is
    pending.
  - The update page has a Release Notes section (Markdown rendered after escaping) and shows the new
    notes in the success box after a Wi-Fi update.
- `web_dev.py` mocks it (`--no-notes` for a non-release build).

**Bench check:**
- after an update, the home banner appears, and opening it shows the notes once;
- it doesn't come back after a restart once seen;
- a release image shows its notes, and a local build shows the GitHub link.

## UI polish

### U1 Droid Control first on phones

**Why.** On a phone you're usually standing next to the droid wanting to drive it or trigger
something, not configure it. The Droid Control card was the first of the Tools, below every
configuration card.

**How.** On narrow screens only, show Droid Control at the top of the home page. Leave the desktop
layout as it is.

### U2 Audit every page on desktop and phone

**Why.** The phone header bug (#320) hid E-Stop on every page and nobody saw it. Other pages
probably have layout problems that only show at phone width or once an editor is open.

**How.**
- With `scripts/web_dev.py` and `scripts/ui_screenshot.mjs`, shoot every page at 900 px and 390 px
  (and light theme): as it loads, and with each editor, dialog or expanded row open (`--eval` sets
  those up).
- List the problems in one report, then fix them in a few grouped PRs, each with before/after
  screenshots.

**Done (2026-12-11).** Desktop held up; phones didn't. #325 fixed an empty What's-new bar on the
home page, #326 made editing work on a phone (the shared edit row, Servos as cards, the command
editor, XBee status) and #327 stopped Power, Droid Control's tabs, Controllers, Foot Drive and
Monitor running off the screen. Left alone: the light-theme toggle's faint border, and RC Radio's
two near-identical info boxes.

## Phase 3: Commands and Maestro

### D3 Decided (Jessica, 2026-12-15): Amidala conducts, accessory boards perform

Amidala doesn't drive servos or lighting itself. Accessory boards do: AstroPixels (logics, PSI,
holoprojectors with their own twitch), a Maestro, a PCA9685 on another controller, a body controller.
Amidala's job is to send them the right commands at the right time, over serial, the WCB mesh or
CAN. So Phase 3 is about making those commands easy to build and to put on a timeline:

- a library of known commands, and pickers that build command strings from it;
- Maestro control, first through the WCB and later on Amidala's own serial port;
- sequences (timed lists of commands), with a builder page. These moved to
  [their own phase](#sequences-before-phase-6), just before Phase 6, keeping their IDs.

Amidala's own outputs stay as they are, with no new output hardware:
- **Native servos.** Up to 8 channels, on header pins given the servo role on the Pins page, with
  limits, neutral, trim, speed and reverse on the Servos page. Some channels are taken by the build:
  PWM drive uses channels 1 and 2 (and 3 for the Roboteq throttle on `ROBOTEQ_PWM`, or 5 on
  `ROBOTEQ_PWM_SERIAL`), and PWM dome uses 4. The rest are free, and sequences can move them
  (P3.4).
- **Digital outputs.** On, off or toggle, through a transistor or relay, are the only direct light
  control: a lamp, a relay or a single LED. Addressable strips and effects stay on accessory boards
  (AstroPixels and similar).

The tasks this decision dropped are listed under [Dropped](#dropped-2026-12-11).

### P3.1 Command library

A data file of known commands, grouped by device: AstroPixels, PSI Pro, Flthy HP, the WCB (including
its Maestro, MP3, DFPlayer, HCR and WLED commands) and Amidala's own `MA,` commands for a Maestro on
its own port. Jessica's body and dome controllers (`BD:`, `DM:`) are left out: their commands are
custom to her droid. Done in #335: `web/assets/command-library.js`, checked by
`test/test_command_library`. Each template is the device's real syntax; whether a command fits the
droid's delimiter is the picker's check (P3.2), since `:` splits Marcduino and WCB commands and `|`
splits FlthyHP and PSI Pro durations.

- Each entry has a name, a short description and a template with typed parameters (a choice list, a
  number with a range, or text), e.g. AstroPixels "holo effect" takes a holo (front, rear, top, all),
  an effect and a duration.
- Take every command set from its project's public documentation, and cite the source and version in
  the file. Don't write a command from memory.
- Pure data, embedded with the web UI, so adding a device needs no firmware change. Keep it small:
  it's served from flash.
- A test fills in every template with each parameter's limits and checks that the result is valid:
  under the 100-character limit for a command, no stray delimiter, and every parameter used.

### P3.2 Command pickers on the Commands page

"Add from library" on the Commands page: pick a device, then an action, then fill in its parameters,
see the resulting string, and save it as an ordinary command (name, string, category). Raw strings
still work as they do today.

- By default, show only the devices this droid has set up: configured gadgets, serial ports, CAN
  routes and the WCB. "Show all" lists the whole library.
- Editing a command made from the library reopens the picker with its parameters filled in when the
  string still matches the template, and falls back to the raw editor when it doesn't.

**Done (#338).** `web/assets/command-picker.js`, tested by `scripts/test_command_picker.mjs`
(Node's runner, in CI).
- Amidala can't see what sits behind a WCB, so "this droid's devices" are the ones its settings
  point at (the Maestro port for `MA,`, the main port or mesh for the WCB) plus any device a saved
  command already uses.
- An accessory board's command can be sent through a WCB serial port (`;S2:OP00`), and reads back
  that way.
- When the command contains the droid's delimiter, the picker shows the lines it would really go
  out as.

### P3.3 Maestro

Issue #275. Decided with Jessica (2026-12-15): two separate paths.

**On a WCB:** use the WCB's own Maestro commands; Amidala sends them like any other command and
needs no Maestro code for this. WCB firmware 6.0 and later has them:
- `;Mxyy` runs subroutine `yy` on Maestro `x` (0 = every Maestro);
- from WCB 6.2.0, there are also servo commands such as `;M2,setTarget,0,6000`, `;M2,stopScript` and
  `;M0,goHome`;
- the WCBs learn which board hosts which Maestro (`?MAESTRO` routing table), so a command reaches a
  Maestro on any WCB.

Source: the WCB wiki's Maestro Control and Command Reference pages. These commands go in the P3.1
library, with the WCB version each needs. Still to check on the bench: whether a `;M` command that
Amidala broadcasts to every WCB runs once or once per WCB. HCR commands did the latter (#219). If so,
send Maestro commands only to the WCB that hosts that Maestro, the way `sendHcrToHost()` sends HCR
commands. (The WCB client library could also send raw Pololu bytes to one WCB port with `sendRaw()`.
That was considered and left out: the WCB's own commands cover it.)

**On Amidala's own serial port** (done):
- `maestroport` (none, serial1 or serial2), `maestrobaud` and `maestrodev` on the Serial Ports page.
  All apply live. The Maestro gives way to the dome/drive link and the power boards.
- `MA,...` commands, using the WCB's words: `MA,sub,4`, `MA,sub,4,2000`, `MA,stopScript`,
  `MA,goHome`, `MA,setTarget,0,6000`, `MA,setSpeed,0,10`, `MA,setAccel,0,20`. `MA5,...` sends to
  device 5. Each is turned into Pololu-protocol bytes and written to the Maestro's port.
- `maestro_protocol.h` (byte-exact, checked against Pololu's user guide) and `maestro_command.h`
  (the parser and the splitter that pulls Maestro pieces out of a command string), tested in
  `test/test_maestro`.

**Follow-up: the main port** (Serial 0 on V1, SERIAL 3 on V2), for builds with no WCB on it
(Jessica, 2026-12-15). Done in PR #334 (`maestroport=main`), which:
- stops writing text commands to it, so they go to CAN, the mesh or nowhere;
- runs it at `maestrobaud` instead of `serialbaud`;
- refuses a power board "through a WCB", and HCR audio, both of which need that port (HCR audio
  takes the port even when its commands go over the mesh: the HCR library reopens it at its own
  baud);
- hides it as a Send target in the Serial Monitor.

### P3.7 Commands to Amidala from other boards

Decided by Jessica on 2026-12-15, to be built after P3.2. A daughter board's sequence (a WCB stored
sequence, a body controller, a CAN board) should be able to drive Amidala in return, starting with
positioning the dome. Today Amidala drops every command sent to it:
- Main port (Serial 0 / SERIAL 3): lines only reach the Serial Monitor. A power board behind a WCB
  has its own parser, which understands only power-board lines.
- Serial 1 and 2: read only by the Serial Monitor, and only while no link holds the port.
- WCB Client mesh: lines go to the power-board parser, then the monitor.
- CAN: Amidala only sends text commands; its node has no handler for commands sent to it.
- Only the USB console's `dome=` command moves the dome, and only with a RoboClaw dome. Other dome
  drives ignore it silently. The console's `dp=` command parses a value and does nothing.

The plan:
- One pure, tested dispatcher for an allowlist of commands, starting with the dome: go to an angle,
  relative move, front, home, stop, random on/off, and pausing and resuming automatic dome
  behaviour. It never changes settings, so a stray line on a wire can't rewrite the config.
- Fed by every inbound path: main-port lines (not while the Maestro has the port), WCB mesh lines
  and a CAN text-command handler on Amidala's node. Power-board lines still go to their parser
  first. If PunderCAN has no receive side for text commands yet, that part goes into PunderCAN
  first.
- A prefix that's clearly Amidala's (e.g. `AM:DOME,90`, spelling to be decided), because the WCB
  broadcasts lines to every port, so Amidala sees traffic meant for other boards.
- Motion obeys `MotorLock` as controller input does: nothing moves under an e-stop, a power stop or
  switched-off dome motors. Positioning needs the RoboClaw's position sensing; on other dome drives
  the command is refused with a reason, not silently ignored.
- The new commands go into the command library (P3.1), so the picker and the sequence builder offer
  them.

**Done (#339, bench).** Spelled `AM,DOME,...` (Jessica, 2026-12-15): commas and no colon, so a
sender that splits at `:` can't cut it. `include/amidala_command.h` parses, checks and routes,
and `test/test_amidala_command` tests it.
- **Commands:**
  - `<angle>`, `+n`/`-n`, `FRONT`, `HOME`, `STOP`;
  - `RANDOM,ON|OFF`;
  - `PAUSE[,s]`, `RESUME`.
- **Where they're read:**
  - main-port lines (from both of its readers);
  - WCB mesh lines;
  - CAN, through PunderCAN's `TextCommandServer`, which already existed, so PunderCAN needed no
    change. Its answer is the result and the reason.
  - the USB console and the Serial Monitor's Send.
- **Run locally:** a button or saved command that sends `AM,...` runs it on Amidala instead of
  sending it out, so the library entries ("Amidala itself") work from the Commands page too.
- **Refusals:** each one is logged with its reason.
  - Every command needs a RoboClaw dome.
  - Moves are refused under MotorLock, and before calibration or homing.
  - Stop, random off, pause and resume always run.
- **Left for later:** Serial 1 and 2 (they're usually a motor link or a power board).

## Phase 4: Sound and behaviour

Reordered by Jessica on 2026-12-15: these smaller items come before sequences, which are a big
piece of work. The order is P4.5, P4.3, P4.6, P4.4. Event profiles (P4.2) moved out to issue #348.

### P4.1 Routines (merged into P3.4)

Routines are sequences: see [P3.4](#p34-sequences). Merged by Jessica on 2026-12-15.

### P4.2 Event profiles (moved to #348)

Moved out of this plan by Jessica on 2026-12-15 and tracked in issue #348. The original notes:

Profiles for special events (Christmas, Halloween, a convention). Switching to one changes how the
droid behaves for the event, for example:
- turning off certain servos or behaviours;
- picking special light colours or modes;
- picking special sounds or a sound set.

Details to settle when we get here: what a profile can change (a set of config overrides is the
simple version), how it's switched (web UI, a button), and whether it survives a restart. Lights are
commands to accessory boards (D3), so a profile's light choices are commands or sequences (P3.4).
Sound options depend on P4.3.

### P4.3 Sound catalog

Builds on native audio (V2) and HCR:
- named sounds and categories;
- import labels from file names;
- a random-sound action;
- volume steps.

Coordinate with the native audio player work already on the roadmap (`sound_library.h`). Don't
duplicate it.

**Testing a sound from the web UI** (Jessica, 2026-12-15): each sound in the catalog gets play and
stop buttons, so a builder can hear it before giving it a name or a category. Use the same controls
as the HCR WAV list (P4.5). No pause: the HCR has no pause command, and play and stop are enough
(Jessica, 2026-12-15).

**Progress.**
- **Part 1 (#344, bench): the native player.** `audiohw=native` ("Amidala (own player)") on the full
  V2 only; V1 and V2 Lite refuse it and carry none of it.
  - `include/native_audio.h`: one sound at a time with a queue of 8; "play now" stops the current
    one; a folder name plays a random sound from it; one volume for every wheel; mute. Tested
    natively.
  - `src/native_player.cpp`: a task on core 0 decodes WAV and MP3 (vendored dr_wav 0.14.6 and
    dr_mp3 0.7.4, public domain / MIT-0) to the PCM5102A through IDF's `i2s_std` driver, with the
    mute pin low between sounds.
  - A Sounds page (`/sounds`, its own tile on the home page) for viewing, trying and uploading
    sound files (Jessica, 2026-12-15). `/sounds` shows a tile per folder, then its own sounds; a
    folder shows its sounds under a `Sounds › happy` breadcrumb (the folder is the URL's `#hash`).
    Only sounds have a ▶; no random-play button. One Stop, and Rescan. Tiles rather than a list so
    a big card doesn't make a long page. `POST /api/sounds/play` and `/api/sounds/stop`. With an
    HCR the page shows the HCR's WAV list (P4.5) instead; the Audio page keeps the settings and
    links there.
  - Upload (`POST /api/sounds/upload?folder=&replace=`, `include/sound_upload.h`, tested
    natively): into the open folder or a new one, through a hidden temp file renamed into place,
    with the library's naming rules. Replacing a sound asks first. Refused while the droid moves
    (`restartBlocked()`), since the upload holds up `loop()`.
- **Organizing (stacked on #344, bench):** make an empty folder, delete an empty one, and move sounds
  between folders by drag and drop (onto a folder tile, the "Sounds" breadcrumb or the "Move to" bar),
  or on a phone with Select mode and the bar (Jessica, 2026-12-15). `include/sound_organize.h`,
  tested natively; the library keeps a folder list so empty folders show. `POST /api/sounds/folder`,
  `/folder/delete` and `/move`.
- **Decided (Jessica, 2026-12-15):** folders are the categories; there's no separate category
  list. The web UI only plays individual sounds, never a random one from a folder. "Volume steps"
  means volume control: set the level, mute, and volume up/down (the Snips step buttons). The volume
  wheel, the step buttons and mute already drive native audio through `AudioBackend`.
- **Part 2 (bench): `AM,AUDIO,...` commands** (`include/amidala_command.h`, tested natively):
  `PLAY,<sound or folder>` (the rest of the line is the name, so commas are fine; Amidala's own
  player only), `STOP`, `VOL,<0-100>`, `VOL,+n/-n`, and `MUTE,ON/OFF/TOGGLE`. Volume is live, not a
  setting. In the command library's "Amidala itself" device, so buttons and saved commands can use
  them, and other boards can send them over serial, the WCB mesh or CAN's text command.
- **Part 3 (bench): CAN audio services** (PunderCAN `punderworks.audio`, already in v0.3.1).
  `audio.Play` (238) plays a sound or folder by name, now or queued, tagged with the caller's node
  and token; `audio.Control` (239) stops, sets the volume and mutes, the same as `AM,AUDIO`;
  `audio.Status` (20720) goes out on every change and at 1 Hz while Amidala's own player is the audio
  board, with what's playing for whom and the last sound that ended and why. Logic in
  `include/can_audio.h` (tested natively), the node adapter in `include/can_audio_server.h`, and the
  player's tags and finish reasons in `native_audio.h`. V2 Lite answers Play with `RESULT_NO_AUDIO`.
  With this, P4.3 is done.

### P4.4 Musing from a sound category

Added by Jessica on 2026-12-15. Muse (random idle chatter) today belongs to the HCR: Amidala turns it on
and off and sets its interval (`AudioBackend::setMuse()`, `HcrAudio`'s `museRange()`), and the HCR
picks the sounds itself. Native audio (V2) has no muse yet.

Give native audio a muse that plays a random sound from a chosen category of the P4.3 sound catalog
(e.g. "chatter" or "beeps") at a random interval. Use the same on/off toggle (the `kHCRMuse` button
action, generalised to any backend), the same min/max interval settings, and mute. It also needs:
- no back-to-back repeats;
- a pause while another sound plays, a sequence runs, or the droid is e-stopped;

Depends on P4.3 for categories. Coordinate with the native audio player work, as P4.3 does.

**Done (#350).** `include/native_muse.h`, run by `NativeAudio::museTick()`:
- a random sound from `musefolder` (empty for the whole library), every `mindelay`-`maxdelay` seconds
  (default 60-120), counted from the last time the player was busy;
- quiet while a sound plays or is queued (a button, a command, CAN), muted, e-stopped, or just after a
  sequence starts (the Snips screen's sequence name, until P3.4 gives a runner to ask: #351);
- no back-to-back repeats; settings apply live on native audio; the muse toggle works on either board.
Choosing a category per event profile goes with #348.

### P4.5 HCR WAV list on the Audio page

Added by Jessica on 2026-12-15. Vocalizer firmware (hex) v7 can list the WAV files on its SD card,
and [HCR API 1.1.0](https://github.com/thePunderWoman/HumanCyborgRelationsAPI) supports it:
`RequestWAVInfo(index)` sends `<QLn>`, and each reply (`QL,index,number,duration,name`) comes back
through `update()` to `onWAVInfo()` as an `HCRWAVInfo` (file number, length in ms, name).
`GetWAVCount()` gives the number of files. `HCR_BUFFER_SIZE` is now 64 by default, so names of up
to about 38 characters fit.

- Bump `HumanCyborgRelationsAPI` to `1.1.0` in `platformio.ini`, in the firmware envs and
  `env:native` alike (they must stay on the same tag).
- Read the list in the background, one request per reply, without blocking `loop()`. Keep it in
  memory with its count. Re-read it on request ("Refresh") and when the HCR reconnects. Put the
  stepping logic (next index, end of list, a timeout when an older firmware never answers) in a
  pure header with tests.
- On the Audio page, when the audio board is an HCR: the list of WAVs (number, name, length), each
  with play and stop. Play sends `PlayWAV` on a chosen channel (A or B). Show "This HCR doesn't
  list its files (needs vocalizer firmware v7)" when nothing comes back, and an empty list when the
  card has no WAVs.
- Works over every HCR link Amidala supports (direct serial and through the WCB, `hcrlink`); check
  that replies make it back through the WCB route.
- Mock it in `scripts/web_dev.py`, and add screenshots to the PR.

**Progress.**
- **Done (#343, bench).** HCR API 1.1.0. `include/hcr_wav_list.h` picks `<QL>` replies out of the main
  port's traffic and reads the list one entry per reply (1.5 s timeout, 2 retries, at most 255 files).
  The Audio page's "Sound Files" section lists the WAVs, with play and stop on channel A or B.
- **Found:** `HCRVocalizer::update()` read one byte per loop from the main serial port, which the
  Serial Monitor tap and `AM,...` commands share, so it could take bytes from them. Amidala no longer
  calls it: the shared reader hands the HCR its replies (`AmidalaAudio::onHcrByte()`).

### P4.6 Play a WAV from a button

Added by Jessica on 2026-12-15. On the Controllers page, the button action list gets "Play a WAV":
pick a WAV from the HCR's list (P4.5), or from the sound library on native audio (P4.3), and the
channel (A or B on an HCR). Buttons on every controller and gestures get it, like the other actions.

- Store the WAV's number and channel in the button action, not its name, so it still works before
  the list has been read. Show the name when the list has it.
- Look at the existing `ButtonAction::kSound` (sound bank and sound) first: it can't play on an HCR
  today (`HcrAudio::playSound()` refuses). Decide whether "Play a WAV" replaces it or sits beside it,
  and keep saved configs loading either way.
- Nothing happens, and the Controllers page says why, when the audio board can't play WAVs.

**Progress.**
- **Decided (Jessica, 2026-12-15):** a button action on the Controllers page, not a command picked on
  the Commands page.
- **Decided (Jessica, 2026-12-15):** on native audio, a button can play one chosen sound or a
  folder, which plays a random sound from it each press.
- **Done (#349):** action type 17, "Play a Sound" (`include/button_sound.h`), beside `kSound`,
  which still loads but plays on no supported board. A sound library name lives in a 64-slot pool
  in params, since an action holds only two bytes; an HCR WAV is stored by number and channel.

## Phase 5: Amidala on the PunderWorks site

Not optional. The PunderWorks site (the `PunderWorks/punderworks` repo, Astro) describes the
Amidala boards (`src/content/boards/amidala.md`, `amidala-lite.md`) but not what it's like to run a
droid on Amidala. Republic Command's site sells the experience; Amidala needs a page that does the
same, and says what sets it apart: open source (GPL-2), free, and no account needed.

### P5.1 Amidala feature page

**Why.** Builders pick a control system from its website. The board page lists hardware; nothing
shows the web UI, Droid Control on a phone, the safety work or how much is configurable without
editing code.

**How.**
- A page on punderworks.com for the Amidala experience, linked from the board pages, in the site's
  own style.
- A section per area, each with what it does, why it's good and real screenshots: Droid Control
  (phone first), drive and dome (drive modes, center-stick safeguard, dome flick), controllers
  (XBee, Snips, Bluetooth, RC; buttons, gestures, analog triggers), commands and gadgets, audio,
  power (DroidPowerSense circuits, graphs, cutoffs), safety (e-stop, failsafe, motion permit),
  connectivity (Wi-Fi AP, WCB mesh, CAN on V2), backup/restore and Wi-Fi updates with release notes.
- A long, complete feature list, grouped by section, kept in step with the firmware.
- Screenshots from `scripts/ui_screenshot.mjs` against `scripts/web_dev.py`, desktop and phone,
  dark and light. Reshoot them when the UI changes.
- The coolness matters as much as the list: lead each section with what it lets you do with the
  droid, not with settings.

### P5.2 Live UI demo

**Why.** Clicking around the real UI convinces people more than screenshots do, and P5.1 links to
it.

**How.** Build `web/` statically with a JavaScript mock of the API (ported from
`scripts/web_dev.py`) and publish it, so people can try every page with no hardware. Mark it
clearly as a demo, and make sure nothing in it can reach a real droid.

## Sequences (before Phase 6)

Moved here by Jessica on 2026-12-15, from Phase 3: sequences and their builder are a big piece of
work, so the smaller sound and behaviour items in Phase 4 come first. They keep their IDs
(P3.4-P3.6), so earlier PRs and commits still point at the right place. The servo channel owners,
P3.4's first PR, are already done (#340).

### P3.4 Sequences

A sequence is a named list of steps that runs in order:
- send a command: a saved one (by its stable id, so later edits to that command carry through) or a
  raw string;
- play a sound;
- move a free native servo to a position (the existing button servo action, `ButtonAction::kServo`);
- set a digital output on, off or toggle (`ButtonAction::kDigitalOut`);
- wait N ms.

A "move the dome to an angle" step can be added with P3.7, which adds dome commands. Steps without a wait
between them run back to back, so "at the same time" works in a single list.

- **Storage:** `/sequences.txt` on the SD card, next to `config.txt`, because the sequences could
  get long. A plain text format, one sequence per block, with the parser and writer in a pure header
  with tests (including a round trip and malformed input).
- **Backup and restore** (P2.1) must cover it: one backup, with config and sequences together, so
  a restore brings both back.
- **Running:** a runner that never blocks `loop()`, in a pure header with tests using a fake clock.
  One sequence plays at a time. Starting another stops the first, unless that turns out to be wrong
  in use.
- **Triggering:** each sequence also appears as a command, so buttons, gestures, favorites, the
  Droid Control page and serial can start it with no new wiring. Stop is a command too.
- **Servo channel owners:** first, move the list of motor channels out of `motor_guard.cpp` into a
  pure header (which channel the drive and dome take in this build), with tests for every
  `DRIVE_SYSTEM` and `DOME_DRIVE`. Use it in three places:
  - the builder offers only servo channels that have a pin and aren't taken;
  - the Servos page labels taken channels ("Drive left", "Dome") instead of offering them;
  - `emergencyStop()` and `domeEmergencyStop()` force neutral only on the channels the drive or dome
    actually owns. Today they always force channels 1, 2 and 4 (4 on anything but a RoboClaw dome),
    so on a serial-drive build an e-stop would jump a sequence's servo on those channels to centre.
    Add a regression test.
- **Safety:** an e-stop or a motor lock stops the runner before the existing e-stop commands go
  out. A stopped sequence sends nothing more; it doesn't try to undo what it already sent.

This replaces P4.1 Routines (Jessica, 2026-12-15).

**Progress.**
- **Decided (Jessica, 2026-12-15):** a sequence starts with `AM,SEQ,<name>` and stops with
  `AM,SEQ,STOP` (P3.7's dispatcher). It is not listed as a built-in command, because injected
  commands have no stable id for buttons to bind to. The builder (P3.5) gets an "Add as command"
  button that saves the command. It is built in two PRs: the channel owners first, then the
  sequences.
- **Found while planning:** the button servo and digital-out actions (`ButtonAction::kServo`,
  `kDigitalOut`) are read from the config but never run, and the Controllers page doesn't offer
  them. The sequence steps move the servo and set the output themselves.
- **Servo channel owners: done (#340).** `include/servo_channels.h` holds each build's drive and
  dome channels, tested for every `DRIVE_SYSTEM` x `DOME_DRIVE`.
  - The e-stop centres only those channels: a serial drive or dome owns none. Before, it always
    centred channels 0 and 1, and channel 3 on a Sabertooth dome.
  - The freeze timer uses the same list.
  - An analog input bound to an owned channel no longer moves it, and the Controllers page warns.
  - The Servos page names each channel's owner.

### P3.5 Sequence builder page

A page to build sequences from the commands Amidala knows about:
- a list of steps, each with an editor: pick a saved command, a library command (P3.1 picker), a
  sound, a free native servo (shown by name and limits from the Servos page) or a digital output, or
  set a wait;
- reorder steps, duplicate and delete them;
- show the total running time;
- test-run the sequence from the page, with a stop button that's always visible while it runs;
- import and export one sequence or all of them as a file.

Phone layout matters here: builders edit at events. Screenshots in the PR, per `AGENTS.md`.

### P3.6 Parallel tracks in sequences

After P3.5 is in use: a sequence can have several tracks that run side by side (e.g. "dome panels"
and "holo and sound" starting together, each with its own waits). The builder shows tracks as
columns, or as lanes on a timeline. Extend the P3.4 format so that a single-track sequence written
before this still loads unchanged, with a test for that.

## Phase 6: Redesign the Commands and Controllers pages

Last, after everything else (Jessica, 2026-12-15). U2 made both pages usable on a phone, but
they grew one feature at a time and are still unwieldy: Controllers is one long page (triggers,
controller settings, button assignments, analog inputs) and Commands is a flat list with
favourites, hidden, utility and categories added on top. Phase 3 adds more to both (library
pickers, sequences as commands), so the redesign waits until those have landed and the pages hold
everything they will need to.

### P6.1 Commands and Controllers UX redesign

**Why.** These are the two pages a builder spends the most time on when setting up a droid, and
the hardest to find your way around.

**How.**
- Design first, code second. Start from the jobs people do on each page (map a button to a
  command, find and fire a command, set up a new controller, tune a trigger) and how often they do
  them, on desktop and on a phone.
- Mock the new layouts (with `scripts/web_dev.py` and `scripts/ui_screenshot.mjs`, or a design
  sketch) and agree on them with Jessica before rebuilding anything.
- Keep the saved config and `/api/config` keys as they are, so backups and existing droids carry
  over. A pure UI change needs no migration.
- Keep the P3.2 picker and the P3.5 sequence builder as their own components, so the redesign
  rehouses them instead of rewriting them.
- Rebuild in a few PRs, each with before/after screenshots (desktop, phone, light theme).
- Reshoot the P5.1 screenshots of these pages afterwards.

## Dropped (2026-12-11)

Kept here so the reasons aren't lost.

- **Station mode (join home Wi-Fi).**
  - Droids are used at events, where there's no home Wi-Fi.
  - Joining a router moves the radio, and with it ESP-NOW, off the WCB mesh's fixed channel.
  - The web UI has no login but can move the droid, so anyone on a shared network could drive it.
  - It adds Wi-Fi memory pressure and support load.

  Revisit only if the UI gets a login and WCB can follow a channel.
- **Check for updates from GitHub Releases.** Without station mode, nothing on the droid's network can
  reliably reach the internet: laptops can't, and phones only sometimes fall back to mobile data.
- **Personality profiles, the Web Control page for phones, Droid profiles on Snips, and a touchscreen
  remote.** Removed from the list by Jessica.
- **Direct servo and lighting outputs on the main board (2026-12-15, D3).** These items went:
  - P3.1 PCA9685 servo outputs;
  - P3.3 servo calibration, names and groups;
  - P3.5 holo projector twitch;
  - P3.7 body LED strip.

  Accessory boards already do these jobs (AstroPixels, a Maestro, a body controller), and Amidala
  sends them commands instead. A Maestro keeps its own calibration in Maestro Control Center.
- **Named dome presets (2026-12-15, Jessica).** These were saved, named dome angles with their own
  import and export. Buttons already have a "go to angle" dome action, and sequences (P3.4) and
  commands from other boards (P3.7) will take an angle directly, so a separate preset store adds
  little. If naming a spot ever matters, let a sequence's dome step carry a label instead.
