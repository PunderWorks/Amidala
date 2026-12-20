// Regression tests for web/config/library.html checkbox toggling and save
// coalescing. Node 18+ only, no npm packages:
//   node --test scripts/test_library_page.mjs
import test from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import path from 'node:path';
import vm from 'node:vm';
import { fileURLToPath } from 'node:url';

const root = path.join(path.dirname(fileURLToPath(import.meta.url)), '..');
const html = fs.readFileSync(path.join(root, 'web/config/library.html'), 'utf8');
const bodyStart = html.indexOf('<body>');
const scriptOpen = html.lastIndexOf('<script>');
const scriptClose = html.indexOf('</script>', scriptOpen);
assert.ok(scriptOpen > bodyStart && scriptClose > scriptOpen, 'library.html must contain its body inline script');
const inlineScript = html.slice(scriptOpen + '<script>'.length, scriptClose);

const flushMicrotasks = () => new Promise((r) => setImmediate(r));

function makeEl(id) {
  const classes = new Set();
  return {
    id,
    checked: false,
    disabled: false,
    textContent: '',
    innerHTML: '',
    classList: {
      toggle(name, on) { if (on) classes.add(name); else classes.delete(name); },
      contains(name) { return classes.has(name); },
    },
  };
}

async function createHarness(initialCfg = { liboff: '' }) {
  const elements = new Map();
  const getEl = (id) => {
    if (!elements.has(id)) elements.set(id, makeEl(id));
    return elements.get(id);
  };
  const posts = [];
  const toasts = [];

  const ctx = {
    document: { getElementById: getEl },
    fetch: () => Promise.resolve({ json: () => Promise.resolve({ ...initialCfg }) }),
    postConfig: (key, value) => new Promise((resolve, reject) => {
      posts.push({ key, value, resolve, reject });
    }),
    showToast: (msg, err) => toasts.push({ msg, err: !!err }),
    esc: (s) => String(s),
    Object,
    Array,
    String,
  };
  ctx.window = ctx;
  vm.createContext(ctx);
  for (const f of ['web/assets/command-library.js', 'web/assets/command-picker.js']) {
    vm.runInContext(fs.readFileSync(path.join(root, f), 'utf8'), ctx, { filename: f });
  }
  vm.runInContext(inlineScript, ctx, { filename: 'web/config/library.html' });
  await flushMicrotasks();
  return { ctx, getEl, posts, toasts };
}

test('single checkbox toggle never disables checkboxes during or after save', async () => {
  const { ctx, getEl, posts, toasts } = await createHarness({ liboff: '' });
  const total = ctx.COMMAND_LIBRARY.devices.length;
  const firstId = ctx.COMMAND_LIBRARY.devices[0].id;
  const secondId = ctx.COMMAND_LIBRARY.devices[1].id;

  ctx.toggleLibDevice(firstId, false);
  // While save is in flight, checkboxes stay enabled (not greyed out)
  assert.equal(getEl('lib-dev-' + firstId).disabled, false);
  assert.equal(getEl('lib-dev-' + secondId).disabled, false);
  assert.equal(getEl('lib-dev-' + firstId).checked, false);
  assert.equal(getEl('lib-row-' + firstId).classList.contains('is-off'), true);
  assert.equal(getEl('lib-count').textContent, `${total - 1} of ${total} enabled`);
  assert.equal(posts.length, 1);
  assert.equal(posts[0].key, 'liboff');
  assert.equal(posts[0].value, firstId);

  posts[0].resolve({ ok: true });
  await flushMicrotasks();

  // After save succeeds, checkboxes remain enabled and toast confirms save
  assert.equal(getEl('lib-dev-' + firstId).disabled, false);
  assert.equal(getEl('lib-dev-' + secondId).disabled, false);
  assert.equal(ctx._cfg.liboff, firstId);
  assert.deepEqual(toasts, [{ msg: 'Saved', err: false }]);
});

