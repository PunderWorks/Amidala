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

## Phase 3: Commands and Maestro
- [x] D3 Decision (Jessica, 2026-12-15): Amidala conducts, accessory boards perform. Direct servo and lighting outputs dropped
- [x] P3.1 Command library (AstroPixels, PSI Pro, Flthy HP, WCB incl. Maestro, Amidala's `MA,` Maestro), from each project's docs (#335)
- [x] P3.2 Command pickers on the Commands page (configured devices first, "show all") (#338)
- [x] P3.3 Maestro (#275): on Amidala's own serial port with `MA,...` commands (#332, bench), or on the main port when no WCB is there (#334, bench); on a WCB, the WCB's own `;M` commands (library entries in P3.1; bench-check one-vs-every-WCB)
- [ ] P3.4-P3.6 Sequences: moved to [their own phase](#sequences-before-phase-6), just before Phase 6 (channel owners already done: #340, bench)
- [x] P3.7 Commands to Amidala from other boards (main port, WCB mesh, CAN): an allowlisted dispatcher, dome positioning first (`AM,DOME,...`) (#339, bench)

## Phase 4: Sound and behaviour
Order (Jessica, 2026-12-15): the smaller sound and behaviour work first, then sequences.
- [x] P4.5 HCR API 1.1.0 and the HCR's WAV list (`<QL>`, vocalizer firmware v7) on the Audio page, with play and stop (#343, bench)
- [x] P4.3 Sound catalog: folders are the categories; play and stop on the web UI (#344), upload and organizing (#345); `AM,AUDIO` play/stop/volume/mute commands (#346); CAN audio services
- [ ] P4.6 Play a WAV from a button: a "Play a WAV" action on the Controllers page, picked from the HCR's list or the sound library
- [ ] P4.4 Native audio musing from a sound category (after P4.3)
- [ ] P4.2 Event profiles (Special events, like Christmas, Halloween, etc. Modes may disable certain servos or behaviors, select special color or sound modes)
- [x] P4.1 Routines: merged into P3.4 Sequences (Jessica, 2026-12-15)

## Phase 5: Amidala on the PunderWorks site (not optional)
- [ ] P5.1 Amidala feature page on punderworks.com: the experience and UI, section by section, with screenshots and a full feature list
- [ ] P5.2 Live UI demo (the web UI with a mocked API, no hardware), linked from the feature page

## Sequences (before Phase 6)
Moved here by Jessica on 2026-12-15: a big piece of work, so it comes after the smaller items. The IDs stay P3.4-P3.6.
- [ ] P3.4 Sequences in `/sequences.txt` (command, sound, free native servo, digital output, wait), non-blocking runner, triggered as commands, covered by backup; servo channel owners shared with e-stop and the Servos page (channel owners: #340, bench); started with `AM,SEQ,<name>`
- [ ] P3.5 Sequence builder page (test run, import/export, phone layout)
- [ ] P3.6 Parallel tracks in sequences

## Phase 6: Commands and Controllers redesign (last)
- [ ] P6.1 Redesign the Commands and Controllers pages around the jobs people do on them; agree on mockups first, keep the config keys

