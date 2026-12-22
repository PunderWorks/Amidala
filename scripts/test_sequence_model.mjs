// Tests for web/assets/sequence-model.js:
//   node --test scripts/test_sequence_model.mjs
import test from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import path from 'node:path';
import vm from 'node:vm';
import {fileURLToPath} from 'node:url';

const root = path.join(path.dirname(fileURLToPath(import.meta.url)), '..');
const ctx = vm.createContext({});
vm.runInContext(fs.readFileSync(path.join(root, 'web/assets/sequence-model.js'), 'utf8'), ctx, {
  filename: 'web/assets/sequence-model.js',
});
const SM = ctx.SequenceModel;

test('validation rejects pipes, empty strings, and forbidden foot/sequence commands', () => {
  assert.equal(SM.validName('Scream & Panels'), true);
  assert.equal(SM.validName(''), false);
  assert.equal(SM.validName('bad|name'), false);
  assert.equal(SM.validName('x'.repeat(SM.MAX_SEQ_NAME + 1)), false);

  assert.equal(SM.isForbiddenCommand(''), true);
  assert.equal(SM.isForbiddenCommand('am,drive,50,0'), true);
  assert.equal(SM.isForbiddenCommand('AM,SEQ,Foo'), true);
  assert.equal(SM.isForbiddenCommand('DM:LEIA'), false);
  assert.equal(SM.isForbiddenCommand('AM,DOME,90'), false);
});