test('rapid checkbox toggles stay enabled and coalesce into sequential saves', async () => {
  const { ctx, getEl, posts, toasts } = await createHarness({ liboff: '' });
  const [d1, d2, d3] = ctx.COMMAND_LIBRARY.devices.slice(0, 3).map((d) => d.id);

  ctx.toggleLibDevice(d1, false);
  ctx.toggleLibDevice(d2, false);
  ctx.toggleLibDevice(d3, false);

  assert.equal(posts.length, 1);
  assert.equal(posts[0].value, d1);
  for (const id of [d1, d2, d3]) {
    assert.equal(getEl('lib-dev-' + id).disabled, false);
    assert.equal(getEl('lib-dev-' + id).checked, false);
  }

  posts[0].resolve({ ok: true });
  await flushMicrotasks();

  // Coalesced second request carries all 3 disabled devices
  assert.equal(posts.length, 2);
  assert.equal(posts[1].value, `${d1},${d2},${d3}`);
  assert.equal(toasts.length, 0);

  posts[1].resolve({ ok: true });
  await flushMicrotasks();

  assert.equal(ctx._cfg.liboff, `${d1},${d2},${d3}`);
  for (const id of [d1, d2, d3]) {
    assert.equal(getEl('lib-dev-' + id).disabled, false);
  }
  assert.deepEqual(toasts, [{ msg: 'Saved', err: false }]);
});

test('failed save and network error roll back to last saved liboff and keep checkboxes enabled', async () => {
  const d1 = (await createHarness()).ctx.COMMAND_LIBRARY.devices[0].id;
  const { ctx, getEl, posts, toasts } = await createHarness({ liboff: d1 });
  const d2 = ctx.COMMAND_LIBRARY.devices[1].id;

  // HTTP failure
  ctx.toggleLibDevice(d2, false);
  assert.equal(getEl('lib-dev-' + d2).checked, false);
  posts[0].resolve({ ok: false });
  await flushMicrotasks();

  assert.equal(ctx._cfg.liboff, d1);
  assert.equal(getEl('lib-dev-' + d1).checked, false);
  assert.equal(getEl('lib-dev-' + d2).checked, true);
  assert.equal(getEl('lib-dev-' + d2).disabled, false);
  assert.deepEqual(toasts[0], { msg: 'Failed', err: true });

  // Network rejection
  ctx.toggleLibDevice(d2, false);
  posts[1].reject(new Error('offline'));
  await flushMicrotasks();

  assert.equal(ctx._cfg.liboff, d1);
  assert.equal(getEl('lib-dev-' + d2).checked, true);
  assert.equal(getEl('lib-dev-' + d2).disabled, false);
  assert.deepEqual(toasts[1], { msg: 'Network error', err: true });
});

test('setAllLibDevices updates checkboxes and Enable All / Disable All buttons cleanly', async () => {
  const { ctx, getEl, posts } = await createHarness({ liboff: '' });
  const devs = ctx.COMMAND_LIBRARY.devices;

  assert.equal(getEl('lib-enable-all').disabled, true);
  assert.equal(getEl('lib-disable-all').disabled, false);

  ctx.setAllLibDevices(false);
  assert.equal(getEl('lib-count').textContent, `0 of ${devs.length} enabled`);
  assert.equal(getEl('lib-enable-all').disabled, false);
  assert.equal(getEl('lib-disable-all').disabled, true);
  for (const d of devs) {
    assert.equal(getEl('lib-dev-' + d.id).checked, false);
    assert.equal(getEl('lib-dev-' + d.id).disabled, false);
  }
  posts[0].resolve({ ok: true });
  await flushMicrotasks();

  ctx.setAllLibDevices(true);
  assert.equal(getEl('lib-count').textContent, `${devs.length} of ${devs.length} enabled`);
  assert.equal(getEl('lib-enable-all').disabled, true);
  assert.equal(getEl('lib-disable-all').disabled, false);
  assert.equal(posts[1].value, '');
  for (const d of devs) {
    assert.equal(getEl('lib-dev-' + d.id).checked, true);
    assert.equal(getEl('lib-dev-' + d.id).disabled, false);
  }
});
