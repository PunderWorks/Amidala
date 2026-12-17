// Tests for web/assets/commands-model.js (#356):
//   node --test scripts/test_commands_model.mjs
import test from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import path from 'node:path';
import vm from 'node:vm';
import {fileURLToPath} from 'node:url';

const root = path.join(path.dirname(fileURLToPath(import.meta.url)), '..');
const ctx = vm.createContext({});
vm.runInContext(fs.readFileSync(path.join(root, 'web/assets/commands-model.js'), 'utf8'), ctx, {
  filename: 'web/assets/commands-model.js',
});
const M = ctx.CommandsModel;

const ROWS = [
  {id: 1, n: 'Vader',      s: 'BD:VADER'},
  {id: 2, n: 'Pie panels', s: 'DM:PIES'},
  {id: 3, n: 'Reset All',  s: 'DM:RESET'},
  {id: 4, n: 'Search',     s: ':PL5:PP100'},
];

const META = {
  favs: [2],
  hidden: [3],
  util: [3],
  cats: [
    {name: 'Music', idx: [1]},
    {name: 'Panels', idx: [2]},
    {name: 'Periscope', idx: [4]},
  ],
};

test('catForIdx, allCategories, and uncategorizedCount read 1-based metadata', () => {
  assert.equal(M.catForIdx(META.cats, 2), 'Panels');
  assert.equal(M.catForIdx(META.cats, 3), '');
  assert.deepEqual(
    Array.from(M.allCategories(META.cats)).map((c) => [c.name, c.count]),
    [['Music', 1], ['Panels', 1], ['Periscope', 1]]
  );
  assert.equal(M.uncategorizedCount(META.cats, ROWS.length), 1);
});

test('buildUsageMap maps controller buttons and gestures for active controller type', () => {
  const buttons = Array.from({length: 30}, () => ({p: {t: 0}, l: {t: 0}, a: {t: 0}, d: {t: 0}}));
  buttons[0].p = {t: 5, x: 2};  // Snips Right Macro 1 Press -> Pie panels (#2)
  buttons[6].p = {t: 5, x: 1};  // Btn 7 is Alt modifier so Press should be skipped
  buttons[6].l = {t: 5, x: 1};  // Long press still counts -> Vader (#1)
  buttons[25].p = {t: 5, x: 2}; // Virtual button Analog 2 -> Left Snips Trigger
  buttons[15].p = {t: 5, x: 99}; // Btn 16 (Snips left Stick Click) is reserved, ignored

  const cfg = {
    controllertype: 1,
    altbtn: 7,
    mutebutton: 22,
    buttons,
    snips_bindings: [
      {u: 1, s: 0, src: 0, t: 6},
      {u: 1, s: 1, src: 0, t: 5},
    ],
    gestures: [{seq: '456', t: 5, x: 2}],
  };

  const used = M.buildUsageMap(cfg);
  assert.deepEqual(Array.from(used[2]), [
    'Right Snips · Macro 1 (Press)',
    'Left Snips · Trigger (Analog 2) (Press)',
    'Gesture 456',
  ]);
  assert.deepEqual(Array.from(used[1]), ['Right Snips · Bumper (Long)']);
  assert.equal(used[99], undefined);
});

test('filterCommands filters by search query, smart views, categories, and computes counts', () => {
  const usedMap = {2: ['Right Snips · Macro 1 (Press)']};
  const all = M.filterCommands(ROWS, META, '', 'all', usedMap);
  assert.equal(all.items.length, 4);
  assert.equal(all.counts.fav, 1);
  assert.equal(all.counts.mapped, 1);
  assert.equal(all.counts.hid, 1);
  assert.equal(all.counts.util, 1);
  assert.equal(all.counts.uncat, 1);

  assert.equal(M.filterCommands(ROWS, META, '', 'fav', usedMap).items[0].row.n, 'Pie panels');
  assert.equal(M.filterCommands(ROWS, META, '', 'mapped', usedMap).items[0].row.n, 'Pie panels');
  assert.equal(M.filterCommands(ROWS, META, '', 'uncat', usedMap).items[0].row.n, 'Reset All');
  assert.equal(M.filterCommands(ROWS, META, '', 'cat:Music', usedMap).items[0].row.n, 'Vader');

  // Query matches command string and category name as well as display name
  assert.equal(M.filterCommands(ROWS, META, 'periscope', 'all', usedMap).items.length, 1);
  assert.equal(M.filterCommands(ROWS, META, 'dm:reset', 'all', usedMap).items[0].row.n, 'Reset All');
});

test('groupByCategory puts Uncategorized last', () => {
  const all = M.filterCommands(ROWS, META, '', 'all', {});
  const groups = M.groupByCategory(all.items);
  assert.deepEqual(
    Array.from(groups).map((g) => g.name),
    ['Music', 'Panels', 'Periscope', 'Uncategorized']
  );
});

test('meta mutation helpers rename, merge, update flags/cats, and shift on delete', () => {
  assert.deepEqual(Array.from(M.applyFlag([1, 2], 2, false)), [1]);
  assert.deepEqual(Array.from(M.applyFlag([1], 3, true)), [1, 3]);

  const moved = M.applyCat(META.cats, 1, 'Panels');
  assert.deepEqual(
    Array.from(moved).map((c) => [c.name, Array.from(c.idx)]),
    [['Panels', [2, 1]], ['Periscope', [4]]]
  );

  // Rename rejects empty and pipe '|'
  assert.equal(M.renameCategory(META.cats, 'Music', 'bad|name').ok, false);
  assert.equal(M.renameCategory(META.cats, 'Music', '  ').ok, false);

  // Rename into existing merges without duplicates
  const merged = M.renameCategory(META.cats, 'Music', 'Panels');
  assert.equal(merged.ok, true);
  assert.deepEqual(
    Array.from(merged.cats).map((c) => [c.name, Array.from(c.idx)]),
    [['Panels', [2, 1]], ['Periscope', [4]]]
  );

  // Deleting index 2 shifts 3->2 and 4->3
  const shifted = M.shiftMetaAfterDelete({
    favs: [2, 4],
    hidden: [3],
    util: [3, 4],
    cats: META.cats,
  }, 2);
  assert.deepEqual(Array.from(shifted.favs), [3]);
  assert.deepEqual(Array.from(shifted.hidden), [2]);
  assert.deepEqual(Array.from(shifted.util), [2, 3]);
  assert.deepEqual(
    Array.from(shifted.cats).map((c) => [c.name, Array.from(c.idx)]),
    [['Music', [1]], ['Periscope', [3]]]
  );
});

test('buildUsageMap includes RC aux switch slots when active', () => {
  const buttons = Array.from({length: 30}, () => ({p: {t: 0}, l: {t: 0}, a: {t: 0}, d: {t: 0}}));
  buttons[0].p = {t: 5, x: 2}; // Ch 7 Momentary Press
  buttons[4].p = {t: 5, x: 2}; // Ch 8 3-Pos Mid
  const cfg = {
    controllertype: 3,
    rcchn: 8,
    rc_aux: [
      {m: 1, sw: 8, inv: 0, t1: 0, t2: 0},
      {m: 3, sw: 1, inv: 0, t1: 0, t2: 0},
    ],
    buttons,
    gestures: [],
  };
  const used = M.buildUsageMap(cfg);
  assert.deepEqual(Array.from(used[2]), [
    'SH (Ch 7) (Press)',
    'SA (Ch 8) · Mid',
  ]);
});
