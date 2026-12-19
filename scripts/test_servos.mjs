// Tests for web/assets/servos.js (#359): dynamic grouping, natural sorting,
// filtering, and HTML rendering for N CAPI boards + Amidala outputs.
//   node --test scripts/test_servos.mjs
import test from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import path from 'node:path';
import vm from 'node:vm';
import {fileURLToPath} from 'node:url';

const root = path.join(path.dirname(fileURLToPath(import.meta.url)), '..');
const ctx = vm.createContext({});
const f = 'web/assets/servos.js';
vm.runInContext(fs.readFileSync(path.join(root, f), 'utf8'), ctx, {filename: f});
const S = ctx.ServosUI;

function sampleData() {
  return {
    stopped: false,
    stop_reason: '',
    minpulse: 1000,
    maxpulse: 2000,
    amidala: [
      {index: 0, channel: 'Servo 1', owner: 'Drive right', min: 0, max: 180, n: 90, d: 0, t: 0, sp: 100, r: false},
      {index: 1, channel: 'Servo 2', owner: '', min: 20, max: 160, n: 90, d: 2, t: 0, sp: 50, r: true},
    ],
    boards: [
      {
        id: 'ASTRO', name: 'AstroPixels Plus', status: 'reporting', link: 'main', node: null,
        unsaved: false, loaded: true, loading: false, lastOp: {seq: 0, ok: true, error: ''},
        servos: [
          {index: 0, channel: 'P1', group: 'Dome/Panels', label: 'Door 10 (P10)', closed: 1100, open: 1900, speed: 150, accel: null, panel: true, managed: false, state: 'idle', readonly: ['ACCEL']},
          {index: 1, channel: 'P2', group: 'Dome/Panels', label: 'Door 2 (P2)', closed: 1100, open: 1900, speed: 150, accel: null, panel: true, managed: false, state: 'idle', readonly: ['ACCEL']},
          {index: 2, channel: 'P17', group: 'Dome/Holos', label: 'Front Holo Horizontal', closed: 1200, open: 1800, speed: 150, accel: null, panel: false, managed: true, state: 'idle', readonly: []},
        ],
      },
      {
        id: 'BODY', name: 'Body Controller', status: 'reporting', link: 'mesh', node: 4,
        unsaved: true, loaded: true, loading: false, lastOp: {seq: 0, ok: true, error: ''},
        servos: [
          {index: 0, channel: 'M0', group: 'Body/Doors', label: 'Left door', closed: 1000, open: 1950, speed: 420, accel: 12, panel: true, managed: false, state: 'idle', readonly: []},
        ],
      },
    ],
  };
}

test('normalizes arbitrary boards and Amidala outputs, and puts Amidala last', () => {
  const items = S.normalize(sampleData());
  assert.equal(items.length, 6);
  const areas = JSON.parse(JSON.stringify(S.areas(items)));
  assert.deepEqual(areas, [
    {name: 'All', count: 6},
    {name: 'Body', count: 1},
    {name: 'Dome', count: 3},
    {name: 'Amidala', count: 2},
  ]);

  // Works for any droid/board structure (e.g. Chopper) with zero hardcoding.
  const chopItems = S.normalize({
    amidala: [{index: 0, channel: 'Servo 1', owner: '', min: 0, max: 180, n: 90, d: 0, t: 0, sp: 50, r: false}],
    boards: [{
      id: 'CHOP', name: 'Chopper Head', status: 'reporting', link: 'can', node: 22,
      servos: [{index: 0, channel: 'S1', group: 'Head/Periscope', label: 'Radar dish', closed: 1000, open: 2000, speed: 200, accel: null, panel: true, managed: false, state: 'idle', readonly: []}],
    }],
  });
  const chopAreas = JSON.parse(JSON.stringify(S.areas(chopItems)));
  assert.deepEqual(chopAreas.map((a) => a.name), ['All', 'Head', 'Amidala']);
});

