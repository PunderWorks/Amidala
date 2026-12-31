// Tests for web/assets/diagnostics-logic.js (#385): Droid Status formatting,
// hall effect sensor status, raised errors collection, and power/network summaries.
//   node --test scripts/test_diagnostics.mjs
import test from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import path from 'node:path';
import vm from 'node:vm';
import {fileURLToPath} from 'node:url';

const root = path.join(path.dirname(fileURLToPath(import.meta.url)), '..');
const ctx = vm.createContext({});
const f = 'web/assets/diagnostics-logic.js';
vm.runInContext(fs.readFileSync(path.join(root, f), 'utf8'), ctx, {filename: f});
const D = ctx.DiagnosticsLogic;

test('formatFreeHeap formats bytes as KB or dash when missing', () => {
  assert.equal(D.formatFreeHeap(290816), '284 KB');
  assert.equal(D.formatFreeHeap(0), '—');
  assert.equal(D.formatFreeHeap(null), '—');
  assert.equal(D.formatFreeHeap(undefined), '—');
});

test('formatDomePosition handles obstructed, homing, calibrating, homed, and unhomed', () => {
  assert.equal(D.formatDomePosition(null), '—');
  assert.equal(D.formatDomePosition({dome_state: 'obstructed', dome_homed: true, dome_degrees: 90}), 'Obstructed');
  assert.equal(D.formatDomePosition({dome_state: 'homing', dome_homed: false}), 'Homing…');
  assert.equal(D.formatDomePosition({dome_state: 'calibrating', dome_homed: false}), 'Calibrating…');
  assert.equal(D.formatDomePosition({dome_state: 'homed', dome_homed: true, dome_degrees: 127}), '127°');
  assert.equal(D.formatDomePosition({dome_state: 'manual', dome_homed: false}), 'Not homed');
});

test('describeHallSensor distinguishes non-RoboClaw, active magnet, obstructed, timeout, homing, and clear', () => {
  assert.equal(D.describeHallSensor({dome: 'pwm'}).badge, 'NOT USED');
  assert.equal(D.describeHallSensor({dome_state: 'obstructed'}).badge, 'OBSTRUCTION DETECTED');
  assert.equal(D.describeHallSensor({dome_state: 'obstructed'}).level, 'danger');

  const active = D.describeHallSensor({dome_state: 'homed', dome_homed: true, dome_hall_active: true});
  assert.equal(active.badge, 'DETECTED');
  assert.equal(active.level, 'high');
  assert.match(active.note, /homed/);

  const timeout = D.describeHallSensor({dome_state: 'manual', dome_homing_failed: true});
  assert.equal(timeout.badge, 'NOT DETECTED');
  assert.equal(timeout.level, 'warn');

  assert.equal(D.describeHallSensor({dome_state: 'homing'}).badge, 'HOMING');
  assert.equal(D.describeHallSensor({dome_state: 'calibrating'}).badge, 'CALIBRATING');
  assert.equal(D.describeHallSensor({dome_state: 'homed', dome_homed: true}).badge, 'CLEAR');
  assert.equal(D.describeHallSensor({dome_state: 'manual', dome_homed: false}).level, 'low');
});

test('describeHallSensor and the homing alert say whether the magnet was ever seen', () => {
  const failed = {dome_state: 'manual', dome_homing_failed: true};
  assert.match(D.describeHallSensor({...failed, dome_hall_count: 0}).note, /never seen since startup/);
  assert.match(D.describeHallSensor({...failed, dome_hall_count: 1}).note, /seen once since startup/);
  assert.match(D.describeHallSensor({...failed, dome_hall_count: 5}).note, /seen 5 times since startup/);
  // Waiting to home (the dome isn't enabled yet) shows it too.
  assert.match(D.describeHallSensor({dome_state: 'homing'}).note, /never seen/);
  assert.match(D.describeHallSensor({dome_state: 'homing', dome_hall_active: true, dome_hall_count: 2}).note, /2 times/);

  const detail = (n) => D.collectErrors({...failed, dome_hall_count: n})[0].detail;
  assert.match(detail(0), /5 V supply/);
  assert.match(detail(2), /sensor works/);
});

test('collectErrors returns empty for healthy droid and reports every fault condition', () => {
  assert.equal(
    D.collectErrors(
      {estop: false, powerstop: false, reset_unexpected: false},
      {circuits: [{id: 1, online: true, alert: null}]},
      {enabled: true, bus: {bus_off: 0, state: 'running'}},
      {clashes: []},
    ).length,
    0,
  );

  const errs = D.collectErrors(
    {
      estop: true,
      powerstop: true,
      dome_state: 'obstructed',
      dome_homing_failed: true,
      dome_error: 'M1_OVERCURRENT_WARN',
      reset_unexpected: true,
      reset_reason: 'watchdog',
    },
    {
      circuits: [
        {id: 1, alert: {level: 'warn', text: 'Circuit 1: battery low'}},
        {id: 2, alert: {level: 'danger', text: 'Circuit 2: LM5060 fault, load is off'}},
      ],
    },
    {enabled: true, bus: {bus_off: 1, state: 'bus_off'}},
    {clashes: [{prefix: 'DM:', boards: ['ASTRO', 'BODY']}]},
  );

  const titles = errs.map((e) => e.title);
  assert.ok(titles.includes('Emergency Stop Active'));
  assert.ok(titles.includes('Power Stop Active'));
  assert.ok(titles.includes('Power — Circuit 1'));
  assert.ok(titles.includes('Power — Circuit 2'));
  assert.ok(titles.includes('Dome Obstruction Detected'));
  assert.ok(titles.includes('Dome Homing Failed'));
  assert.ok(titles.includes('Dome Controller Fault'));
  assert.ok(titles.includes('Unexpected Restart'));
  assert.ok(titles.includes('CAN Bus Fault'));
  assert.ok(titles.includes('Command Prefix Clash'));
  // Dome fault links point into the combined Drive Systems page (#dome tab).
  assert.equal(errs.find((e) => e.title === 'Dome Obstruction Detected').href, '/config/drive#dome');
  assert.equal(errs.find((e) => e.title === 'Dome Homing Failed').href, '/config/drive#dome');
  assert.equal(errs.find((e) => e.title === 'Dome Controller Fault').href, '/config/drive#dome');

  // Falls back to info.poweralert when /api/power is unavailable.
  const fallback = D.collectErrors({poweralert: {level: 'danger', text: 'Cutoff imminent'}}, null, null, null);
  assert.equal(fallback.length, 1);
  assert.equal(fallback[0].title, 'Power Alert');
  assert.equal(fallback[0].level, 'danger');
});

