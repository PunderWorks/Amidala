// Tests for web/assets/capi-action.js: direct CAPI board command button and
// gesture picker. Node 18+ only, no npm packages:
//   node --test scripts/test_capi_action.mjs
import test from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import path from 'node:path';
import vm from 'node:vm';
import {fileURLToPath} from 'node:url';

const root = path.join(path.dirname(fileURLToPath(import.meta.url)), '..');
const ctx = vm.createContext({});
vm.runInContext(fs.readFileSync(path.join(root, 'web/assets/capi-action.js'), 'utf8'), ctx, {
  filename: 'web/assets/capi-action.js',
});
const CA = ctx.CapiAction;

const BOARDS = [
  {
    id: 'ASTRO',
    name: 'AstroPixels Plus',
    status: 'reporting',
    link: 'main',
    node: null,
    loaded: true,
    loading: false,
    commands: [
      {index: 0, cmd: 'DM:LEIA', desc: 'Leia message', duration_ms: 12000},
      {index: 1, cmd: 'DM:STOP', desc: 'Stop panels', duration_ms: null},
    ],
  },
  {
    id: 'BODY',
    name: 'Body Controller',
    status: 'reporting',
    link: 'mesh',
    node: 4,
    loaded: true,
    loading: false,
    commands: [
      {index: 0, cmd: 'BD:WAVE', desc: 'Utility arm wave', duration_ms: 1500},
    ],
  },
  {
    id: 'EMPTY',
    name: 'No Commands',
    status: 'reporting',
    link: 'can',
    node: 30,
    loaded: true,
    loading: false,
    commands: [],
  },
];

test('values and selection helpers match button_capi.h', () => {
  assert.equal(CA.TYPE, 18);
  assert.equal(CA.value('ASTRO', 'DM:LEIA'), '18,0,ASTRO,DM:LEIA');
  assert.equal(CA.isCapi({t: 18, b: 'ASTRO', c: 'DM:LEIA'}), true);
  assert.equal(CA.isCapi({t: 17}), false);
  assert.equal(CA.selectVal({t: 18, b: 'ASTRO', c: 'DM:LEIA'}), 'capi:ASTRO');
  assert.equal(CA.isSelectVal('capi:ASTRO'), true);
  assert.equal(CA.isSelectVal('capi:'), false);
  assert.equal(CA.isSelectVal('snd'), false);
  assert.equal(CA.boardFromSelectVal('capi:BODY'), 'BODY');
});

test('boardOptions builds Board Commands optgroup and keeps offline selections', () => {
  const html = CA.boardOptions(BOARDS, 'capi:ASTRO');
  assert.match(html, /<optgroup label="Board Commands">/);
  assert.match(html, /value="capi:ASTRO" selected>ASTRO — AstroPixels Plus…<\/option>/);
  assert.match(html, /value="capi:BODY">BODY — Body Controller…<\/option>/);
  assert.doesNotMatch(html, /EMPTY/);

  const offlineHtml = CA.boardOptions(BOARDS, 'capi:PERI');
  assert.match(offlineHtml, /value="capi:PERI" selected>PERI \(offline\)…<\/option>/);

  assert.equal(CA.boardOptions([], ''), '');
});

test('commandOptions formats descriptions, durations, and keeps unlisted commands', () => {
  const html = CA.commandOptions(BOARDS, 'ASTRO', 'DM:LEIA');
  assert.match(html, /Choose a command…/);
  assert.match(html, /value="DM:LEIA" selected>DM:LEIA — Leia message \(12 s\)<\/option>/);
  assert.match(html, /value="DM:STOP">DM:STOP — Stop panels<\/option>/);

  const missingHtml = CA.commandOptions(BOARDS, 'BODY', 'BD:OLD');
  assert.match(missingHtml, /value="BD:OLD" selected>BD:OLD \(not in current list\)<\/option>/);
});

test('note and why summarize link, duration, and offline or missing problems', () => {
  assert.equal(CA.note(BOARDS, 'ASTRO', 'DM:LEIA'), 'Leia message · 12 s · via main serial port');
  assert.equal(CA.note(BOARDS, 'BODY', 'BD:WAVE'), 'Utility arm wave · 1.5 s · via WCB mesh, node 4');
  assert.equal(CA.note(BOARDS, 'PERI', 'PS:SCAN'), '');

  assert.equal(CA.why(BOARDS, 'ASTRO', 'DM:LEIA'), '');
  assert.match(CA.why(BOARDS, 'PERI', 'PS:SCAN'), /PERI isn’t registered.*still try to send PS:SCAN/);
  assert.match(CA.why([{id: 'PERI', status: 'not reporting'}], 'PERI', 'PS:SCAN'), /isn’t reporting right now/);
  assert.match(CA.why([{id: 'PERI', status: 'reporting', loading: true, loaded: false}], 'PERI', 'PS:SCAN'), /Reading PERI/);
  assert.match(CA.why(BOARDS, 'BODY', 'BD:OLD'), /didn’t list “BD:OLD”/);
});

test('CMD v1 optgroups, Admin/Destructive/Template badges, and fillTemplate', () => {
  const boards = [{
    id: 'PERI', name: 'Periscope', status: 'reporting', link: 'can', node: 30, loaded: true, loading: false,
    commands: [
      { index: 0, cmd: 'PS:RESET', desc: 'Reset', duration_ms: null, group: 'Safety', admin: true, destructive: true, template: false, args: [] },
      { index: 1, cmd: 'PS:ROT:{deg}', desc: 'Rotate', duration_ms: 1200, group: 'Motion', admin: false, destructive: false, template: true,
        args: [{ index: 0, name: 'deg', type: 'int', min: -180, max: 180, default: '45', detail: 'deg' }] },
    ],
  }];
  const opts = CA.commandOptions(boards, 'PERI', '');
  assert.match(opts, /<optgroup label="Safety">/);
  assert.match(opts, /<optgroup label="Motion">/);
  assert.match(opts, /\[Admin\] \[Destructive\]/);
  assert.match(opts, /\[Template\]/);
  assert.match(CA.note(boards, 'PERI', 'PS:RESET'), /Destructive.*Safety/);
  assert.equal(CA.fillTemplate(boards[0].commands[1]), 'PS:ROT:45');
  assert.equal(CA.fillTemplate(boards[0].commands[1], { deg: '-90' }), 'PS:ROT:-90');
});
