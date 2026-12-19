// Tests for web/assets/axes-ui.js (Droid Control Axes tab, AXIS v1).
import test from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import path from 'node:path';
import vm from 'node:vm';
import {fileURLToPath} from 'node:url';

const root = path.join(path.dirname(fileURLToPath(import.meta.url)), '..');
const ctx = vm.createContext({});
vm.runInContext(fs.readFileSync(path.join(root, 'web/assets/axes-ui.js'), 'utf8'), ctx);
const A = ctx.AxesUI;

const SAMPLE = {
  stopped: false,
  stop_reason: '',
  boards: [{
    id: 'PERI',
    name: 'Periscope',
    status: 'reporting',
    lastOp: {seq: 0, ok: true, error: ''},
    axes: [
      {index: 0, group: 'Head/Periscope', label: 'Lift', unit: 'pct', min: 0, max: 100, pos: 25,
       state: 'idle', canHome: true, canRel: true, canVel: false, wraps: false, managed: false},
      {index: 1, group: 'Head/Periscope', label: 'Rotator', unit: 'deg', min: 0, max: 360, pos: null,
       state: 'unhomed', canHome: true, canRel: true, canVel: true, wraps: true, managed: false},
      {index: 2, group: 'Head/Periscope', label: 'Auto', unit: 'pct', min: 0, max: 100, pos: 50,
       state: 'moving', canHome: false, canRel: false, canVel: false, wraps: false, managed: true},
    ],
  }],
};

test('hasAxes, unitSuffix, nudgeStep, and formatPos', () => {
  assert.equal(A.hasAxes(null), false);
  assert.equal(A.hasAxes({boards: []}), false);
  assert.equal(A.hasAxes(SAMPLE), true);
  assert.equal(A.unitSuffix('pct'), '%');
  assert.equal(A.unitSuffix('deg'), '°');
  assert.equal(A.unitSuffix('mm'), ' mm');
  assert.equal(A.nudgeStep('deg', 0, 360), 15);
  assert.equal(A.nudgeStep('pct', 0, 100), 10);
  assert.equal(A.formatPos(SAMPLE.boards[0].axes[0]), '25%');
  assert.equal(A.formatPos(SAMPLE.boards[0].axes[1]), '—');
});

test('renderAxesHtml renders controls, velocity, managed Stop-only, and stopped banner', () => {
  const html = A.renderAxesHtml(SAMPLE);
  assert.match(html, /PERI — Periscope/);
  assert.match(html, /axisMove\('PERI',0,100\)/);
  assert.match(html, /axisRel\('PERI',0,-10\)/);
  assert.match(html, /axisVel\('PERI',1,50\)/);
  assert.match(html, /axisHome\('PERI','0'\)/);
  assert.match(html, /axisStop\('PERI','2'\)/);
  assert.doesNotMatch(html, /axisMove\('PERI',2,/);

  const stopped = A.renderAxesHtml(Object.assign({}, SAMPLE, {stopped: true, stop_reason: 'E-Stop'}));
  assert.match(stopped, /Motion stopped: E-Stop/);
  assert.match(stopped, /disabled onclick="axisMove\('PERI',0,100\)"/);
  // Stop stays enabled even during E-Stop.
  assert.match(stopped, /<button class="grid-btn ax-btn ax-stop" onclick="axisStop\('PERI','0'\)">Stop<\/button>/);
});
