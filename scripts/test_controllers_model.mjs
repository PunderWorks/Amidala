// Tests for web/assets/controllers-model.js (#356):
//   node --test scripts/test_controllers_model.mjs
import test from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import path from 'node:path';
import vm from 'node:vm';
import {fileURLToPath} from 'node:url';

const root = path.join(path.dirname(fileURLToPath(import.meta.url)), '..');
const ctx = vm.createContext({});
for (const f of [
  'web/assets/sound-action.js',
  'web/assets/capi-action.js',
  'web/assets/sequence-action.js',
  'web/assets/controllers-model.js',
]) {
  vm.runInContext(fs.readFileSync(path.join(root, f), 'utf8'), ctx, {filename: f});
}
const M = ctx.ControllersModel;

function makeCfg(overrides = {}) {
  const buttons = Array.from({length: 30}, () => ({p: {t: 0}, l: {t: 0}, a: {t: 0}, d: {t: 0}}));
  return Object.assign({
    controllertype: M.CONTROLLER_TYPE_SNIPS,
    audiohw: 'native',
    altbtn: 7,
    mutebutton: 22,
    dbtimeout: 300,
    snipsvolumestep: 5,
    snipsthrottlestep: 10,
    drivemode1: 'Crowd,35,60,30',
    drivemode2: 'Normal,100,1,1',
    drivemode3: 'Smooth,100,30,15',
    sstr: [
      {id: 11, n: 'Pie Open'},
      {id: 12, n: 'Panel Wave'},
      {id: 99, n: 'Hidden Utility'},
    ],
    sstr_user_cnt: 2,
    sstr_cats: [{name: 'Dome Panels', idx: [1]}],
    snips_bindings: [
      {u: 1, s: 0, src: 0, t: 6, a: 0, min: 0, max: 100, inv: 0, p: 'DM:PIEPCT', ap: 'DM:WAVEPCT'},
      {u: 1, s: 1, src: 0, t: 5, a: 0, min: 0, max: 100, inv: 0, p: '', ap: ''},
      {u: 0, s: 0, src: 0, t: 0, a: 0, min: 0, max: 100, inv: 0, p: '', ap: ''},
    ],
    buttons,
  }, overrides);
}

const SND_LIB = {
  available: true,
  folders: ['beeps', 'music'],
  sounds: [
    {folder: '', name: 'chime', format: 'wav', duration_ms: 900},
    {folder: 'music', name: '001Cantina', format: 'mp3', duration_ms: 42000},
  ],
};
const SND_WAVS = {
  state: 'done',
  wavs: [{n: 3, name: '0003 Happy.wav'}],
};
const CAPI_BOARDS = [
  {id: 'MARC', name: 'MarcDuino', status: 'ok', link: 'can', node: 10,
   commands: [{cmd: 'OPEN_ALL', desc: 'Open All Panels', duration_ms: 1500}]},
];
const SEQUENCES = [
  {name: 'Cantina Wave', duration_ms: 5800, events: [{}, {}, {}]},
];

test('actToVal maps all firmware action types identically', () => {
  assert.equal(M.actToVal(null), '0');
  assert.equal(M.actToVal({t: 0}), '0');
  assert.equal(M.actToVal({t: 5, x: 11}), '5,11');
  assert.equal(M.actToVal({t: 7, x: 2, y: 1}), '7,2,1');
  assert.equal(M.actToVal({t: 8}), '8');
  assert.equal(M.actToVal({t: 9, x: 8}), '9,8');
  assert.equal(M.actToVal({t: 10, x: 1, y: 0}), '10,1,0');
  assert.equal(M.actToVal({t: 11, x: 0}), '11,0');
  assert.equal(M.actToVal({t: 12}), '12');
  assert.equal(M.actToVal({t: 13}), '13');
  assert.equal(M.actToVal({t: 14}), '14');
  assert.equal(M.actToVal({t: 15}), '15');
  assert.equal(M.actToVal({t: 16, x: 2}), '16,2');
  assert.equal(M.actToVal({t: 17, x: 0, r: 'music/001Cantina'}), '17,0,0,music/001Cantina');
  assert.equal(M.actToVal({t: 17, x: 2, y: 3}), '17,2,3');
  assert.equal(M.actToVal({t: 18, b: 'MARC', c: 'OPEN_ALL'}), '18,0,MARC,OPEN_ALL');
  assert.equal(M.actToVal({t: 19, n: 'Cantina Wave'}), '19,0,Cantina Wave');
});

test('activeAltButton and btnNameByNum respect controller type boundaries', () => {
  const snipsCfg = makeCfg({controllertype: M.CONTROLLER_TYPE_SNIPS, altbtn: 12});
  assert.equal(M.activeAltButton(snipsCfg), 12);
  assert.equal(M.btnNameByNum(snipsCfg, 12), 'Left · Macro 4');

  const btCfg = makeCfg({controllertype: M.CONTROLLER_TYPE_BLUETOOTH, altbtn: 12, btl2pct: 'DM:PIEPCT'});
  assert.equal(M.activeAltButton(btCfg), 12);
  assert.equal(M.btnNameByNum(btCfg, 12), 'Right Bumper');

  // Trigger switched to Send Percent is excluded from being an Alt button.
  assert.equal(M.activeAltButton(makeCfg({controllertype: M.CONTROLLER_TYPE_BLUETOOTH, altbtn: 11, btl2pct: 'DM:PIEPCT'})), 0);

  // Button 16 (Snips left Stick Click) is reserved for gestures, never a configurable Alt button.
  assert.equal(M.activeAltButton(makeCfg({controllertype: M.CONTROLLER_TYPE_SNIPS, altbtn: 16})), 0);
  assert.equal(M.activeAltButton(makeCfg({controllertype: M.CONTROLLER_TYPE_RC, altbtn: 1})), 0);
});

