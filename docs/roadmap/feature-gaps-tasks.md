# Feature gaps checklist

The details for each task are in [feature-gaps-plan.md](feature-gaps-plan.md). Read its "Rules for every
task" section before starting one. One task per PR. Tick the box and add the PR number in the same PR
that does the work. `(bench)` means the PR's bench-check list still needs real hardware.

## Phase 1: Safety hardening
- [x] P1.1 Loop watchdog and reset reason on Diagnostics (#303, bench)
- [x] P1.2 Motor controllers stop by themselves when Amidala goes quiet (#304, bench)
- [x] P1.3 Drive modes (Crowd/Normal/Smooth by default) with live acceleration ramps (#306, bench)
- [x] P1.4 Refuse updates and restarts while moving (#307, bench)
- [x] P1.5 Audit web motion controls (no hold-to-move controls today; found and fixed a stopped RoboClaw dome still moving on new requests, #308)

## Phase 2: Backup, restore and updates
- [x] P2.1 Config backup download and validated restore (split config parsing from applying first) (#317, bench)
- [x] P2.2 Show "updated to X.Y.Z" and release notes after an update (#324, bench)

## UI polish
- [x] U1 Droid Control first on the home page on phones (#322)
- [x] U2 Audit every page on desktop and phone, as it loads and while editing (screenshots with `scripts/ui_screenshot.mjs`); fix in grouped PRs

## Phase 3: Servos, lighting and accessories
- [ ] D3 Decision (Jessica): main board, CAN accessory boards, or both
- [ ] P3.1 PCA9685 servo outputs (V1/V2; hidden on V2 Lite)
- [ ] P3.2 Pololu Maestro outputs and stored-script playback
- [ ] P3.3 Servo calibration, names, groups, open/closed positions and release-after
- [ ] P3.4 Sequences on SD: parser, import/export, triggers; stop holds position
- [ ] P3.5 Holo projector twitch
- [ ] P3.6 AstroPixels / PSI Pro / Flthy command pickers on the Serial Strings page
- [ ] P3.7 Body LED strip (only if D3 puts it on the main board)

## Phase 4: Behaviour and control
- [ ] P4.1 Routines (steps: command, sound, sequence, dome preset, wait, lights)
- [ ] P4.2 Event profiles (Special events, like Christmas, Halloween, etc. Modes may disable certain servos or behaviors, select special color or sound modes)
- [ ] P4.3 Sound catalog (names, categories, random sound, volume steps), merged into the native audio work
- [ ] P4.4 Named dome presets

## Phase 5: Amidala on the PunderWorks site (not optional)
- [ ] P5.1 Amidala feature page on punderworks.com: the experience and UI, section by section, with screenshots and a full feature list
- [ ] P5.2 Live UI demo (the web UI with a mocked API, no hardware), linked from the feature page
