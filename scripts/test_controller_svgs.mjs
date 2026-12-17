// Tests for web/assets/controllers/*.svg: structure, CSS custom properties,
// interactive g.ctl contracts, and Amidala button mappings.
//   node --test scripts/test_controller_svgs.mjs
import test from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import path from 'node:path';
import {fileURLToPath} from 'node:url';

const dir = path.join(path.dirname(fileURLToPath(import.meta.url)), '../web/assets/controllers');

const EXPECTED = {
  'snips-top.svg': {
    cls: 'snips-top',
    ctls: ['bumper', 'left-up', 'left-down', 'right-up', 'right-down', 'power', 'stick',
           'macro1', 'macro2', 'macro3', 'macro4', 'macro5', 'macro6'],
    btns: { macro1: 0, macro2: 1, macro3: 2, macro4: 3, macro5: 4, macro6: 5,
            bumper: 6, stick: 7, 'left-up': 8, 'left-down': 9, 'right-up': 10, 'right-down': 11 },
  },
  'xbee-top.svg': {
    cls: 'xbee-top',
    ctls: ['trigger-left', 'trigger-right', 'stick', 'top', 'bottom'],
    btns: { 'trigger-right': 1, 'trigger-left': 2, top: 3, bottom: 4, stick: 5 },
  },
  'gamepad-top.svg': {
    cls: 'gamepad-top',
    ctls: ['lt', 'rt', 'lb', 'rb', 'l3', 'dpad', 'r3', 'guide', 'view', 'menu', 'share', 'a', 'b', 'x', 'y'],
    btns: { a: 1, b: 2, x: 3, y: 4, l3: 5, lb: 10, lt: 11, rb: 12, rt: 13 },
  },
  'frsky-top.svg': {
    cls: 'frsky-top',
    ctls: ['se', 'sf', 'sg', 'sh', 'sa', 'sb', 'sc', 'sd', 's1', 's2', 'left-stick', 'right-stick', 'power', 'menu', 'page', 'exit', 'dial'],
    btns: {},
  },
};

test('all 4 controller SVGs exist and satisfy SVG & interactive conventions', () => {
  for (const [file, spec] of Object.entries(EXPECTED)) {
    const svg = fs.readFileSync(path.join(dir, file), 'utf8').trim();
    assert.match(svg, /^<svg\b[^>]*xmlns="http:\/\/www\.w3\.org\/2000\/svg"/);
    assert.match(svg, /<\/svg>$/);
    assert.match(svg, /\bviewBox="[^"]+"/);
    assert.match(svg, /\brole="img"/);
    assert.match(svg, /\baria-label="[^"]+"/);
    assert.ok(svg.includes(`class="${spec.cls}"`), `${file} missing class ${spec.cls}`);
    assert.match(svg, /\.ctl\.on\s+\.cap\b/);
    assert.equal(svg.includes(')html"'), false, `${file} must not contain C++ raw-string terminator`);

    for (const ctl of spec.ctls) {
      assert.ok(svg.includes(`data-ctl="${ctl}"`), `${file} missing data-ctl="${ctl}"`);
    }
    for (const [ctl, btn] of Object.entries(spec.btns)) {
      const re = new RegExp(`data-ctl="${ctl}"[^>]*data-btn="${btn}"|data-btn="${btn}"[^>]*data-ctl="${ctl}"`);
      assert.match(svg, re, `${file} control ${ctl} should map to data-btn="${btn}"`);
    }
  }
});
