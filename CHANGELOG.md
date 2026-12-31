# Changelog

What's changed in each Amidala firmware release, newest first. Each entry is
also that release's notes: the GitHub release page shows it, and the firmware
shows it once on the update page after an update (only the first 6 KB fit, so
put what matters most first).

A version bump has to bring its entry: CI fails a PR when `include/version.h`
names a version with no dated entry here. Every entry is a release: there's no
"Unreleased" section, and the PR that bumps the version writes its entry. See
"Releases" in `AGENTS.md`.

## [2.1.0](https://github.com/PunderWorks/Amidala/releases/tag/v2.1.0) - 2026-12-31

### Before you update
- **Move your serial cables (V2 and V2 Lite).** The serial headers now follow V1's order, plus one. Move the cables with the power off, right after updating. Your settings carry over unchanged. (#462)
  - Main port (WCB, HCR): SERIAL 3 → **SERIAL 1**
  - RoboClaw dome (default): SERIAL 1 → **SERIAL 2**
  - Extra port: SERIAL 2 → **SERIAL 3**
- **Moving a V1 `config.txt` to a V2 or V2 Lite?** V1's pin settings are removed from the file the first time it's read, because they name different headers on V2. Download a copy from **Backup & Restore** first, and check the Pins page afterwards. (#465)
- **Updating over USB needs the buttons one last time (V2 and V2 Lite).** Hold BOOT, tap RESET, release BOOT, upload, then tap RESET. After this release, USB uploads work without them. Wi-Fi updates aren't affected. (#463)
- **Some CAN node IDs are now reserved** for other boards: 50, 70-99 and 100-119. If you gave Amidala one of those, it's ignored; pick another on the Network page. (#435, #450, #460)

### Added
The CAN features below are for V2 and V2 Lite. **WirelessCAN, DroidCANBridge, Vocalizer CAN and MaestroCAN support is new and hasn't been fully tested on real hardware yet.**

- **DroidCANBridge**: use a serial device from the CAN bus. Amidala finds each bridge by its label, and the Network page shows its traffic and can send it a test line. (#435, #436, #442, #444)
  - Send it text from sequences, with command presets for the device behind it and a warning when a step won't reach its bridge, or from anywhere with `AM,BRIDGE,<label>,<text>`. (#438, #440, #441, #443)
  - Drive a **Maestro** or an **HCR** wired to a bridge. (#439, #446)
- **Vocalizer CAN** boards are found and work like an HCR on a bridge. (#450)
- **MaestroCAN**: Pololu Maestros on the CAN bus, found by label. The Servos page knows the Maestro's size and refuses channels it doesn't have. (#460)
- **WirelessCAN**: your CAN bus over the air, as a gateway, a node or a monitor. Set it up on the Network page. The network key stays in the board's flash, never in `config.txt` or a backup. WirelessCAN and WCB Client can't run together, so turning one on turns the other off. (#447, #448, #449)
- **Import sequences without losing yours.** Importing a file adds to the sequences on the droid instead of replacing them. The Sequence Builder can also import and export a single sequence. (#434)

### Changed
- **The extra serial port is always on** for text when nothing else uses it, so its "Enable Serial 2" setting is gone. Older backups still restore. (#461)
- **Droid Status is clearer about CAN**: it says when CAN is switched off in the Network settings, and when no other board is on the bus. (#461)
- **Droid Status shows whether the hall sensor works**: it counts how often the sensor has seen the magnet since startup, and a failed homing says what to check. `dome=status` shows it over serial. (#465)
- Tabs look the same on every page, with the selected one filled in. (#455)

### Fixed
- **USB uploads no longer fail after the first one** with "No serial data received" on V2 and V2 Lite. (#463)
- **A V1 config no longer turns GP 1-3 into servo outputs on V2**, or logs "pin role rejected" at every start. (#465)
- **A RoboClaw on the extra serial port** no longer interferes with Servo 4 and the audio output (V2), or the XBee (V1). (#465)
- **The action picker works properly on phones**: its tabs keep their height, long names wrap, the page behind it stays still, and iOS no longer zooms in. (#455, #456)
- Backup & Restore accepts sequence files over 64 KB. (#434)
- Droid Control's Lights tab lines up with the rest of the page. (#432)

### Hardware
- V2 and V2 Lite boards use a smaller, easier-to-source switch for RESET and BOOT, and the production files are updated. (#457, #458)

## [2.0.1](https://github.com/PunderWorks/Amidala/releases/tag/v2.0.1) - 2026-12-20

### Changed
- **The Gadgets page is now the Library.** The new **Library** card on the Home screen (Devices · commands) lists the boards in the command library, each with an on/off checkbox. A board you switch off drops out of the command pickers and the Sequence Builder's Asset Bin. Commands and sequence steps you've already saved keep working and can still be edited. Old `/config/gadgets` links open the Library. (#426, #428)
- **Uppity Spinner periscope commands are in the library**, as their own device. **The Gadgets tab on Droid Control is gone**: use the Library and the command pickers instead. Backups that contain `gadget=` lines still restore. (#426, #428)

### Added
- **Search the Sequence Builder's Asset Bin** across every category at once. Each tab shows how many matches it has, and Escape clears the search. (#425, #428)
- **Resize the Asset Bin** by dragging the bar under it, or with the arrow keys. Double-click resets it, and it remembers its height. (#427, #428)

### Fixed
- **Library checkboxes no longer stay greyed out after a change.** They stay usable while saving, and quick clicks are saved in order. (#429)
- **The live demo shows the real firmware version** instead of an old one. (#430)

## [2.0.0](https://github.com/PunderWorks/Amidala/releases/tag/v2.0.0) - 2026-12-19

Amidala 2.0 is the firmware for the new **Amidala V2** and **V2 Lite** boards. It adds CAN, daughter boards that describe themselves, sequences, native audio, power monitoring and a rebuilt web UI. That's over 200 changes since 1.4.1.

### Before you update
- **Prebuilt images are for Amidala V2 and V2 Lite only.** The web installer and the attached `*-factory.bin` / `*-ota.bin` files cover those two boards, in every drive and dome combination. The V1 shield still builds from source (`pio run -e esp32s3-n16r8`).
- **Only the N16R8 ESP32-S3 module is supported.** N8R2 builds are gone.
- **VMusic audio is gone.** Use an HCR board, or the native player on the full V2.
- **General Settings is gone.** Its options moved to Foot Drive, Gestures, and Serial & I2C. "Serial Commands" and "Serial Monitor" are now **Commands** and **Monitor**.
- **Five unused settings were removed** (`acktype`, `b9`, `ackgest`, `slowgest`, `domegest`). Restoring an older backup lists them as problems; you can restore it anyway.
- **Back up first:** the **Backup & Restore** card on the Home screen saves your `config.txt`, and restores it.

### New boards
- **Amidala V2**: built-in CAN, a microSD slot, a PCM5102A audio output, GP headers and doubled servo headers. **V2 Lite**: a smaller board with no native audio and no GP or I2C headers. Each has its own firmware build. On V2 boards the main serial port is labelled **SERIAL 3**, as on the silkscreen.
- 3D-printable standoffs and solder jigs for both boards are in `PCB/`.

### CAN and daughter boards (V2)
- **A Network page** finds boards on CAN, the WCB mesh and serial using the **Capabilities API**, and registers them. Registered boards are cached, and **Ping** checks one on request.
- **Commands are routed** to a board by the prefixes it declares.
- **Daughter boards' servos, axes, lights, telemetry and parameters** show up on the Servos, Droid Control and Droid Status pages, and in sequences and button actions.
- **Firmware updates over CAN** from the Network page. Updates refuse an image built for a different board.
- **A motion permit on CAN.** E-stop, a power stop, or switching the motors off stops the matching CAN boards, and they also stop if Amidala goes quiet.

### Sequences
- **Sequence Builder**: a timeline of servo moves, sounds, commands and lights, with loops, repeat regions and randomized servo-group clips. Sequences run without blocking the droid.
- Start them from buttons, gestures, Droid Control, or `AM,SEQ,<name>` from another board. E-stop and power stops cut them off.

### Audio
- **Native player on the full V2**: play sounds from the SD card. The **Sounds page** has folders, uploads and drag-and-drop.
- **Muse** plays random sounds from a folder, and **Pause Muse During Sequences** keeps it quiet while a sequence runs.
- **HCR WAV list** with play and stop, a **Play a Sound** button action, volume sliders, and one-press mute.
- `AM,AUDIO` commands from other boards, and audio services over CAN.

### Power
- **DroidPowerSense support**: a Power page with live graphs, session peaks and an SD log. Each circuit has a capacity in Ah and a list of what it powers. Every cutoff stops the motors. It connects over serial, a WCB, the WCB mesh, or CAN.

### Controllers and commands
- **Snips controllers**: drive, dome, dome flick, analog triggers and tilt, status screen, connection status, and battery level.
- **Controllers page redesign**: controller diagrams, editing buttons in place, and a searchable action picker.
- **Command library**: known commands for the boards your droid talks to (including registered CAPI boards), used on the Commands page, in button actions and in sequences.
- **Pololu Maestro** on Amidala's own serial port, or on the main port when no WCB is there.
- **Analog triggers** can stream percent commands (`DM:PIEPCT`, `DM:WAVEPCT`), with smoothing. Settings that would fight over one output are refused.
- **XBee encryption** (EE/KY) on the Connectivity page, and the coordinator stays open to joins.
- **RC aux channels** as momentary, 2-position or 3-position switches. An opt-in **I2C bus** with `AM,I2C` commands. `AM,DOME` commands from other boards.

### Safety
- **Drive modes**, each with its own top speed and smoothing, on a new **Foot Drive** page.
- The drive only turns on once its stick is centered.
- The droid restarts if its main loop hangs, and stops its motors if Amidala goes quiet.
- No restarts or updates while the droid is moving.
- E-stop centers only the drive's and dome's own servo channels, and drops queued daughter-board servo moves.

### Web UI
- **Works on phones**: E-Stop stays on screen, Droid Control comes first, and settings can be edited.
- **"Updated to X.Y.Z"** and these notes appear once after an update.
- Help text moved into **?** popovers. The Home screen is tidier, and Droid Status shows more.
- A **live demo** of the web UI runs in your browser without a droid; the link is in the README.

### Fixes
- Fixed timer bugs that appeared after about 49.7 days of uptime (`millis()` rollover) and after about 71.6 minutes (`micros()` rollover).
- Fixed memory leaks and reduced internal RAM use. The web UI loads faster.
- Dome random mode stays in its range.
- Long `config.txt` lines stay whole at boot. A stopped RoboClaw dome stays stopped.
- The Hall sensor and serial swap settings persist again.

## [1.4.1](https://github.com/PunderWorks/Amidala/releases/tag/v1.4.1) - 2026-09-19

### Fixed
- **Firmware installer images were missing for most drive/dome combinations in v1.4.0.** Only the RoboClaw-dome builds (10 of 30) were published; every build with a PWM or Saber dome drive failed to compile. All 30 combinations build again. **If you use a PWM or Saber dome drive, install this release rather than v1.4.0.** (#223)
- **HCR commands now show up in the Monitor's TX log.** Each command sent to an HCR, or through a WCB to one, is logged as it goes out, tagged `S0:` for the serial link or `MESH:` for the mesh. In WCB Native mode you'll see the `;H,RAW,...` command that was actually sent. (#224)
- **Stray `>` lines in the Monitor's LOG output are gone.** The console's interactive prompt no longer gets mirrored into the web Monitor after every burst of output. (#225)

## [1.4.0](https://github.com/PunderWorks/Amidala/releases/tag/v1.4.0) - 2026-09-19

> **Superseded by [v1.4.1](https://github.com/thePunderWoman/Amidala/releases/tag/v1.4.1).** Only 10 of this release's 30 firmware installer images were published: every build with a PWM or Saber dome drive failed to compile. v1.4.1 fixes that and attaches all 30. If you use a PWM or Saber dome drive, install v1.4.1 instead.

### Added
- **WCB Native HCR mode.** A new **Serial Configuration** setting on the Audio page (shown when your audio board is an HCR) lets you choose **Serial** (the default, unchanged) or **WCB Native**. Pick WCB Native if a Wireless Communication Board owns your HCR through its own HCR mode (`?HCR,PORT,Sx:baud`, WCB firmware 6.1.0+). Amidala then sends commands the WCB routes to its dedicated HCR port, over the mesh or over UART0 to a wired WCB, and applies the setting live with no reboot. For best results put the HCR on WCB port S1 or S2. (#219, #220)
- **Snips Controllers support (prototype).** The packet protocol, button dispatch, downlink to the controller's display, and volume/throttle step buttons. Snips Controllers hardware is still in the prototype stage. (#204, #206, #207)
- **Controller Type setting** on the Controllers page: XBee Pocket Remote, Snips Controllers, Bluetooth Gamepad, or RC (PPM). (#203, #205)
- **Bluetooth gamepad buttons.** Face buttons and L3 now trigger your configured button actions (previously only the stick did anything). Bumpers and triggers are now configurable too, and clicking the right stick starts and ends gesture drawing the way a dome remote's stick click does. (#205, #210)
- **XBee PAN ID and coordinator setup from the web UI.** The Connectivity page shows the module's live PAN ID, lets you change it, and has a **Set as Coordinator** button when the module isn't one. Amidala now also warns on the Monitor page at boot if the XBee isn't a coordinator, instead of remotes silently never connecting. (#213, #214, #215, #216)
- **Runtime debug mode.** Turn it on from the Debugging page to save everything flowing through the serial monitor to size-capped log files on the SD card (1 MiB per session, 5 most recent kept). The page also has a log viewer and a read-only `config.txt` viewer, and a "DEBUG MODE ACTIVE" badge shows on every page while it's recording. (#199, #200)
- **Stealth controller XBee profile** (`xbee/stealth-profile.xpro`) for setting up XBee 3 modules for Stealth controllers in XCTU. (#217)

### Fixed
- **RC (PPM) mode never activated on any board.** Selecting "RC (PPM)" as the Controller Type now actually enables it, and losing the PPM signal correctly triggers the safety stop. (#211)

### Changed
- HumanCyborgRelationsAPI updated to 1.0.6 and WCBClient to 1.13.2. (#220, #221)

### Known issue
- HCR traffic that passes through a WCB's S3-S5 ports (software serial, 9600 baud only) can show garbled characters in logs. Use S1 or S2 for the HCR. (#218)

## [1.3.0](https://github.com/PunderWorks/Amidala/releases/tag/v1.3.0) - 2026-08-28

### Added
- **802.15.4 pocket-remote frame support**, accepted alongside the existing ZigBee format, ahead of a planned migration off ZigBee. (#187, #188)
- **`USE_DEBUG` output now mirrors into the web Monitor page**, not just physical serial — useful for remote diagnosis without a laptop plugged in. (#194)

### Fixed
- **XBee packet corruption silently accepted** — a mis-framed/corrupted SPI read from a pocket remote could be parsed as if it were real data instead of being detected and dropped. (#185, #186, #193)
- **Failsafe timeout defaulted to 0 on fresh boards**, causing the web UI's controller status to flicker constantly between online/offline. (#185, #186, #193)
- **One corrupt XBee frame could abort draining the rest of the queue**, delaying real frames queued behind it. (#185, #186, #193)
- **Corrupted-but-signature-intact EEPROM data** could hand a running remote a nonsensical failsafe timeout or servo pulse limit instead of being rejected. (#189)
- **XBee3 cold-boot race** intermittently prevented pocket remotes from ever connecting on power-up until a reset. (#190)
- **Dome ignored all joystick input on fresh boards** — `domespeed` defaulted to 1% instead of 100% due to a type-truncation bug. (#196, #197)
- **RoboClaw library** migrated off `roboclaw_arduino_library` (now marked "Legacy" upstream) to the current `basicmicro_arduino`. (#195)

## [1.2.2](https://github.com/PunderWorks/Amidala/releases/tag/v1.2.2) - 2026-08-02

### Added
- **Gesture capture UI** — capture a gesture from the browser (Controllers > Gestures) instead of only drawing it physically on the remote. (#138, #173)
- **RoboClaw stall/error logging** to the monitor, gated behind a config toggle that's off by default so it doesn't spam the log unless turned on. (#166, #170)
- **Gesture idle timeout** is now a runtime setting (Controllers > Gestures) instead of fixed at compile time. (#177)

### Fixed
- **Gesture end press could be silently dropped** — if drawing a gesture took close to the idle-timeout window, the final press meant to end it could be swallowed instead of firing, reading as "gestures need a long wait before the next one registers." (#177)
- **Multi-stroke gesture capture and a stuck-axis regression** from an earlier gesture-buffer fix. (#164, #167)
- **Stale gesture buffer** carried over between dome-stick gesture collections. (#163, #164)
- **Dome random mode** now resumes correctly through remote disconnects instead of stopping. (#162, #165)
- **RoboClaw error bit table** corrected against the official manual. (#169)
- **HCR's periodic status poll** no longer floods the serial monitor. (#168)
- **CI's HumanCyborgRelationsAPI pin** re-synced to platformio.ini's 1.0.5, closing a gap where the release matrix could silently build against a stale HCR version. (#174)

### Performance
- **RAM/heap usage trimmed significantly** — the 500-entry serial-string table and monitor log buffer moved from internal SRAM to PSRAM (RAM usage 57.8% → 27.8%), and the two hottest JSON API endpoints (config, monitor) no longer churn/fragment the heap on every request. (#172)

## [1.2.1](https://github.com/PunderWorks/Amidala/releases/tag/v1.2.1) - 2026-07-31

### Fixed
- **Autocorrect Gestures** didn't actually affect gesture matching — the setting was fully wired into config storage, the API, and the General settings UI, but nothing ever read it. `Gesture::matches()` now honors it, tolerating the stray/missing center-recenter characters a human introduces performing a real joystick gesture, instead of requiring an exact character-for-character match. (#137)
- **Boot loop on RoboClaw-dome droids**: `processConfig()` dereferenced `fDomeDrive` while parsing `config.txt` at boot, before it was constructed — any droid with a persisted `domespeed=`, `domeflip=`, `domercaddr=`, `domercchan=`, `domercqpps=`, `domefront=`, or `domestall=` line (i.e. any RoboClaw-dome droid with a saved config) hit a null-pointer crash (`Guru Meditation StoreProhibited`) on every boot, before any console output. (#160)

## [1.2.0](https://github.com/PunderWorks/Amidala/releases/tag/v1.2.0) - 2026-07-26

### What's new

**New: Reassignable GPIO pin roles**

Each of the 11 pins already broken out on this board's headers can now be assigned a role (Digital Out / Analog In / PPM In / Servo / Hall Sensor) from the web UI's new **Pins** page, instead of a fixed compile-time mapping — e.g. trade a digital-out pin for a 5th servo channel. Defaults reproduce today's real wiring exactly, so this is zero behavior change until you actually reassign something. Hardware ceilings (8 servo channels, 1 PPM input, 1 hall sensor, analog only on ADC1-capable pins) are enforced server-side.

**New: Reassignable dome/drive serial ports**

The physical UART used by the dome drive and drive system's serial link (RoboClaw, Sabertooth, Roboteq-serial) can now be reassigned between the two available hardware ports from the new **Serial Ports** config page — useful if your wiring doesn't match the reference PCB, or you want to free up a specific header for other hardware. Defaults reproduce today's wiring; picking a port the other active subsystem already holds is rejected with a specific reason. Also fixes a latent bug where that link's serial port could be opened on the wrong GPIO pins for Sabertooth/Roboteq-serial builds.

**New: E-stop across all boards during firmware flash**

Flashing new firmware over WiFi blocks the main loop for the whole upload, so nothing was re-reading joystick/throttle input during that window — the droid would just keep executing whatever it was last commanded to do. The firmware now broadcasts an e-stop (across the WCB mesh too, if configured) the moment a flash upload starts, and resumes once the flash completes or fails, so nothing keeps moving unattended mid-update.

#### Other changes
- Fixed: drive/dome stayed disabled after a brief XBee packet drop instead of automatically re-enabling.
- Fixed: dome random wander mode didn't resume on its own after a connection-loss safety stop.
- Fixed: mDNS hostname (`amidala.local`) could change if you renamed the WiFi AP's SSID — now fixed independent of it.
- Fixed: dome homing didn't compensate for processing delay when registering home position.
- Fixed: "Autocorrect Gestures" setting didn't actually affect gesture matching.
- Fixed: builds using a Sabertooth or PWM dome (rather than RoboClaw) failed to compile at all, due to a missing guard around RoboClaw-only calls in the connection-loss handler.
- CI now builds real firmware for both board environments on every push/PR, not just the native test suite.

## [1.1.2](https://github.com/PunderWorks/Amidala/releases/tag/v1.1.2) - 2026-07-17

### What's new

**New: WCB Client mesh networking**

Amidala boards can now join a WCB (Wireless Communication Board) ESP-NOW mesh — configure it under Connectivity, and gadget/HCR commands can be routed out over the mesh instead of (or alongside) the wired UART link. The mesh channel is explicitly coordinated with the WiFi AP's channel (`setMeshChannel()`, WCBClient 1.9.7) so the two never silently disagree. Off by default (`wcbenable`), zero behavior change for anyone not using it.

**Rebuilt: Serial Monitor**

The web Serial Monitor (`/monitor`) got a significant overhaul after live mesh testing surfaced several real bugs:
- Fixed a flood where an idle serial port could spam its own label ("S0:", etc.) into the log forever, even with no real traffic.
- Fixed a bug where a single stray byte in mesh traffic could produce invalid JSON, permanently breaking the monitor's connection ("Disconnected — retrying…") until the page was reloaded.
- The log no longer clears itself or resets your scroll position while polling — new lines append in place.
- Clear now actually stays clear (no more auto-repopulating from server history), and Pause/Resume no longer dumps everything that arrived while paused.
- Added a new **LOG** source: Amidala's own console output (boot banner, config dumps, command replies) now shows up in the monitor with its own filter toggle — previously only physical serial ports and mesh traffic were visible there.
- The S1 filter button is now hidden automatically on builds where it isn't monitorable (e.g. RoboClaw dome builds, where UART1 is a dedicated binary link).

#### Other changes
- Bumped `HumanCyborgRelationsAPI` to 1.0.2, fixing a `<String.h>` vs `<string.h>` case-sensitivity build failure on case-sensitive filesystems (the first thing to catch it was `build-firmware-matrix.yml`'s CI matrix).

## [1.1.1](https://github.com/PunderWorks/Amidala/releases/tag/v1.1.1) - 2026-07-14

### What's new

**New: Firmware Installer wizard**

Flash Amidala straight from your browser — pick your ESP32-S3 module, drive system, and dome drive, and the wizard writes the matching prebuilt firmware over USB via Web Serial. No PlatformIO, no toolchain, no manual header edits. Find it alongside the Config Converter at the [Amidala Wizards](https://thepunderwoman.github.io/Amidala/) page.

#### Other changes
- Fixed several latent compile-time configuration bugs that silently broke every `DRIVE_SYSTEM`/`DOME_DRIVE` combination except the shipping default (RoboteQ PWM + RoboClaw) — anyone building from source with Sabertooth drive, PWM dome, Sabertooth dome, or RoboteQ serial drive would have hit a compile error or a corrupted WCB serial link. All 30 combinations (5 drive systems × 3 dome drives × 2 board variants) now build cleanly and are exercised automatically by CI on every release.

## [1.1.0](https://github.com/PunderWorks/Amidala/releases/tag/v1.1.0) - 2026-07-12

### What's new

**Migrated to a modern platform (arduino-esp32 3.3.9 / IDF5)**

Amidala was stuck on an old, unversioned platform pin that could get silently swapped out by other ESP32 projects sharing the same machine-wide PlatformIO cache. This release pins a modern pioarduino platform release instead — fully reproducible regardless of what else is built on your machine — now that the two things blocking this move (Reeltwo's ESP32-S3 compile support, HumanCyborgRelationsAPI's IDF5 compile fixes) are fixed and released upstream. This also ships purpose-built N16R8/N8R2 board definitions with correctly vetted Octal/Quad PSRAM bring-up, so the platform's known PSRAM boot-panic problems are gone entirely rather than papered over.

**Fixed: WiFi clients couldn't join the droid's AP**

The platform update above initially broke WiFi entirely — a correct password would be rejected, or the join would simply time out. Root cause: WiFi driver + web server + mDNS initialization was consuming nearly all of the chip's internal RAM, leaving too little for the WiFi driver to actually accept a new connection. Fixed by redirecting more of that memory to the chip's PSRAM, which was previously sitting almost entirely unused.

**Fixed: SD card silently failing to initialize**

A peripheral-manager quirk introduced by the new platform's driver stack could disconnect the SD card's data line during boot before it was ever pulled up. Reordered initialization so this can't happen.

**Fixed: web UI pages loading blank**

Every config page was serving an empty body after the platform update. Fixed a string-handling bug that corrupted the large flash-resident page content.

**Fixed: Bluetooth gamepad scanning forever, colliding with WiFi**

If no BLE gamepad was paired, the firmware would scan for one indefinitely in the background — this could intermittently disrupt WiFi timing badly enough to crash the board when a client tried to connect. Bluetooth now only scans when actually paired with a device or when you explicitly ask it to pair, bounded by a timeout, with backoff if a paired controller isn't found (e.g. powered off).

**New**: explicit `esp32s3-n8r2` build environment alongside the default `esp32s3-n16r8`, for boards with 8MB flash / 2MB PSRAM instead of 16MB / 8MB.

#### Also included
- `example_config.txt` now documents ~20 previously-undocumented settings (including WiFi AP and Bluetooth controller options), and the firmware now self-heals `config.txt` on boot, appending defaults for any setting that's missing so nothing is left in an invisible, in-memory-only state.

## [1.0.6](https://github.com/PunderWorks/Amidala/releases/tag/v1.0.6) - 2026-07-10

### What's new

**Bluetooth controller support is now a runtime toggle**

`USE_BT_CONTROLLER` used to be a compile-time flag — nobody could pair a BLE gamepad without editing build flags and reflashing firmware, and it caused a bug where the Connectivity settings page 404'd on hardware built without it. It's now a setting on the Connectivity page: flip "Enable Bluetooth Controller" on, and pairing/scanning is available immediately — no reboot required. Disabling it stops driving input immediately too, even if the BLE link is still technically connected.

#### Other changes
- Fixed the config converter wizard to emit the new ID-based `sstr=`/button-assignment format introduced in v1.0.5, instead of the old name-based one

## [1.0.5](https://github.com/PunderWorks/Amidala/releases/tag/v1.0.5) - 2026-07-02

### What's new

**Stable ID-based serial string references**

Button and gesture assignments now reference serial strings by a permanent numeric ID rather than by array index. IDs are auto-assigned when you add a new string and never change — reordering, deleting, or renaming strings can no longer silently remap your button assignments.

#### Breaking change

The config file format for serial strings has changed:

```
# Before
sstr=Hello There|DM:HELLO
b=1,5,Hello There

# After
sstr=9|Hello There|DM:HELLO
b=1,5,9
```

**If you have an existing config**, you'll need to add IDs to your `sstr=` lines and update `b=`/`lb=`/`ab=`/`db=`/`g=` assignments to use the numeric ID. See `example_config.txt` for the full format reference.

#### Other changes
- Memory savings: ~1.16 KB freed from button action slots (removed 32-byte name field per slot)
- Renaming a serial string no longer requires propagating the change to every button that uses it
- Deleting a serial string now automatically clears any button/gesture refs that pointed to it (instead of silently leaving stale refs)

## [1.0.4](https://github.com/PunderWorks/Amidala/releases/tag/v1.0.4) - 2026-07-02

### What's new

- **Double-press button layer** — Every button now supports a fourth action layer triggered by tapping the button twice in quick succession. When a double-press action is assigned, the single-press is delayed by a configurable timeout (default 300 ms) to detect the second tap; if no second tap arrives, the single-press fires normally. Buttons without a double-press action assigned are completely unaffected and continue to fire immediately with no added latency.

  Configure in the web UI under **Controllers → Controller Settings → Double Press Timeout**, or via config keys `dbtimeout=<ms>` and `db=<N>,<action>,...`.

### Internal

- Updated GitHub Actions to Node.js 24-compatible versions (checkout v7, setup-python v6, cache v6, configure-pages v6, upload-pages-artifact v5)

## [1.0.3](https://github.com/PunderWorks/Amidala/releases/tag/v1.0.3) - 2026-06-29

### What's new

- **Controller button assignment — commands grouped by category** — The action dropdown now groups serial commands under their category name (matching the Gadgets tab on Droid Control). Uncategorised commands appear under "Serial Commands". Periscope-categorised commands appear under "Periscope" — no more unrelated auto-injected entries cluttering the list.

## [1.0.2](https://github.com/PunderWorks/Amidala/releases/tag/v1.0.2) - 2026-06-28

### What's new

- **Periscope gadget tab** — Droid Control › Gadgets now shows serial commands categorised as "Periscope" instead of a hardcoded list. Create commands in Serial Commands, set their category to "Periscope", and they appear as buttons automatically.
- **Serial Commands: Send button** — Every command row has a ▶ button to fire it directly to the droid. Also available in the edit form so you can test before saving.
- **Serial Commands: Filter bar** — Live search narrows the list by name or serial string as you type.
- **Wider serial string buffer** — `SerialString::str` increased from 32 → 100 bytes to support long Uppity Spinner sequences.

## [1.0.1](https://github.com/PunderWorks/Amidala/releases/tag/v1.0.1) - 2026-06-28

### New Features

**Serial Command Organization**

Serial commands can now be organized with favorites, visibility control, and categories — all stored as separate config blocks so existing `sstr=` entries are fully backwards-compatible.

- **Favorites** — Star any command to pin it to the **Favorites** tab on the Droid Control page for one-tap access.
- **Hide from Sequences** — Hide utility commands (volume toggles, mode switches, etc.) from the Sequences tab without removing them. They still work normally via button mappings.
- **Categories** — Assign commands to free-text categories. Commands in the same category are grouped together on the Sequences tab. Commands in a category matching a gadget's name appear on the **Gadgets** tab.

The Droid Control page's serial strings section is now organized into three tabs: **Favorites**, **Sequences**, and **Gadgets**.

### Config Format

Three new optional config blocks in `config.txt`:

```
f=15,17                       # favorites (1-based sstr indices)
hidden=7,10                   # hidden from Sequences tab
cat=HCR Emotes|1,2,3,4,5,6   # category → command index mapping
```

See [example_config.txt](https://github.com/thePunderWoman/AmidalaFirmware/blob/main/example_config.txt) for a full example. Existing configs require no changes.

## [1.0.0](https://github.com/PunderWorks/Amidala/releases/tag/v1.0.0) - 2026-06-27

First stable release of the Amidala ESP32-S3 firmware for R2 droid builds.

### Features

- **XBee wireless control** — SPI-connected XBee 3, compatible with Stealth RC and Amidala controllers
- **Wi-Fi configuration UI** — full browser-based interface for configuring every aspect of your build without pulling the SD card
- **HCR vocalizer integration** — volume, random sound, musing, emotes, and startup sequences
- **Advanced dome drive** — RoboClaw closed-loop encoder control with hall sensor homing, auto-seek, and obstruction detection; PWM and Roam-a-dome also supported
- **Flexible drive systems** — PWM, Sabertooth serial, and RoboteQ support
- **BLE HID gamepad** — connect a Bluetooth controller as a secondary input alongside XBee
- **Button layers** — short press, long press, and alt-modifier layers per button
- **Serial string commands** — effectively unlimited named serial strings, assignable to buttons, gestures, and gadgets
- **Gesture recognition** — stick-movement gestures mapped to any action
- **Gadget support** — Uppity Spinner periscope with auto-injected commands
- **OTA firmware update** — flash new firmware over Wi-Fi from the browser
- **Configurable e-stop/resume** — per-device broadcast commands sent to child boards on emergency stop and resume
- **Serial monitor** — live serial output viewer in the browser
- **SD card config** — human-readable `config.txt` with full annotation in `example_config.txt`
- **669 native unit tests** — no hardware required to run the test suite

### Hardware

Designed for the [Amidala PCB](PCB/) — ESP32-S3 N8R2 or N16R8 module variants.

### Tools

- **[Amidala Wizards](https://thepunderwoman.github.io/Amidala/)** — browser-based config converter for migrating Stealth RC / OG Amidala configs

### Bug fixes since pre-release

- Fixed first serial string name appearing empty in the web UI on every boot (buffer overflow: `D[4]` overflowed into `Str[0].name`)
- SD write failures now correctly return HTTP 500 instead of silently returning 207

### Upgrading from OG Amidala / Stealth RC

Use the [Config Converter wizard](https://thepunderwoman.github.io/Amidala/config-converter/) to migrate your existing config file to the current format.
