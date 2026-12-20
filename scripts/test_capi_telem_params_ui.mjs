import { test } from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import vm from 'node:vm';

const src = fs.readFileSync('web/assets/capi-telem-params-ui.js', 'utf8');
const ctx = { module: { exports: {} }, exports: {} };
vm.runInNewContext(src, ctx);
const UI = ctx.module.exports;

test('renderTelemHtml groups channels, formats bool, and shows F/W badges', () => {
  const html = UI.renderTelemHtml({
    boards: [{
      id: 'PERI', name: 'Periscope', status: 'reporting', faults: 1, warnings: 1,
      channels: [
        { index: 0, group: 'Power', key: 'rail_v', label: 'Rail V', type: 'dec', unit: 'V', value: '10.1', fault: true, warn: false },
        { index: 1, group: 'Power', key: 'temp', label: 'Temp', type: 'int', unit: 'C', value: '68', fault: false, warn: true },
        { index: 2, group: 'Switches', key: 'top', label: 'Top', type: 'bool', unit: '', value: '1', fault: false, warn: false },
      ],
    }],
  });
  assert.match(html, /1 fault/);
  assert.match(html, /1 warn/);
  assert.match(html, /tp-fault/);
  assert.match(html, /tp-warning/);
  assert.match(html, /10\.1 V/);
  assert.match(html, /Yes/);
});

test('renderParamsHtml renders typed inputs, RO/Admin/Reboot badges, and showAdmin filter', () => {
  const data = {
    boards: [{
      id: 'PERI', name: 'Periscope', status: 'reporting', unsaved: true,
      params: [
        { index: 0, group: 'Motion', key: 'spd', label: 'Max Speed', type: 'int', min: 10, max: 100, value: '80', readonly: false, admin: false, rebootRequired: false, options: [] },
        { index: 1, group: 'Safety', key: 'mode', label: 'Mode', type: 'enum', value: 'normal', readonly: false, admin: false, rebootRequired: true, options: ['slow', 'normal'] },
        { index: 2, group: 'System', key: 'rev', label: 'Board Rev', type: 'str', value: 'rev-b', readonly: true, admin: true, rebootRequired: false, options: [] },
      ],
    }],
  };
  const hiddenAdmin = UI.renderParamsHtml(data, false);
  assert.match(hiddenAdmin, /Max Speed/);
  assert.match(hiddenAdmin, /Reboot/);
  assert.doesNotMatch(hiddenAdmin, /Board Rev/);

  const withAdmin = UI.renderParamsHtml(data, true);
  assert.match(withAdmin, /Board Rev/);
  assert.match(withAdmin, /RO/);
  assert.match(withAdmin, /Admin/);
  assert.match(withAdmin, /disabled/);

  const offlineHtml = UI.renderParamsHtml({
    boards: [{
      id: 'PERI', name: 'Periscope', status: 'not reporting', unsaved: false,
      params: [
        { index: 0, group: 'Motion', key: 'spd', label: 'Max Speed', type: 'int', min: 10, max: 100, value: '80', readonly: false, admin: false, rebootRequired: false, options: [] },
      ],
    }],
  }, false);
  assert.doesNotMatch(offlineHtml, /disabled/);

  const dupTelem = UI.renderTelemHtml({
    boards: [{ id: 'PERI', name: 'Periscope', status: 'duplicate', faults: 0, warnings: 0, channels: [] }],
  });
  assert.match(dupTelem, /disabled/);
});