test('sorts subgroups and servos alphabetically with natural numeric order', () => {
  const items = S.normalize(sampleData());
  const groups = JSON.parse(JSON.stringify(S.groupItems(items)));
  assert.deepEqual(groups.map((g) => g.area), ['Body', 'Dome', 'Amidala']);
  const dome = groups[1];
  assert.deepEqual(dome.subgroups.map((s) => s.name), ['Holos', 'Panels']);
  assert.deepEqual(dome.subgroups[1].items.map((s) => s.label), ['Door 2 (P2)', 'Door 10 (P10)']);
});

test('filters by area, search text, and hideLocked', () => {
  const items = S.normalize(sampleData());
  assert.equal(S.filterItems(items, {area: 'Dome'}).length, 3);
  assert.equal(S.filterItems(items, {area: 'All', search: 'holo'}).length, 1);
  assert.equal(S.filterItems(items, {area: 'All', search: 'mesh'}) .length, 0);
  assert.equal(S.filterItems(items, {area: 'All', search: 'body'}).length, 1);
  assert.equal(S.filterItems(items, {area: 'All', hideLocked: true}).length, 4);
});

test('boardStripHtml shows unsaved buttons and empty state link to /network', () => {
  const html = S.boardStripHtml(sampleData());
  assert.match(html, /ASTRO/);
  assert.match(html, /BODY/);
  assert.match(html, /unsaved/);
  assert.match(html, /saveBoard\('BODY'\)/);
  assert.match(html, /resetBoard\('BODY'\)/);
  assert.doesNotMatch(html, /saveBoard\('ASTRO'\)/);

  const empty = S.boardStripHtml({boards: []});
  assert.match(empty, /href="\/network"/);
});

test('groupsHtml handles stopped, managed, owner, readonly fields, and escaping', () => {
  const data = sampleData();
  data.boards[0].servos[0].label = '<script>x</script>';
  const items = S.normalize(data);
  const groups = S.groupItems(items);

  const html = S.groupsHtml(groups, {
    stopped: true,
    editingId: 'capi:ASTRO:0',
    collapsedAreas: {Body: true},
    pctById: {},
  });
  assert.match(html, /&lt;script&gt;x&lt;\/script&gt;/);
  assert.match(html, /Managed by board/);
  assert.match(html, /Reserved by drive right/);
  assert.match(html, /Accel \(read-only\)/);
  assert.match(html, /<details class="sv-area" data-area="Body" ontoggle/);
  assert.match(html, /<details class="sv-area" data-area="Dome" open ontoggle/);
});

