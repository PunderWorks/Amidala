// Tests for web/assets/native-sounds.js (P4.3): the SD card's sound library
// on the Sounds page: play, stop and upload. Node 18+ only, no npm packages:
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
  folders: ['happy', 'sad'],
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

test('folders are listed in the API order, empty ones too, with their counts', () => {
  const plain = (x) => JSON.parse(JSON.stringify(x));
  assert.deepEqual(plain(N.folders(lib)), [{folder: 'happy', count: 2}, {folder: 'sad', count: 0}]);
  assert.deepEqual(plain(N.folders(null)), []);
  // A sound's folder missing from the list (an older reply) still shows.
  const {folders, ...old} = lib;
  assert.deepEqual(plain(N.folders(old)), [{folder: 'happy', count: 2}]);
});

test('the top shows a tile per folder, then its own sounds, under "Sounds"', () => {
  const h = N.view(lib, '');
  assert.equal((h.match(/class="snd-tile snd-folder snd-drop"/g) || []).length, 2);
  assert.match(h, /data-folder="sad"[^>]*>.*?0 sounds/);           // an empty folder shows
  assert.match(h, /data-folder="happy" onclick="NativeSounds\.open/);
  assert.match(h, />2 sounds</);
  assert.match(h, /draggable="true"[^>]*data-ref="beep" onclick="NativeSounds\.tap/);  // the top's own sound
  assert.doesNotMatch(h, /Top level/);
  assert.doesNotMatch(h, /chirp/);                                 // inside happy
  assert.doesNotMatch(h, /data-folder="[^"]*"[^>]*NativeSounds\.tap/);   // folders don't play
  assert.match(h, /<nav class="snd-crumb"><span class="snd-here">Sounds<\/span><\/nav>/);
  assert.equal(N.view(lib, null), h);                              // null is the top too
});

test('a folder shows its sounds as tiles that play, under Sounds › folder', () => {
  const h = N.view(lib, 'happy');
  assert.equal((h.match(/class="snd-tile snd-sound"/g) || []).length, 2);
  assert.match(h, /data-ref="happy\/chirp" onclick="NativeSounds\.tap/);
  assert.match(h, /<span class="snd-play">&#9654;<\/span>/);
  assert.match(h, /data-ref="happy\/it's &quot;fine&quot;"/);      // escaped
  assert.match(h, /class="snd-up snd-drop" data-folder="" onclick="return NativeSounds\.open\(''\)">Sounds<\/a>/);
  assert.match(h, /&rsaquo;<\/span><span class="snd-here">happy<\/span><span class="snd-sub">2 sounds/);
  assert.doesNotMatch(h, /Random/);
  assert.doesNotMatch(h, /beep/);
  assert.doesNotMatch(h, /snd-folder/);
});

test('an empty card or folder', () => {
  const empty = {...lib, count: 0, folders: [], sounds: []};
  assert.equal(N.view(empty, ''), '<nav class="snd-crumb"><span class="snd-here">Sounds</span></nav>');
  // No sounds but folders: the folders show, so sounds can be uploaded into them.
  assert.match(N.view({...lib, count: 0, sounds: []}, ''), /data-folder="sad"/);
  const sad = N.view(lib, 'sad');
  assert.match(sad, /No sounds here\. <button[^>]*data-folder="sad" onclick="NativeSounds\.removeFolder/);
  assert.match(N.view(null, ''), /Sounds/);
});

test('names follow the firmware rules (sound_upload.h)', () => {
  assert.equal(N.nameRefusal('chirp', false), '');
  assert.equal(N.nameRefusal('x'.repeat(47), false), '');
  assert.match(N.nameRefusal('x'.repeat(48), false), /47 characters/);
  assert.equal(N.nameRefusal('f'.repeat(31), true), '');
  assert.match(N.nameRefusal('f'.repeat(32), true), /31 characters/);
  assert.match(N.nameRefusal('', true), /Give the folder a name/);
  assert.match(N.nameRefusal('._x', false), /start with a dot/);
  for (const bad of ['a/b', 'a\\b', 'a:b', 'a?b', 'a*b', 'a"b', 'a<b', 'a|b', 'a\tb'])
    assert.match(N.nameRefusal(bad, false), /can’t hold/, bad);
  assert.match(N.nameRefusal('dots.', true), /end with a dot/);
  assert.match(N.nameRefusal('space ', false), /end with a dot/);
});

test('an upload plan: replacements by name, refusals with why', () => {
  const p = JSON.parse(JSON.stringify(N.plan(lib, 'happy',
    ['CHIRP.mp3', 'new.WAV', 'song.ogg', 'new.mp3', '.hidden.mp3'])));
  assert.deepEqual(p.upload, [
    {file: 'CHIRP.mp3', name: 'CHIRP', replace: true},              // chirp.wav is there
    {file: 'new.WAV', name: 'new', replace: false},
  ]);
  assert.deepEqual(p.refused.map((r) => r.file), ['song.ogg', 'new.mp3', '.hidden.mp3']);
  assert.match(p.refused[0].why, /MP3 and WAV/);
  assert.match(p.refused[1].why, /same name/);
  const top = N.plan(lib, '', ['beep.wav', 'chirp.mp3']);
  assert.equal(top.upload[0].replace, true);                        // beep.mp3 at the top
  assert.equal(top.upload[1].replace, false);                       // chirp is in happy
  const bad = N.plan(lib, 'a/b', ['x.mp3']);
  assert.equal(bad.upload.length, 0);
  assert.match(bad.refused[0].why, /can’t hold/);
  assert.equal(N.plan(null, 'new', ['x.mp3']).upload[0].replace, false);
});

test('select mode: picked sounds are marked, and tapping picks instead of playing', () => {
  const h = N.view(lib, 'happy', {on: true, refs: {'happy/chirp': true}});
  assert.match(h, /class="snd-tile snd-sound snd-picked"[^>]*data-ref="happy\/chirp" aria-pressed="true"/);
  assert.match(h, /data-ref="happy\/it's &quot;fine&quot;" aria-pressed="false"/);
  assert.match(h, /&#9745;/);
  assert.match(h, /&#9744;/);
  assert.doesNotMatch(N.view(lib, 'happy'), /aria-pressed/);
});

test('a sound can move to the top or any other folder', () => {
  const plain = (x) => JSON.parse(JSON.stringify(x));
  assert.deepEqual(plain(N.targets(lib, 'happy')), [{folder: '', label: 'Sounds'}, {folder: 'sad', label: 'sad'}]);
  assert.deepEqual(plain(N.targets(lib, '')), [{folder: 'happy', label: 'happy'}, {folder: 'sad', label: 'sad'}]);
  assert.deepEqual(plain(N.targets(lib, 'HAPPY')).map((t) => t.folder), ['', 'sad']);
  assert.deepEqual(plain(N.targets({...lib, folders: [], sounds: [lib.sounds[0]]}, '')), []);
});

test('the move bar: chips for each place, off until something is picked', () => {
  const bar = N.moveBar(lib, 'happy', 2);
  assert.match(bar, /Move 2 sounds to/);
  assert.match(bar, /class="snd-chip snd-drop" data-folder="" onclick="NativeSounds\.moveTo\(this\.dataset\.folder\)">&#8962; Sounds</);
  assert.match(bar, /data-folder="sad" onclick/);
  assert.match(N.moveBar(lib, 'happy', 1), /Move 1 sound to/);
  const none = N.moveBar(lib, 'happy', 0);
  assert.match(none, /Pick sounds to move/);
  assert.equal((none.match(/ disabled/g) || []).length, 2);
  assert.match(N.moveBar({...lib, folders: [], sounds: [lib.sounds[0]]}, '', 1), /Make a folder first/);
});
