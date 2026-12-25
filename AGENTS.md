# Amidala Firmware — Claude Notes

## Design principles

This firmware is intended to run on many different R2 builds with varying hardware configurations. Keep these principles in mind for all new features, integrations, and refactoring work.

**Modularity and flexibility**
- Features should be independently enable/disable-able via runtime configuration (stored settings) rather than requiring source edits. Reserve `#define` compile-time flags for major component-level choices only — e.g. swapping in a different drive system or audio system.
- Avoid hard-coding assumptions about which hardware is present. New integrations should degrade gracefully when a feature is disabled.
- Prefer small, focused classes and functions with clear responsibilities over monolithic ones.

**Test coverage**
- All new logic should have unit tests in `test/` to prevent regressions.
- Tests run on the native PlatformIO environment (no hardware required) — keep them that way. Do not introduce test dependencies that require Arduino or physical hardware.
- When fixing a bug, add a test that would have caught it.
- CI enforces a minimum aggregate line coverage (`scripts/coverage.sh --fail-under 80`, scoped to `src/`/`include/`) — see [Code coverage](#code-coverage). Run it locally before opening a PR that adds untested logic.

**Bug fixes and regression test**
- Any time you fix a bug, that bugfix should be covered by a new regression test.

**Restart-required settings**
- Most subsystems are constructed once at boot from `params` and never look at it again — writing a new value via `/api/config` silently does nothing until the device reboots. Before adding a new setting, check whether its consumer actually re-reads `params` live (e.g. every `animate()` tick, or via a live setter called from `processConfig()`) or only at `setup()`/construction time.
- Prefer making a setting apply live over flagging it as needing a restart — it's usually a small addition (add a setter to the subsystem, call it from both `setup()` and the relevant `processConfig()` branch; see `domercaddr`/`domercchan`/`domespeed` in `src/config/config.cpp` and `include/dome/dome_drive_roboclaw.h` for the pattern). Don't leave a setting silently inert just because flagging it is easier.
- If a setting genuinely can't apply until reboot (e.g. it's baked into an object's constructor), mark its SCHEMA row with `restart:true`:
  ```js
  {key:'wifissid', label:'SSID', type:'text', restart:true},
  ```
  `buildRow()`/`doSave()` in `web/assets/edit.js` pick this up automatically — saving that field shows the shared "restart required" banner with a "Restart Now" button (`POST /api/reboot`), on every page, no extra wiring needed. This also works for one-off `buildRow(s, val)` calls outside a `SCHEMA`/`buildPage()` page (see `servos.html`'s global pulse-limit rows).
  - If a field's "needs restart" status is *stateful* rather than a fixed property of the key (e.g. only true once a subsystem is already running — see `WCBClientController::rebootRequired()` and `connectivity.html`'s WCB panel), don't use `restart:true`; instead compute it server-side and call the shared `_flagRestartRequired()` JS function directly when it's true.

**32-bit `millis()` / `micros()` rollover safety**
- `millis()` wraps every ~49.7 days and `micros()` every ~71.6 minutes. Store timestamps as `uint32_t` (not `unsigned long`, which is 64-bit on native test hosts and hides 32-bit wraparound).
- Never write `start + dur < now`, `now < deadline`, or `tsA > tsB`. For elapsed durations, use unsigned subtraction: `(uint32_t)(now - start) >= dur` (or `>`).
- When a future deadline must be stored, check it with signed difference: `(int32_t)(now - deadline) >= 0` (or `>`), only for horizons well under `INT32_MAX` (~24.85 days for `millis()`). Clear or deactivate expired deadlines so they cannot silently resurface ~24.85 days later.
- Never use `0` as an "unset / inactive" sentinel on a timestamp or deadline (`0` is a valid rollover tick, and `now + dur` can wrap to `0`). Track active/seen state with an explicit `bool` instead.
- Any new timer, timeout, or timestamp comparison should include a native unit test that crosses `UINT32_MAX` (e.g., starting near `0xFFFFF000u` and stepping past `0`).

## Git workflow

**All changes must go through pull requests — never push directly to `main`.**

1. Create a feature branch, make your changes, then open a PR.
2. Once a PR lands, delete the local feature branch. This repo always squash or rebase merges — `main` never gets a merge commit for the PR, so `git branch -d` (and `--merged` checks) won't recognize the branch as merged even though its content has landed. Confirm via `git log --oneline` (look for the PR's commit/title on `main`) or `gh pr view <branch> --json state`, then use `git branch -D <branch>` to remove it.