test('formatControllerConn formats offline, non-Snips, and Snips battery levels', () => {
  assert.deepEqual({...D.formatControllerConn(false, true, 80, true)}, {level: 'low', text: 'OFFLINE'});
  assert.deepEqual({...D.formatControllerConn(false, false, 80, false)}, {level: 'low', text: 'OFFLINE'});
  assert.deepEqual({...D.formatControllerConn(true, false, 80, false)}, {level: 'high', text: 'CONNECTED'});
  assert.deepEqual({...D.formatControllerConn(true, true, null, false)}, {level: 'high', text: 'CONNECTED'});
  assert.deepEqual({...D.formatControllerConn(true, true, 84, false)}, {level: 'high', text: 'CONNECTED — 84%'});
  assert.deepEqual({...D.formatControllerConn(true, true, 20, false)}, {level: 'warn', text: 'CONNECTED — 20%'});
  assert.deepEqual({...D.formatControllerConn(true, true, 10, false)}, {level: 'danger', text: 'CONNECTED — 10%'});
  assert.deepEqual({...D.formatControllerConn(true, true, 8, true)}, {level: 'high', text: 'CONNECTED — 8% (CHARGING)'});
});

test('summarizePower summarizes seen circuits and handles absent boards', () => {
  const empty = D.summarizePower({power_seen: false}, {circuits: [{id: 1, seen: false}]});
  assert.equal(empty.rows.length, 0);
  assert.equal(empty.emptyText, 'No power boards detected');

  const summary = D.summarizePower(
    {power_seen: true},
    {
      circuits: [
        {id: 1, seen: true, online: true, vbat_mv: 19400, soc: 64, ma: 1800, alert: null},
        {id: 2, seen: true, online: false, alert: {level: 'warn', text: 'offline'}},
      ],
    },
  );
  assert.equal(summary.rows.length, 2);
  assert.equal(summary.rows[0].value, '19.4 V, 64%, 1.8 A');
  assert.equal(summary.rows[0].level, 'high');
  assert.equal(summary.rows[1].value, 'Offline');
  assert.equal(summary.rows[1].level, 'danger');
});

test('summarizeNetwork summarizes CAN bus and registered CAPI boards', () => {
  const v1 = D.summarizeNetwork({can_available: false}, {available: false}, {boards: []});
  assert.equal(v1.canState, 'Not on this board');
  assert.equal(v1.boardsState, 'None registered');

  const v2 = D.summarizeNetwork(
    {can_available: true},
    {
      available: true,
      enabled: true,
      node: 10,
      bus: {state: 'running', bus_off: 0},
      nodes: [{id: 30, online: true}, {id: 61, online: true}, {id: 62, online: false}],
    },
    {
      boards: [
        {id: 'ASTRO', registered: true, status: 'reporting'},
        {id: 'PERI', registered: true, status: 'reporting'},
        {id: 'BODY', registered: false, status: 'offline'},
      ],
    },
  );
  assert.equal(v2.canState, 'Running — Node 10, 2/3 nodes online');
  assert.equal(v2.canLevel, 'warn');
  assert.equal(v2.boardsState, '2 registered, 2 reporting');
  assert.equal(v2.boardsLevel, 'high');
});

test('summarizeNetwork says when CAN is switched off, and when nothing is on the bus', () => {
  const net = {available: true, enabled: false, node: 10, bus: {state: 'off', bus_off: 0}, nodes: []};
  const off = D.summarizeNetwork({can_available: true}, net, null);
  assert.equal(off.canState, 'Turned off in Network settings');
  assert.equal(off.canLevel, 'low');

  // Regression: this was a green "Running — Node 10", as if a board were there.
  const alone = D.summarizeNetwork({can_available: true}, {...net, enabled: true, bus: {state: 'running', bus_off: 0}}, null);
  assert.equal(alone.canState, 'On, no boards found');
  assert.equal(alone.canLevel, 'low');

  const fault = D.summarizeNetwork({can_available: true}, {...net, enabled: true, bus: {state: 'running', bus_off: 1}}, null);
  assert.equal(fault.canLevel, 'danger');
});

test('collectErrors raises TELEM fault and warning alerts for registered boards', () => {
  const errs = D.collectErrors(null, null, null, {
    boards: [
      { id: 'PERI', registered: true, telemFaults: 1, telemWarnings: 2 },
      { id: 'BODY', registered: true, telemFaults: 0, telemWarnings: 1 },
      { id: 'UNREG', registered: false, telemFaults: 3, telemWarnings: 0 },
    ],
  });
  assert.equal(errs.length, 2);
  assert.equal(errs[0].level, 'danger');
  assert.match(errs[0].title, /PERI Telemetry Fault/);
  assert.equal(errs[1].level, 'warn');
  assert.match(errs[1].title, /BODY Telemetry Warning/);
});
