import { test } from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import vm from 'node:vm';

const src = fs.readFileSync('web/assets/lights-ui.js', 'utf8');
const ctx = { module: { exports: {} }, exports: {} };
vm.runInNewContext(src, ctx);
const LightsUI = ctx.module.exports;

test('hasLights and formatColor', () => {
  assert.equal(LightsUI.hasLights(null), false);
  assert.equal(LightsUI.hasLights({ boards: [] }), false);
  assert.equal(LightsUI.hasLights({ boards: [{ id: 'PERI', zones: [] }] }), true);
  assert.equal(LightsUI.formatColor('#0a84ff'), '0A84FF');
  assert.equal(LightsUI.formatColor('invalid'), null);
  assert.equal(LightsUI.formatColor(null), null);
});

test('renderLightsHtml renders controls, swatches, modes, random, and blackout', () => {
  const html = LightsUI.renderLightsHtml({
    boards: [{
      id: 'PERI',
      name: 'Periscope',
      status: 'reporting',
      zones: [{
        index: 0,
        group: 'Head',
        label: 'Top Ring',
        state: 'on',
        brightness: 75,
        color: '0A84FF',
        mode: 1,
        modeCount: 2,
        canPower: true,
        canBright: true,
        canColor: true,
        canMode: true,
        canRandom: true,
        modes: [{ index: 0, label: 'Solid' }, { index: 1, label: 'Scan' }]
      }]
    }]
  });
  assert.match(html, /All On/);
  assert.match(html, /Blackout/);
  assert.match(html, /Top Ring/);
  assert.match(html, /75%/);
  assert.match(html, /#0A84FF/);
  assert.match(html, /Scan/);
  assert.match(html, /Random/);
});

// Regression: the Lights tab spanned the whole window instead of Droid
// Control's centred column, because its HTML wasn't wrapped in .ctrl-section
// like every other tab's.
test('renderLightsHtml stays inside the centred .ctrl-section column', () => {
  const wrapped = (html) => {
    assert.ok(html.startsWith('<div class="ctrl-section">'), html.slice(0, 60));
    assert.ok(html.endsWith('</div>'));
  };
  wrapped(LightsUI.renderLightsHtml(null));
  wrapped(LightsUI.renderLightsHtml({ boards: [{ id: 'BODY', name: 'Body Controller', status: 'reporting', zones: [] }] }));
  wrapped(LightsUI.renderLightsHtml({
    boards: [{ id: 'PERI', status: 'reporting', zones: [{ index: 0, label: 'Ring', state: 'on', canPower: true }] }]
  }));
});