test('supports manual/Maestro servos, readiness gating, Amidala overrides, and escaping', () => {
  const data = sampleData();
  data.maestro_ready = false;
  data.wcb_ready = true;
  data.amidala[1] = {
    index: 1, channel: 'Servo 2', label: 'Periscope Lift', group: 'Dome/Periscope',
    orig_label: 'Servo 2', orig_group: 'Amidala/Outputs',
    label_override: true, group_override: true,
    owner: '', min: 20, max: 160, n: 90, d: 2, t: 0, sp: 50, r: true,
  };
  data.boards[0].servos[0].readonly = ['ACCEL', 'LABEL', 'GROUP'];
  data.boards[0].servos[0].label_override = true;
  data.manual = [
    {id: 1, kind: 'maestro', board: 'Maestro', device: 12, channel_num: 0, channel: 'CH0',
      group: 'Body/Arms', label: 'Upper Arm', closed: 1000, open: 2000, speed: 500},
    {id: 2, kind: 'wcb_maestro', board: 'WCB Maestro', device: 3, channel_num: 4, channel: 'CH4',
      group: 'Dome/Flaps', label: 'Top Flap', closed: 1100, open: 1900, speed: 300},
    {id: 3, kind: 'other', board: '<Ext>', device: null, channel_num: 0, channel: 'S1',
      group: 'Body/Other', label: '<b>Aux</b>', closed: 1200, open: 1800, speed: 0},
  ];

  const items = S.normalize(data);
  // Servo 2 moved from Amidala into Dome/Periscope via override.
  const areas = JSON.parse(JSON.stringify(S.areas(items)));
  assert.deepEqual(areas.map((a) => a.name), ['All', 'Body', 'Dome', 'Amidala']);
  const groups = S.groupItems(items);
  const html = S.groupsHtml(groups, {
    stopped: false,
    editingId: 'capi:ASTRO:0',
    collapsedAreas: {},
    pctById: {},
  });
  assert.match(html, /Configure Maestro on Serial &amp; I&#178;C/);
  assert.match(html, /No live link — stored on Amidala/);
  assert.match(html, /&lt;b&gt;Aux&lt;\/b&gt;/);
  assert.match(html, /&lt;Ext&gt;/);
  assert.match(html, /Saved on Amidala/);
  assert.match(html, /Label \(saved on Amidala\)/);
  assert.match(html, /Clear override/);
  // Read-only CAPI label/group inputs stay enabled so Amidala stores overrides.
  assert.doesNotMatch(html, /name="label"[^>]*disabled/);
  assert.doesNotMatch(html, /name="group"[^>]*disabled/);

  const manualEditHtml = S.groupsHtml(groups, {editingId: 'manual:1', pctById: {}});
  assert.match(manualEditHtml, /Maestro Control Center/);
  assert.match(manualEditHtml, /deleteManual\(1,/);

  const addHtml = S.addFormHtml({kind: 'maestro', maestroReady: false, wcbReady: true});
  assert.match(addHtml, /Maestro Control Center/);
  assert.match(addHtml, /\/config\/serial-ports/);

  assert.equal(S.canMoveManual({kind: 'maestro'}, data), false);
  assert.equal(S.canMoveManual({kind: 'wcb_maestro'}, data), true);
  assert.equal(S.canMoveManual({kind: 'other'}, data), false);
  assert.ok(S.groupSuggestions(items).includes('Dome/Periscope'));
});

test('named servo groups serialize tokens, suggest tags, and render editor', () => {
  const data = {
    stopped: false,
    amidala: [{index: 3, channel: 'Servo 4', label: 'Lift', group: 'Dome/Periscope', owner: ''}],
    boards: [{
      id: 'ASTRO', name: 'Astro', status: 'reporting', link: 'main', unsaved: false, loaded: true, loading: false,
      servos: [
        {index: 8, channel: 'P9', group: 'Dome/Pie', label: 'Pie 1', closed: 1000, open: 2000, speed: 150, managed: false, readonly: []},
        {index: 9, channel: 'P10', group: 'Dome/Pie', label: 'Pie 2', closed: 1000, open: 2000, speed: 150, managed: false, readonly: []},
        {index: 10, channel: 'P11', group: 'Dome/Holos', label: 'Holo 1', closed: 1000, open: 2000, speed: 150, managed: true, readonly: []},
      ],
    }],
    manual: [{id: 2, kind: 'maestro', board: 'Maestro', channel: 'CH0', group: 'Body/Arms', label: 'Arm', closed: 1000, open: 2000, speed: 400}],
    groups: [{
      name: 'Top Pies',
      members: [
        {kind: 'capi', board: 'ASTRO', id: 8, invert: false},
        {kind: 'capi', board: 'ASTRO', id: 9, invert: true},
        {kind: 'amidala', board: '', id: 3, invert: false},
        {kind: 'manual', board: '', id: 2, invert: true},
      ],
    }],
  };
  const items = S.normalize(data);
  assert.equal(S.serializeMembers(data.groups[0].members), 'c:ASTRO:8,~c:ASTRO:9,a:3,~m:2');
  assert.equal(S.isValidGroupName('Pie Panels'), true);
  assert.equal(S.isValidGroupName('Bad|Name'), false);
  assert.equal(S.isValidGroupName('Bad,Name'), false);

  const sugg = S.capiTagSuggestions(items, data.groups);
  assert.equal(sugg.length, 1);
  assert.equal(sugg[0].tag, 'Dome/Pie');
  assert.equal(sugg[0].suggestedName, 'Pie');

  const html = S.namedGroupsHtml(data.groups, items, {
    stopped: false,
    editingGroupKey: 'Top Pies',
    groupDraft: {origName: 'Top Pies', name: 'Top Pies', members: data.groups[0].members},
    groupPctByName: {'Top Pies': 40},
  });
  assert.match(html, /Top Pies/);
  assert.match(html, /4 servos/);
  assert.match(html, /~Pie 2/);
  assert.match(html, /Quick-create from tag/);
  assert.match(html, /Delete Group/);
});
