// Tests for web/assets/capi-boards.js (#361): the Network page's daughter
// boards, from GET /api/capi. Node 18+ only, no npm packages:
//   node --test scripts/test_capi_boards.mjs
import test from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import path from 'node:path';
import vm from 'node:vm';
import {fileURLToPath} from 'node:url';

const root = path.join(path.dirname(fileURLToPath(import.meta.url)), '..');
const ctx = vm.createContext({});
const f = 'web/assets/capi-boards.js';
vm.runInContext(fs.readFileSync(path.join(root, f), 'utf8'), ctx, {filename: f});
const C = ctx.CapiBoards;

function board(over) {
  return Object.assign({id: 'ASTRO', name: 'AstroPixels', type: 'ESP32', firmware: '1.4.0+g897e185',
    date: '2026-12-16', status: 'reporting', link: 'main', node: null, registered: true,
    unsaved: false, capsRead: true, caps: [], prefixes: []}, over);
}

test('status text and colour', () => {
  assert.deepEqual([...C.status(board())], ['st-ok', 'reporting']);
  assert.deepEqual([...C.status(board({status: 'not reporting'}))], ['st-bad', 'not reporting']);
  assert.deepEqual([...C.status(board({status: 'duplicate'}))], ['st-bad', 'two boards use this ID']);
  assert.deepEqual([...C.status(board({status: 'unknown'}))], ['st-warn', 'not heard yet']);
});

test('the link it answered on', () => {
  assert.equal(C.link(board()), 'main serial port');
  assert.equal(C.link(board({link: 'mesh', node: 5})), 'WCB mesh, node 5');
  assert.equal(C.link(board({link: 'mesh'})), 'WCB mesh');
  assert.equal(C.link(board({link: 'can', node: 30})), 'CAN node 30');
  assert.equal(C.link(board({link: 'can'})), 'CAN bus');
  assert.equal(C.link(board({link: ''})), '—');
});

test('capabilities by name, with counts', () => {
  const b = board({caps: [
    {name: 'SERVO', version: 1, count: 19},
    {name: 'SYS', version: 1, count: null},
    {name: 'LIGHT', version: 1, count: 4},
    {name: 'AXIS', version: 1, count: 2},
    {name: 'TELEM', version: 1, count: 3},
    {name: 'PARAM', version: 1, count: 5},
    {name: 'OTA', version: 1, count: null},
    {name: 'WIFIAP', version: 2, count: null},
    {name: 'LIGHTS', version: 2, count: 3},
  ]});
  assert.equal(C.caps(b), '19 servos, system, 4 lights, 2 axes, 3 telemetry, 5 settings, Wi-Fi update, Wi-Fi AP, 3 LIGHTS');
  assert.equal(C.caps(board({capsRead: false})), 'reading…');
  assert.equal(C.caps(board({capsRead: false, status: 'not reporting'})), '—');
  assert.equal(C.caps(board({registered: false})), '');
  assert.equal(C.caps(board()), 'nothing yet');
});

test('registered boards first, then by ID', () => {
  const s = C.sorted([board({id: 'ZED', registered: false}), board({id: 'BODY'}), board({id: 'ALPHA', registered: false}), board({id: 'ASTRO'})]);
  assert.deepEqual(s.map((b) => b.id), ['ASTRO', 'BODY', 'ALPHA', 'ZED']);
});