test('serializeAll and parseText round-trip all 7 event kinds identically', () => {
  const seq = SM.createEmptySequence('Show One');
  SM.addAnimationTrack(seq, 'Panels & Dome');
  seq.events = [
    {track: 0, start_ms: 0, duration_ms: 2100, type: 'audio_native', ref: 'happy/whistle', label: 'Whistle'},
    {track: 0, start_ms: 2500, duration_ms: 1400, type: 'audio_hcr', ch: 'B', wav: 12, label: 'HCR B 12'},
    {track: 0, start_ms: 4200, duration_ms: 0, type: 'audio_emote', emotion: 2, level: 1, label: 'Mad Strong'},
    {track: 1, start_ms: 150, duration_ms: 900, type: 'servo', servo_kind: 'capi', board: 'ASTRO', id: 3, start_pct: -1, end_pct: 100, easing: 'bounce', label: 'Panel 3'},
    {track: 2, start_ms: 500, duration_ms: 1200, type: 'dome', op: 'goto', arg: 135, label: 'Dome 135'},
    {track: 2, start_ms: 900, duration_ms: 1500, type: 'capi', board: 'ASTRO', cmd: 'DM:LEIA', label: 'Leia'},
    {track: 1, start_ms: 1700, duration_ms: 800, type: 'serial', cmd: 'LE:1', label: 'Logic Blue'},
  ];

  const txt = SM.serializeAll([seq]);
  assert.match(txt, /^# Amidala sequences/m);
  assert.match(txt, /^seq=Show One$/m);
  assert.match(txt, /^ev=0\|4200\|1000\|audio_emote\|2\|1\|Mad Strong$/m);

  const parsed = SM.parseText(txt);
  assert.equal(parsed.length, 1);
  assert.equal(parsed[0].tracks.length, 3);
  assert.equal(parsed[0].events.length, 7);
  assert.equal(parsed[0].events[0].ref, 'happy/whistle');
  assert.equal(parsed[0].events[1].easing, 'bounce');
  assert.equal(parsed[0].events[3].board, 'ASTRO');
  assert.equal(parsed[0].events[6].duration_ms, 1000);
});

test('track management guards audio track and adjusts higher indices', () => {
  const seq = SM.createEmptySequence('Tracks');
  assert.equal(SM.removeAnimationTrack(seq, 0).ok, false);
  assert.equal(SM.removeAnimationTrack(seq, 1).ok, false);

  assert.equal(SM.addAnimationTrack(seq, 'Track Two').index, 2);
  assert.equal(SM.addAnimationTrack(seq, 'Track Three').index, 3);
  seq.events = [
    {track: 1, start_ms: 100, duration_ms: 500, type: 'serial', cmd: 'A', label: 'A'},
    {track: 2, start_ms: 200, duration_ms: 500, type: 'serial', cmd: 'B', label: 'B'},
    {track: 3, start_ms: 300, duration_ms: 500, type: 'serial', cmd: 'C', label: 'C'},
  ];
  SM.normalizeSequence(seq);
  assert.equal(SM.removeAnimationTrack(seq, 2).ok, true);
  assert.equal(seq.tracks.length, 3);
  assert.equal(seq.events.length, 2);
  assert.equal(seq.events[1].track, 2);
  assert.equal(seq.events[1].label, 'C');
});

test('single audio track prevents overlap on drop and drag', () => {
  const events = [
    {_id: 'a1', track: 0, start_ms: 1000, duration_ms: 2000, type: 'audio_native'},
    {_id: 'a2', track: 0, start_ms: 4000, duration_ms: 1000, type: 'audio_native'},
  ];
  assert.equal(SM.hasAudioOverlap(events, 500, 600), true);
  assert.equal(SM.hasAudioOverlap(events, 3000, 1000), false);
  assert.equal(SM.hasAudioOverlap(events, 1200, 1000, 'a1'), false);

  const r1 = SM.resolveAudioStart(events, 1400, 1000);
  assert.equal(r1.ok, true);
  assert.equal(r1.shifted, true);
  assert.equal(r1.startMs, 0);

  const r1b = SM.resolveAudioStart(events, 1600, 1000);
  assert.equal(r1b.ok, true);
  assert.equal(r1b.shifted, true);
  assert.equal(r1b.startMs, 3000);

  const r2 = SM.resolveAudioStart(events, 2600, 1500);
  assert.equal(r2.ok, true);
  assert.equal(r2.startMs, 5000);
});

test('playhead snapping snaps near playhead and falls back to grid', () => {
  const s1 = SM.snapTime(1440, 1500, 100, 120);
  assert.equal(s1.snappedToPlayhead, true);
  assert.equal(s1.ms, 1500);

  const s2 = SM.snapTime(1180, 1500, 100, 120);
  assert.equal(s2.snappedToPlayhead, false);
  assert.equal(s2.ms, 1200);
});

test('rippleShift shifts forward and backwards while clamping at 0 and fixed audio', () => {
  const events = [
    {_id: 'e1', track: 0, start_ms: 0, duration_ms: 2000, type: 'audio_native'},
    {_id: 'e2', track: 1, start_ms: 500, duration_ms: 600, type: 'serial', cmd: 'A'},
    {_id: 'e3', track: 0, start_ms: 2500, duration_ms: 1000, type: 'audio_emote'},
    {_id: 'e4', track: 1, start_ms: 2400, duration_ms: 800, type: 'dome', op: 'front', arg: 0},
  ];

  const fwd = SM.rippleShift(events, 2000, 500);
  assert.equal(fwd.appliedDeltaMs, 500);
  assert.equal(fwd.movedCount, 2);
  assert.equal(fwd.events.find((e) => e._id === 'e4').start_ms, 2900);
  assert.equal(fwd.events.find((e) => e._id === 'e3').start_ms, 3000);

  // Pull back past fixed audio ending at 2000 -> clamped to -1000 instead of -1200.
  const back = SM.rippleShift(fwd.events, 2200, -1200);
  assert.equal(back.clamped, true);
  assert.equal(back.appliedDeltaMs, -1000);
  assert.equal(back.events.find((e) => e._id === 'e3').start_ms, 2000);
  assert.equal(back.events.find((e) => e._id === 'e4').start_ms, 1900);

  // Negative pull beyond zero clamps cleanly at 0.
  const zero = SM.rippleShift([{_id: 's1', track: 1, start_ms: 300, duration_ms: 400, type: 'serial'}], 300, -1000);
  assert.equal(zero.clamped, true);
  assert.equal(zero.appliedDeltaMs, -300);
  assert.equal(zero.events[0].start_ms, 0);
});

test('asset bin builders transform firmware payloads safely', () => {
  const aud = SM.buildAudioAssets(
    {audiohw: 'hcr'},
    {sounds: [{folder: 'happy', name: 'whistle', duration_ms: 1850}]},
    {wavs: [{n: 3, ms: 2400, name: 'Alarm'}]}
  );
  assert.equal(aud[0].event.type, 'audio_native');
  assert.equal(aud[0].event.ref, 'happy/whistle');
  assert.equal(aud.some((a) => a.event.type === 'audio_hcr' && a.event.wav === 3), true);
  assert.equal(aud.some((a) => a.event.type === 'audio_emote' && a.event.duration_ms === 1000), true);

  const srv = SM.buildServoAssets({
    amidala: [{index: 0, channel: 'Servo 1', owner: 'Drive right'}, {index: 3, channel: 'Servo 4', label: 'Periscope'}],
    boards: [{id: 'ASTRO', servos: [{index: 0, channel: 'P1', label: 'Pie 1'}]}],
    manual: [{id: 1, kind: 'maestro', board: 'Maestro', channel: 'CH0', label: 'Arm'}],
  });
  assert.equal(srv.find((a) => a.id === 'srv_am_0').disabled, true);
  assert.equal(srv.find((a) => a.id === 'srv_am_3').disabled, false);
  assert.equal(srv.find((a) => a.id === 'srv_man_1').event.servo_kind, 'manual');

  const ser = SM.buildSerialAssets({sstr: [{n: 'DriveHack', c: 'AM,DRIVE,50'}, {n: 'Wave', c: 'DM:WAVE'}]});
  assert.equal(ser.some((a) => a.label === 'DriveHack'), false);
  assert.equal(ser.some((a) => a.label === 'Wave'), true);
});

test('forwardGroupIds selects all events across tracks at or after anchor', () => {
  const events = [
    {_id: 'a0', track: 0, start_ms: 0},
    {_id: 's1', track: 1, start_ms: 500},
    {_id: 's2', track: 2, start_ms: 500},
    {_id: 'd1', track: 3, start_ms: 1200},
    {_id: 'a1', track: 0, start_ms: 2800},
  ];
  assert.deepEqual(Array.from(SM.forwardGroupIds(events, 500)), ['s1', 's2', 'd1', 'a1']);
  assert.deepEqual(Array.from(SM.forwardGroupIds(events, 600)), ['d1', 'a1']);
  assert.deepEqual(Array.from(SM.forwardGroupIds(events, 5000)), []);
});

test('isTextEntryElement allows spacebar after clicking buttons, checkboxes, or sliders', () => {
  assert.equal(SM.isTextEntryElement(null), false);
  assert.equal(SM.isTextEntryElement({tagName: 'BUTTON'}), false);
  assert.equal(SM.isTextEntryElement({tagName: 'INPUT', type: 'checkbox'}), false);
  assert.equal(SM.isTextEntryElement({tagName: 'INPUT', type: 'range'}), false);
  assert.equal(SM.isTextEntryElement({tagName: 'DIV'}), false);

  assert.equal(SM.isTextEntryElement({tagName: 'INPUT', type: 'text'}), true);
  assert.equal(SM.isTextEntryElement({tagName: 'INPUT', type: 'search'}), true);
  assert.equal(SM.isTextEntryElement({tagName: 'INPUT', type: 'number'}), true);
  assert.equal(SM.isTextEntryElement({tagName: 'TEXTAREA'}), true);
  assert.equal(SM.isTextEntryElement({tagName: 'SELECT'}), true);
  assert.equal(SM.isTextEntryElement({tagName: 'DIV', isContentEditable: true}), true);
});

test('supports 100/30/192 limits, lifecycle opts, servo_op round-trip, and HCR/servo op assets', () => {
  assert.equal(SM.MAX_SEQUENCES, 100);
  assert.equal(SM.MAX_TRACKS, 30);
  assert.equal(SM.MAX_EVENTS, 192);

  const seq = SM.createEmptySequence('Cleanup Show');
  seq.home_on_stop = true;
  seq.relax_on_end = true;
  seq.events = [
    {track: 1, start_ms: 0, duration_ms: 300, type: 'servo_op', op: 'home', board: 'ASTRO', label: 'Home ASTRO'},
    {track: 1, start_ms: 800, duration_ms: 300, type: 'servo_op', op: 'relax', board: '*', label: 'Relax All'},
  ];

  const txt = SM.serializeAll([seq]);
  assert.doesNotMatch(txt, /^opt=pause_dome/m);
  assert.match(txt, /^opt=home_on_stop\|1$/m);
  assert.match(txt, /^opt=relax_on_end\|1$/m);
  assert.doesNotMatch(txt, /^opt=on_stop/m);
  assert.match(txt, /^ev=1\|0\|300\|servo_op\|home\|ASTRO\|Home ASTRO$/m);

  const parsed = SM.parseText(txt);
  assert.equal(parsed[0].home_on_stop, true);
  assert.equal(parsed[0].relax_on_end, true);
  assert.equal(parsed[0].events[0].type, 'servo_op');
  assert.equal(parsed[0].events[0].op, 'home');
  assert.equal(parsed[0].events[1].op, 'relax');

  // Legacy pause_dome and on_stop lines parse silently and drop on re-serialize.
  const legacyParsed = SM.parseText('seq=Legacy\nopt=pause_dome|1\nopt=on_stop|Reset All\nopt=home_on_stop|1\n');
  assert.equal(legacyParsed[0].home_on_stop, true);
  assert.equal(legacyParsed[0].pause_dome, undefined);
  assert.equal(legacyParsed[0].on_stop, undefined);
  const reser = SM.serializeSequence(legacyParsed[0]);
  assert.doesNotMatch(reser, /opt=pause_dome|opt=on_stop/);
  assert.match(reser, /^opt=home_on_stop\|1$/m);

  const aud = SM.buildAudioAssets({audiohw: 'hcr'}, {sounds: []}, {wavs: []});
  assert.equal(aud.some((a) => a.event.cmd === 'AM,AUDIO,MUSE,OFF'), true);
  assert.equal(aud.some((a) => a.event.cmd === 'AM,AUDIO,MUSE,ON'), true);
  assert.equal(aud.some((a) => a.event.cmd === 'AM,AUDIO,STOP'), true);

  const srv = SM.buildServoAssets({boards: [{id: 'ASTRO', servos: []}]});
  assert.equal(srv.some((a) => a.id === 'srv_op_home_all'), true);
  assert.equal(srv.some((a) => a.id === 'srv_op_relax_all'), true);
  assert.equal(srv.some((a) => a.id === 'srv_op_home_ASTRO'), true);
  assert.equal(srv.some((a) => a.id === 'srv_op_relax_ASTRO'), true);
});

test('loop regions validate, serialize, map wallToTimeline, compute duration, and rippleShift', () => {
  const seq = SM.createEmptySequence('Loop Show');
  seq.events = [
    {track: 0, start_ms: 0, duration_ms: 5000, type: 'audio_native', ref: 'cantina', label: 'Cantina'},
    {track: 1, start_ms: 1200, duration_ms: 300, type: 'serial', cmd: 'A', label: 'A'},
    {track: 1, start_ms: 2500, duration_ms: 200, type: 'serial', cmd: 'B', label: 'B'},
  ];

  const r1 = SM.addLoopRegion(seq, 1000, 2000, 3, 'Chorus');
  assert.equal(r1.ok, true);
  assert.equal(SM.addLoopRegion(seq, 1500, 2500, 2, 'Overlap').ok, false);
  assert.equal(SM.addLoopRegion(seq, 3000, 3050, 2, 'TooShort').ok, false);

  // loop adds (3-1)*1000 = 2000ms -> audio ends 5000, event B wall end = 2500+2000+200 = 4700
  assert.equal(SM.timelineDurationMs(seq), 5000);
  assert.equal(SM.totalDurationMs(seq), 5000);

  // Extend loop count to 4 -> B wall end = 2500+3000+200 = 5700
  seq.loops[0].count = 4;
  assert.equal(SM.totalDurationMs(seq), 5700);

  // wallToTimeline mapping inside loop iter 2 (elapsed = 1000 + 2*1000 + 400 = 3400)
  const m = SM.wallToTimeline(seq, 3400);
  assert.equal(m.loopIndex, 0);
  assert.equal(m.loopIter, 2);
  assert.equal(m.loopCount, 4);
  assert.equal(m.timelineMs, 1400);

  // After loop (elapsed = 5500 -> tl = 5500 - 3000 = 2500)
  const after = SM.wallToTimeline(seq, 5500);
  assert.equal(after.loopIndex, -1);
  assert.equal(after.timelineMs, 2500);

  // Serialize/parse round-trip
  const txt = SM.serializeAll([seq]);
  assert.match(txt, /^loop=1000\|2000\|4\|Chorus$/m);
  const parsed = SM.parseText(txt);
  assert.equal(parsed[0].loops.length, 1);
  assert.equal(parsed[0].loops[0].count, 4);
  assert.equal(parsed[0].loops[0].label, 'Chorus');

  // Ripple shift moves loops starting at/after anchor
  const shifted = SM.rippleShiftLoops(seq.loops, 1000, 500);
  assert.equal(shifted[0].start_ms, 1500);
  assert.equal(shifted[0].end_ms, 2500);

  // Delete loop
  assert.equal(SM.removeLoopRegion(seq, r1.loop._id), true);
  assert.equal(seq.loops.length, 0);
});

test('servo_group events round-trip, summarize, and build bin assets', () => {
  const seq = SM.createEmptySequence('Group Seq');
  seq.events = [{
    track: 1, start_ms: 200, duration_ms: 800,
    type: 'servo_group', group: 'Pie Panels', start_pct: 0, end_pct: 100,
    easing: 'ease-in-out', stagger_ms: 80, label: 'Pie Wave'
  }];
  const txt = SM.serializeAll([seq]);
  assert.match(txt, /^ev=1\|200\|800\|servo_group\|Pie Panels\|0\|100\|ease-in-out\|80\|Pie Wave$/m);
  const parsed = SM.parseText(txt);
  assert.equal(parsed[0].events[0].type, 'servo_group');
  assert.equal(parsed[0].events[0].group, 'Pie Panels');
  assert.equal(parsed[0].events[0].stagger_ms, 80);
  assert.match(SM.clipSummary(parsed[0].events[0]), /wave 80ms/);

  const assets = SM.buildServoAssets({groups: [{name: 'Pie Panels', members: [{kind: 'capi', board: 'ASTRO', id: 8}]}], boards: []});
  const grpAsset = assets.find((a) => a.event.type === 'servo_group');
  assert.ok(grpAsset);
  assert.equal(grpAsset.badge, 'GROUP · 1');
});

test('servo_group randomization round-trips, summarizes, and checks hasRandomizedEvents', () => {
  const seq = SM.createEmptySequence('Rand Show');
  seq.events = [
    {
      track: 1, start_ms: 0, duration_ms: 600,
      type: 'servo_group', group: 'Pie Panels', start_pct: -1, end_pct: 100,
      easing: 'ease-out', stagger_ms: 50, label: 'Rand Sub',
      rand_mode: 'subset', rand_count: 3, rand_min_pct: 40, rand_max_pct: 95,
      rand_stagger_max_ms: 180, rand_speed_ms: 1200
    },
    {
      track: 1, start_ms: 1000, duration_ms: 1500,
      type: 'servo_group', group: 'Lower Panels', start_pct: 0, end_pct: 100,
      easing: 'linear', stagger_ms: 80, label: 'Rand Flut',
      rand_mode: 'flutter', rand_count: 0, rand_min_pct: 50, rand_max_pct: 100,
      rand_stagger_max_ms: 240, rand_speed_ms: 200
    }
  ];
  assert.equal(SM.hasRandomizedEvents(seq), true);
  assert.equal(SM.hasRandomizedEvents(SM.createEmptySequence('Plain')), false);

  const txt = SM.serializeAll([seq]);
  assert.match(txt, /^ev=1\|0\|600\|servo_group\|Pie Panels\|-1\|100\|ease-out\|50\|Rand Sub\|subset\|3\|40\|95\|180\|1200$/m);
  assert.match(txt, /^ev=1\|1000\|1500\|servo_group\|Lower Panels\|0\|100\|linear\|80\|Rand Flut\|flutter\|0\|50\|100\|240\|200$/m);

  const parsed = SM.parseText(txt);
  assert.equal(parsed[0].events.length, 2);
  assert.equal(parsed[0].events[0].label, 'Rand Sub');
  assert.equal(parsed[0].events[0].rand_mode, 'subset');
  assert.equal(parsed[0].events[0].rand_count, 3);
  assert.equal(parsed[0].events[0].rand_min_pct, 40);
  assert.equal(parsed[0].events[0].rand_max_pct, 95);
  assert.equal(parsed[0].events[0].rand_stagger_max_ms, 180);
  assert.equal(parsed[0].events[0].rand_speed_ms, 1200);
  assert.match(SM.clipSummary(parsed[0].events[0]), /Subset 3/);

  assert.equal(parsed[0].events[1].label, 'Rand Flut');
  assert.equal(parsed[0].events[1].rand_mode, 'flutter');
  assert.equal(parsed[0].events[1].rand_speed_ms, 200);
  assert.match(SM.clipSummary(parsed[0].events[1]), /Flutter 50–100%/);

  const p1 = SM.createPrng(1234);
  const p2 = SM.createPrng(1234);
  assert.equal(p1.range(10, 50), p2.range(10, 50));
  assert.equal(p1.range(10, 50), p2.range(10, 50));
});

test('timing assets, moveLoopRegion, clip-edge snapping, and jumpClipEdge', () => {
  const timing = SM.buildTimingAssets();
  assert.equal(timing.length, 1);
  assert.equal(timing[0].category, 'timing');
  assert.equal(timing[0].isLoop, true);

  const seq = SM.createEmptySequence('Snap Show');
  seq.events = [
    {_id: 'e1', track: 1, start_ms: 500, duration_ms: 700, type: 'serial', cmd: 'A', label: 'A'},
    {_id: 'e2', track: 1, start_ms: 2000, duration_ms: 1000, type: 'serial', cmd: 'B', label: 'B'},
  ];
  const l1 = SM.addLoopRegion(seq, 1000, 1800, 3, 'L1');
  const l2 = SM.addLoopRegion(seq, 3500, 4500, 2, 'L2');
  assert.equal(l1.ok, true);
  assert.equal(l2.ok, true);

  // Move preserves span, clamps at 0, rejects overlap.
  assert.equal(SM.moveLoopRegion(seq, l1.loop._id, -200).start_ms, 0);
  assert.equal(seq.loops[0].end_ms, 800);
  assert.equal(SM.moveLoopRegion(seq, l1.loop._id, 3000).ok, false);
  assert.equal(SM.moveLoopRegion(seq, l1.loop._id, 1200).ok, true);
  assert.equal(seq.loops[0].start_ms, 1200);
  assert.equal(seq.loops[0].end_ms, 2000);

  // collectSnapTargets returns sorted unique edges and respects exclusions.
  const allTargets = SM.collectSnapTargets(seq);
  assert.deepEqual(Array.from(allTargets), [500, 1200, 2000, 3000, 3500, 4500]);
  const noE1 = SM.collectSnapTargets(seq, {excludeEventId: 'e1'});
  assert.deepEqual(Array.from(noE1), [1200, 2000, 3000, 3500, 4500]);
  const noL1 = SM.collectSnapTargets(seq, {excludeLoopId: l1.loop._id});
  assert.deepEqual(Array.from(noL1), [500, 1200, 2000, 3000, 3500, 4500]);

  // snapTime snaps to playhead or closest clip/loop edge within threshold.
  const sEdge = SM.snapTime(1930, 5000, 50, 120, allTargets);
  assert.equal(sEdge.ms, 2000);
  assert.equal(sEdge.snappedToEdge, true);
  assert.equal(sEdge.snappedToPlayhead, false);
  assert.equal(sEdge.snapLineMs, 2000);

  const sPh = SM.snapTime(4970, 5000, 50, 120, allTargets);
  assert.equal(sPh.ms, 5000);
  assert.equal(sPh.snappedToPlayhead, true);
  assert.equal(sPh.snapLineMs, 5000);

  const sGrid = SM.snapTime(1570, 5000, 50, 120, allTargets);
  assert.equal(sGrid.ms, 1550);
  assert.equal(sGrid.snappedToEdge, false);
  assert.equal(sGrid.snapLineMs, null);

  // jumpClipEdge steps cleanly forward & backward across edges and bounds.
  assert.equal(SM.jumpClipEdge(seq, 0, 1), 500);
  assert.equal(SM.jumpClipEdge(seq, 500, 1), 1200);
  assert.equal(SM.jumpClipEdge(seq, 1250, 1), 2000);
  assert.equal(SM.jumpClipEdge(seq, 4500, 1), 4500);
  assert.equal(SM.jumpClipEdge(seq, 4500, -1), 3500);
  assert.equal(SM.jumpClipEdge(seq, 1300, -1), 1200);
  assert.equal(SM.jumpClipEdge(seq, 500, -1), 0);
  assert.equal(SM.jumpClipEdge(seq, 0, -1), 0);
});

test('serial commands preserve pipes and buildLibraryAssets builds valid library steps', () => {
  const libCtx = vm.createContext({});
  vm.runInContext(fs.readFileSync(path.join(root, 'web/assets/command-library.js'), 'utf8'), libCtx);
  vm.runInContext(fs.readFileSync(path.join(root, 'web/assets/command-picker.js'), 'utf8'), libCtx);

  const libAssets = SM.buildLibraryAssets(libCtx.COMMAND_LIBRARY, libCtx.CommandPicker);
  assert.ok(libAssets.length > 40);
  assert.equal(libAssets.some((a) => a.deviceId === 'sequences'), false);
  assert.equal(libAssets.some((a) => a.deviceId === 'psipro' && a.event.cmd === '0T0'), true);
  assert.equal(libAssets.some((a) => a.deviceId === 'psipro' && a.event.cmd === '0A'), true);
  for (const a of libAssets) {
    assert.equal(a.category, 'library');
    assert.equal(a.event.type, 'serial');
    assert.equal(SM.isForbiddenCommand(a.event.cmd), false, `${a.id}: ${a.event.cmd}`);
  }

  const seq = SM.createEmptySequence('Pipe Cmds');
  seq.events = [
    {track: 1, start_ms: 0, duration_ms: 20000, type: 'serial', cmd: '4T6|20', label: 'Front PSI Leia'},
    {track: 1, start_ms: 2000, duration_ms: 5000, type: 'serial', cmd: '@4T6|256', label: 'PSI Indefinite'},
    {track: 1, start_ms: 4000, duration_ms: 15000, type: 'serial', cmd: 'F001|15', label: 'Holo Leia'},
  ];
  const txt = SM.serializeAll([seq]);
  assert.match(txt, /^ev=1\|0\|20000\|serial\|4T6\|20\|Front PSI Leia$/m);
  assert.match(txt, /^ev=1\|2000\|5000\|serial\|@4T6\|256\|PSI Indefinite$/m);
  assert.match(txt, /^ev=1\|4000\|15000\|serial\|F001\|15\|Holo Leia$/m);

  const parsed = SM.parseText(txt);
  assert.equal(parsed[0].events[0].cmd, '4T6|20');
  assert.equal(parsed[0].events[0].label, 'Front PSI Leia');
  assert.equal(parsed[0].events[1].cmd, '@4T6|256');
  assert.equal(parsed[0].events[1].label, 'PSI Indefinite');
  assert.equal(parsed[0].events[2].cmd, 'F001|15');
  assert.equal(parsed[0].events[2].label, 'Holo Leia');
});

test('bridge events round-trip with pipes, summarize, and build bin assets', () => {
  const seq = SM.createEmptySequence('Bridges');
  seq.events = [
    {track: 1, start_ms: 0, duration_ms: 800, type: 'bridge', bridge: 'dome-front-psi', eol: 'auto', cmd: '4T6|20', label: 'Leia'},
    {track: 1, start_ms: 1000, duration_ms: 500, type: 'bridge', bridge: 'body-hcr', eol: 'none', cmd: '<SH1>', label: ''},
  ];
  const txt = SM.serializeAll([seq]);
  assert.match(txt, /^ev=1\|0\|800\|bridge\|dome-front-psi\|auto\|4T6\|20\|Leia$/m);
  assert.match(txt, /^ev=1\|1000\|500\|bridge\|body-hcr\|none\|<SH1>\|body-hcr: <SH1>$/m);
  const parsed = SM.parseText(txt);
  assert.equal(parsed[0].events[0].type, 'bridge');
  assert.equal(parsed[0].events[0].bridge, 'dome-front-psi');
  assert.equal(parsed[0].events[0].eol, 'auto');
  assert.equal(parsed[0].events[0].cmd, '4T6|20');
  assert.equal(parsed[0].events[0].label, 'Leia');
  assert.equal(parsed[0].events[1].eol, 'none');
  assert.equal(SM.clipSummary(parsed[0].events[0]), 'dome-front-psi · 4T6|20');
  assert.equal(SM.serializeAll(parsed), txt);

  // Never empty, a known line ending, and a label no longer than a bridge's.
  const ev = SM.normalizeEvent({type: 'bridge', track: 1, bridge: '', eol: 'sideways', cmd: ''}, 2);
  assert.equal(ev.bridge, 'bridge-label');
  assert.equal(ev.eol, 'auto');
  assert.equal(ev.cmd, 'text');
  assert.equal(SM.normalizeEvent({type: 'bridge', track: 1, bridge: 'x'.repeat(40), cmd: 'a'}, 2).bridge.length,
               SM.MAX_BRIDGE_LABEL);
  // Bridge text is the device's, so Amidala's command rules don't touch it.
  assert.equal(SM.normalizeEvent({type: 'bridge', track: 1, bridge: 'b', cmd: 'AM,SEQ,x'}, 2).cmd, 'AM,SEQ,x');

  const network = {nodes: [
    {id: 61, name: 'com.punderworks.droidpowersense'},
    {id: 72, bridge: {info: 'known', label: 'dome-front-psi', profile: 'PSI Pro'}},
    {id: 73, bridge: {info: 'known', label: 'Body-Maestro', profile: 'Maestro'}},
    {id: 76, bridge: {info: 'known', label: 'body-maestro', profile: 'Maestro'}},
    {id: 74, bridge: {info: 'known', label: '', profile: 'HCR Vocalizer'}},
    {id: 75, bridge: {info: 'asking'}},
  ]};
  const assets = SM.buildBridgeAssets(network);
  assert.deepEqual(Array.from(assets, (a) => a.label), ['dome-front-psi', 'Body-Maestro', 'Text to a Bridge…']);
  for (const a of assets) {
    assert.equal(a.category, 'bridge');
    assert.equal(a.event.type, 'bridge');
  }
  assert.equal(assets[0].event.bridge, 'dome-front-psi');
  assert.equal(assets[0].kindLabel, 'PSI Pro');
  assert.deepEqual(Array.from(SM.buildBridgeAssets(null), (a) => a.id), ['bridge_custom']);
  assert.deepEqual(Array.from(SM.bridgeLabels(network)), ['Body-Maestro', 'dome-front-psi']);
  assert.ok(SM.BIN_CATEGORIES.includes('bridge'));
});

test('bridge steps that would not send say why: no CAN, CAN off, a missing or shared label', () => {
  const net = {available: true, enabled: true, nodes: [
    {id: 72, online: true, bridge: {info: 'known', label: 'dome-front-psi'}},
    {id: 73, online: true, bridge: {info: 'known', label: 'Body-Maestro'}},
    {id: 76, online: true, bridge: {info: 'known', label: 'body-maestro'}},
    {id: 77, online: false, bridge: {info: 'known', label: 'arm-psi'}},
  ]};
  assert.equal(SM.bridgeProblem('DOME-FRONT-PSI', net), '');
  assert.equal(SM.bridgeProblem('body-maestro', net), 'Two bridges on the bus are labelled body-maestro');
  assert.equal(SM.bridgeProblem('arm-psi', net), 'No bridge on the bus is labelled arm-psi');  // offline
  assert.equal(SM.bridgeProblem('x', null), 'This board has no CAN, so bridge steps won’t send');
  assert.equal(SM.bridgeProblem('x', {available: false}), 'This board has no CAN, so bridge steps won’t send');
  assert.equal(SM.bridgeProblem('x', {available: true, enabled: false}), 'CAN is off, so bridge steps won’t send');
  // An offline bridge's label isn't offered either.
  assert.deepEqual(Array.from(SM.bridgeLabels(net)), ['Body-Maestro', 'dome-front-psi']);

  const seq = {events: [
    {type: 'bridge', bridge: 'dome-front-psi'},
    {type: 'bridge', bridge: 'arm-psi'},
    {type: 'bridge', bridge: 'ARM-PSI'},
    {type: 'serial', cmd: 'x'},
    {type: 'bridge', bridge: 'Body-Maestro'},
  ]};
  assert.deepEqual(Array.from(SM.sequenceBridgeProblems(seq, net)),
    ['No bridge on the bus is labelled arm-psi', 'Two bridges on the bus are labelled Body-Maestro']);
  // "CAN off" is said once, however many bridge steps.
  assert.deepEqual(Array.from(SM.sequenceBridgeProblems(seq, {available: true, enabled: false})),
    ['CAN is off, so bridge steps won’t send']);
  assert.deepEqual(Array.from(SM.sequenceBridgeProblems({events: [{type: 'serial'}]}, null)), []);
  assert.deepEqual(Array.from(SM.sequenceBridgeProblems(null, net)), []);
});

test('the bridge label limit matches the firmware', () => {
  const store = fs.readFileSync(path.join(root, 'include/sequences/sequence_store.h'), 'utf8');
  assert.match(store, new RegExp('kMaxBridgeLabelLen = ' + SM.MAX_BRIDGE_LABEL + ';'));
});

test('axis events round-trip, summarize, and build bin assets', () => {
  const axesPayload = {
    boards: [{
      id: 'PERI',
      axes: [
        {index: 0, label: 'Lift', group: 'Head/Periscope', unit: 'pct', min: 0, max: 100, canHome: true, managed: false},
        {index: 1, label: 'Auto', group: 'Head', unit: 'deg', min: 0, max: 360, canHome: false, managed: true},
      ],
    }],
  };
  const assets = SM.buildAxisAssets(axesPayload);
  assert.equal(assets.length, 3); // move, home, stop for Lift; Auto skipped (managed)
  assert.equal(assets[0].category, 'axis');
  assert.ok(assets[0].label && assets[0].kindLabel && assets[0].badge);

  const seq = SM.createEmptySequence('Periscope');
  seq.events = [
    {track: 1, start_ms: 0, duration_ms: 1200, type: 'axis', board: 'PERI', index: 0, op: 'move', value: 100, speed: 60, label: 'Lift Up'},
    {track: 1, start_ms: 1500, duration_ms: 300, type: 'axis', board: 'PERI', index: '*', op: 'stop', value: 0, speed: null, label: 'Stop All'},
  ];
  const txt = SM.serializeAll([seq]);
  assert.match(txt, /^ev=1\|0\|1200\|axis\|PERI\|0\|move\|100\|60\|Lift Up$/m);
  assert.match(txt, /^ev=1\|1500\|300\|axis\|PERI\|\*\|stop\|0\|-1\|Stop All$/m);
  const parsed = SM.parseText(txt);
  assert.equal(parsed[0].events[0].op, 'move');
  assert.equal(parsed[0].events[0].value, 100);
  assert.equal(parsed[0].events[0].speed, 60);
  assert.equal(parsed[0].events[1].index, '*');
  assert.equal(parsed[0].events[1].speed, null);
  assert.match(SM.clipSummary(parsed[0].events[0]), /PERI #0 → 100 @60%/);
});

test('light events round-trip, summarize, and build bin assets', () => {
  const lightsPayload = {
    boards: [{
      id: 'PERI',
      zones: [{
        index: 0, label: 'Top Ring', state: 'on', brightness: 80, color: '0A84FF',
        mode: 0, modeCount: 2,
        canPower: true, canBright: true, canColor: true, canMode: true, canRandom: true,
        modes: [{ index: 0, label: 'Solid' }, { index: 1, label: 'Scan' }],
      }],
    }],
  };
  const assets = SM.buildLightAssets(lightsPayload);
  assert.equal(assets.length, 7); // blackout + on + off + bright + color + mode + random
  assert.equal(assets[0].category, 'light');
  assert.ok(assets[0].label && assets[0].kindLabel && assets[0].badge);

  const seq = SM.createEmptySequence('LightShow');
  seq.events = [
    { track: 1, start_ms: 0, duration_ms: 300, type: 'light', board: 'PERI', index: '*', op: 'power', value: 0, label: 'Blackout' },
    { track: 1, start_ms: 400, duration_ms: 400, type: 'light', board: 'PERI', index: 0, op: 'color', value: '#0a84ff', label: 'Blue Ring' },
    { track: 1, start_ms: 900, duration_ms: 500, type: 'light', board: 'PERI', index: 0, op: 'mode', value: 'R', label: 'Rand Ring' },
  ];
  const txt = SM.serializeAll([seq]);
  assert.match(txt, /^ev=1\|0\|300\|light\|PERI\|\*\|power\|0\|Blackout$/m);
  assert.match(txt, /^ev=1\|400\|400\|light\|PERI\|0\|color\|0A84FF\|Blue Ring$/m);
  assert.match(txt, /^ev=1\|900\|500\|light\|PERI\|0\|mode\|R\|Rand Ring$/m);
  const parsed = SM.parseText(txt);
  assert.equal(parsed[0].events[0].index, '*');
  assert.equal(parsed[0].events[1].value, '0A84FF');
  assert.equal(parsed[0].events[2].value, 'R');
  assert.match(SM.clipSummary(parsed[0].events[1]), /#0A84FF/);
  assert.match(SM.clipSummary(parsed[0].events[2]), /Random/);
});

test('buildCapiAssets prefills template defaults and carries group/admin/destructive metadata', () => {
  const assets = SM.buildCapiAssets({
    boards: [{
      id: 'ASTRO',
      commands: [
        { index: 0, cmd: 'DM:RESET', desc: 'Reset', duration_ms: null, group: 'Safety', admin: true, destructive: true, template: false, args: [] },
        { index: 1, cmd: 'DM:RGB:{hex}:{mode}', desc: 'Color', duration_ms: 1200, group: 'Lights', admin: false, destructive: false, template: true,
          args: [
            { name: 'hex', type: 'rgb', default: '0A84FF' },
            { name: 'mode', type: 'enum', default: 'pulse', detail: 'solid|pulse' },
          ] },
      ],
    }],
  });
  assert.equal(assets.length, 2);
  assert.equal(assets[0].badge, 'DESTRUCTIVE');
  assert.equal(assets[0].admin, true);
  assert.equal(assets[0].destructive, true);
  assert.equal(assets[1].badge, 'Lights');
  assert.equal(assets[1].template, true);
  assert.equal(assets[1].event.cmd, 'DM:RGB:0A84FF:pulse');
});

test('buildLibraryAssets respects disabledIds and preserves desc for search', () => {
  const libCtx = vm.createContext({});
  vm.runInContext(fs.readFileSync(path.join(root, 'web/assets/command-library.js'), 'utf8'), libCtx);
  vm.runInContext(fs.readFileSync(path.join(root, 'web/assets/command-picker.js'), 'utf8'), libCtx);

  const all = SM.buildLibraryAssets(libCtx.COMMAND_LIBRARY, libCtx.CommandPicker);
  const filtered = SM.buildLibraryAssets(libCtx.COMMAND_LIBRARY, libCtx.CommandPicker, ['flthyhp', 'wcb']);
  assert.ok(filtered.length < all.length);
  assert.equal(filtered.some((a) => a.deviceId === 'flthyhp'), false);
  assert.equal(filtered.some((a) => a.deviceId === 'wcb'), false);
  assert.ok(filtered.every((a) => typeof a.desc === 'string'));
  assert.ok(filtered.some((a) => a.desc.length > 0));
});

test('assetMatchesQuery and filterBinAssets support cross-category search and tab locking', () => {
  const bin = {
    audio: [{ id: 'a1', category: 'audio', kindLabel: 'Sound', label: 'Leia Beep', badge: 'WAV' }],
    servo: [{ id: 's1', category: 'servo', kindLabel: 'Servo', label: 'Pie Panel 1', badge: 'P1' }],
    axis: [],
    light: [{ id: 'l1', category: 'light', kindLabel: 'Light Mode', label: 'Dome Ring', badge: 'ASTRO', desc: 'Leia blue pulse' }],
    dome: [],
    capi: [],
    library: [
      { id: 'lib1', category: 'library', deviceId: 'flthyhp', deviceName: 'FlthyHP', kindLabel: 'FlthyHP', label: 'Leia', badge: 'FlthyHP', desc: 'Random shades of blue', cmdPreview: 'F001' },
      { id: 'lib2', category: 'library', deviceId: 'psipro', deviceName: 'PSI Pro', kindLabel: 'PSI Pro', label: 'Pattern', badge: 'PSI Pro', desc: 'Triggers mode', cmdPreview: '0T6' },
    ],
    serial: [],
    timing: [{ id: 't1', category: 'timing', kindLabel: 'Timing', label: 'Loop Region', badge: '2-50x' }],
  };

  assert.equal(SM.assetMatchesQuery(bin.light[0], 'leia pulse'), true);
  assert.equal(SM.assetMatchesQuery(bin.light[0], 'leia red'), false);
  assert.equal(SM.assetMatchesQuery(bin.library[1], '0t6'), true);
  assert.equal(SM.assetMatchesQuery(bin.library[0], ''), true);

  const cross = SM.filterBinAssets(bin, { activeCategory: 'audio', query: 'leia', libDeviceFilter: 'psipro', searchTabLocked: false });
  assert.equal(cross.searching, true);
  assert.equal(cross.crossCategory, true);
  assert.equal(cross.totalMatches, 3);
  assert.equal(cross.counts.audio, 1);
  assert.equal(cross.counts.light, 1);
  assert.equal(cross.counts.library, 1);
  assert.deepEqual(Array.from(cross.groups.map((g) => g.cat)), ['audio', 'light', 'library']);

  const locked = SM.filterBinAssets(bin, { activeCategory: 'light', query: 'leia', libDeviceFilter: '', searchTabLocked: true });
  assert.equal(locked.searching, true);
  assert.equal(locked.crossCategory, false);
  assert.equal(locked.items.length, 1);
  assert.equal(locked.items[0].id, 'l1');

  const browseLib = SM.filterBinAssets(bin, { activeCategory: 'library', query: '', libDeviceFilter: 'psipro', searchTabLocked: false });
  assert.equal(browseLib.searching, false);
  assert.equal(browseLib.items.length, 1);
  assert.equal(browseLib.items[0].id, 'lib2');
});

test('clampDeckHeight enforces min, max, viewport 65% cap, and default fallback', () => {
  assert.equal(SM.clampDeckHeight(50, 1000), SM.DECK_MIN_HEIGHT);
  assert.equal(SM.clampDeckHeight(999, 1000), SM.DECK_MAX_HEIGHT);
  assert.equal(SM.clampDeckHeight(500, 600), Math.floor(600 * 0.65));
  assert.equal(SM.clampDeckHeight(300, 1000), 300);
  assert.equal(SM.clampDeckHeight('not-a-number', 1000), SM.DECK_DEFAULT_HEIGHT);
  assert.equal(SM.clampDeckHeight(240, 0), 240);
  // Transient tiny viewports (e.g. mobile keyboard) should not crush height
  assert.equal(SM.clampDeckHeight(340, 200), 340);
});

test('a bridge step offers presets for what its bridge profile has behind it', () => {
  const net = {available: true, enabled: true, nodes: [
    {id: 72, online: true, bridge: {info: 'known', label: 'dome-front-psi', profile_id: 2}},
    {id: 73, online: true, bridge: {info: 'known', label: 'logics', profile_id: 1}},
    {id: 74, online: true, bridge: {info: 'known', label: 'body-maestro', profile_id: 3}},
    {id: 75, online: true, bridge: {info: 'known', label: 'twin', profile_id: 2}},
    {id: 76, online: true, bridge: {info: 'known', label: 'TWIN', profile_id: 1}},
    {id: 77, online: false, bridge: {info: 'known', label: 'gone', profile_id: 2}},
    {id: 78, online: true, bridge: {info: 'known', label: 'old', profile: 'PSI Pro'}},
  ]};
  assert.equal(SM.bridgeProfileId('DOME-FRONT-PSI', net), 2);
  assert.equal(SM.bridgeProfileId('body-maestro', net), 3);
  assert.equal(SM.bridgeProfileId('twin', net), null);     // shared label
  assert.equal(SM.bridgeProfileId('gone', net), null);     // offline
  assert.equal(SM.bridgeProfileId('nobody', net), null);
  assert.equal(SM.bridgeProfileId('old', net), null);      // no profile_id
  assert.equal(SM.bridgeProfileId('x', null), null);

  assert.deepEqual(Array.from(SM.bridgeProfileDevices(2)), ['psipro']);
  assert.deepEqual(Array.from(SM.bridgeProfileDevices(1)), ['astropixels']);
  assert.deepEqual(Array.from(SM.bridgeProfileDevices(3)), []);  // Maestro: binary, Servos page
  assert.deepEqual(Array.from(SM.bridgeProfileDevices(4)), []);  // HCR: no library text commands
  assert.equal(SM.bridgeProfileDevices(0), null);                // Custom: anything
  assert.equal(SM.bridgeProfileDevices(null), null);
  assert.equal(SM.bridgeProfileDevices(9), null);                // a newer profile
  // The caller can't change the table through what it's handed.
  SM.bridgeProfileDevices(2).push('wcb');
  assert.deepEqual(Array.from(SM.bridgeProfileDevices(2)), ['psipro']);

  // Every preset device is a real library device, and none is hidden.
  const libSrc = fs.readFileSync(path.join(path.dirname(fileURLToPath(import.meta.url)), '..', 'web', 'assets', 'command-library.js'), 'utf8');
  const ids = Array.from(libSrc.matchAll(/^\{"id":"([a-z0-9_]+)"/gm), (m) => m[1]);
  for (const p of [1, 2]) {
    for (const d of SM.bridgeProfileDevices(p)) {
      assert.ok(ids.includes(d), d + ' is a library device');
      assert.ok(!SM.BRIDGE_HIDDEN_DEVICES.includes(d));
    }
  }
  for (const d of SM.BRIDGE_HIDDEN_DEVICES) assert.ok(ids.includes(d), d + ' is a library device');
});
