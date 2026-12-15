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

test('folders are counted in the API order, top level first', () => {
  const f = JSON.parse(JSON.stringify(N.folders(lib)));
  assert.deepEqual(f, [{folder: '', count: 1}, {folder: 'happy', count: 2}]);
  assert.deepEqual(JSON.parse(JSON.stringify(N.folders(null))), []);
});

test('the first view is a tile per folder, with a random play for named folders', () => {
  const h = N.view(lib, null);
  assert.equal((h.match(/class="snd-tile snd-folder"/g) || []).length, 2);
  assert.match(h, /data-folder="" onclick="NativeSounds\.open/);
  assert.match(h, />Top level</);
  assert.match(h, /data-folder="happy"/);
  assert.match(h, />2 sounds</);
  assert.match(h, />1 sound</);
  assert.equal((h.match(/class="snd-rand"/g) || []).length, 1);   // not for the top level
  assert.match(h, /class="snd-rand"[^>]*data-ref="happy"/);
  assert.doesNotMatch(h, /chirp/);                                 // no sounds yet
});

test('a folder shows its sounds as tiles that play, and a way back', () => {
  const h = N.view(lib, 'happy');
  assert.equal((h.match(/class="snd-tile snd-sound"/g) || []).length, 2);
  assert.match(h, /data-ref="happy\/chirp" onclick="NativeSounds\.play/);
  assert.match(h, /data-ref="happy\/it's &quot;fine&quot;"/);      // escaped
  assert.match(h, /NativeSounds\.open\(null\)/);
  assert.match(h, /happy · 2 sounds/);
  assert.match(h, /data-ref="happy" onclick="NativeSounds\.play\(this\.dataset\.ref\)">&#9654; Random/);
  assert.doesNotMatch(h, /beep/);
  const top = N.view(lib, '');
  assert.match(top, /data-ref="beep"/);
  assert.doesNotMatch(top, /Random/);                              // the top level has no name
  assert.equal(N.view(null, null), '');
  assert.equal(N.view({...lib, sounds: []}, null), '');
});
