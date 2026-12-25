// Tests for the page behind a modal (lockPageScroll() in web/assets/edit.js),
// for the style rules that fix layout bugs only a phone or a long list shows
// (#452, #453, #454), and for the shared tab look (#451). Run with: node --test scripts/test_*.mjs

import { test } from 'node:test';
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import vm from 'node:vm';

const read = (p) => readFileSync(new URL('../web/' + p, import.meta.url), 'utf8');

// Only the modal section: the rest of edit.js builds page furniture on load.
function loadEditJs(scrollY) {
  const src = read('assets/edit.js').match(/\/\/ -+ modals -+\n([\s\S]*?)\/\/ -+ help -+\n/)[1];
  const classes = new Set();
  const body = {
    style: {},
    classList: { add: (c) => classes.add(c), remove: (c) => classes.delete(c) },
  };
  const window = { scrollY, innerWidth: 1000, scrollTo(x, y) { this.scrollY = y; } };
  const document = { body, documentElement: { clientWidth: 985 } };
  const ctx = vm.createContext({ window, document });
  vm.runInContext(src, ctx);
  return { ctx, body, classes, window };
}

test('locking holds the page where it was, and unlocking puts it back', () => {
  const { ctx, body, classes, window } = loadEditJs(640);
  ctx.lockPageScroll();
  assert.ok(classes.has('scroll-locked'));
  assert.equal(body.style.top, '-640px');
  assert.equal(body.style.right, '15px'); // the scrollbar's width
  window.scrollY = 0; // what a fixed body does to the page
  ctx.unlockPageScroll();
  assert.ok(!classes.has('scroll-locked'));
  assert.equal(body.style.top, '');
  assert.equal(body.style.right, '');
  assert.equal(window.scrollY, 640);
});

test('a second lock keeps the first position; an unlock without a lock does nothing', () => {
  const { ctx, window } = loadEditJs(300);
  ctx.unlockPageScroll();
  assert.equal(window.scrollY, 300);
  ctx.lockPageScroll();
  window.scrollY = 0;
  ctx.lockPageScroll();
  ctx.unlockPageScroll();
  assert.equal(window.scrollY, 300);
  window.scrollY = 50;
  ctx.unlockPageScroll();
  assert.equal(window.scrollY, 50);
});

test('every full-screen modal page locks and unlocks the page', () => {
  for (const page of ['config/controllers.html', 'config/serial-strings.html']) {
    const html = read(page);
    assert.match(html, /classList\.remove\('hidden'\);\n\s*lockPageScroll\(\)/, page);
    assert.match(html, /classList\.add\('hidden'\);\n\s*unlockPageScroll\(\)/, page);
  }
});

test('iOS text enlarging is off on every page', () => {
  assert.match(read('assets/common.css'), /html \{[^}]*-webkit-text-size-adjust: 100%/);
});

test("the picker's filter tabs keep their height above a long list", () => {
  const rule = read('assets/controllers.css').match(/\.pk-tabs \{[^}]*\}/)[0];
  assert.match(rule, /flex-shrink: 0/);
});

test('modal fields are 16px on touch screens, so iOS does not zoom in on them', () => {
  assert.match(read('assets/controllers.css'), /pointer: coarse\) \{\s*\.pk-search[^}]*font-size: 16px/);
  assert.match(read('assets/commands.css'), /pointer: coarse\) \{\s*\.ed-input[^}]*font-size: 16px/);
});

test('the selected tab is filled in, and only common.css says how', () => {
  const selected = ['.tab.active', '.seg-btn.active', '.side-btn.active', '.trig-mode-btn.active',
    '.pk-tab.active', '.sv-chip.on', '.m-pill.active', '.cat-chip.active', '.bin-tab.active'];
  const rules = (css) => [...css.replace(/\/\*[\s\S]*?\*\//g, '').matchAll(/([^{}]+)\{([^{}]*)\}/g)]
    .map((m) => ({ sels: m[1].split(',').map((s) => s.trim()), body: m[2] }));
  const common = rules(read('assets/common.css'));
  for (const sel of selected) {
    assert.ok(common.some((r) => r.sels.includes(sel) && /background: var\(--accent\)/.test(r.body)), sel);
  }
  for (const file of ['assets/controllers.css', 'assets/commands.css', 'assets/sequences.css', 'assets/power.css',
    'config/servos.html', 'config/drive.html', 'droid-control.html', 'power-circuit.html']) {
    for (const r of rules(read(file))) {
      for (const sel of r.sels) {
        if (selected.some((s) => sel.endsWith(s))) assert.doesNotMatch(r.body, /background|(^|[^-])color/, file + ' ' + sel);
      }
    }
  }
});

test("a long command name can't widen the picker's list on a phone", () => {
  const css = read('assets/controllers.css');
  assert.doesNotMatch(css, /\.pk-grid \{[^}]*grid-template-columns: 1fr/);
  assert.match(css, /\.pk-grid \{ grid-template-columns: minmax\(0, 1fr\); \}/);
});

test("the live demo's notice sits below modals and can be hidden", () => {
  const demo = readFileSync(new URL('./demo/demo-mock.js', import.meta.url), 'utf8');
  const z = Number(demo.match(/bar\.style\.cssText = 'position:sticky;top:0;z-index:(\d+)/)[1]);
  for (const [file, sel] of [['controllers', 'picker'], ['commands', 'ed']]) {
    const modal = read(`assets/${file}.css`).match(new RegExp(`\\.${sel}-backdrop \\{[^}]*z-index: (\\d+)`))[1];
    assert.ok(z < Number(modal), file);
  }
  assert.match(demo, /amidala-demo-close/);
});
