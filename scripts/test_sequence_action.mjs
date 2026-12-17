// Tests for web/assets/sequence-action.js:
//   node --test scripts/test_sequence_action.mjs
import test from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import path from 'node:path';
import vm from 'node:vm';
import {fileURLToPath} from 'node:url';

const root = path.join(path.dirname(fileURLToPath(import.meta.url)), '..');
const ctx = vm.createContext({});
vm.runInContext(fs.readFileSync(path.join(root, 'web/assets/sequence-action.js'), 'utf8'), ctx, {
  filename: 'web/assets/sequence-action.js',
});
const SA = ctx.SequenceAction;

const SEQUENCES = [
  {name: 'Scream & Panels', duration_ms: 5800, events: [{}, {}, {}, {}]},
  {name: 'Short <Beep>', duration_ms: 650, events: []},
];

test('type constant and helpers match button_sequence.h', () => {
  assert.equal(SA.TYPE, 19);
  assert.equal(SA.SELECT_VAL, 'seq');
  assert.equal(SA.isSequence({t: 19, x: 0, n: 'Scream & Panels'}), true);
  assert.equal(SA.isSequence({t: 18}), false);
  assert.equal(SA.nameOf({t: 19, n: 'Scream & Panels'}), 'Scream & Panels');
  assert.equal(SA.value('Scream & Panels'), '19,0,Scream & Panels');
});

test('sequenceOptions lists durations, escapes HTML, and keeps missing sequences', () => {
  const html = SA.sequenceOptions(SEQUENCES, 'scream & panels');
  assert.match(html, /Choose a sequence…/);
  assert.match(html, /value="Scream &amp; Panels" selected>Scream &amp; Panels \(5\.8 s\)<\/option>/);
  assert.match(html, /value="Short &lt;Beep&gt;">Short &lt;Beep&gt; \(650 ms\)<\/option>/);

  const missingHtml = SA.sequenceOptions(SEQUENCES, 'Old Show');
  assert.match(missingHtml, /value="Old Show" selected>Old Show \(not saved\)<\/option>/);
});

test('note and why summarize events, duration, and empty or missing sequences', () => {
  assert.equal(SA.note(SEQUENCES, 'Scream & Panels'), '4 events · 5.8 s');
  assert.equal(SA.note(SEQUENCES, 'Missing'), '');
  assert.equal(SA.why(SEQUENCES, 'Scream & Panels', true), '');
  assert.match(SA.why(SEQUENCES, 'Missing', true), /isn’t saved on \/sequences\.txt/);
  assert.match(SA.why(SEQUENCES, 'Short <Beep>', true), /has no events yet/);
});