## Commands to Amidala (`AM,...`)

Other boards (main serial port, WCB mesh, CAN), the console, and Amidala's own buttons and saved commands can send Amidala `AM,...` commands (`include/console/amidala_command.h`, e.g. `AM,DOME,90`). They're an allowlist: a new one goes into `amcmd::parse()`/`check()` with tests in `test/test_amidala_command`, and into the command library's "Amidala itself" device. They never change a setting. A command that moves something is refused, with a reason, while `MotorLock` holds that motor.

## CAN (V2): the PunderCAN library

DroneCAN on Amidala comes from the shared PunderWorks library, [PunderCAN](https://github.com/PunderWorks/PunderCAN): libcanard, the generated DroneCAN and PunderWorks vendor types (`punder_can/types.h`), and the ESP32 TWAI driver (`punder_can::Esp32TwaiBus`, 1 Mbit/s with the PunderWorks 80 % sample point). It is a `lib_deps` entry pinned to a release tag. **Don't copy or regenerate DroneCAN code in this repo**: a new message type or a driver fix goes into PunderCAN, gets tagged, and Amidala bumps its pin in `platformio.ini` (both `env:esp32s3-v2` and `env:native`, kept on the same tag).

CAN exists on V2 and later only (`AMIDALA_HAS_CAN` in `include/core/board.h`). Every firmware env lists PunderCAN, because every image carries a PunderWorks app descriptor (`src/core/app_identity.cpp`) for the Wi-Fi update's board check (`include/core/ota_guard.h`). But every CAN source is wrapped in `#if AMIDALA_HAS_CAN`, so the linker leaves the V1 image only the descriptor and its scanner. Keep it that way: after touching CAN code, check that `xtensa-esp32s3-elf-nm -C` on the V1 `firmware.elf` shows no `canard` or `twai_` symbols, and no `punder_can` symbols besides `AppDescriptorScanner`, `appDescriptorValid` and `kMagicInv`.

WirelessCAN (the CAN bus over ESP-NOW) comes from [WirelessCANClient](https://github.com/PunderWorks/WirelessCANClient), listed only in `env:esp32s3-v2` (V2 Lite inherits it). `include/can/wireless_can_plan.h` decides which bus runs: in gateway mode WirelessCan owns the TWAI driver, so `pollCan()` ends `Esp32TwaiBus` before starting it and ends it before the wire comes back, and Amidala's node moves to whichever bus the plan says. WCB Client and WirelessCAN never run together (turning one on turns the other off; WCB only starts at boot). The network key lives in NVS (`can/wcan_key_store.h`), never in config.txt or a backup.

While CAN is on, Amidala broadcasts PunderCAN's motion permit (`SafetyPublisher`), worked out from `MotorLock` by `safetyPermitFrom()` in `include/can/can_safety.h`: an e-stop stops every group, and a power stop or switched-off motors stop drive and/or dome. CAN boards that move things stop when their group is stopped or the permit goes quiet. So a new reason to stop the droid belongs in `MotorLock` (or in `safetyPermitFrom()`), or CAN boards won't hear it.

Every image's descriptor gives its board (`com.punderworks.amidala`) and the hardware range it runs on (`AMIDALA_HW_*` in `core/board.h`: V1 1.0-1.99, V2 2.0-2.99, V2 Lite 2.100-2.199). The version comes from `FIRMWARE_MAJOR`/`MINOR`/`PATCH` in `version.h`, and the git hash from `scripts/git_version.py`. Bump the version there; `FIRMWARE_VERSION` is built from the numbers.

## Web UI development

**Never edit `include/web_pages.h` directly** — it is generated from the source files in `web/`. Edits to the header will be overwritten the next time the script runs.

The correct workflow for any UI change:
1. Edit the source files in `web/` (HTML, CSS, JS).
2. Regenerate the header: `python3 scripts/embed_web.py`
3. Preview in a browser: `python3 scripts/web_dev.py` → http://localhost:8080

`web_dev.py` serves `web/` directly and mocks the firmware REST API, so no hardware is needed to iterate on the UI.

Logic in the UI's own JavaScript that's worth testing (building and reading command strings, say) goes in its own `web/assets/*.js` file with no DOM in its logic half, and gets a test in `scripts/test_*.mjs` run with Node's built-in runner (`node --test scripts/test_*.mjs`, Node 18+, no npm packages). CI runs them in the native test job. `scripts/test_command_picker.mjs` shows how to load a page script into a `vm` context.

### Tabs

Every tab-like control fills the selected one with the accent colour. There are three kinds, all styled in `web/assets/common.css`; use one of them instead of styling a new one in a page:

- **A page's main sections**: `.tabs` holding `.tab` buttons, with `.active` on the selected one (Droid Control, Controllers, Drive Systems). `initHashTabs()` in `edit.js` switches them.
- **A switch between a few views**: `.seg-switch` holding `.seg-btn` buttons, with `.active` (Power Circuit's chart range).
- **Category pills**, any number of them, often with a count: add the page's class to the shared pill rules, next to `.pk-tab` and `.bin-tab`.

A page's own CSS adds only layout (width, alignment). `scripts/test_modal_ui.mjs` fails if a page restyles the selected state of a class it lists, so add any new class to its list. On/off buttons aren't tabs and don't follow this.

### Screenshots in UI PRs

Any PR that changes what a page looks like, or adds a page, shows it in its description, so it can be reviewed without checking out the branch.

1. Start the dev server (`python3 scripts/web_dev.py`), then take each shot with `scripts/ui_screenshot.mjs`. It drives headless Chrome over the DevTools protocol with Node's built-in WebSocket (Node 22+, no npm packages; set `CHROME=` if Chrome isn't at the usual path):
   ```
   node scripts/ui_screenshot.mjs /backup shots/backup.png
   node scripts/ui_screenshot.mjs /backup shots/backup-phone.png --width 390 --theme light
   node scripts/ui_screenshot.mjs /backup shots/problems.png --eval "showProblems({...})"
   ```
   `--eval` runs JavaScript after the page loads, to show a state you'd otherwise reach by clicking or uploading (an error list, a dialog, progress). The shot is the full page.
2. Show what changed: each new or changed page, and each new state (errors, empty lists, progress). Include at least one phone-width (`--width 390`) shot, and a light-theme one when colours changed. For a change to an existing page, a before/after pair from `main` and the branch helps.
3. Look at every shot before posting it. They catch layout bugs the tests can't.
4. Publish them on the `pr-screenshots` branch (an orphan branch that is never merged, so images stay out of `main`'s history), one folder per PR:
   ```
   git worktree add /tmp/pr-shots pr-screenshots      # once; then git -C /tmp/pr-shots pull
   mkdir -p /tmp/pr-shots/pr-<N> && cp shots/*.png /tmp/pr-shots/pr-<N>/
   git -C /tmp/pr-shots add pr-<N> && git -C /tmp/pr-shots commit -m "Screenshots for #<N>" && git -C /tmp/pr-shots push
   ```
5. Add a **Screenshots** section to the PR description linking `https://raw.githubusercontent.com/PunderWorks/Amidala/pr-screenshots/pr-<N>/<file>.png`. A table of `<img src="..." width="420">` cells keeps it compact. Open the PR first if you need its number, then edit the description with `gh pr edit <N> --body-file`.

## Hardware design (Stackup)

Hardware lives in versioned folders: `PCB/v1.x/` is the current DevKit-based shield, and `PCB/v2.x/` is the integrated V2 board in progress. Each version's electrical design is Stackup KDL — `PCB/<version>/stackup/board.kdl` and `parts.kdl` beside it — not KiCad schematics (there are none). Hardware work follows the `pcb-design` skill.

- Check the design with `stackup check PCB/v1.x/stackup/board.kdl --locked` (CLI 0.3.0; CI uses the Cargo-locked copy in `ci/stackup/`). The parts library is pinned by commit in `manifest.kdl`.
- After any change to the KDL, sync `PCB/v1.x/AmidalaShield.kicad_pcb` from it with the Stackup KiCad plugin (never edit footprint nets by hand) and commit the PCB with the KDL. CI's `stackup` job fails if a sync would change the committed PCB, and footprints record their `board.kdl` line, so even reordering lines (or moving the folder: footprints store the path from the repo root) needs a resync.
- Mounting holes and logos are KiCad `board_only` footprints; the sync leaves them alone.

## Build verification

CI (`ci.yml`) runs the native unit tests with coverage instrumentation (`scripts/coverage.sh --fail-under 80`, see [Code coverage](#code-coverage)) and compiles the real firmware for every board (`esp32s3-n16r8` for V1, `esp32s3-v2` for V2, `esp32s3-v2lite` for V2 Lite; default `DRIVE_SYSTEM`/`DOME_DRIVE` config only — not the full release matrix) on every push/PR. **Still always verify locally before pushing too** — CI catching it is a safety net, not a substitute for finding out before you open the PR:

```
pio run -e esp32s3-n16r8 && pio run -e esp32s3-v2 && pio run -e esp32s3-v2lite
```

If the firmware build is broken, fix it before opening or merging a PR.

On PRs, `ci.yml` skips jobs the change can't affect (a `changes` job runs `dorny/paths-filter`): PCB-only changes (`PCB/`, `ci/`, `manifest.kdl`) skip the firmware tests and builds, and firmware-only changes skip the Stackup check. Changes under `wizard/` run the web installer's checks (`python3 -m unittest discover -s wizard -p 'test_*.py'`, which check that `flasher.js` only calls loader methods the vendored esptool-js bundle has). The Stackup check runs once per hardware version, and only for the `PCB/<version>/` folders a PR touches (all of them when it touches `ci/`, `manifest.kdl` or the workflow). A version is checked once it has a `stackup/board.kdl`, and its PCB sync is checked once a `.stackup_sch` links a board, so a new version folder needs no CI edits. Pushes to `main` always run everything, and the `changelog` job (see [Releases](#releases)) runs on every PR. If you add a new top-level path that feeds the firmware build or the Stackup check, add it to the filter. Everything under `scripts/` counts as firmware except the files listed in `NOT_FIRMWARE` in the `changes` job (`scripts/changelog.py` and its test, which only release builds and the `changelog` job use); add a script there only if no ordinary build or test reads it. The only required status check on `main` is `CI Result`, a final job that passes only if every other job succeeded or was skipped, so a failed, cancelled or abandoned job (one no runner ever picked up) fails it. Add any new CI job to its `needs` list, or that job won't block merges.

The full 15-combination `DRIVE_SYSTEM` x `DOME_DRIVE` matrix (`build-firmware-matrix.yml`) only runs on release/manual dispatch, not every push — it's too expensive for routine CI. `HumanCyborgRelationsAPI` is a normal `lib_deps` URL entry in `env:esp32s3-n16r8` (pinned to the same tag as `env:native`'s own entry) — no manual install step, no local `lib/` copy, and nothing to keep in sync by hand. This replaced an older setup where the firmware environments relied on a manually-cloned local `lib/` copy that had to be kept in sync by hand with `env:native`'s `lib_deps` pin; a mismatch there previously shipped all the way to a published release (HCR pinned to 1.0.3 in `platformio.ini` but the release workflow still cloning 1.0.2) before anyone noticed, which is why `ci.yml`'s `build-firmware` job exists as a routine real-firmware sanity check. If you ever reintroduce a local `lib/` copy of a dependency that also has a `lib_deps` entry, remember PlatformIO's LDF prefers the local copy silently — a stale clone left in `lib/` would keep building against the wrong version without any error.

## Releases

**Every release has an entry in `CHANGELOG.md`, and that entry is its release notes.** The GitHub release page shows it, and the firmware shows it once after an update (`scripts/release_notes.py` builds it into release images; only the first 6 KB fit, so lead with what matters most: anything a builder must do before updating, then new features, then fixes).

CI's `changelog` job runs on every PR and fails if `include/version.h` names a version with no dated entry (`python3 scripts/changelog.py check`). So a version bump brings its entry in the same PR. Every entry is a release: there's no `## Unreleased` section (the check refuses one), so the changelog only ever lists what shipped. Whoever bumps the version writes the entry from the PRs since the last release (`git log --oneline vX.Y.Z..HEAD`).

To cut a release:
1. Open a PR that bumps `FIRMWARE_MAJOR`/`MINOR`/`PATCH` in `include/version.h` and adds the entry, newest first, in the form `## [X.Y.Z](https://github.com/PunderWorks/Amidala/releases/tag/vX.Y.Z) - YYYY-MM-DD`. Use `###` headings inside it (Before you update, Added, Changed, Fixed, ...), and give PR numbers.
2. Once it lands, publish the release from that commit, with the notes taken from the changelog:
   ```
   gh release create vX.Y.Z --target main --title vX.Y.Z --notes-file <(python3 scripts/changelog.py notes X.Y.Z --release)
   ```
   `--release` adds the line saying CI attaches the binaries. Publishing starts `build-firmware-matrix.yml`, which builds every image from the tag and fails if the tag doesn't match `version.h` or has no changelog entry.
3. Fix a typo in a published release's notes in `CHANGELOG.md` too, or the next look at the file disagrees with the release page. Images already built keep the notes they were built with.

## Running tests

```
pio test -e native
pio test -e native-v2
pio test -e native-v2lite
```

Tests live in `test/` and use the native PlatformIO environment (no hardware required). The board is a build-time choice (`AMIDALA_BOARD`, see `include/core/board.h`): `env:native` builds the tests for V1, `env:native-v2` builds only the `test/test_*_v2` suites, for V2, and `env:native-v2lite` only the `test/test_*_v2lite` suites, for V2 Lite (`AMIDALA_V2_LITE=1`: no GP headers, no native audio). Put a test in a `_v2` or `_v2lite` suite only when it checks that board's pin map, pool or compiled-in features; everything board-independent runs once, in `env:native`.

The native envs build with AddressSanitizer and UndefinedBehaviorSanitizer (`scripts/native_sanitizers.py`), so an out-of-bounds write, use-after-free, signed overflow or negative left shift fails the suite instead of passing by luck. A suite that dies with `ERRORED` and `SIGABRT` is usually a sanitizer finding. On Linux it shows as `signal SIGHUP` instead, because the sanitizer exits with status 1. Run its binary (`.pio/build/native/program`) to see the report; in CI, the "Print sanitizer reports" step shows it. GCC's UBSan checks a few things macOS clang's doesn't (e.g. `memcpy` from a null pointer, even for 0 bytes), so a CI-only finding is possible. Set `AMIDALA_NO_SANITIZERS=1` to build without them.

## Code coverage

```
scripts/coverage.sh --fail-under 80
```

Runs the suite under `env:native-coverage` (`env:native` plus gcov instrumentation, see `scripts/coverage_flags.py`) and generates an HTML/XML report in `coverage/`, scoped to `src/` and `include/` (excludes `test/`, Unity, and vendored libs). Requires `gcovr` (`pip install gcovr`).

CI runs this same script instead of a plain test pass and fails the build if aggregate line coverage drops below 80%. That threshold exists to catch regressions, not to be a target — ratchet it up as coverage improves rather than treating it as a permanent ceiling.