test('buildActionCatalog groups commands, sequences, sounds, board cmds, and droid actions', () => {
  const cfg = makeCfg();
  const items = M.buildActionCatalog(cfg, SND_LIB, SND_WAVS, CAPI_BOARDS, SEQUENCES, 'A');

  // Hidden utility command beyond sstr_user_cnt must not appear
  assert.equal(items.some((x) => x.val === '5,99'), false);
  const pie = items.find((x) => x.val === '5,11');
  assert.equal(pie.group, 'Dome Panels');
  const uncat = items.find((x) => x.val === '5,12');
  assert.equal(uncat.group, 'Commands');

  // Sequences, native sounds, folder random, CAPI, and safety toggles all present
  assert.ok(items.some((x) => x.val === '19,0,Cantina Wave' && x.cat === 'Sequences'));
  assert.ok(items.some((x) => x.val === '17,0,0,beeps' && x.cat === 'Sounds'));
  assert.ok(items.some((x) => x.val === '17,0,0,music/001Cantina' && x.cat === 'Sounds'));
  assert.ok(items.some((x) => x.val === '18,0,MARC,OPEN_ALL' && x.cat === 'Board Cmds'));
  assert.ok(items.some((x) => x.val === '14' && x.label === 'Foot Motors On/Off' && x.cat === 'Droid'));

  // HCR mode encodes channel B when selected + adds emotes
  const hcrItems = M.buildActionCatalog(makeCfg({audiohw: 'hcr'}), null, SND_WAVS, CAPI_BOARDS, SEQUENCES, 'B');
  assert.ok(hcrItems.some((x) => x.val === '17,2,3' && x.meta === 'Ch B'));
  assert.ok(hcrItems.some((x) => x.val === '7,0,0' && x.group === 'HCR Emotes'));
});

test('filterActionCatalog matches query across label/group/meta and computes category counts', () => {
  const items = M.buildActionCatalog(makeCfg(), SND_LIB, SND_WAVS, CAPI_BOARDS, SEQUENCES, 'A');
  const res = M.filterActionCatalog(items, 'cantina', 'All');
  assert.equal(res.counts.Sequences, 1);
  assert.equal(res.counts.Sounds, 1);
  assert.equal(res.counts.All, 2);

  const onlySeq = M.filterActionCatalog(items, 'cantina', 'Sequences');
  assert.equal(onlySeq.items.length, 1);
  assert.equal(onlySeq.items[0].cat, 'Sequences');
});

test('describeAction surfaces SoundAction, CapiAction, and SequenceAction warnings', () => {
  const cfg = makeCfg({audiohw: 'native'});
  const missingSound = M.describeAction({t: 17, x: 0, r: 'missing/clip'}, cfg, SND_LIB, SND_WAVS, CAPI_BOARDS, SEQUENCES, true);
  assert.match(missingSound.why, /isn’t on the SD card/);

  const missingSeq = M.describeAction({t: 19, n: 'Old Show'}, cfg, SND_LIB, SND_WAVS, CAPI_BOARDS, SEQUENCES, true);
  assert.match(missingSeq.why, /isn’t saved/);

  const healthyCapi = M.describeAction({t: 18, b: 'MARC', c: 'OPEN_ALL'}, cfg, SND_LIB, SND_WAVS, CAPI_BOARDS, SEQUENCES, true);
  assert.equal(healthyCapi.why, '');
  assert.match(healthyCapi.note, /Open All Panels/);
});

test('bind helpers and itemSummary handle Snips trigger and Bluetooth Send Percent', () => {
  assert.equal(M.validPercentPrefix('DM:PIEPCT'), true);
  assert.equal(M.validPercentPrefix('bad space'), false);
  assert.deepEqual(Array.from(M.bindDefaultRange(0)), [0, 100]);
  assert.deepEqual(Array.from(M.bindDefaultRange(1)), [-45, 45]);
  assert.deepEqual(Array.from(M.bindDefaultRange(5)), [-180, 180]);
  assert.equal(M.bindCsv({s: 0, src: 0, t: 6, a: 0, min: 0, max: 100, inv: 0, p: 'DM:PIEPCT', ap: 'DM:WAVEPCT'}),
    '0,0,6,0,0,100,0,DM:PIEPCT,DM:WAVEPCT');
  assert.equal(M.findSnipsTriggerSlot(makeCfg().snips_bindings, 1), 1);

  const cfg = makeCfg();
  cfg.buttons[25].p = {t: 19, n: 'Cantina Wave'}; // virtual button for slot 1 (btn 26)
  const leftTrig = M.SNIPS_ITEMS.left[0];
  const trigSum = M.itemSummary(leftTrig, cfg, {}, SND_LIB, SND_WAVS, CAPI_BOARDS, SEQUENCES, true);
  assert.equal(trigSum.mapped, true);
  assert.equal(trigSum.chips.length, 2);
  assert.equal(trigSum.chips[1].label, 'Cantina Wave');

  const btCfg = makeCfg({controllertype: M.CONTROLLER_TYPE_BLUETOOTH, btl2pct: 'DM:PIEPCT', altbtn: 0});
  const ltItem = M.GAMEPAD_ITEMS[1];
  const btSum = M.itemSummary(ltItem, btCfg, {}, SND_LIB, SND_WAVS, CAPI_BOARDS, SEQUENCES, true);
  assert.equal(btSum.mapped, true);
  assert.equal(btSum.chips[0].tag, 'Send %');
});
