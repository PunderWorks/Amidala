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
  assert.equal(M.actToVal({t: 20}), '20');
});

test('activeAltButton and btnNameByNum respect controller type boundaries', () => {
  const snipsCfg = makeCfg({controllertype: M.CONTROLLER_TYPE_SNIPS, altbtn: 12});
  assert.equal(M.activeAltButton(snipsCfg), 12);
  assert.equal(M.btnNameByNum(snipsCfg, 12), 'Left — Macro 4');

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
  assert.ok(items.some((x) => x.val === '20' && x.label === 'Toggle Mute' && x.cat === 'Droid'));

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

  const muteAct = M.describeAction({t: 20}, cfg, SND_LIB, SND_WAVS, CAPI_BOARDS, SEQUENCES, true);
  assert.equal(muteAct.val, '20');
  assert.equal(muteAct.label, 'Toggle Mute');
  assert.equal(muteAct.cat, 'Droid');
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

  assert.equal(M.SNIPS_ITEMS.right[0].ctl, 'bumper');
  assert.equal(M.SNIPS_ITEMS.right[1].id, 'trigger');
  assert.equal(M.SNIPS_ITEMS.left[0].ctl, 'bumper');
  assert.equal(M.SNIPS_ITEMS.left[1].id, 'trigger');

  const cfg = makeCfg();
  cfg.buttons[25].p = {t: 19, n: 'Cantina Wave'}; // virtual button for slot 1 (btn 26)
  const leftTrig = M.SNIPS_ITEMS.left.find((it) => it.id === 'trigger');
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

test('RC aux switch items, button names, and summaries follow rcchn and rc_aux', () => {
  const rc6 = makeCfg({controllertype: M.CONTROLLER_TYPE_RC, rcchn: 6});
  const items6 = M.itemsForController(rc6);
  assert.equal(items6.length, 5);
  assert.equal(items6[4].kind, 'rc-expand');

  const buttons = Array.from({length: 30}, () => ({p: {t: 0}, l: {t: 0}, a: {t: 0}, d: {t: 0}}));
  buttons[0].p = {t: 5, x: 11}; // slot 0 Mom Press (btn 1)
  buttons[0].l = {t: 12};       // slot 0 Mom Long  (btn 1)
  buttons[3].p = {t: 14};       // slot 1 3-pos Low (btn 4)
  buttons[4].p = {t: 15};       // slot 1 3-pos Mid (btn 5)
  buttons[5].p = {t: 13};       // slot 1 3-pos High (btn 6)
  const rc8 = makeCfg({
    controllertype: M.CONTROLLER_TYPE_RC,
    rcchn: 8,
    rc_aux: [
      {m: 1, sw: 8, inv: 0, t1: 0, t2: 0},
      {m: 3, sw: 1, inv: 0, t1: 300, t2: 700},
      {m: 0, sw: 0, inv: 0, t1: 0, t2: 0},
    ],
    buttons,
  });
  const items8 = M.itemsForController(rc8);
  assert.equal(items8.length, 6);
  assert.equal(items8[4].kind, 'rc-aux');
  assert.equal(items8[4].ctl, 'sh');
  assert.equal(items8[5].ctl, 'sa');
  assert.equal(M.btnNameByNum(rc8, 1), 'SH (Ch 7)');
  assert.equal(M.btnNameByNum(rc8, 4), 'SA (Ch 8) — Low');
  assert.equal(M.btnNameByNum(rc8, 5), 'SA (Ch 8) — Mid');
  assert.equal(M.btnNameByNum(rc8, 6), 'SA (Ch 8) — High');

  const sMom = M.itemSummary(items8[4], rc8, {}, SND_LIB, SND_WAVS, CAPI_BOARDS, SEQUENCES, true);
  assert.equal(sMom.mapped, true);
  assert.equal(sMom.chips.length, 2);
  assert.equal(sMom.chips[0].tag, 'Press');
  assert.equal(sMom.chips[1].tag, 'Long');

  const s3 = M.itemSummary(items8[5], rc8, {}, SND_LIB, SND_WAVS, CAPI_BOARDS, SEQUENCES, true);
  assert.equal(s3.mapped, true);
  assert.equal(s3.chips.length, 3);
  assert.equal(s3.chips[1].tag, 'Mid');
  assert.equal(M.rcAuxCsv(rc8.rc_aux[1]), '3,1,0,300,700');
});

const SERVOS_DATA = {
  amidala: [
    { index: 0, channel: 'S1', label: 'Dome Lift', owner: '' },
    { index: 1, channel: 'S2', label: 'Left Motor', owner: 'Foot drive' },
  ],
  boards: [
    {
      id: 'ASTRO',
      servos: [
        { index: 8, channel: 'P8', label: 'Pie 1', managed: false },
        { index: 12, channel: 'P12', label: 'Holo Pan', managed: true },
      ],
    },
  ],
  manual: [
    { id: 1, kind: 'maestro', board: 'MAESTRO', channel: 'Ch 0', label: 'Arm 1' },
    { id: 2, kind: 'other', board: 'OTHER', channel: 'Ch 1', label: 'Passive' },
  ],
  groups: [
    { name: 'Pie Panels', members: [{ kind: 'capi', board: 'ASTRO', id: 8, invert: false }] },
    { name: 'Utility Arms', members: [] },
  ],
};

test('Snips trigger targets 8 (servo group) and 9 (CAPI servo) summaries', () => {
  const cfg = {
    controllertype: M.CONTROLLER_TYPE_SNIPS,
    snips_bindings: [
      { u: 1, s: 0, src: 0, t: 8, a: 0, min: 0, max: 100, inv: 0, p: 'Pie Panels', ap: '' },
      { u: 1, s: 1, src: 0, t: 9, a: 0, min: 0, max: 100, inv: 0, p: 'ASTRO:8', ap: '' },
    ],
    buttons: [],
  };
  const rTrig = M.SNIPS_ITEMS.right.find((i) => i.kind === 'snips-trigger');
  const lTrig = M.SNIPS_ITEMS.left.find((i) => i.kind === 'snips-trigger');
  assert.equal(M.itemSummary(rTrig, cfg, {}, SND_LIB, SND_WAVS, CAPI_BOARDS, SEQUENCES, true, null, SERVOS_DATA).chips[0].label, 'Group: Pie Panels');
  assert.equal(M.itemSummary(lTrig, cfg, {}, SND_LIB, SND_WAVS, CAPI_BOARDS, SEQUENCES, true, null, SERVOS_DATA).chips[0].label, 'Servo ASTRO:8');
});

test('Servos catalog excludes managed CAPI, owned Amidala, and other manual servos', () => {
  const cfg = { audiohw: 'native', sstr: [], sstr_cats: [] };
  const catalog = M.buildActionCatalog(cfg, SND_LIB, SND_WAVS, CAPI_BOARDS, SEQUENCES, 'A', null, SERVOS_DATA);
  const filtered = M.filterActionCatalog(catalog, '', 'Servos');
  assert.ok(filtered.cats.includes('Servos'));
  const vals = filtered.items.map((it) => it.val);
  assert.ok(vals.includes('21,0,g:Pie Panels'));
  assert.ok(vals.includes('21,0,c:ASTRO:8'));
  assert.ok(!vals.includes('21,0,c:ASTRO:12'));
  assert.ok(vals.includes('21,0,a:0'));
  assert.ok(!vals.includes('21,0,a:1'));
  assert.ok(vals.includes('21,0,m:1'));
  assert.ok(!vals.includes('21,0,m:2'));
});

test('actToVal and describeAction handle t=21 servo toggle and t=22 seq toggle', () => {
  const cfg = { audiohw: 'native' };
  const aGrp = { t: 21, x: 0, tg: 'g:Pie Panels' };
  assert.equal(M.actToVal(aGrp), '21,0,g:Pie Panels');
  const dGrp = M.describeAction(aGrp, cfg, SND_LIB, SND_WAVS, CAPI_BOARDS, SEQUENCES, true, null, SERVOS_DATA);
  assert.equal(dGrp.label, 'Toggle Group: Pie Panels');
  assert.equal(dGrp.why, '');

  const dManaged = M.describeAction({ t: 21, x: 0, tg: 'c:ASTRO:12' }, cfg, SND_LIB, SND_WAVS, CAPI_BOARDS, SEQUENCES, true, null, SERVOS_DATA);
  assert.ok(dManaged.why.includes('managed'));

  const dMissGrp = M.describeAction({ t: 21, x: 0, tg: 'g:Nope' }, cfg, SND_LIB, SND_WAVS, CAPI_BOARDS, SEQUENCES, true, null, SERVOS_DATA);
  assert.ok(dMissGrp.why.includes('no longer exists'));

  const aPair = { t: 22, x: 0, o: 'Wave', cl: 'Idle' };
  assert.equal(M.actToVal(aPair), '22,0,Wave|Idle');
  const dPair = M.describeAction(aPair, cfg, SND_LIB, SND_WAVS, CAPI_BOARDS, SEQUENCES, true, null, SERVOS_DATA);
  assert.equal(dPair.label, 'Wave ↔ Idle');
  assert.ok(dPair.why.includes('Sequence not found'));
});

test('t=23 axis actions in catalog, actToVal, and describeAction', () => {
  const axesData = {
    boards: [{
      id: 'PERI', name: 'Periscope',
      axes: [
        {index: 0, label: 'Lift', unit: 'pct', min: 0, max: 100, canHome: true, managed: false},
        {index: 1, label: 'Auto', unit: 'deg', min: 0, max: 360, canHome: false, managed: true},
      ],
    }],
  };
  const cfg = { audiohw: 'native' };
  const catalog = M.buildActionCatalog(cfg, SND_LIB, SND_WAVS, CAPI_BOARDS, SEQUENCES, 'A', null, SERVOS_DATA, axesData);
  const axisVals = catalog.filter((it) => it.cat === 'Axes').map((it) => it.val);
  assert.ok(axisVals.includes('23,0,PERI:0:toggle'));
  assert.ok(axisVals.includes('23,0,PERI:0:move:100'));
  assert.ok(axisVals.includes('23,0,PERI:0:home'));
  assert.ok(axisVals.includes('23,0,PERI:0:stop'));
  assert.ok(!axisVals.includes('23,0,PERI:1:toggle'));
  assert.ok(axisVals.includes('23,0,PERI:1:stop'));
  assert.ok(axisVals.includes('23,0,PERI:*:stop'));

  assert.equal(M.actToVal({t: 23, x: 0, ax: 'PERI:0:toggle'}), '23,0,PERI:0:toggle');
  const d = M.describeAction({t: 23, x: 0, ax: 'PERI:0:move:100'}, cfg, SND_LIB, SND_WAVS, CAPI_BOARDS, SEQUENCES, true, null, SERVOS_DATA, axesData);
  assert.equal(d.cat, 'Axes');
  assert.equal(d.label, 'Move PERI Lift → 100 pct');
  assert.equal(d.why, '');
  const dMan = M.describeAction({t: 23, x: 0, ax: 'PERI:1:move:90'}, cfg, SND_LIB, SND_WAVS, CAPI_BOARDS, SEQUENCES, true, null, SERVOS_DATA, axesData);
  assert.ok(dMan.why.includes('managed'));
});

test('t=24 light actions in catalog, actToVal, and describeAction', () => {
  const lightsData = {
    boards: [{
      id: 'PERI', name: 'Periscope', loaded: true,
      zones: [
        { index: 0, label: 'Top Ring', canPower: true, canBright: true, canColor: true, canMode: true, canRandom: true },
      ],
    }],
  };
  const cfg = { audiohw: 'native' };
  const catalog = M.buildActionCatalog(cfg, SND_LIB, SND_WAVS, CAPI_BOARDS, SEQUENCES, 'A', null, SERVOS_DATA, null, lightsData);
  const lightVals = catalog.filter((it) => it.cat === 'Lights').map((it) => it.val);
  assert.ok(lightVals.includes('24,0,PERI:*:toggle'));
  assert.ok(lightVals.includes('24,0,PERI:*:power:0'));
  assert.ok(lightVals.includes('24,0,PERI:0:toggle'));
  assert.ok(lightVals.includes('24,0,PERI:0:mode:R'));

  assert.equal(M.actToVal({ t: 24, x: 0, lt: 'PERI:0:color:0A84FF' }), '24,0,PERI:0:color:0A84FF');
  const d = M.describeAction({ t: 24, x: 0, lt: 'PERI:0:color:0A84FF' }, cfg, SND_LIB, SND_WAVS, CAPI_BOARDS, SEQUENCES, true, null, SERVOS_DATA, null, lightsData);
  assert.equal(d.cat, 'Lights');
  assert.equal(d.label, 'PERI Top Ring #0A84FF');
  assert.equal(d.why, '');
  const dMiss = M.describeAction({ t: 24, x: 0, lt: 'PERI:9:power:1' }, cfg, SND_LIB, SND_WAVS, CAPI_BOARDS, SEQUENCES, true, null, SERVOS_DATA, null, lightsData);
  assert.ok(dMiss.why.includes('not found'));
});
