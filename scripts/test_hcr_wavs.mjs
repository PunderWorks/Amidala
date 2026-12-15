// Tests for web/assets/hcr-wavs.js (P4.5): the HCR's WAV list on the Audio
// page. Node 18+ only, no npm packages:
//   node --test scripts/test_hcr_wavs.mjs
import test from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import path from 'node:path';
import vm from 'node:vm';
import {fileURLToPath} from 'node:url';

const root = path.join(path.dirname(fileURLToPath(import.meta.url)), '..');
const ctx = vm.createContext({});
const f = 'web/assets/hcr-wavs.js';
vm.runInContext(fs.readFileSync(path.join(root, f), 'utf8'), ctx, {filename: f});
const W = ctx.HcrWavs;

test('lengths read as seconds, then minutes', () => {
  assert.equal(W.length(800), '0.8 s');
  assert.equal(W.length(12499), '12.4 s');
  assert.equal(W.length(59999), '59.9 s');
  assert.equal(W.length(65000), '1:05');
  assert.equal(W.length(0), '0.0 s');
  assert.equal(W.length(-1), '');
  assert.equal(W.length(undefined), '');
});

test('each state says what is going on', () => {
  assert.match(W.message({available: false}), /isn’t an HCR/);
  assert.match(W.message({available: true, state: 'idle', count: 0}), /once the HCR has started/);
  assert.match(W.message({available: true, state: 'reading', count: 3}), /3 so far/);
  assert.match(W.message({available: true, state: 'noreply', count: 0}), /firmware v7/);
  assert.match(W.message({available: true, state: 'incomplete', count: 4}), /4 files listed/);
  assert.match(W.message({available: true, state: 'done', count: 0}), /No WAV files/);
  assert.equal(W.message({available: true, state: 'done', count: 2, truncated: false}), '');
  assert.match(W.message({available: true, state: 'done', count: 255, truncated: true}), /first 255/);
});

test('names lose the number they start with and the .wav ending', () => {
  assert.equal(W.label({n: 12, name: '0012 beep.wav'}), 'beep');
  assert.equal(W.label({n: 12, name: '0012_beep.WAV'}), 'beep');
  assert.equal(W.label({n: 7, name: '0012 beep.wav'}), '0012 beep');  // not its own number
  assert.equal(W.label({n: 3, name: '0003.wav'}), '0003');             // nothing else to show
  assert.equal(W.label({n: 3, name: ''}), '');
});

test('rows show the number padded, the name escaped and the length', () => {
  const h = W.rows({wavs: [{n: 12, ms: 1500, name: '0012 <beep> & "boop".wav'}]});
  assert.match(h, /<span class="wav-n">0012<\/span>/);
  assert.match(h, />&lt;beep&gt; &amp; &quot;boop&quot;</);
  assert.match(h, /title="0012 &lt;beep&gt; &amp; &quot;boop&quot;\.wav"/);
  assert.match(h, /1\.5 s/);
  assert.match(h, /HcrWavs\.play\(12\)/);
  assert.match(h, /HcrWavs\.stop\(\)/);
  assert.equal(W.rows({wavs: []}), '');
  assert.equal(W.rows(null), '');
});
