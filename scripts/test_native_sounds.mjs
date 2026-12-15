// Tests for web/assets/native-sounds.js (P4.3): the SD card's sound library
// on the Audio page, with play and stop. Node 18+ only, no npm packages:
//   node --test scripts/test_native_sounds.mjs
import test from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import path from 'node:path';
import vm from 'node:vm';
import {fileURLToPath} from 'node:url';

const root = path.join(path.dirname(fileURLToPath(import.meta.url)), '..');
const ctx = vm.createContext({});
const f = 'web/assets/native-sounds.js';
vm.runInContext(fs.readFileSync(path.join(root, f), 'utf8'), ctx, {filename: f});
const N = ctx.NativeSounds;

const lib = {
  available: true, root: '/sounds', count: 3, skipped: 0,
  sounds: [
    {folder: '', name: 'beep', format: 'mp3', bytes: 10},
    {folder: 'happy', name: 'chirp', format: 'wav', bytes: 10},
    {folder: 'happy', name: 'it\'s "fine"', format: 'wav', bytes: 10},
  ],
};

test('a sound is named by folder and name', () => {
  assert.equal(N.ref({folder: '', name: 'beep'}), 'beep');
  assert.equal(N.ref({folder: 'happy', name: 'chirp'}), 'happy/chirp');
});

test('messages for no output, an empty card and skipped files', () => {
  assert.match(N.message({available: false}), /no audio output/);
  assert.match(N.message({available: true, root: '/sounds', count: 0, skipped: 0}), /No sounds.*\/sounds.*Rescan/);
  assert.equal(N.message(lib), '');
  assert.match(N.message({...lib, skipped: 1}), /^1 file was skipped/);
  assert.match(N.message({...lib, skipped: 2}), /^2 files were skipped/);
});

test('rows group by folder, with a random play per folder', () => {
  const h = N.rows(lib);
  assert.equal((h.match(/class="snd-folder"/g) || []).length, 1);
  assert.match(h, /data-ref="happy" onclick/);                // the folder's random play
  assert.match(h, /data-ref="beep" onclick/);
  assert.match(h, /data-ref="happy\/chirp" onclick/);
  assert.ok(h.indexOf('beep') < h.indexOf('snd-folder'));      // top level first
  assert.match(h, /it's &quot;fine&quot;/);                    // escaped
  assert.match(h, /data-ref="happy\/it's &quot;fine&quot;"/);
  assert.equal(N.rows(null), '');
});