test('rows: buttons by registration, and text is escaped', () => {
  const reg = C.rowHtml(board());
  assert.match(reg, /<button onclick="capiPost\('ping','ASTRO'\)">Ping<\/button>/);
  assert.match(reg, /capiPost\('reread','ASTRO'\)/);
  assert.match(reg, /capiForget\('ASTRO'\)/);
  const found = C.rowHtml(board({registered: false}));
  assert.match(found, /capiPost\('register','ASTRO'\)/);
  assert.doesNotMatch(found, /capiPost\('ping'/);
  assert.doesNotMatch(found, /Forget/);
  assert.match(C.rowHtml(board({name: '<b>x</b>'})), /&lt;b&gt;x&lt;\/b&gt;/);
  assert.match(C.rowHtml(board({status: 'not reporting'})), /<tr class="off">/);
  assert.match(C.rowHtml(board({unsaved: true})), /unsaved changes on the board/);
});

test('empty list says what to do, or that it is looking', () => {
  assert.match(C.tableHtml({rollcall: false, boards: []}), /Press Find boards/);
  assert.match(C.tableHtml({rollcall: true, boards: []}), /Looking/);
  assert.match(C.tableHtml({rollcall: false, boards: [board()]}), /<table class="nodes capi-t">/);
});

test('warnings for a duplicate ID or prefix clash, and the hint to register', () => {
  const d = {rollcall: false,
    boards: [board({status: 'duplicate'}), board({id: 'BODY', registered: false})],
    clashes: [{prefix: ':', boards: ['ASTRO', 'BODY']}, {prefix: 'X:', boards: ['A', 'B', 'C']}]};
  assert.deepEqual([...C.warnings(d)], [
    'Two boards answer as ASTRO. Amidala sends it nothing until one of them gets a different ID.',
    'Prefix ":" is declared by ASTRO and BODY. Amidala routes it to neither until one board stops declaring it.',
    'Prefix "X:" is declared by A, B and C. Amidala routes it to neither until one board stops declaring it.',
  ]);
  assert.match(C.hint(d), /^Register the board you want/);
  assert.match(C.hint(d), /without periodic pings/);
  assert.doesNotMatch(C.hint(d), /every 30 seconds/);
  assert.equal(C.hint({rollcall: true, boards: d.boards}), '');
  assert.equal(C.hint({rollcall: false, boards: [board()]}), '');
});

test('command routes: collects sorted non-clashed routes from registered boards', () => {
  const d = {
    boards: [
      board({id: 'ASTRO', name: 'AstroPixels Plus', link: 'main', prefixes: ['DM:', ':']}),
      board({id: 'BODY', name: 'Body Controller', link: 'mesh', node: 4, prefixes: ['BD:', ':']}),
      board({id: 'PERI', name: 'Periscope', link: 'can', node: 30, status: 'not reporting', prefixes: ['PS:']}),
      board({id: 'UNREG', registered: false, capsRead: false, prefixes: ['UN:']}),
      board({id: 'WAIT', registered: true, capsRead: false, prefixes: ['WT:']}),
    ],
    clashes: [{prefix: ':', boards: ['ASTRO', 'BODY']}],
  };
  assert.deepEqual(JSON.parse(JSON.stringify(C.routes(d))), [
    {prefix: 'BD:', id: 'BODY', name: 'Body Controller', link: 'WCB mesh, node 4', off: false},
    {prefix: 'DM:', id: 'ASTRO', name: 'AstroPixels Plus', link: 'main serial port', off: false},
    {prefix: 'PS:', id: 'PERI', name: 'Periscope', link: 'CAN node 30', off: true},
  ]);
});

test('command routes table HTML: rows, escaping, and empty states', () => {
  assert.match(C.routesTableHtml({boards: [], clashes: []}), /No command routes yet/);
  assert.match(C.routesTableHtml({
    boards: [board({prefixes: [':']})],
    clashes: [{prefix: ':', boards: ['ASTRO', 'BODY']}],
  }), /No active command routes/);

  const html = C.routesTableHtml({
    boards: [
      board({id: 'ASTRO', name: '<b>Astro</b>', prefixes: ['<P']}),
      board({id: 'BODY', name: 'Body', link: 'mesh', node: 4, status: 'not reporting', prefixes: ['BD:']}),
    ],
    clashes: [],
  });
  assert.match(html, /<table class="nodes routes-t">/);
  assert.match(html, /<code>&lt;P<\/code>/);
  assert.match(html, /&lt;b&gt;Astro&lt;\/b&gt;/);
  assert.match(html, /<tr class="off">.*not reporting/);
});

test('wifi AP v2 controls, status line, error, and flag-only v1', () => {
  const onHtml = C.rowHtml(board({
    caps: [{name: 'WIFIAP', version: 2, count: null}],
    wifiAp: {controllable: true, known: true, busy: false, state: 'on', ssid: 'Body-AP', ip: '192.168.4.1', error: ''},
  }));
  assert.match(onHtml, /Wi-Fi AP on: Body-AP \(192\.168\.4\.1\)/);
  assert.match(onHtml, /capiWifiAp\('ASTRO',0\)/);
  assert.match(onHtml, /Wi-Fi Off/);

  const offHtml = C.rowHtml(board({
    caps: [{name: 'WIFIAP', version: 2, count: null}],
    wifiAp: {controllable: true, known: true, busy: false, state: 'off', ssid: 'Astro-AP', ip: '', error: ''},
  }));
  assert.match(offHtml, /Wi-Fi AP off/);
  assert.match(offHtml, /capiWifiAp\('ASTRO',1\)/);
  assert.match(offHtml, /Wi-Fi On/);

  const busyHtml = C.rowHtml(board({
    caps: [{name: 'WIFIAP', version: 2, count: null}],
    wifiAp: {controllable: true, known: true, busy: true, state: 'off', ssid: '', ip: '', error: ''},
  }));
  assert.match(busyHtml, /<button disabled>Wi-Fi…<\/button>/);

  const errHtml = C.rowHtml(board({
    caps: [{name: 'WIFIAP', version: 2, count: null}],
    wifiAp: {controllable: true, known: true, busy: false, state: 'off', ssid: '', ip: '', error: 'readonly'},
  }));
  assert.match(errHtml, /Wi-Fi AP: readonly/);

  // Flag-only WIFIAP v1 has no toggle button.
  const v1Html = C.rowHtml(board({
    caps: [{name: 'WIFIAP', version: 1, count: null}],
    wifiAp: null,
  }));
  assert.doesNotMatch(v1Html, /capiWifiAp/);
});

test('SYS buttons: Save only when unsaved, kept enabled when not reporting, hidden on duplicate', () => {
  const cleanHtml = C.rowHtml(board({caps: [{name: 'SYS', version: 1, count: null}], unsaved: false}));
  assert.match(cleanHtml, /capiSys\('ASTRO','reboot'\)/);
  assert.doesNotMatch(cleanHtml, /capiSys\('ASTRO','save'\)/);

  const dirtyHtml = C.rowHtml(board({caps: [{name: 'SYS', version: 1, count: null}], unsaved: true}));
  assert.match(dirtyHtml, /capiSys\('ASTRO','save'\)/);
  assert.match(dirtyHtml, /capiSys\('ASTRO','reboot'\)/);

  const offlineHtml = C.rowHtml(board({
    caps: [{name: 'SYS', version: 1, count: null}, {name: 'WIFIAP', version: 2, count: null}],
    unsaved: true,
    status: 'not reporting',
    wifiAp: {controllable: true, known: true, busy: false, state: 'on', ssid: 'AP', ip: '192.168.4.1', error: ''},
  }));
  assert.match(offlineHtml, /capiSys\('ASTRO','save'\)/);
  assert.match(offlineHtml, /capiSys\('ASTRO','reboot'\)/);
  assert.match(offlineHtml, /<button class="wifi-on" onclick="capiWifiAp\('ASTRO',0\)">/);
  assert.match(offlineHtml, /<button onclick="capiPost\('ping','ASTRO'\)">Ping<\/button>/);
  assert.match(offlineHtml, /capiForget\('ASTRO'\)/);

  const dupHtml = C.rowHtml(board({
    caps: [{name: 'SYS', version: 1, count: null}, {name: 'WIFIAP', version: 2, count: null}],
    unsaved: true,
    status: 'duplicate',
    wifiAp: {controllable: true, known: true, busy: false, state: 'on', ssid: 'AP', ip: '192.168.4.1', error: ''},
  }));
  assert.doesNotMatch(dupHtml, /capiSys/);
  assert.match(dupHtml, /<button class="wifi-on" disabled onclick="capiWifiAp\('ASTRO',0\)">/);
  assert.match(dupHtml, /<button disabled onclick="capiPost\('ping','ASTRO'\)">Ping<\/button>/);
  assert.match(dupHtml, /capiForget\('ASTRO'\)/);
});

test('TELEM F/W pills show on board rows when faults or warnings are non-zero', () => {
  const html = C.rowHtml(board({ telemFaults: 2, telemWarnings: 1 }));
  assert.match(html, /2F/);
  assert.match(html, /1W/);
});
